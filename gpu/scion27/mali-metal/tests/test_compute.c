/* SPDX-License-Identifier: MIT */
/*
 * M3's compute path on the fake GPU: kernels from hand-written AIR (shaders/mm_*_cs.ll) through the front end and the
 * Bifrost compiler, a compute pass's COMPUTE jobs compared word for word with what PanVK v6's dispatch packs for the
 * same grid (pan_pack_work_groups_compute, its job_task_split, GENX(pan_emit_tls) of the local storage it sizes), the
 * driver's table read back, pandecode over the chain, and the calls through the ABI with their refusals. The fake GPU
 * runs nothing: what the kernels compute is mmtest's `compute` on the phone.
 */
#include <stdlib.h>
#include <string.h>

#include "mm_private.h"
#include "mm_test.h"
#include "mm_tri_air.h"
#include "mmd_abi.h"

#include "lib/pan_encoder.h"
#include "lib/pan_props.h"
#include "compiler/glsl_types.h"
#include "drm-uapi/drm_fourcc.h"
#include "lib/pan_mod.h"
#include "lib/pan_texture.h"
#include "util/format/u_format.h"

static struct {
   unsigned calls;
   char call[64], reason[256];
} cs_refusal;

static void
cs_on_refusal(const char *call, const char *reason)
{
   cs_refusal.calls++;
   snprintf(cs_refusal.call, sizeof(cs_refusal.call), "%s", call ? call : "(encoder)");
   snprintf(cs_refusal.reason, sizeof(cs_refusal.reason), "%s", reason);
}

/* PanVK's local storage for one dispatch (panvk_per_arch(cmd_dispatch_prepare_tls)), with the props given. */
static void
panvk_tls(const struct pan_kmod_dev_props *props, const uint32_t l[3], const uint32_t g[3], unsigned wls, uint64_t ptr,
          struct mali_local_storage_packed *out, unsigned *total)
{
   struct pan_tls_info tls = {0};
   *total = 0;
   if (wls) {
      const struct pan_compute_dim local = {l[0], l[1], l[2]}, dim = {g[0], g[1], g[2]};
      tls.wls.size = wls;
      tls.wls.instances = pan_calc_wls_instances(&local, props, &dim);
      *total = pan_calc_total_wls_size(wls, tls.wls.instances, pan_query_core_id_range(props));
      tls.wls.ptr = ptr;
   }
   GENX(pan_emit_tls)(&tls, out);
}

static const void *
cpu_of(struct mm_fake_gpu *f, uint64_t gpu, uint64_t size)
{
   const struct mm_bo *bo = mm_fake_gpu_find(f, gpu, size);
   return bo ? (const char *)bo->cpu + (gpu - bo->gpu) : NULL;
}

/* ---- the driver level: kernels, jobs, words ---------------------------------------------------------------------- */

static void
test_kernel_jobs(void)
{
   struct mm_fake_gpu *f = mm_fake_gpu_new();
   struct mm_device *dev = mm_device_new(&f->gpu);
   struct mm_air_library *lib = mm_air_library_new(mm_tg_cs_bc, mm_tg_cs_bc_size, true);
   struct mm_air_function *fn = lib ? mm_air_function_new(lib, "mm_tg_cs") : NULL;
   CHECK(dev && fn && mm_air_function_type(fn) == 3, "the kernel's function: %s", mm_last_error());
   struct mm_kernel *k = fn ? mm_kernel_new(dev, fn) : NULL;
   CHECK(k, "mm_tg_cs compiles: %s", mm_last_error());
   if (!k)
      goto out;
   struct mm_kernel_props kp;
   mm_kernel_get_props(k, &kp);
   CHECK(kp.static_threadgroup_bytes == 256 && kp.threadgroup_arg && kp.threadgroup_arg_base == 256,
         "threadgroup memory: s[64] static, the argument past it (%u, %d, %u)", kp.static_threadgroup_bytes,
         kp.threadgroup_arg, kp.threadgroup_arg_base);
   CHECK(kp.device_buffers == 0x5 && kp.constant_buffers == 0x2, "device buffers 0 and 2, constant buffer 1 (0x%x 0x%x)",
         kp.device_buffers, kp.constant_buffers);
   CHECK(k->table_ubo >= 2 && (k->cs.info.ubo_mask >> k->table_ubo) & 1, "the driver's table is uniform buffer %d, read",
         k->table_ubo);

   struct mm_gpu *g = &f->gpu;
   struct mm_bo out, info, cbuf;
   CHECK(g->ops->bo_new(g->impl, 4096, false, "out", &out) && g->ops->bo_new(g->impl, 4096, false, "info", &info) &&
            g->ops->bo_new(g->impl, 4096, false, "c", &cbuf),
         "buffers");
   *(uint32_t *)cbuf.cpu = 7;
   struct mm_pass *pass = mm_compute_begin(dev);
   struct mm_dispatch d = {.kernel = k, .groups = {4, 1, 1}, .group_size = {16, 1, 1}, .threadgroup_length = 2048};
   d.buffers[0] = (struct mm_buffer_binding){.gpu = out.gpu, .cpu = out.cpu, .size = 4096};
   d.buffers[1] = (struct mm_buffer_binding){.gpu = cbuf.gpu, .cpu = cbuf.cpu, .size = 4};
   d.buffers[2] = (struct mm_buffer_binding){.gpu = info.gpu, .cpu = info.cpu, .size = 4096};
   CHECK(mm_pass_dispatch(pass, &d), "dispatch 1: %s", mm_last_error());
   struct mm_dispatch d2 = d;
   d2.groups[0] = 3, d2.groups[1] = 5, d2.group_size[0] = 8, d2.group_size[1] = 2, d2.threadgroup_length = 0;
   d2.buffers[0].gpu = out.gpu + 1024; /* setBuffer:offset: */
   CHECK(mm_pass_dispatch(pass, &d2), "dispatch 2: %s", mm_last_error());
   struct mm_dispatch bad = d;
   bad.buffers[2].size = 0;
   CHECK(!mm_pass_dispatch(pass, &bad) && strstr(mm_last_error(), "device buffer 2"),
         "a device buffer the kernel uses, unbound: %s", mm_last_error());
   bad = d;
   bad.group_size[0] = 257;
   CHECK(!mm_pass_dispatch(pass, &bad), "a threadgroup past 256 threads");
   bad = d;
   bad.groups[0] = 0;
   CHECK(mm_pass_dispatch(pass, &bad), "an empty grid encodes nothing");
   uint64_t vtc = 0, frag = 1;
   CHECK(mm_pass_end(pass, &vtc, &frag) && vtc && frag == 0, "a compute pass: one chain, no fragment job");
   struct mm_pass_stats st;
   mm_pass_get_stats(pass, &st);
   CHECK(st.jobs == 2 && st.draws == 0 && st.fbd == 0, "two COMPUTE jobs (%u)", st.jobs);

   const struct pan_kmod_dev_props props = {
      .gpu_id = g->gpu_id, .shader_present = 0xffffffffull, .max_threads_per_core = 384, .max_threads_per_wg = 384,
      .max_tasks_per_core = 1,
   };
   const struct mm_dispatch *ds[2] = {&d, &d2};
   for (unsigned i = 0; i < 2; i++) {
      struct mm_dispatch_report r;
      CHECK(mm_pass_dispatch_report(pass, i, &r), "report %u", i);
      const void *job = cpu_of(f, r.job, pan_size(COMPUTE_JOB));
      const uint32_t *table = cpu_of(f, r.table, MM_KT_BYTES);
      const void *tsd = cpu_of(f, r.thread_storage, pan_size(LOCAL_STORAGE));
      if (!job || !table || !tsd) {
         CHECK(false, "dispatch %u's words are mapped", i);
         continue;
      }
      const uint32_t *l = ds[i]->group_size, *gr = ds[i]->groups;
      struct mali_invocation_packed inv;
      pan_pack_work_groups_compute(&inv, gr[0], gr[1], gr[2], l[0], l[1], l[2], false, false);
      CHECK(!memcmp(pan_section_ptr(job, COMPUTE_JOB, INVOCATION), &inv, sizeof(inv)),
            "dispatch %u: INVOCATION is PanVK's word for word", i);
      pan_section_unpack(job, COMPUTE_JOB, PARAMETERS, par);
      CHECK(par.job_task_split == util_logbase2_ceil(l[0] + 1) + util_logbase2_ceil(l[1] + 1) +
                                     util_logbase2_ceil(l[2] + 1),
            "dispatch %u: PanVK's job_task_split (%u)", i, par.job_task_split);
      pan_section_unpack(job, COMPUTE_JOB, HEADER, hdr);
      CHECK(hdr.type == MALI_JOB_TYPE_COMPUTE && hdr.barrier, "dispatch %u: a COMPUTE job behind a barrier", i);
      pan_section_unpack(job, COMPUTE_JOB, DRAW, draw);
      CHECK(draw.state == k->rsd && draw.thread_storage == r.thread_storage && draw.uniform_buffers,
            "dispatch %u: the kernel's RSD, its own thread storage, a uniform buffer table", i);
      const unsigned wls = kp.static_threadgroup_bytes + ds[i]->threadgroup_length;
      struct mali_local_storage_packed want;
      unsigned total;
      panvk_tls(&props, l, gr, wls, r.wls, &want, &total);
      CHECK(r.wls_size == wls && r.wls_total == total && !memcmp(tsd, &want, sizeof(want)),
            "dispatch %u: LOCAL_STORAGE is PanVK's for %u bytes (%u of %u total)", i, wls, r.wls_total, total);
      struct mali_local_storage_packed twin;
      panvk_tls(&props, l, gr, kp.static_threadgroup_bytes, r.wls, &twin, &total);
      CHECK(i == 1 || memcmp(tsd, &twin, sizeof(twin)) != 0,
            "twin: local storage without the argument's length differs and is detected");
      CHECK(!memcmp(table + MM_KT_GROUP_SIZE / 4, l, 12) && !memcmp(table + MM_KT_GROUPS / 4, gr, 12),
            "dispatch %u: the table's threadgroup size %ux%ux%u and grid %ux%ux%u", i, table[0], table[1], table[2],
            table[4], table[5], table[6]);
      uint64_t a0, a2;
      memcpy(&a0, table + MM_KT_BUFFERS / 4, 8);
      memcpy(&a2, table + (MM_KT_BUFFERS + 32) / 4, 8);
      CHECK(a0 == ds[i]->buffers[0].gpu && table[(MM_KT_BUFFERS + 8) / 4] == 4096 && a2 == info.gpu,
            "dispatch %u: the device buffers' addresses and lengths (0x%llx)", i, (unsigned long long)a0);
      const struct mali_uniform_buffer_packed *ubo =
         cpu_of(f, draw.uniform_buffers, pan_size(UNIFORM_BUFFER) * k->cs.info.ubo_count);
      if (ubo) {
         pan_unpack(&ubo[k->table_ubo], UNIFORM_BUFFER, tu);
         pan_unpack(&ubo[1], UNIFORM_BUFFER, cu);
         CHECK(tu.pointer == r.table && tu.entries == MM_KT_BYTES / 16 && cu.pointer == cbuf.gpu,
               "dispatch %u: uniform buffers: the table at its slot, constant buffer 1 in place", i);
      }
   }
   char *text = NULL;
   CHECK(mm_test_decode(f, vtc, &text), "pandecode of the compute chain:\n%s", text ? text : "");
   if (text && getenv("MM_TEST_DUMP"))
      mm_test_dump("compute", text);
   CHECK(text && strstr(text, "Compute") != NULL, "pandecode saw compute jobs");
   free(text);
   const struct mm_range *uses;
   bool all;
   const unsigned nu = mm_pass_uses(pass, &uses, &all);
   bool written = false;
   for (unsigned i = 0; i < nu; i++)
      written |= uses[i].gpu == info.gpu && uses[i].written;
   CHECK(written && !all, "the pass names the device buffers as written (cache maintenance of imported memory)");
   mm_pass_destroy(pass);

   /* The kernel's answers about the cores: the kernel's own, then the maxima where it gave none. */
   g->shader_present = 0x3ffff;
   g->max_threads_per_core = 384;
   g->max_threads_per_wg = 384;
   g->max_tasks_per_core = 2;
   pass = mm_compute_begin(dev);
   CHECK(mm_pass_dispatch(pass, &d), "dispatch with the kernel's core mask: %s", mm_last_error());
   struct mm_dispatch_report r;
   const struct pan_kmod_dev_props p18 = {.gpu_id = g->gpu_id, .shader_present = 0x3ffff, .max_threads_per_core = 384,
                                          .max_threads_per_wg = 384, .max_tasks_per_core = 2};
   struct mali_local_storage_packed want;
   unsigned total;
   if (mm_pass_dispatch_report(pass, 0, &r)) {
      panvk_tls(&p18, d.group_size, d.groups, 2304, r.wls, &want, &total);
      CHECK(r.wls_total == total && total < 4096u * 4 * 32 &&
               !memcmp(cpu_of(f, r.thread_storage, pan_size(LOCAL_STORAGE)), &want, sizeof(want)),
            "18 cores, 2 tasks a core: PanVK's sizing (%u bytes)", r.wls_total);
   }
   mm_pass_destroy(pass);

   mm_kernel_destroy(k);
   g->ops->bo_free(g->impl, &out);
   g->ops->bo_free(g->impl, &info);
   g->ops->bo_free(g->impl, &cbuf);
out:
   mm_air_function_destroy(fn);
   mm_air_library_destroy(lib);
   mm_device_destroy(dev);
   mm_fake_gpu_destroy(f);
}

/* ---- the ABI: pipelines, refusals, a compute encoder in a command buffer --------------------------------------- */

static NmbComputePipeline *
pipeline_of(NmbDevice *dev, const void *bc, size_t size, const char *name)
{
   NmbLibrary *l = mmd_library_new(dev, bc, size, true);
   NmbFunction *fn = l ? mmd_function_new(l, name) : NULL;
   NmbComputePipeline *cp = fn ? mmd_compute_pipeline_new(dev, fn) : NULL;
   mmd_function_release(fn);
   mmd_library_release(l);
   return cp;
}

/* Texture indices computed from function constants (mm_locexpr_cs: src at s, dst at d + 1, a third one absent): the
 * records are the destination's at its own index and nobody's at the source's. Read as 0, every one of them, before:
 * VideoToolbox's scaler wrote over its source and the poster stayed black. The destination is sRGB, which the attribute
 * unit cannot encode: bound as its linear twin, the kernel told by the driver's table. */
static void
test_computed_textures(NmbDevice *dev, struct mm_fake_gpu *f, NmbQueue *q)
{
   const int32_t s = 1, d = 2, u = 0;
   const struct NmbConstant k[3] = {{.type = 29, .index = 0, .bytes = &s, .length = 4},
                                    {.type = 29, .index = 1, .bytes = &d, .length = 4},
                                    {.type = 29, .index = 2, .bytes = &u, .length = 4}};
   NmbLibrary *l = mmd_library_new(dev, mm_locexpr_cs_bc, mm_locexpr_cs_bc_size, true);
   for (unsigned with_u = 0; with_u < 2; with_u++) {
      NmbFunction *fn = l ? mmd_function_new_specialized(l, "mm_locexpr_cs", k, 2 + with_u) : NULL;
      NmbComputePipeline *cp = fn ? mmd_compute_pipeline_new(dev, fn) : NULL;
      struct mm_air_binding b[8];
      const unsigned n = fn ? mm_air_function_bindings(mm_function_air(fn), b, 8) : 0;
      CHECK(cp && n == 2 + with_u && b[0].index == 1 && b[n - 1].index == 3 && (!with_u || b[1].index == 0),
            "mm_locexpr_cs: textures at s = 1 and d + 1 = 3%s (%u bindings): %s", with_u ? ", and u = 0" : ", no third",
            n, mmd_last_error());
      struct NmbTextureDescriptor td = {.type = 2, .format = 70, .width = 8, .height = 8, .levels = 1, .samples = 1,
                                        .usage = 3};
      NmbTexture *src = mmd_texture_new(dev, &td);
      td.format = 73;
      NmbTexture *alt = mmd_texture_new(dev, &td);
      td.format = 71 /* RGBA8Unorm_sRGB */;
      NmbTexture *dst = mmd_texture_new(dev, &td);
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      NmbEncoder *e = mmd_compute_encoder_new(cb);
      const uint64_t one[3] = {1, 1, 1}, l88[3] = {8, 8, 1};
      const unsigned subs = f->nr_submits;
      CHECK(cp && src && dst && mmd_compute_set_pipeline(e, cp) && mmd_encoder_set_texture(e, 0, alt, 0) &&
               mmd_encoder_set_texture(e, 0, src, 1) && mmd_encoder_set_texture(e, 0, dst, 3) &&
               mmd_compute_dispatch(e, one, l88, false) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
               mmd_command_buffer_wait(cb, 1000) == 0 && f->nr_submits == subs + 1,
            "a dispatch into an sRGB texture at a computed index: %s", mmd_last_error());
      if (f->nr_submits == subs + 1) {
         char *text = NULL;
         CHECK(mm_test_decode(f, f->submits[subs].vtc_jc, &text), "pandecode:\n%s", text ? text : "");
         free(text);
         pan_section_unpack(cpu_of(f, f->submits[subs].vtc_jc, pan_size(COMPUTE_JOB)), COMPUTE_JOB, DRAW, draw);
         const struct mali_attribute_packed *at = cpu_of(f, draw.attributes, 4 * pan_size(ATTRIBUTE));
         const struct mali_attribute_buffer_packed *ab =
            cpu_of(f, draw.attribute_buffers, 9 * pan_size(ATTRIBUTE_BUFFER));
         const struct mali_texture_packed *tx = cpu_of(f, draw.textures, 2 * pan_size(TEXTURE));
         const uint32_t *table = NULL;
         for (unsigned i = 0; i < 8 && !table; i++) { /* the table: the one uniform buffer of its size */
            const struct mali_uniform_buffer_packed *ub = cpu_of(f, draw.uniform_buffers, (i + 1) * pan_size(UNIFORM_BUFFER));
            if (!ub)
               break;
            pan_unpack(&ub[i], UNIFORM_BUFFER, uc);
            if (uc.entries == MM_KT_BYTES / 16)
               table = cpu_of(f, uc.pointer, MM_KT_BYTES);
         }
         CHECK(at && ab && tx && table, "the dispatch's records");
         if (at && ab && tx && table) {
            pan_unpack(&at[3], ATTRIBUTE, a3);
            pan_unpack(&ab[0], ATTRIBUTE_BUFFER, b0);
            pan_unpack(&ab[2], ATTRIBUTE_BUFFER, b1);
            pan_unpack(&ab[6], ATTRIBUTE_BUFFER, b3);
            pan_unpack(&tx[1], TEXTURE, t1);
            CHECK(b3.pointer && b3.type == MALI_ATTRIBUTE_TYPE_3D_LINEAR && !b1.pointer && (b0.pointer != 0) == with_u &&
                     t1.width == 8 && t1.surfaces,
                  "written: texture 3%s; texture 1, the source, is only read", with_u ? " and 0" : "");
            CHECK(a3.format == GENX(pan_format_from_pipe_format)(PIPE_FORMAT_R8G8B8A8_UNORM)->hw &&
                     table[MM_KT_SRGB_WRITES / 4] == 0x8,
                  "the sRGB destination: its linear format, and the table's bit 3 (0x%x)", table[MM_KT_SRGB_WRITES / 4]);
         }
      }
      mmd_command_buffer_release(cb);
      mmd_texture_release(src);
      mmd_texture_release(alt);
      mmd_texture_release(dst);
      mmd_compute_pipeline_release(cp);
      mmd_function_release(fn);
   }
   mmd_library_release(l);
}

/* mm_wide_cs: a _got kernel must be its _want to the byte (the same thing said plainly), the rest has to compile: Mesa's
 * assertions are the check, and the phone's build has none. mm_many: 40 varyings, more than a varying buffer's slots. */
static void
test_wide(void)
{
   struct mm_fake_gpu *f = mm_fake_gpu_new();
   struct mm_device *dev = mm_device_new(&f->gpu);
   static const char *const names[] = {"layer_got", "layer_want", "bits_got", "bits_want", "units"};
   const void *const bc[] = {mm_wide2_bc, mm_wide3_bc, mm_wide4_bc, mm_wide5_bc, mm_wide6_bc};
   const size_t size[] = {mm_wide2_bc_size, mm_wide3_bc_size, mm_wide4_bc_size, mm_wide5_bc_size, mm_wide6_bc_size};
   struct mm_kernel *k[ARRAY_SIZE(names)];
   for (unsigned i = 0; i < ARRAY_SIZE(names); i++) {
      struct mm_air_library *lib = mm_air_library_new(bc[i], size[i], true);
      struct mm_air_function *fn = lib ? mm_air_function_new(lib, names[i]) : NULL;
      k[i] = fn ? mm_kernel_new(dev, fn) : NULL;
      CHECK(k[i], "mm_wide_cs %s: %s", names[i], mm_last_error());
      mm_air_function_destroy(fn);
      mm_air_library_destroy(lib);
      if (i < 4 && i % 2 && k[i - 1] && k[i]) {
         const struct mm_shader *a = &k[i - 1]->cs, *b = &k[i]->cs;
         CHECK(a->code_size == b->code_size && !memcmp(mm_fake_gpu_cpu(f, a->code, a->code_size),
                                                      mm_fake_gpu_cpu(f, b->code, b->code_size), a->code_size),
               "%s is %s to the byte (%u and %u bytes)", names[i - 1], names[i], a->code_size, b->code_size);
      }
   }
   CHECK(!k[0] || k[0]->cs.info.tls_size >= 40, "the layer's five float2 are in scratch memory");
   for (unsigned i = 0; i < ARRAY_SIZE(names); i++)
      mm_kernel_destroy(k[i]);

   struct mm_air_library *vl = mm_air_library_new(mm_many_vs_bc, mm_many_vs_bc_size, true);
   struct mm_air_library *fl = mm_air_library_new(mm_many_fs_bc, mm_many_fs_bc_size, true);
   struct mm_air_function *vs = vl ? mm_air_function_new(vl, "mm_many_vs") : NULL;
   struct mm_air_function *fs = fl ? mm_air_function_new(fl, "mm_many_fs") : NULL;
   struct pan_varying_layout layout = {0};
   struct mm_shader v, p;
   const enum pipe_format rts[MM_MAX_COLORS] = {PIPE_FORMAT_R8G8B8A8_UNORM};
   CHECK(vs && fs && mm_compile_air(dev, vs, fs, NULL, &layout, NULL, &v) &&
            mm_compile_air(dev, fs, vs, &layout, NULL, rts, &p),
         "40 varyings: %s", mm_last_error());
   CHECK(layout.generic_size_B == 160, "40 floats in ten vec4 slots (%u bytes a vertex)", layout.generic_size_B);
   mm_air_function_destroy(vs);
   mm_air_function_destroy(fs);
   mm_air_library_destroy(vl);
   mm_air_library_destroy(fl);
   mm_device_destroy(dev);
   mm_fake_gpu_destroy(f);
}

/* A kernel writing a texture at a level it computes: past the 16 textures' records, one a level, of that level's place and
 * size, and of no bytes past the last level. And the functions called out of a table (mm_choose_cs.metal). */
static void
test_level_write(NmbDevice *dev, struct mm_fake_gpu *f, NmbQueue *q)
{
   NmbComputePipeline *choose = pipeline_of(dev, mm_choose_cs_bc, mm_choose_cs_bc_size, "mm_choose_cs");
   CHECK(choose, "functions out of a table, program-scope textures: %s", mmd_last_error());
   NmbComputePipeline *handles = pipeline_of(dev, mm_handles_cs_bc, mm_handles_cs_bc_size, "mm_handles_cs");
   CHECK(handles, "an array of textures in a local struct, at a computed index: %s", mmd_last_error());
   mmd_compute_pipeline_release(handles);
   CHECK(!pipeline_of(dev, mm_handles_called_cs_bc, mm_handles_called_cs_bc_size, "mm_handles_cs") &&
            strstr(mmd_last_error(), "has not been written"),
         "what a callee changed in such a struct, refused: %s", mmd_last_error());
   CHECK(!pipeline_of(dev, mm_argbuf_cs_bc, mm_argbuf_cs_bc_size, "mm_argbuf_cs") &&
            strstr(mmd_last_error(), "out of the argument buffer at index 0"),
         "a texture in an argument buffer, refused: %s", mmd_last_error());
   NmbComputePipeline *p = pipeline_of(dev, mm_level_cs_bc, mm_level_cs_bc_size, "mm_level_cs");
   CHECK(p, "a write at a level the kernel reads: %s", mmd_last_error());
   struct NmbTextureDescriptor td = {.type = 2, .format = 73 /* RGBA8Uint */, .width = 24, .height = 8, .levels = 4,
                                     .samples = 1, .usage = 3};
   NmbTexture *t = mmd_texture_new(dev, &td);
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   NmbEncoder *e = mmd_compute_encoder_new(cb);
   const uint32_t level = 2;
   const uint64_t threads[3] = {6, 2, 1}, group[3] = {2, 2, 1};
   CHECK(p && t && e && mmd_compute_set_pipeline(e, p) && mmd_encoder_set_texture(e, 0, t, 0) &&
            mmd_encoder_set_bytes(e, 0, &level, 4, 0) && mmd_compute_dispatch(e, threads, group, true) &&
            mmd_encoder_end(e),
         "a dispatch that writes level 2: %s", mmd_last_error());
   const unsigned subs = f->nr_submits;
   CHECK(mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0 && f->nr_submits == subs + 1,
         "one submission: %s", mmd_last_error());
   if (f->nr_submits > subs) {
      char *text = NULL;
      CHECK(mm_test_decode(f, f->submits[subs].vtc_jc, &text), "pandecode of the level write:\n%s", text ? text : "");
      free(text);
      pan_section_unpack(cpu_of(f, f->submits[subs].vtc_jc, pan_size(COMPUTE_JOB)), COMPUTE_JOB, DRAW, draw);
      const struct mali_attribute_packed *at = cpu_of(f, draw.attributes, 32 * pan_size(ATTRIBUTE));
      const struct mali_attribute_buffer_packed *ab = cpu_of(f, draw.attribute_buffers, 65 * pan_size(ATTRIBUTE_BUFFER));
      CHECK(at && ab, "32 image records");
      uint64_t end = 0;
      for (unsigned l = 0; at && ab && l < 16; l++) {
         pan_unpack(&at[16 + l], ATTRIBUTE, a);
         pan_unpack(&ab[a.buffer_index], ATTRIBUTE_BUFFER, b);
         struct mali_attribute_buffer_continuation_3d_packed dims;
         memcpy(&dims, &ab[a.buffer_index + 1], sizeof(dims));
         pan_unpack(&dims, ATTRIBUTE_BUFFER_CONTINUATION_3D, d3);
         CHECK(a.buffer_index == 2 * (16 + l) &&
                  (l < 4 ? b.pointer >= end && b.pointer && d3.s_dimension == 24u >> l && d3.t_dimension == 8u >> l &&
                              d3.r_dimension == 1
                         : !b.pointer && !b.size),
               "level %u: %ux%u at %llx", l, d3.s_dimension, d3.t_dimension, (unsigned long long)b.pointer);
         end = b.pointer + b.size;
      }
   }
   mmd_command_buffer_release(cb);
   mmd_texture_release(t);
   mmd_compute_pipeline_release(p);
   mmd_compute_pipeline_release(choose);
}

static void
test_compute_abi(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   mm_set_refusal_hook(cs_on_refusal);
   cs_refusal.calls = 0;

   NmbComputePipeline *cp = pipeline_of(dev, mm_tg_cs_bc, mm_tg_cs_bc_size, "mm_tg_cs");
   uint64_t req[3] = {1, 1, 1};
   CHECK(cp && mmd_compute_pipeline_max_threads(cp) == 256 && mmd_compute_pipeline_execution_width(cp) == 4 &&
            mmd_compute_pipeline_static_threadgroup_memory(cp) == 256 && mmd_compute_pipeline_required_threads(cp, req) &&
            !req[0] && !req[1] && !req[2] && cs_refusal.calls == 0,
         "mm_tg_cs's pipeline and its answers: %s", mmd_last_error());
   NmbComputePipeline *sp = pipeline_of(dev, mm_sample_cs_bc, mm_sample_cs_bc_size, "mm_sample_cs");
   CHECK(sp && cs_refusal.calls == 0, "mm_sample_cs (a texture and a sampler): %s", mmd_last_error());

   NmbComputePipeline *wp = pipeline_of(dev, mm_texw_cs_bc, mm_texw_cs_bc_size, "mm_texw_cs");
   CHECK(wp && cs_refusal.calls == 0, "mm_texw_cs (a texture it writes): %s", mmd_last_error());
   CHECK(!pipeline_of(dev, mm_ballot_cs_bc, mm_ballot_cs_bc_size, "mm_ballot_cs") && cs_refusal.calls == 1 &&
            strstr(cs_refusal.reason, "SIMD-group"),
         "a SIMD-group function is refused by name: %s", cs_refusal.reason);
   NmbLibrary *vl = mmd_library_new(dev, mm_tri_vs_bc, mm_tri_vs_bc_size, true);
   NmbFunction *vf = vl ? mmd_function_new(vl, "mm_tri_vs") : NULL;
   CHECK(vf && !mmd_compute_pipeline_new(dev, vf) && cs_refusal.calls == 2 && strstr(cs_refusal.reason, "not a kernel"),
         "a vertex function is not a kernel: %s", cs_refusal.reason);
   mmd_function_release(vf);
   mmd_library_release(vl);
   NmbLibrary *kl = mmd_library_new(dev, mm_tg_cs_bc, mm_tg_cs_bc_size, true);
   NmbFunction *kf = kl ? mmd_function_new(kl, "mm_tg_cs") : NULL;
   struct NmbComputePipelineDescriptor desc = {.function = kf, .max_threads = 64};
   NmbComputePipeline *cp64 = mmd_compute_pipeline_new_with_descriptor(dev, &desc, NULL);
   CHECK(cp64 && mmd_compute_pipeline_max_threads(cp64) == 64, "maxTotalThreadsPerThreadgroup 64: %s",
         mmd_last_error());
   desc.indirect = 1;
   CHECK(!mmd_compute_pipeline_new_with_descriptor(dev, &desc, NULL) && cs_refusal.calls == 3 &&
            strstr(cs_refusal.reason, "indirect command buffers"),
         "indirect command buffers refused by name");
   NmbBinaryArchive *ar = mmd_binary_archive_new(dev, NULL);
   CHECK(ar && mmd_binary_archive_add_compute(ar, kf), "an archive takes a kernel: %s", mmd_last_error());
   mmd_binary_archive_release(ar);
   const uint64_t w0[10] = {0};
   uint64_t w[10];
   memcpy(w, w0, sizeof(w));
   CHECK(mmd_device_work_stats(dev, w) && w[0] >= 5 && w[4] >= 2, "work stats count compute pipelines (%llu made, %llu "
         "failed)", (unsigned long long)w[0], (unsigned long long)w[4]);

   /* a command buffer: a compute pass of two dispatches, then one of the sampling kernel */
   NmbQueue *q = mmd_queue_new(dev);
   NmbBuffer *out = mmd_buffer_new(dev, 4096, 0, NULL), *info = mmd_buffer_new(dev, 64, 0, NULL);
   struct NmbTextureDescriptor td = {.type = 2, .format = 70, .width = 8, .height = 8, .levels = 1, .samples = 1};
   NmbTexture *tex = mmd_texture_new(dev, &td);
   struct NmbSamplerDescriptor sd = {.normalized = 1, .lod_max = 1000};
   NmbSampler *smp = mmd_sampler_new(dev, &sd);
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   NmbEncoder *e = mmd_compute_encoder_new(cb);
   const uint32_t c = 7;
   const uint64_t g4[3] = {4, 1, 1}, l16[3] = {16, 1, 1}, t32[3] = {32, 1, 1}, l8[3] = {8, 1, 1}, t30[3] = {30, 1, 1};
   CHECK(e && mmd_compute_set_pipeline(e, cp) && mmd_encoder_set_buffer(e, 0, out, 0, 0) &&
            mmd_encoder_set_bytes(e, 0, &c, 4, 1) && mmd_encoder_set_buffer(e, 0, info, 0, 2) &&
            mmd_compute_set_threadgroup_memory(e, 2048, 0) && mmd_compute_dispatch(e, g4, l16, false),
         "dispatchThreadgroups: %s", mmd_last_error());
   const unsigned before = cs_refusal.calls;
   CHECK(!mmd_encoder_set_buffer(e, 1, out, 0, 0) && cs_refusal.calls == before + 1, "a vertex buffer in a compute "
         "encoder is refused");
   CHECK(!mmd_compute_set_threadgroup_memory(e, 64, 1) && cs_refusal.calls == before + 2 &&
            strstr(cs_refusal.reason, "index 1"),
         "threadgroup memory at index 1 refused by name");
   CHECK(!mmd_compute_set_threadgroup_memory(e, 20, 0) && cs_refusal.calls == before + 2,
         "20 bytes of threadgroup memory: a failure (Metal's multiple of 16), not a refusal");
   CHECK(!mmd_compute_dispatch(e, t30, l8, true) && cs_refusal.calls == before + 3 &&
            strstr(cs_refusal.reason, "non-uniform"),
         "dispatchThreads: of 30 in groups of 8 refused by name: %s", cs_refusal.reason);
   CHECK(mmd_encoder_set_buffer_offset(e, 0, 1024, 0) && mmd_compute_dispatch(e, t32, l8, true),
         "dispatchThreads: of 32 in groups of 8: %s", mmd_last_error());
   CHECK(mmd_encoder_end(e), "the compute encoder ends: %s", mmd_last_error());
   NmbEncoder *e2 = mmd_compute_encoder_new(cb);
   const uint64_t t88[3] = {8, 8, 1}, l44[3] = {4, 4, 1};
   CHECK(e2 && mmd_compute_set_pipeline(e2, sp) && mmd_encoder_set_texture(e2, 0, tex, 0) &&
            mmd_encoder_set_sampler(e2, 0, smp, 0) && mmd_encoder_set_buffer(e2, 0, out, 0, 0) &&
            !mmd_encoder_set_texture(e2, 2, tex, 0) && mmd_compute_dispatch(e2, t88, l44, true) && mmd_encoder_end(e2),
         "the sampling kernel over 8x8: %s", mmd_last_error());
   const unsigned subs = f->nr_submits;
   CHECK(mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0 && mmd_command_buffer_status(cb) == 4,
         "the command buffer completes: %s", mmd_last_error());
   CHECK(f->nr_submits == subs + 2, "two compute passes, two submissions (%u)", f->nr_submits - subs);
   for (unsigned i = subs; i < f->nr_submits; i++) {
      char *text = NULL;
      CHECK(f->submits[i].vtc_jc && !f->submits[i].frag_jc && mm_test_decode(f, f->submits[i].vtc_jc, &text),
            "submission %u: a compute chain, no fragment chain, pandecode clean:\n%s", i, text ? text : "");
      free(text);
   }
   mmd_command_buffer_release(cb);

   /* a texture written, written again, then sampled in one encoder: the last dispatch gets a pass of its own */
   struct NmbTextureDescriptor wd = {.type = 2, .format = 73 /* RGBA8Uint */, .width = 24, .height = 8, .levels = 1,
                                     .samples = 1, .usage = 3};
   NmbTexture *wt = mmd_texture_new(dev, &wd);
   cb = mmd_command_buffer_new(q);
   e = mmd_compute_encoder_new(cb);
   const uint64_t t248[3] = {24, 8, 1};
   CHECK(e && mmd_compute_set_pipeline(e, wp) && mmd_encoder_set_texture(e, 0, wt, 0) &&
            mmd_encoder_set_bytes(e, 0, &c, 4, 0) && mmd_compute_dispatch(e, t248, l8, true) &&
            mmd_encoder_set_texture(e, 0, NULL, 0) && mmd_compute_dispatch(e, t248, l8, true),
         "a kernel writes a texture, then none: %s", mmd_last_error());
   CHECK(mmd_compute_set_pipeline(e, sp) && mmd_encoder_set_texture(e, 0, wt, 0) &&
            mmd_encoder_set_sampler(e, 0, smp, 0) && mmd_encoder_set_buffer(e, 0, out, 0, 0) &&
            mmd_compute_dispatch(e, t88, l44, true) && mmd_encoder_end(e),
         "and the sampling kernel reads it: %s", mmd_last_error());
   const unsigned wsubs = f->nr_submits;
   CHECK(mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0 && f->nr_submits == wsubs + 2,
         "written then sampled: two submissions (%u)", f->nr_submits - wsubs);
   if (f->nr_submits > wsubs) {
      char *text = NULL;
      CHECK(mm_test_decode(f, f->submits[wsubs].vtc_jc, &text), "pandecode of the writes:\n%s", text ? text : "");
      if (text && getenv("MM_TEST_DUMP"))
         mm_test_dump("texw", text);
      free(text);
      const void *job = cpu_of(f, f->submits[wsubs].vtc_jc, pan_size(COMPUTE_JOB));
      pan_section_unpack(job, COMPUTE_JOB, HEADER, hdr);
      for (unsigned i = 0; i < 2; i++) {
         if (i)
            job = cpu_of(f, hdr.next, pan_size(COMPUTE_JOB));
         pan_section_unpack(job, COMPUTE_JOB, DRAW, draw);
         const struct mali_attribute_packed *at = cpu_of(f, draw.attributes, pan_size(ATTRIBUTE));
         const struct mali_attribute_buffer_packed *ab =
            cpu_of(f, draw.attribute_buffers, 3 * pan_size(ATTRIBUTE_BUFFER));
         if (!at || !ab) {
            CHECK(false, "dispatch %u has its attribute records", i);
            continue;
         }
         pan_unpack(at, ATTRIBUTE, a);
         pan_unpack(&ab[0], ATTRIBUTE_BUFFER, b);
         struct mali_attribute_buffer_continuation_3d_packed dims;
         memcpy(&dims, &ab[1], sizeof(dims));
         pan_unpack(&dims, ATTRIBUTE_BUFFER_CONTINUATION_3D, d3);
         CHECK(i ? b.pointer == 0 && b.size == 0
                 : a.buffer_index == 0 && !a.offset_enable &&
                      a.format == GENX(pan_format_from_pipe_format)(PIPE_FORMAT_R8G8B8A8_UINT)->hw &&
                      b.type == MALI_ATTRIBUTE_TYPE_3D_LINEAR && b.pointer && b.stride == 4 && d3.s_dimension == 24 &&
                      d3.t_dimension == 8 && d3.r_dimension == 1 && d3.row_stride >= 96 &&
                      b.size == d3.row_stride * 8,
               "dispatch %u: %s", i, i ? "an unbound texture has a record of no bytes" : "the texture's records");
      }
   }
   mmd_command_buffer_release(cb);
   mmd_texture_release(wt);
   mmd_compute_pipeline_release(wp);
   test_level_write(dev, f, q);
   test_computed_textures(dev, f, q);
   test_wide();

   mmd_sampler_release(smp);
   mmd_texture_release(tex);
   mmd_buffer_release(out);
   mmd_buffer_release(info);
   mmd_queue_release(q);
   mmd_compute_pipeline_release(cp);
   mmd_compute_pipeline_release(cp64);
   mmd_compute_pipeline_release(sp);
   mmd_function_release(kf);
   mmd_library_release(kl);
   mm_set_refusal_hook(NULL);
   mmd_device_release(dev);
}

/* N5: QuartzCore's pipeline with a private array killed backboardd in bifrost_postprocess_nir's scratch lowering, which
 * builds GLSL array types; the type cache was never taken by mali-metal (PanVK takes it in vk_instance). The device holds
 * it now; main runs this first, so nothing before it has touched GLSL types, and a second device after the first is
 * gone takes the cache again. */
void
mm_test_scratch(void)
{
   for (unsigned round = 0; round < 2; round++) {
      struct mm_fake_gpu *f = mm_fake_gpu_new();
      struct mm_device *dev = mm_device_new(&f->gpu);
      struct mm_air_library *lib = mm_air_library_new(mm_scratch_cs_bc, mm_scratch_cs_bc_size, true);
      struct mm_air_function *fn = lib ? mm_air_function_new(lib, "mm_scratch_cs") : NULL;
      struct mm_kernel *k = fn ? mm_kernel_new(dev, fn) : NULL;
      CHECK(k, "round %u: a kernel with a run-time-indexed private array compiles: %s", round, mm_last_error());
      CHECK(dev && glsl_array_type(glsl_uint_type(), 4, 0), "round %u: the device holds Mesa's GLSL type cache", round);
      mm_kernel_destroy(k);
      mm_air_function_destroy(fn);
      mm_air_library_destroy(lib);
      mm_device_destroy(dev);
      mm_fake_gpu_destroy(f);
   }
}

/* A loop of two turns that ends on a flag is unrolled, and the private array it indexes is no memory (air_lower_nir.c,
 * count_first_iterations); an array indexed by a value of run time still is. */
void
mm_test_first_iteration(void)
{
   struct mm_fake_gpu *f = mm_fake_gpu_new();
   struct mm_device *dev = mm_device_new(&f->gpu);
   uint32_t tls[2] = {~0u, 0};
   for (unsigned i = 0; i < 2; i++) {
      struct mm_air_library *lib = i ? mm_air_library_new(mm_scratch_cs_bc, mm_scratch_cs_bc_size, true)
                                     : mm_air_library_new(mm_first_cs_bc, mm_first_cs_bc_size, true);
      struct mm_air_function *fn = lib ? mm_air_function_new(lib, i ? "mm_scratch_cs" : "mm_first_cs") : NULL;
      struct mm_kernel *k = fn ? mm_kernel_new(dev, fn) : NULL;
      if (k)
         tls[i] = k->cs.info.tls_size;
      mm_kernel_destroy(k);
      mm_air_function_destroy(fn);
      mm_air_library_destroy(lib);
   }
   CHECK(!tls[0] && tls[1], "scratch of the loop of two turns %u bytes (0), of the array indexed at run time %u (some): %s",
         tls[0], tls[1], mm_last_error());
   mm_device_destroy(dev);
   mm_fake_gpu_destroy(f);
}

/* ---- 1D textures (N5: QuartzCore's lookup tables) ---------------------------------------------------------------- */

/* The image PanVK makes for a VK_IMAGE_TYPE_1D linear image and its 1D view, emitted against the same payload address. */
static void
panvk_1d(enum pipe_format format, uint32_t width, uint64_t base, uint64_t payload_gpu, void *payload_cpu,
         struct mali_texture_packed *out)
{
   struct pan_image_plane plane = {0};
   struct pan_image image = {
      .props = {.modifier = DRM_FORMAT_MOD_LINEAR, .format = format, .extent_px = {width, 1, 1}, .nr_samples = 1,
                .dim = MALI_TEXTURE_DIMENSION_1D, .nr_slices = 1, .array_size = 1},
      .mod_handler = GENX(pan_mod_get_handler)(DRM_FORMAT_MOD_LINEAR),
   };
   image.planes[0] = &plane;
   pan_image_layout_init(PAN_ARCH, &image, 0, NULL);
   plane.base = base;
   const struct pan_image_view view = {
      .format = format, .dim = MALI_TEXTURE_DIMENSION_1D,
      .swizzle = {PIPE_SWIZZLE_X, PIPE_SWIZZLE_Y, PIPE_SWIZZLE_Z, PIPE_SWIZZLE_W},
      .planes = {{.image = &image, .plane_idx = 0}}, .nr_samples = 1,
   };
   struct pan_ptr payload = {.cpu = payload_cpu, .gpu = payload_gpu};
   GENX(pan_sampled_texture_emit)(&view, out, &payload);
}

static void
test_texture_1d(void)
{
   /* the driver level: N5's seven, word for word with PanVK's 1D image */
   struct mm_fake_gpu *f = mm_fake_gpu_new();
   struct mm_device *dev = mm_device_new(&f->gpu);
   static const struct {
      uint64_t mtl;
      uint32_t width;
      enum pipe_format pipe;
   } n5[] = {{23, 3072, PIPE_FORMAT_R16_UINT}, {25, 4096, PIPE_FORMAT_R16_FLOAT}, {55, 1024, PIPE_FORMAT_R32_FLOAT},
             {55, 4096, PIPE_FORMAT_R32_FLOAT}, {105, 1024, PIPE_FORMAT_R32G32_FLOAT}};
   struct mm_bo bo;
   CHECK(f->gpu.ops->bo_new(f->gpu.impl, 65536, false, "1d", &bo), "memory");
   for (unsigned i = 0; i < ARRAY_SIZE(n5); i++) {
      const uint32_t pitch = n5[i].width * util_format_get_blocksize(n5[i].pipe);
      struct mm_image *img = mm_image_new_dim(dev, n5[i].mtl, true, n5[i].width, 1, 1, bo.gpu, pitch);
      CHECK(img && mm_image_is_1d(img) && img->view.format == n5[i].pipe, "format %llu %ux1 as a 1D %s image: %s",
            (unsigned long long)n5[i].mtl, n5[i].width, util_format_short_name(n5[i].pipe), mm_last_error());
      if (!img)
         continue;
      const unsigned psize = GENX(pan_texture_estimate_payload_size)(&img->view);
      uint8_t want_payload[256] = {0};
      struct mali_texture_packed want;
      panvk_1d(n5[i].pipe, n5[i].width, bo.gpu, img->payload, want_payload, &want);
      const void *have_payload = cpu_of(f, img->payload, psize);
      CHECK(psize <= sizeof(want_payload) && !memcmp(&img->texture, &want, sizeof(want)) && have_payload &&
               !memcmp(have_payload, want_payload, psize),
            "format %llu: the texture descriptor and its surface are PanVK's 1D image's, word for word",
            (unsigned long long)n5[i].mtl);
      pan_unpack(&img->texture, TEXTURE, tx);
      CHECK(tx.dimension == MALI_TEXTURE_DIMENSION_1D && tx.width == n5[i].width && tx.height == 1,
            "format %llu: a 1D descriptor %ux%u", (unsigned long long)n5[i].mtl, tx.width, tx.height);
      struct mali_texture_packed twin;
      struct mm_image *as2d = mm_image_new_dim(dev, n5[i].mtl, false, n5[i].width, 1, 1, bo.gpu, pitch);
      if (as2d) {
         twin = as2d->texture;
         CHECK(memcmp(&twin, &want, sizeof(twin)) != 0, "twin: the same row as a 2D image is not the 1D descriptor");
      }
      mm_image_destroy(as2d);
      mm_image_destroy(img);
   }
   CHECK(!mm_image_new_dim(dev, 55, true, 64, 2, 1, bo.gpu, 256), "a 1D image two rows high is no image");
   /* a grey and alpha bitmap (RenderBox: RG8 read as red, red, red, green), and a view of it */
   struct mm_image *grey = mm_image_new_dim(dev, 30, false, 64, 64, 1, bo.gpu, 128);
   const uint8_t rrrg[4] = {2, 2, 2, 3}, rgba[4] = {2, 3, 4, 5}, none[4] = {2, 2, 2, 6};
   CHECK(grey && mm_image_set_swizzle(grey, rrrg), "a swizzle: %s", mm_last_error());
   struct mm_image *of_grey = grey ? mm_image_new_view(grey, 30, 0, 0) : NULL;
   CHECK(of_grey, "a view of it: %s", mm_last_error());
   if (of_grey) {
      const unsigned want = PIPE_SWIZZLE_X | PIPE_SWIZZLE_X << 3 | PIPE_SWIZZLE_X << 6 | PIPE_SWIZZLE_Y << 9;
      pan_unpack(&grey->texture, TEXTURE, a);
      pan_unpack(&of_grey->texture, TEXTURE, b);
      CHECK(a.swizzle == want && b.swizzle == want, "red, red, red, green in both descriptors (%x, %x)", a.swizzle, b.swizzle);
      CHECK(mm_image_set_swizzle(of_grey, rgba) && !mm_image_set_swizzle(of_grey, none), "6 is no swizzle");
      pan_unpack(&of_grey->texture, TEXTURE, c);
      CHECK(c.swizzle != want, "the view's own replaces it");
   }
   mm_image_destroy(of_grey);
   mm_image_destroy(grey);
   f->gpu.ops->bo_free(f->gpu.impl, &bo);
   mm_device_destroy(dev);
   mm_fake_gpu_destroy(f);

   /* the ABI: N5's calls succeed, bytes round-trip, a 1D sample through a kernel decodes clean */
   NmbDevice *d = mmd_device_open("fake", NULL);
   if (!d)
      return;
   struct mm_fake_gpu *ff = mm_objects_fake_gpu(d);
   mm_set_refusal_hook(cs_on_refusal);
   cs_refusal.calls = 0;
   static const uint64_t abi[][2] = {{23, 3072}, {23, 3072}, {23, 3072}, {25, 4096}, {55, 1024}, {55, 4096}, {105, 1024}};
   NmbTexture *tex[7] = {0};
   for (unsigned i = 0; i < 7; i++) {
      const struct NmbTextureDescriptor td = {.type = 0, .format = abi[i][0], .width = abi[i][1], .height = 1,
                                              .depth = 1, .levels = 1, .samples = 1, .array_length = 1};
      tex[i] = mmd_texture_new(d, &td);
      CHECK(tex[i] && cs_refusal.calls == 0, "N5's texture %u: type 0 format %llu %llux1 is made: %s", i,
            (unsigned long long)abi[i][0], (unsigned long long)abi[i][1], cs_refusal.reason);
   }
   float lut[1024], back[1024];
   for (unsigned i = 0; i < 1024; i++)
      lut[i] = (float)i / 1023.0f;
   const uint64_t region[6] = {0, 0, 0, 1024, 1, 1};
   memset(back, 0, sizeof(back));
   CHECK(tex[4] && mmd_texture_replace(tex[4], region, 0, 0, lut, sizeof(lut), 0, sizeof(lut)) &&
            mmd_texture_get_bytes(tex[4], back, sizeof(back), 0, sizeof(back), region, 0, 0) &&
            !memcmp(lut, back, sizeof(lut)),
         "replaceRegion: and getBytes: round-trip a 1024-entry R32Float table");
   const struct NmbTextureDescriptor tall = {.type = 0, .format = 55, .width = 64, .height = 2, .depth = 1, .levels = 1,
                                             .samples = 1, .array_length = 1};
   CHECK(!mmd_texture_new(d, &tall) && cs_refusal.calls == 1 && strstr(cs_refusal.reason, "2D or 1D"),
         "a 1D texture two rows high is refused by name");
   const uint64_t lv[2] = {0, 1}, sl[2] = {0, 1};
   NmbTexture *v1 = tex[4] ? mmd_texture_new_view(tex[4], 53 /* R32Uint */, 0, lv, sl, false) : NULL;
   CHECK(v1, "a 1D view of a 1D texture as R32Uint: %s", mmd_last_error());
   mmd_texture_release(v1);
   CHECK(tex[4] && !mmd_texture_new_view(tex[4], 55, 2, lv, sl, false) && 
            strstr(cs_refusal.reason, "a 1D or 3D texture as itself"),
         "a 2D view of a 1D texture is refused by name");
   struct NmbRenderPassDescriptor rp = {.width = 1024, .height = 1};
   rp.colors[0].texture = tex[4];
   NmbQueue *q = mmd_queue_new(d);
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   const unsigned before = cs_refusal.calls;
   CHECK(!mmd_render_encoder_new(cb, &rp) && cs_refusal.calls == before + 1 && strstr(cs_refusal.reason, "1D texture"),
         "a 1D texture as a colour attachment is refused by name");
   mmd_command_buffer_release(cb);

   NmbComputePipeline *cp = pipeline_of(d, mm_sample1d_cs_bc, mm_sample1d_cs_bc_size, "mm_sample1d_cs");
   CHECK(cp, "a kernel sampling a texture1d: %s", mmd_last_error());
   struct NmbSamplerDescriptor sd = {.normalized = 1, .lod_max = 1000};
   NmbSampler *smp = mmd_sampler_new(d, &sd);
   NmbBuffer *out = mmd_buffer_new(d, 1024 * 16, 0, NULL);
   cb = mmd_command_buffer_new(q);
   NmbEncoder *e = mmd_compute_encoder_new(cb);
   const uint64_t t1024[3] = {1024, 1, 1}, l64[3] = {64, 1, 1};
   const unsigned subs = ff->nr_submits;
   CHECK(cp && e && mmd_compute_set_pipeline(e, cp) && mmd_encoder_set_texture(e, 0, tex[4], 0) &&
            mmd_encoder_set_sampler(e, 0, smp, 0) && mmd_encoder_set_buffer(e, 0, out, 0, 0) &&
            mmd_compute_dispatch(e, t1024, l64, true) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
            mmd_command_buffer_wait(cb, 1000) == 0 && mmd_command_buffer_status(cb) == 4,
         "the 1D lookup through a kernel: %s", mmd_last_error());
   char *text = NULL;
   CHECK(ff->nr_submits == subs + 1 && mm_test_decode(ff, ff->submits[subs].vtc_jc, &text) && text &&
            strstr(text, "Dimension: 1D"),
         "pandecode: the kernel's texture is a 1D one, the chain clean:\n%s", text ? text : "");
   free(text);
   mmd_command_buffer_release(cb);
   mmd_buffer_release(out);
   mmd_sampler_release(smp);
   mmd_compute_pipeline_release(cp);
   mmd_queue_release(q);
   for (unsigned i = 0; i < 7; i++)
      mmd_texture_release(tex[i]);
   mm_set_refusal_hook(NULL);
   mmd_device_release(d);
}

void
mm_test_compute(void)
{
   test_texture_1d();
   test_kernel_jobs();
   test_compute_abi();
}
