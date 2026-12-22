/* SPDX-License-Identifier: MIT */
/*
 * mm-scalejob: the fragment job with which HakiOS's kernel has the G76 stretch the window server's frame over the panel
 * (hakios-s10, drivers/iokit/BoardMali.cpp HakiosMaliScale), made on the Mac so that the kernel needs no compiler.
 *
 *   mm-scalejob SRC_W SRC_H DST_W DST_H > hakios.mali_scale_job.h
 *
 * One job, no vertices and no tiler: a framebuffer descriptor whose pre-frame shader (as Mesa's own colour loads,
 * src/frame.c) samples the source bilinearly at every pixel. Everything it points at is in the one block it prints, whose
 * GPU address is fixed (SCALE_GPU); the kernel fills in the source's address and row pitch and the target's address.
 * The block is read back by Mesa's pandecode before it is printed. Exit: 0, or 1 with the reason.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mm_private.h"
#include "../tests/mm_test.h"

#include "compiler/nir/nir_builder.h"
#include "lib/pan_format.h"
#include "lib/pan_samples.h"
#include "lib/pan_shader.h"
#include "lib/pan_texture.h"
#include "util/u_dynarray.h"

#define SCALE_GPU 0x01000000ull /* under the 32 MB the kernel's allocator starts at (hakios.mali_va.h) */
#define SCALE_BYTES 16384u
/* Addresses no other word of the block can hold, to find the ones the kernel fills in */
#define SRC_GPU 0x123450000ull
#define DST_GPU 0x234560000ull

static uint8_t block[SCALE_BYTES] __attribute__((aligned(4096)));
static uint32_t used;

static struct pan_ptr
take(size_t size, unsigned align)
{
   used = ALIGN_POT(used, align);
   struct pan_ptr p = {.cpu = block + used, .gpu = SCALE_GPU + used};
   used += size;
   if (used > SCALE_BYTES) {
      fprintf(stderr, "mm-scalejob: more than %u bytes\n", SCALE_BYTES);
      exit(1);
   }
   return p;
}
#define TAKE(name) take(pan_size(name), pan_alignment(name))

/* The one place `value` is at, as a byte offset. */
static uint32_t
place_of(uint64_t value)
{
   uint32_t at = 0, n = 0;
   for (uint32_t i = 0; i + 8 <= used; i += 4) {
      uint64_t v;
      memcpy(&v, block + i, 8);
      if (v == value)
         at = i, n++;
   }
   if (n != 1) {
      fprintf(stderr, "mm-scalejob: address %#llx is there %u times, not once\n", (unsigned long long)value, n);
      exit(1);
   }
   return at;
}

static uint64_t
shader(uint64_t gpu_id, const unsigned size[2], struct pan_shader_info *info)
{
   nir_builder builder = nir_builder_init_simple_shader(
      MESA_SHADER_FRAGMENT, pan_get_nir_shader_compiler_options(pan_arch(gpu_id), MESA_SHADER_FRAGMENT, false), "scale");
   nir_builder *b = &builder;
   nir_def *px = nir_fadd_imm(b, nir_u2f32(b, nir_u2u32(b, nir_load_pixel_coord(b))), 0.5);
   nir_def *uv = nir_fmul(b, px, nir_imm_vec2(b, 1.0f / size[0], 1.0f / size[1]));

   nir_tex_instr *tex = nir_tex_instr_create(b->shader, 2);
   tex->op = nir_texop_txl;
   tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
   tex->dest_type = nir_type_float32;
   tex->coord_components = 2;
   tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, uv);
   tex->src[1] = nir_tex_src_for_ssa(nir_tex_src_lod, nir_imm_float(b, 0));
   nir_def_init(&tex->instr, &tex->def, 4, 32);
   nir_builder_instr_insert(b, &tex->instr);

   nir_blend_pan(b, nir_load_cumulative_coverage_pan(b), nir_load_blend_descriptor_pan(b, .base = 0), &tex->def,
                 .src_type = nir_type_float32, .io_semantics.location = FRAG_RESULT_DATA0, .io_semantics.num_slots = 1);
   nir_shader_gather_info(b->shader, nir_shader_get_entrypoint(b->shader));

   struct pan_compile_inputs inputs = {.gpu_id = gpu_id, .is_blit = true};
   struct util_dynarray binary;
   util_dynarray_init(&binary, NULL);
   pan_preprocess_nir(b->shader, gpu_id);
   pan_postprocess_nir(b->shader, &inputs, info);
   pan_shader_compile(b->shader, &inputs, &binary, info);
   ralloc_free(b->shader);
   if (!binary.size || info->tls_size || info->fau.count) {
      fprintf(stderr, "mm-scalejob: %u bytes of code, %u of stack, %u push words: not what is laid out here\n",
              (unsigned)binary.size, info->tls_size, info->fau.count);
      exit(1);
   }
   struct pan_ptr code = take(binary.size + 128, 128); /* (the prefetcher reads past the end) */
   memcpy(code.cpu, binary.data, binary.size);
   util_dynarray_fini(&binary);
   return code.gpu;
}

int
main(int argc, char **argv)
{
   unsigned sw, sh, dw, dh;
   if (argc != 5 || !(sw = atoi(argv[1])) || !(sh = atoi(argv[2])) || !(dw = atoi(argv[3])) || !(dh = atoi(argv[4]))) {
      fprintf(stderr, "usage: mm-scalejob SRC_W SRC_H DST_W DST_H\n");
      return 1;
   }
   struct mm_fake_gpu *fake = mm_fake_gpu_new();
   struct mm_device *dev = fake ? mm_device_new(&fake->gpu) : NULL;
   struct mm_image *src = dev ? mm_image_new(dev, MM_FMT_BGRA8_UNORM, sw, sh, SRC_GPU, ALIGN_POT(sw * 4, 64)) : NULL;
   struct mm_image *dst = dev ? mm_image_new(dev, MM_FMT_BGRA8_UNORM, dw, dh, DST_GPU, dw * 4) : NULL;
   if (!src || !dst) {
      fprintf(stderr, "mm-scalejob: %s\n", mm_last_error());
      return 1;
   }

   struct pan_ptr job = TAKE(FRAGMENT_JOB); /* first: the job's address is the block's */
   struct pan_shader_info info = {0};
   const uint64_t code = shader(fake->gpu.gpu_id, (unsigned[2]){dw, dh}, &info);

   /* the layout, as mm_pass_begin's for one BGRA8 target */
   struct pan_fb_layout fb = {
      .width_px = dw,
      .height_px = dh,
      .render_area_px = pan_fb_bbox_from_xywh(0, 0, dw, dh),
      .tiling_area_px = pan_fb_bbox_from_xywh(0, 0, dw, dh),
      .sample_count = 1,
      .rt_count = 1,
      .rt_formats[0] = dst->image.props.format,
      .z_format = PIPE_FORMAT_NONE,
      .s_format = PIPE_FORMAT_NONE,
      .tile_rt_budget_B = pan_query_optimal_tib_size(PAN_ARCH, dev->model),
      .tile_z_budget_B = pan_query_optimal_z_tib_size(PAN_ARCH, dev->model),
   };
   struct pan_fb_store store = {.rts[0] = pan_fb_store_iview(&dst->view)};
   store.rts[0].always = true; /* every tile written back: no draw ever touches one */
   GENX(pan_select_fb_tile_size)(&fb);
   GENX(pan_align_fb_tiling_area)(&fb, &store);

   struct pan_ptr rsd = take(pan_size(RENDERER_STATE) + pan_size(BLEND), pan_alignment(RENDERER_STATE));
   pan_cast_and_pack(rsd.cpu, RENDERER_STATE, cfg) {
      pan_shader_prepare_rsd(&info, code, &cfg);
      cfg.shader.texture_count = 1;
      cfg.shader.sampler_count = 1;
      cfg.multisample_misc.sample_mask = 0xFFFF;
      cfg.multisample_misc.depth_function = MALI_FUNC_ALWAYS;
      cfg.properties.zs_update_operation = MALI_PIXEL_KILL_FORCE_EARLY;
      cfg.properties.pixel_kill_operation = MALI_PIXEL_KILL_FORCE_EARLY;
   }
   pan_cast_and_pack((char *)rsd.cpu + pan_size(RENDERER_STATE), BLEND, cfg) {
      cfg.round_to_fb_precision = true;
      cfg.internal.mode = MALI_BLEND_MODE_OPAQUE;
      cfg.equation.rgb.a = MALI_BLEND_OPERAND_A_SRC;
      cfg.equation.rgb.b = MALI_BLEND_OPERAND_B_SRC;
      cfg.equation.rgb.c = MALI_BLEND_OPERAND_C_ZERO;
      cfg.equation.alpha = cfg.equation.rgb;
      cfg.equation.color_mask = 0xf;
      cfg.internal.fixed_function.num_comps = 4;
      cfg.internal.fixed_function.conversion.memory_format =
         GENX(pan_dithered_format_from_pipe_format)(fb.rt_formats[0], false);
      cfg.internal.fixed_function.conversion.register_format = MALI_REGISTER_FILE_FORMAT_F32;
   }
   struct pan_ptr viewport = TAKE(VIEWPORT);
   const struct pan_fb_bbox all = pan_fb_bbox_align(fb.render_area_px, 32, 32);
   pan_cast_and_pack(viewport.cpu, VIEWPORT, cfg) {
      cfg.scissor_minimum_x = all.min_x;
      cfg.scissor_minimum_y = all.min_y;
      cfg.scissor_maximum_x = all.max_x;
      cfg.scissor_maximum_y = all.max_y;
   }
   struct mm_sampler *linear = mm_sampler_new(dev, 1, 1, 0, 0);
   struct pan_ptr sampler = TAKE(SAMPLER);
   memcpy(sampler.cpu, &linear->packed, pan_size(SAMPLER));
   struct pan_ptr surface = take(src->payload_size, src->payload_align);
   memcpy(surface.cpu, src->payload_cpu, src->payload_size);
   struct pan_ptr texture = TAKE(TEXTURE);
   memcpy(texture.cpu, &src->texture, pan_size(TEXTURE));
   memcpy((char *)texture.cpu + 16, &surface.gpu, 8); /* TEXTURE's Surfaces, words 4 and 5 */

   struct pan_tls_info none = {0};
   struct pan_ptr tls = TAKE(LOCAL_STORAGE);
   GENX(pan_emit_tls)(&none, tls.cpu);
   struct pan_ptr dcds = take(3 * pan_size(DRAW), pan_alignment(DRAW));
   pan_cast_and_pack(dcds.cpu, DRAW, cfg) {
      cfg.thread_storage = tls.gpu;
      cfg.state = rsd.gpu;
      cfg.viewport = viewport.gpu;
      cfg.textures = texture.gpu;
      cfg.samplers = sampler.gpu;
   }
   struct pan_ptr samples = take(pan_sample_positions_buffer_size(), 64);
   memcpy(samples.cpu, dev->sample_positions.cpu, pan_sample_positions_buffer_size());

   struct pan_ptr fbd = take(ALIGN_POT(pan_size(FRAMEBUFFER), pan_alignment(RENDER_TARGET)) + pan_size(RENDER_TARGET),
                             pan_alignment(FRAMEBUFFER));
   const struct pan_tiler_context no_tiler = {0};
   const struct pan_fb_desc_info desc = {
      .fb = &fb,
      .frame_shaders = {.dcd_pointer = dcds.gpu, .modes[0] = MALI_PRE_POST_FRAME_SHADER_MODE_ALWAYS},
      .store = &store,
      .sample_pos_array_pointer = samples.gpu + pan_sample_positions_offset(pan_sample_pattern(1)),
      .provoking_vertex_first = true,
      .tls = &none,
      .tiler_ctx = &no_tiler,
   };
   const struct pan_fb_descs descs = {
      .fbd = fbd.cpu,
      .rts = (void *)((char *)fbd.cpu + ALIGN_POT(pan_size(FRAMEBUFFER), pan_alignment(RENDER_TARGET))),
   };
   const uint64_t tagged = fbd.gpu | GENX(pan_emit_fb_desc)(&desc, &descs);
   pan_section_pack(job.cpu, FRAGMENT_JOB, PAYLOAD, payload) {
      payload.bound_min_x = fb.tiling_area_px.min_x >> MALI_TILE_SHIFT;
      payload.bound_min_y = fb.tiling_area_px.min_y >> MALI_TILE_SHIFT;
      payload.bound_max_x = fb.tiling_area_px.max_x >> MALI_TILE_SHIFT;
      payload.bound_max_y = fb.tiling_area_px.max_y >> MALI_TILE_SHIFT;
      payload.framebuffer = tagged;
   }
   struct pan_jc chain = {0};
   pan_jc_add_job(&chain, MALI_JOB_TYPE_FRAGMENT, false, false, 0, 0, &job, false);

   /* read back whole by pandecode: every pointer inside the block */
   fake->bos[fake->nr_bos] = (struct mm_bo){.cpu = block, .gpu = SCALE_GPU, .size = SCALE_BYTES, .imported = true,
                                           .name = "scale"};
   fake->live[fake->nr_bos++] = true;
   char *text = NULL;
   const bool ok = mm_test_decode(fake, chain.first_job, &text);
   if (!ok || getenv("MM_SCALEJOB_DECODE"))
      fprintf(stderr, "%s", text ? text : "");
   if (!ok || chain.first_job != SCALE_GPU) {
      fprintf(stderr, "mm-scalejob: pandecode does not take the job\n");
      return 1;
   }

   const uint32_t src_at = place_of(SRC_GPU), dst_at = place_of(DST_GPU);
   uint32_t pitch;
   memcpy(&pitch, block + src_at + 8, 4); /* SURFACE_WITH_STRIDE's Row stride */
   if (pitch != ALIGN_POT(sw * 4, 64)) {
      fprintf(stderr, "mm-scalejob: the source's row pitch is not after its address\n");
      return 1;
   }
   printf("/* Made by mm-scalejob %u %u %u %u (beyond2lte-ios, gpu/scion27/mali-metal/mmtest/scalejob.c); not to be edited.\n"
          " * A Mali-G76 fragment job packed and compiled with Mesa 26.2.6 (MIT). SPDX-License-Identifier: MIT */\n",
          sw, sh, dw, dh);
   printf("#define MALI_SCALE_SRC_W %u\n#define MALI_SCALE_SRC_H %u\n#define MALI_SCALE_DST_W %u\n#define MALI_SCALE_DST_H %u\n",
          sw, sh, dw, dh);
   printf("#define MALI_SCALE_GPU 0x%llxull\n", (unsigned long long)SCALE_GPU);
   printf("#define MALI_SCALE_SRC_WORD %u /* the source's GPU address, two words, then its bytes a row */\n", src_at / 4);
   printf("#define MALI_SCALE_DST_WORD %u /* the target's GPU address, two words (%u bytes a row) */\n", dst_at / 4, dw * 4);
   printf("static const uint32_t mali_scale_job[] = {");
   memset(block + src_at, 0, 12);
   memset(block + dst_at, 0, 8);
   for (uint32_t i = 0; i < DIV_ROUND_UP(used, 4); i++) {
      uint32_t w;
      memcpy(&w, block + 4 * i, 4);
      printf("%s0x%x,", i % 10 ? " " : "\n\t", w);
   }
   printf("\n};\n");
   return 0;
}
