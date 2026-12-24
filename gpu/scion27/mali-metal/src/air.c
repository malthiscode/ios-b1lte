/* SPDX-License-Identifier: MIT */
/*
 * Metal shaders: a library's AIR (the LLVM bitcode inside a .metallib, or bare) through the AIR front end
 * (tools/mesa/air: air_to_nir, air_lower_panfrost_nir) into the same Panfrost pipeline the built-in shaders take
 * (src/shaders.c: pan_preprocess_nir, the varying layout, pan_postprocess_nir, the viewport sysvals,
 * pan_shader_compile, pan_shader_prepare_rsd). What comes out is the same struct mm_shader.
 *
 * Linking is by name, as Metal links: a fragment input takes the slot of the vertex output whose AIR name
 * (air.vertex_output / air.fragment_input, "generated(...)" or user(...)) it carries, whatever order the two
 * functions declare them in. A vertex attribute's NIR base is its Metal [[attribute(n)]] index, so the encoder's
 * ATTRIBUTE record n is the vertex descriptor's attribute n.
 *
 * Compiled shaders are cached on disk, under the cache directory the frontend gives nmb_device_open (beside
 * metal2vulkan's own cache), in <cache>/mali-metal/<key>.bin: the key a BLAKE3 hash of everything the binary depends
 * on (the cache version, this compiler's struct sizes, the GPU id, the stage, the bitcode, the entry point, the
 * function constants and, for a fragment function, the vertex function's varying layout and names); the entry a
 * header, the pan_shader_info, the varying layout and the code, with a BLAKE3 hash of the payload that is checked on
 * every load (an entry that does not match is a miss, and is rewritten). Writes go to a temporary file renamed into
 * place, so a reader never sees half an entry.
 */
#include <errno.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "mm_private.h"
#include "mm_compiler_id.h" /* generated: tools/compiler-id.py */

#include "compiler/nir/nir_builder.h"
#include "lib/pan_blend.h"
#include "lib/pan_shader.h"
#include "nir_air.h"
#include "nir_format_convert.h"
#include "util/half_float.h"
#include "util/hash_table.h"
#include "util/mesa-blake3.h"
#include "util/ralloc.h"
#include "util/u_dynarray.h"

/* Bump when what a cache entry holds, or how a binary is made from AIR, changes (a new Mesa pin or patch too). */
#define MM_CACHE_VERSION 12 /* 2: pan_shader_info.ubo_mask is the constant buffers read (M2); 3: constant data;
                            * 4: a fragment function's key holds its targets' formats (framebuffer fetch);
                            * 5: noperspective from the linked fragment function; 6: render functions' device
                            * buffers (the trailer's table and buffer words); 7: fragment functions reserve FAU
                            * words 0-3 (the blend colour); 8: texture size queries through the driver's table
                            * (the trailer's texture word); 9: [[position]] at the pixel's centre;
                            * 10: vertices read through a `constant` pointer, as through a `device` one;
                            * 11: a kernel's `constant` buffers past 64 KiB; 12: writes at a computed level */
static const char mm_cache_magic[8] = "mmshade1";

struct mm_air_library {
   void *ctx;
   unsigned count;
   const char **names;
   const void **bitcode;
   size_t *size;
};

struct mm_air_function {
   void *ctx;
   const void *bitcode;
   size_t size;
   const char *entry;
   mesa_shader_stage stage;
   struct air_shader_info info; /* the interface: stage, varyings, attributes, resources */
   struct air_constant_value *constants;
   unsigned num_constants;
   /* specialized (nmb_function_new_specialized): the values, and the hash of (bitcode, entry, values) for the key */
   struct air_function_constant_value *fc_values;
   unsigned num_fc_values;
   bool specialized;
   uint8_t fc_hash[32];
   /* mm_air_function_link: the visible functions a pipeline links into this one, and their hash for the key */
   struct air_linked_function *linked;
   unsigned num_linked;
   uint8_t link_hash[32];
};

/* P5: what a function can read of each constant buffer, by Metal index: its `air.buffer_size` (a `constant T &`), 0
 * where Apple's metadata gives none (a pointer the function indexes, an argument buffer's member) or two resources
 * disagree. A draw that must copy a constant buffer (bound at an offset off 16 bytes) copies that much, not the rest
 * of the buffer: Core Animation binds a 48-byte block deep in a megabyte of uniforms, and the copy of up to 64 KiB
 * from the buffer's own memory was N12.1's render thread (spindump, 10 Dec). *unsized: bit n, constant buffer n has
 * no size of its own (P7: the NIR's extents below give one). Without the mutation's knock-out. */
static void
mm_air_constant_sizes_raw(const struct mm_air_function *fn, uint32_t sizes[MM_MAX_BUFFERS], uint32_t *unsized)
{
   uint32_t seen = 0, constant = 0;
   memset(sizes, 0, MM_MAX_BUFFERS * sizeof(*sizes));
   for (unsigned i = 0; fn && i < fn->info.num_resources; i++) {
      const struct air_resource *r = &fn->info.resources[i];
      if (r->kind != AIR_RESOURCE_CONSTANT_BUFFER && r->kind != AIR_RESOURCE_DEVICE_BUFFER)
         continue;
      if (r->index >= MM_MAX_BUFFERS)
         continue;
      const uint32_t size = r->kind == AIR_RESOURCE_CONSTANT_BUFFER ? r->size : 0;
      if (r->kind == AIR_RESOURCE_CONSTANT_BUFFER)
         constant |= 1u << r->index;
      if ((seen >> r->index) & 1) {
         if (sizes[r->index] != size)
            sizes[r->index] = 0;
         continue;
      }
      seen |= 1u << r->index;
      sizes[r->index] = size;
   }
   uint32_t none = 0;
   for (unsigned i = 0; i < MM_MAX_BUFFERS; i++)
      if (!sizes[i])
         none |= 1u << i;
   if (unsized)
      *unsized = constant & none;
}

static void
mm_air_constant_sizes(const struct mm_air_function *fn, uint32_t sizes[MM_MAX_BUFFERS])
{
   mm_air_constant_sizes_raw(fn, sizes, NULL);
   if (mm_ubo_mutation == 1)
      memset(sizes, 0, MM_MAX_BUFFERS * sizeof(*sizes));
}

/* P7: what the function's loads reach of each constant buffer, out of the NIR the Bifrost compiler is handed.
 * Phone 1's P5 spindump (10 Dec): 9 of the 10 constant copies of an idle frame were still "unbounded" -- Core
 * Animation's uniforms reached through a pointer (`constant T *`), which has no air.buffer_size -- each copying 64
 * KiB out of a write-combined buffer: the memcpy was 82-94 % of the render thread at idle. Every load_ubo with a
 * constant offset (or a known range) bounds its buffer; one at a run-time offset with no range leaves the buffer
 * unknown, and its copy as it was. Kept in the cache entry beside the binary (mm_ubo_ext, below), so a pipeline
 * from the cache has it without the NIR; MM_CACHE_VERSION, the key and every entry without it are unchanged. */
struct mm_ubo_ext {
   uint32_t read[MM_MAX_BUFFERS]; /* bytes from the binding's offset that the function's loads reach */
   uint32_t known;                /* bit n: read[n] holds (no load of buffer n at an offset unknown here) */
   char magic[8];
};
static const char mm_ubo_ext_magic[8] = {'m', 'm', 'u', 'b', 'o', 'e', 'x', '1'};

static void
mm_nir_ubo_extents(nir_shader *nir, struct mm_ubo_ext *ext)
{
   uint32_t dynamic = 0;
   memset(ext, 0, sizeof(*ext));
   memcpy(ext->magic, mm_ubo_ext_magic, sizeof(ext->magic));
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_intrinsic)
               continue;
            nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
            if (intr->intrinsic != nir_intrinsic_load_ubo)
               continue;
            if (!nir_src_is_const(intr->src[0])) {
               dynamic = ~0u;
               continue;
            }
            const uint64_t i = nir_src_as_uint(intr->src[0]);
            if (i >= MM_MAX_BUFFERS)
               continue;
            const uint64_t bytes = (uint64_t)intr->def.num_components * DIV_ROUND_UP(intr->def.bit_size, 8);
            uint64_t end;
            if (nir_src_is_const(intr->src[1]))
               end = nir_src_as_uint(intr->src[1]) + bytes;
            else if (nir_intrinsic_range(intr) != ~0u)
               end = (uint64_t)nir_intrinsic_range_base(intr) + nir_intrinsic_range(intr);
            else {
               dynamic |= 1u << i;
               continue;
            }
            ext->read[i] = (uint32_t)MAX2((uint64_t)ext->read[i], MIN2(end, (uint64_t)1 << 16));
         }
      }
   }
   ext->known = BITFIELD_MASK(MM_MAX_BUFFERS) & ~dynamic; /* a buffer no load reads: known, 0 bytes */
}

/* P7: bit n, constant buffer n is read (ubo_mask) and has no air.buffer_size: what the extents are for */
static uint32_t
mm_ubo_ext_wanted(const struct mm_air_function *fn, uint32_t ubo_mask)
{
   uint32_t sizes[MM_MAX_BUFFERS], unsized = 0;
   mm_air_constant_sizes_raw(fn, sizes, &unsized);
   return unsized & ubo_mask;
}

/* P7: the extents at the end of a cached binary's code (before its constant data and trailer), if it has them */
static bool
mm_ubo_ext_find(const struct util_dynarray *binary, uint32_t code_size, struct mm_ubo_ext *ext)
{
   if (code_size < sizeof(*ext) + 4 || code_size > binary->size)
      return false;
   memcpy(ext, (const uint8_t *)binary->data + code_size - sizeof(*ext), sizeof(*ext));
   return !memcmp(ext->magic, mm_ubo_ext_magic, sizeof(ext->magic)) && !(ext->known >> MM_MAX_BUFFERS);
}

/* P8: what a vertex function reaches of each `device` buffer, a vertex at a time. Phone 2's P7 "sync why" (10 Dec):
 * one 4379 KiB plain buffer -- Core Animation's no-copy vertex/index/uniform memory -- still cleaned whole before every
 * submit, idle or not, though no binding was unbounded any more: QuartzCore's fixed_vert_lph_spc reads its vertices
 * out of a `device` buffer by [[vertex_id]] (N5), and a device binding was synced whole, from its offset to the
 * buffer's end. Every access whose offset is k x vertex_id + c (c known, or bounded) bounds its buffer to
 * [kmin x first + cmin, kmax x last + end) for the vertices a draw shades; one at any other offset leaves the buffer
 * unknown and synced whole, as before. Kept beside the binary like mm_ubo_ext (before it: a build that knows only the
 * UBO extents finds them where it looks, and uploads these as code it never reaches). */
struct mm_dev_ext {
   uint32_t kmin[MM_MAX_BUFFERS], kmax[MM_MAX_BUFFERS]; /* bytes per vertex id of the accesses' offsets */
   uint32_t cmin[MM_MAX_BUFFERS], end[MM_MAX_BUFFERS];  /* the least constant part, the furthest byte past k x vid */
   uint32_t known;                                      /* bit n: buffer n bounded so */
   char magic[8];
};
static const char mm_dev_ext_magic[8] = {'m', 'm', 'd', 'e', 'v', 'e', 'x', '1'};

/* s = k x vertex_id + [cmin, cmax], each below 2^30 (an offset is 32 bits: no wrap at any vertex a draw can name) */
static bool
mm_dev_linear(nir_shader *nir, struct hash_table *ht, nir_scalar s, unsigned depth, uint64_t *k, uint64_t *cmin,
              uint64_t *cmax)
{
   const uint64_t cap = 1ull << 30;
   if (depth > 24)
      return false;
   if (nir_scalar_is_const(s)) {
      const uint64_t v = nir_scalar_as_uint(s);
      if (v >= cap)
         return false;
      *k = 0, *cmin = *cmax = v;
      return true;
   }
   if (nir_scalar_is_intrinsic(s) && nir_scalar_intrinsic_op(s) == nir_intrinsic_load_vertex_id) {
      *k = 1, *cmin = *cmax = 0;
      return true;
   }
   if (nir_scalar_is_alu(s)) {
      const nir_op op = nir_scalar_alu_op(s);
      uint64_t k0, l0, h0, k1, l1, h1;
      switch (op) {
      case nir_op_mov:
      case nir_op_u2u32:
      case nir_op_u2u64:
      case nir_op_i2i32:
      case nir_op_i2i64:
         return mm_dev_linear(nir, ht, nir_scalar_chase_alu_src(s, 0), depth + 1, k, cmin, cmax);
      case nir_op_iadd:
         if (!mm_dev_linear(nir, ht, nir_scalar_chase_alu_src(s, 0), depth + 1, &k0, &l0, &h0) ||
             !mm_dev_linear(nir, ht, nir_scalar_chase_alu_src(s, 1), depth + 1, &k1, &l1, &h1) ||
             k0 + k1 >= cap || h0 + h1 >= cap)
            return false;
         *k = k0 + k1, *cmin = l0 + l1, *cmax = h0 + h1;
         return true;
      case nir_op_imul:
      case nir_op_ishl:
         if (!mm_dev_linear(nir, ht, nir_scalar_chase_alu_src(s, 0), depth + 1, &k0, &l0, &h0) ||
             !mm_dev_linear(nir, ht, nir_scalar_chase_alu_src(s, 1), depth + 1, &k1, &l1, &h1))
            break;
         if (op == nir_op_ishl) {
            if (k1 || l1 != h1 || l1 >= 30)
               break;
            k1 = 0, l1 = h1 = 1ull << l1;
         } else if (k0 == 0 && l0 == h0) { /* the constant first: swap */
            uint64_t t;
            t = k0, k0 = k1, k1 = t;
            t = l0, l0 = l1, l1 = t;
            t = h0, h0 = h1, h1 = t;
         }
         if (k1 || l1 != h1 || (l1 && (k0 >= cap / l1 || h0 >= cap / l1)))
            break;
         *k = k0 * l1, *cmin = l0 * l1, *cmax = h0 * l1;
         return true;
      default:
         break;
      }
   }
   /* anything else: a term of its own, bounded by NIR's range analysis or not at all */
   if (s.def->bit_size > 32)
      return false;
   const uint32_t ub = nir_unsigned_upper_bound(nir, ht, s);
   if (ub >= cap)
      return false;
   *k = 0, *cmin = 0, *cmax = ub;
   return true;
}

static void
mm_nir_dev_extents(nir_shader *nir, struct mm_dev_ext *ext)
{
   uint32_t dynamic = 0, seen = 0;
   memset(ext, 0, sizeof(*ext));
   memcpy(ext->magic, mm_dev_ext_magic, sizeof(ext->magic));
   struct hash_table *ht = _mesa_pointer_hash_table_create(NULL);
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_intrinsic)
               continue;
            nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
            nir_src *index, *offset;
            unsigned bytes;
            switch (intr->intrinsic) {
            case nir_intrinsic_load_ssbo:
               index = &intr->src[0], offset = &intr->src[1];
               bytes = intr->def.num_components * DIV_ROUND_UP(intr->def.bit_size, 8);
               break;
            case nir_intrinsic_store_ssbo:
               index = &intr->src[1], offset = &intr->src[2];
               bytes = nir_src_num_components(intr->src[0]) * DIV_ROUND_UP(nir_src_bit_size(intr->src[0]), 8);
               break;
            case nir_intrinsic_ssbo_atomic:
            case nir_intrinsic_ssbo_atomic_swap:
               index = &intr->src[0], offset = &intr->src[1];
               bytes = DIV_ROUND_UP(intr->def.bit_size, 8);
               break;
            case nir_intrinsic_get_ssbo_size:
               continue; /* reads no memory */
            default:
               if (strstr(nir_intrinsic_infos[intr->intrinsic].name, "ssbo"))
                  dynamic = ~0u; /* an SSBO access of a kind not read here: nothing bounded */
               continue;
            }
            if (!nir_src_is_const(*index) || nir_src_as_uint(*index) >= MM_MAX_BUFFERS) {
               dynamic = ~0u;
               continue;
            }
            const unsigned i = nir_src_as_uint(*index);
            uint64_t k, lo, hi;
            if (nir_src_num_components(*offset) != 1 ||
                !mm_dev_linear(nir, ht, nir_get_scalar(offset->ssa, 0), 0, &k, &lo, &hi)) {
               dynamic |= 1u << i;
               continue;
            }
            const uint32_t end = (uint32_t)(hi + bytes);
            if (!(seen & (1u << i))) {
               ext->kmin[i] = ext->kmax[i] = (uint32_t)k;
               ext->cmin[i] = (uint32_t)lo;
               ext->end[i] = end;
               seen |= 1u << i;
            } else {
               ext->kmin[i] = MIN2(ext->kmin[i], (uint32_t)k);
               ext->kmax[i] = MAX2(ext->kmax[i], (uint32_t)k);
               ext->cmin[i] = MIN2(ext->cmin[i], (uint32_t)lo);
               ext->end[i] = MAX2(ext->end[i], end);
            }
         }
      }
   }
   _mesa_hash_table_destroy(ht, NULL);
   ext->known = BITFIELD_MASK(MM_MAX_BUFFERS) & ~dynamic;
}

/* A vertex function that reads its vertices through a `constant` pointer by [[vertex_id]] (NanoUniverse's planets:
 * calliope_patch_tangent_vsh, 6936 vertices of 16 bytes). Metal bounds no constant buffer, a UNIFORM_BUFFER record
 * ends at 4096 x 16 bytes: the vertices past it read 0, and two faces of the cube each sphere is made of were gone.
 * Such a buffer is read as a `device` one from here on: its address from the driver's table, and only the vertices a
 * draw shades synced (mm_nir_dev_extents). Bit n of the result: buffer n has no air.buffer_size, a load at
 * k x vertex_id + c, or at an offset bounded past 64 KiB (a ushort [[vertex_id]]: MercuryPoster's
 * space::rasterizeMeshVertex), and none at an unbounded offset.
 * A kernel's (KERNEL) whatever the index: QuartzCore's have 87 KB bound, and a dispatch has no vertex range to sync.
 * shortcut: a draw's constant buffer indexed otherwise (by instance, by a value read) still ends at 64 KiB; do the same
 * for it once one is seen larger (its extent is unknown: the whole buffer would be synced before each submit). */
static uint32_t
mm_nir_vertex_constants(nir_shader *nir, uint32_t unsized, bool kernel)
{
   uint32_t by_vertex = 0, other = 0;
   struct hash_table *ht = _mesa_pointer_hash_table_create(NULL);
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_intrinsic)
               continue;
            nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
            if (intr->intrinsic != nir_intrinsic_load_ubo)
               continue;
            if (!nir_src_is_const(intr->src[0])) {
               other = ~0u;
               continue;
            }
            const uint64_t i = nir_src_as_uint(intr->src[0]);
            uint64_t k, cmin, cmax;
            if (i >= MM_MAX_BUFFERS)
               continue;
            if (!mm_dev_linear(nir, ht, nir_get_scalar(intr->src[1].ssa, 0), 0, &k, &cmin, &cmax))
               other |= 1u << i;
            else if (k || cmax + intr->def.num_components * DIV_ROUND_UP(intr->def.bit_size, 8) > 4096 * 16)
               by_vertex |= 1u << i;
         }
      }
   }
   _mesa_hash_table_destroy(ht, NULL);
   return (kernel ? by_vertex | other : by_vertex & ~other) & unsized;
}

static bool
lower_vertex_constants(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   if (intr->intrinsic != nir_intrinsic_load_ubo || !nir_src_is_const(intr->src[0]))
      return false;
   const uint64_t i = nir_src_as_uint(intr->src[0]);
   if (i >= MM_MAX_BUFFERS || !((*(const uint32_t *)data >> i) & 1))
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *v = nir_load_ssbo(b, intr->def.num_components, intr->def.bit_size, intr->src[0].ssa, intr->src[1].ssa,
                              .access = ACCESS_NON_WRITEABLE, .align_mul = nir_intrinsic_align_mul(intr),
                              .align_offset = nir_intrinsic_align_offset(intr));
   nir_def_replace(&intr->def, v);
   b->shader->info.num_ssbos = MAX2(b->shader->info.num_ssbos, (unsigned)i + 1);
   return true;
}

/* P8: the device extents at the end of a cached binary's code, if it has them */
static bool
mm_dev_ext_find(const struct util_dynarray *binary, uint32_t code_size, struct mm_dev_ext *ext)
{
   if (code_size < sizeof(*ext) + 4 || code_size > binary->size)
      return false;
   memcpy(ext, (const uint8_t *)binary->data + code_size - sizeof(*ext), sizeof(*ext));
   return !memcmp(ext->magic, mm_dev_ext_magic, sizeof(ext->magic)) && !(ext->known >> MM_MAX_BUFFERS);
}

/* The code's size in a cached binary (past it: the extents, the constant data, the trailer), each extent found */
static uint32_t
mm_entry_code(const struct util_dynarray *binary, struct mm_ubo_ext *ubo, bool *has_ubo, struct mm_dev_ext *dev,
              bool *has_dev)
{
   uint32_t csize = 0;
   *has_ubo = *has_dev = false;
   if (binary->size < 20)
      return 0;
   memcpy(&csize, (const uint8_t *)binary->data + binary->size - 8, 4);
   if (csize > binary->size - 20)
      return 0;
   uint32_t code = binary->size - 20 - csize;
   if ((*has_ubo = mm_ubo_ext_find(binary, code, ubo)))
      code -= sizeof(*ubo);
   if ((*has_dev = mm_dev_ext_find(binary, code, dev)))
      code -= sizeof(*dev);
   return code;
}

/* ---- samplers -------------------------------------------------------------------------------------------- */

unsigned
mm_air_function_bindings(const struct mm_air_function *fn, struct mm_air_binding *out, unsigned max)
{
   unsigned n = 0;
   for (unsigned i = 0; fn && i < fn->info.num_resources && n < max; i++) {
      const struct air_resource *r = &fn->info.resources[i];
      if (r->absent)
         continue;
      struct mm_air_binding b = {.index = r->index, .size = r->size, .air_kind = r->kind, .type_name = r->type_name};
      switch (r->kind) {
      case AIR_RESOURCE_CONSTANT_BUFFER:
      case AIR_RESOURCE_DEVICE_BUFFER:
         b.kind = 0;
         break;
      case AIR_RESOURCE_TEXTURE:
      case AIR_RESOURCE_IMAGE: /* a texture the function writes */
         b.kind = 1;
         b.one_d = r->type_name && strstr(r->type_name, "texture1d");
         break;
      case AIR_RESOURCE_SAMPLER:
         if (r->inline_sampler)
            continue; /* the function's own (constexpr) sampler */
         b.kind = 2;
         break;
      default:
         continue;
      }
      out[n++] = b;
   }
   return n;
}

/* A `constexpr sampler` is a module global holding a state word (air_decode_sampler_state); the translator gives it
 * the sampler index past the API's. Its fields into MTLSamplerDescriptor's values, as air_metal.c's
 * sampler_state_from_air: the word's compare_func is NOT MTLCompareFunction's order (its default, 8, is never). */
bool
mm_air_function_samplers(const struct mm_air_function *fn, uint32_t *api, uint32_t *own,
                         struct mm_own_sampler states[MM_MAX_TEXTURES])
{
   static const uint32_t address[] = {
      [AIR_SAMPLER_CLAMP_TO_ZERO] = 4,   /* MTLSamplerAddressModeClampToZero */
      [AIR_SAMPLER_CLAMP_TO_EDGE] = 0,   /* ClampToEdge */
      [AIR_SAMPLER_REPEAT] = 2,          /* Repeat */
      [AIR_SAMPLER_MIRRORED_REPEAT] = 3, /* MirrorRepeat */
      [AIR_SAMPLER_CLAMP_TO_BORDER] = 5, /* ClampToBorderColor */
   };
   static const uint32_t compare[] = {0, 1, 3, 4, 6, 2, 5, 7, 0}; /* none, less, ..., always, never */
   *api = *own = 0;
   for (unsigned i = 0; fn && i < fn->info.num_resources; i++) {
      const struct air_resource *r = &fn->info.resources[i];
      if (r->kind != AIR_RESOURCE_SAMPLER)
         continue;
      if (r->index >= MM_MAX_TEXTURES) {
         mm_set_error("mali-metal: not supported: sampler %u of %s (0..%u)", r->index, fn->entry, MM_MAX_TEXTURES - 1);
         return false;
      }
      if (!r->inline_sampler) {
         *api |= 1u << r->index;
         continue;
      }
      const struct air_sampler_state *a = &r->sampler;
      bool ok = a->mag_filter <= AIR_SAMPLER_LINEAR && a->min_filter <= AIR_SAMPLER_LINEAR &&
                a->mip_filter <= AIR_SAMPLER_MIP_LINEAR && a->compare_func < ARRAY_SIZE(compare) &&
                a->border_color <= 2;
      for (unsigned c = 0; c < 3; c++)
         ok = ok && a->address[c] < ARRAY_SIZE(address);
      if (!ok) {
         mm_set_error("mali-metal: not supported: %s's own sampler %u (filters %u/%u/%u, address %u/%u/%u, compare %u, "
                      "border %u)", fn->entry, r->index, a->min_filter, a->mag_filter, a->mip_filter, a->address[0],
                      a->address[1], a->address[2], a->compare_func, a->border_color);
         return false;
      }
      *own |= 1u << r->index;
      states[r->index] = (struct mm_own_sampler){
         .min_filter = a->min_filter, .mag_filter = a->mag_filter, .mip_filter = a->mip_filter,
         .address = {address[a->address[0]], address[a->address[1]], address[a->address[2]]},
         .compare = compare[a->compare_func], .max_anisotropy = a->max_anisotropy ? a->max_anisotropy : 1,
         .border_color = a->border_color, .lod_min = _mesa_half_to_float(a->lod_min),
         .lod_max = _mesa_half_to_float(a->lod_max), .normalized = !a->pixel_coord,
      };
   }
   return true;
}

static const nir_shader_compiler_options *
mm_air_nir_options(mesa_shader_stage stage)
{
   return pan_get_nir_shader_compiler_options(6, stage == MESA_SHADER_NONE ? MESA_SHADER_FRAGMENT : stage, false);
}

/* ---- libraries and functions ------------------------------------------------------------------------------- */

struct mm_air_library *
mm_air_library_new(const void *bytes, size_t size, bool bare_air)
{
   if (!bytes || !size) {
      mm_set_error("mali-metal: an empty library");
      return NULL;
   }
   void *ctx = ralloc_context(NULL);
   struct mm_air_library *l = rzalloc(ctx, struct mm_air_library);
   l->ctx = ctx;
   void *copy = ralloc_memdup(ctx, bytes, size);
   if (bare_air) {
      /* One module: its entry point is its name. */
      struct air_shader_info info;
      const char *err = NULL;
      struct air_to_nir_options opts = {.interface_only = true, .interface_inline_samplers = true};
      if (!air_to_nir(ctx, copy, size, NULL, &opts, mm_air_nir_options(MESA_SHADER_FRAGMENT), &info, &err)) {
         mm_set_error("mali-metal: not supported: AIR module: %s", err ? err : "unreadable");
         ralloc_free(ctx);
         return NULL;
      }
      l->count = 1;
      l->names = ralloc_array(ctx, const char *, 1);
      l->bitcode = ralloc_array(ctx, const void *, 1);
      l->size = ralloc_array(ctx, size_t, 1);
      l->names[0] = ralloc_strdup(ctx, info.entry_point);
      l->bitcode[0] = copy;
      l->size[0] = size;
      return l;
   }
   struct air_metallib lib;
   const char *err = NULL;
   if (!air_metallib_parse(ctx, copy, size, &lib, &err)) {
      mm_set_error("mali-metal: not supported: metallib: %s", err ? err : "unreadable");
      ralloc_free(ctx);
      return NULL;
   }
   l->count = lib.num_functions;
   l->names = ralloc_array(ctx, const char *, lib.num_functions);
   l->bitcode = ralloc_array(ctx, const void *, lib.num_functions);
   l->size = ralloc_array(ctx, size_t, lib.num_functions);
   for (unsigned i = 0; i < lib.num_functions; i++) {
      l->names[i] = lib.functions[i].name;
      l->bitcode[i] = lib.functions[i].bitcode;
      l->size[i] = lib.functions[i].bitcode_size;
   }
   return l;
}

void
mm_air_library_destroy(struct mm_air_library *l)
{
   if (l)
      ralloc_free(l->ctx);
}

unsigned
mm_air_library_count(const struct mm_air_library *l)
{
   return l->count;
}

const char *
mm_air_library_name(const struct mm_air_library *l, unsigned i)
{
   return i < l->count ? l->names[i] : NULL;
}

struct mm_air_function *
mm_air_function_new(const struct mm_air_library *l, const char *name)
{
   unsigned i = 0;
   while (i < l->count && (!name || strcmp(l->names[i], name)))
      i++;
   if (i == l->count) {
      mm_set_error("mali-metal: no function \"%s\" in the library", name ? name : "(null)");
      return NULL;
   }
   void *ctx = ralloc_context(NULL);
   struct mm_air_function *f = rzalloc(ctx, struct mm_air_function);
   f->ctx = ctx;
   f->bitcode = ralloc_memdup(ctx, l->bitcode[i], l->size[i]); /* a function outlives its library */
   f->size = l->size[i];
   f->entry = ralloc_strdup(ctx, l->names[i]);
   const char *err = NULL;
   struct air_to_nir_options opts = {.interface_only = true, .interface_inline_samplers = true};
   if (!air_to_nir(ctx, f->bitcode, f->size, f->entry, &opts, mm_air_nir_options(MESA_SHADER_FRAGMENT), &f->info,
                   &err)) {
      mm_set_error("mali-metal: not supported: function %s: %s", f->entry, err ? err : "unreadable");
      ralloc_free(ctx);
      return NULL;
   }
   f->stage = f->info.stage;
   /* Function constants: the module's own list, each at zero until nmb_function_new_specialized (M2) gives values. */
   if (!air_stitch_is_packed(f->bitcode, f->size))
      f->num_constants = air_module_function_constants(ctx, f->bitcode, f->size, &f->constants);
   return f;
}

struct mm_air_function *
mm_air_function_specialize(const struct mm_air_library *l, const char *name, const struct mm_function_constant *values,
                           unsigned count)
{
   struct mm_air_function *f = mm_air_function_new(l, name);
   if (!f)
      return NULL;
   f->fc_values = rzalloc_array(f->ctx, struct air_function_constant_value, count ? count : 1);
   for (unsigned i = 0; i < count; i++) {
      f->fc_values[i].index = values[i].index;
      f->fc_values[i].name = values[i].name ? ralloc_strdup(f->ctx, values[i].name) : NULL;
      f->fc_values[i].type = values[i].type;
      memcpy(f->fc_values[i].bytes, values[i].bytes, sizeof(f->fc_values[i].bytes));
   }
   f->num_fc_values = count;
   f->specialized = true;
   /* air_function_constants_hash checks what Metal checks: every required constant set, each value's type */
   const char *err = NULL;
   if (!air_function_constants_hash(f->ctx, f->bitcode, f->size, f->entry, f->fc_values, count, f->fc_hash, &err)) {
      mm_set_error("mali-metal: not supported: function %s with %u constant values: %s", f->entry, count,
                   err ? err : "refused");
      mm_air_function_destroy(f);
      return NULL;
   }
   if (f->info.computed_indices) { /* the interface with the values: its indices, and which arguments exist */
      struct air_to_nir_options opts = {.interface_only = true, .interface_inline_samplers = true,
                                        .fc_values = f->fc_values, .num_fc_values = count};
      if (!air_to_nir(f->ctx, f->bitcode, f->size, f->entry, &opts, mm_air_nir_options(f->stage), &f->info, &err)) {
         mm_set_error("mali-metal: not supported: function %s: %s", f->entry, err ? err : "unreadable");
         mm_air_function_destroy(f);
         return NULL;
      }
   }
   return f;
}

/* MTLLinkedFunctions: a copy of F whose calls of visible functions find FUNCTIONS by NAMES. */
struct mm_air_function *
mm_air_function_link(const struct mm_air_function *f, const char *const *names,
                     const struct mm_air_function *const *functions, unsigned count)
{
   void *ctx = ralloc_context(NULL);
   struct mm_air_function *n = ralloc_memdup(ctx, f, sizeof(*f));
   struct mesa_blake3 b;
   blake3_hash h;
   n->ctx = ctx;
   n->bitcode = ralloc_memdup(ctx, f->bitcode, f->size);
   n->linked = rzalloc_array(ctx, struct air_linked_function, count);
   n->num_linked = count;
   _mesa_blake3_init(&b);
   for (unsigned i = 0; i < count; i++) {
      const struct mm_air_function *g = functions[i];
      n->linked[i] = (struct air_linked_function){
         .name = ralloc_strdup(ctx, names[i]), .bitcode = ralloc_memdup(ctx, g->bitcode, g->size), .size = g->size,
         .fc_values = g->fc_values, .num_fc_values = g->num_fc_values,
      };
      _mesa_blake3_update(&b, names[i], strlen(names[i]) + 1);
      _mesa_blake3_update(&b, &g->size, sizeof(g->size));
      _mesa_blake3_update(&b, g->bitcode, g->size);
      _mesa_blake3_update(&b, g->fc_hash, sizeof(g->fc_hash));
   }
   _mesa_blake3_final(&b, h);
   memcpy(n->link_hash, h, sizeof(n->link_hash));
   /* the interface again: the linked functions' own samplers are the pipeline's too */
   const char *err = NULL;
   struct air_to_nir_options opts = {.interface_only = true, .interface_inline_samplers = true,
                                     .fc_values = n->fc_values, .num_fc_values = n->num_fc_values,
                                     .linked = n->linked, .num_linked = count};
   if (!air_to_nir(ctx, n->bitcode, n->size, n->entry, &opts, mm_air_nir_options(n->stage), &n->info, &err)) {
      mm_set_error("mali-metal: not supported: function %s with %u linked functions: %s", n->entry, count,
                   err ? err : "unreadable");
      ralloc_free(ctx);
      return NULL;
   }
   return n;
}

/* newLibraryWithStitchedDescriptor: TEXTS are the graphs as air_stitch_parse reads them. Each graph's module is itself and
 * the functions it names, in its nodes' order: the same bytes, so the same cache key, whatever order (or surplus) of
 * functions the library was made with. */
struct mm_air_library *
mm_air_library_stitch(const char *const *names, const char *const *texts, unsigned num_graphs,
                      const struct mm_air_function *const *functions, unsigned count)
{
   void *ctx = ralloc_context(NULL);
   struct mm_air_library *l = rzalloc(ctx, struct mm_air_library);
   l->ctx = ctx;
   l->count = num_graphs;
   l->names = ralloc_array(ctx, const char *, num_graphs);
   l->bitcode = ralloc_array(ctx, const void *, num_graphs);
   l->size = ralloc_array(ctx, size_t, num_graphs);
   for (unsigned i = 0; i < num_graphs; i++) {
      char err[192] = "";
      const struct air_stitch_graph *g = air_stitch_parse(ctx, texts[i], err, sizeof(err));
      if (!g) {
         mm_set_error("mali-metal: not supported: stitched function %s: %s", names[i], err);
         goto fail;
      }
      struct air_stitch_function *fns = rzalloc_array(ctx, struct air_stitch_function, g->num_nodes);
      unsigned used = 0;
      for (unsigned n = 0; n < g->num_nodes; n++) {
         const char *name = g->nodes[n].early_return ? NULL : g->nodes[n].function;
         for (unsigned k = 0; k < used && name; k++)
            if (!strcmp(fns[k].name, name))
               name = NULL;
         if (!name)
            continue;
         const struct mm_air_function *f = NULL;
         for (unsigned k = 0; k < count && !f; k++)
            if (!strcmp(functions[k]->entry, name))
               f = functions[k];
         /* CoreImage specializes each with no value at all: only a function that has constants is a specialized one */
         if (!f || f->stage != MESA_SHADER_NONE || f->num_constants || air_stitch_is_packed(f->bitcode, f->size)) {
            mm_set_error("mali-metal: not supported: stitched function %s: %s %s", names[i], name,
                         !f ? "is not among the functions given" : f->num_constants ? "has function constants"
                                                                                     : "is not a visible function");
            goto fail;
         }
         fns[used++] = (struct air_stitch_function){f->entry, f->bitcode, f->size};
      }
      l->names[i] = ralloc_strdup(ctx, names[i]);
      l->bitcode[i] = air_stitch_pack(ctx, &names[i], &texts[i], 1, fns, used, &l->size[i]);
      if (!l->names[i] || !l->bitcode[i]) {
         mm_set_error("mali-metal: out of memory");
         goto fail;
      }
   }
   return l;
fail:
   ralloc_free(ctx);
   return NULL;
}

unsigned
mm_air_function_constant_count(const struct mm_air_function *f)
{
   return f->num_constants;
}

void
mm_air_function_destroy(struct mm_air_function *f)
{
   if (f)
      ralloc_free(f->ctx);
}

const char *
mm_air_function_name(const struct mm_air_function *f)
{
   return f && f->entry ? f->entry : "?";
}

uint64_t
mm_air_function_identity(const struct mm_air_function *f)
{
   struct mesa_blake3 b;
   blake3_hash h;
   uint64_t id = 0;
   if (!f)
      return 0;
   _mesa_blake3_init(&b);
   _mesa_blake3_update(&b, f->entry, strlen(f->entry) + 1);
   _mesa_blake3_update(&b, f->bitcode, f->size);
   if (f->specialized)
      _mesa_blake3_update(&b, f->fc_hash, sizeof(f->fc_hash));
   else
      for (unsigned i = 0; i < f->num_constants; i++) {
         _mesa_blake3_update(&b, &f->constants[i].index, sizeof(f->constants[i].index));
         _mesa_blake3_update(&b, &f->constants[i].bits, sizeof(f->constants[i].bits));
      }
   _mesa_blake3_final(&b, h);
   memcpy(&id, h, sizeof(id));
   return id;
}

uint64_t
mm_air_function_type(const struct mm_air_function *f)
{
   switch (f->stage) {
   case MESA_SHADER_VERTEX:
      return 1; /* MTLFunctionTypeVertex */
   case MESA_SHADER_FRAGMENT:
      return 2;
   case MESA_SHADER_COMPUTE:
      return 3; /* MTLFunctionTypeKernel */
   case MESA_SHADER_NONE:
      return 5; /* MTLFunctionTypeVisible: linked into a pipeline (mm_air_function_link) */
   default:
      return 0;
   }
}

/* ---- the disk cache ---------------------------------------------------------------------------------------- */

struct mm_cache_header {
   char magic[8];
   uint32_t version, info_size, layout_size, code_size;
   blake3_hash key;
   blake3_hash sum; /* of what follows the header */
};

void
mm_device_set_cache(struct mm_device *dev, const char *dir)
{
   dev->cache[0] = 0;
   if (!dir || !*dir)
      return;
   char path[sizeof(dev->cache)];
   if (snprintf(path, sizeof(path), "%s/mali-metal", dir) >= (int)sizeof(path))
      return;
   if (mkdir(path, 0755) != 0 && errno != EEXIST)
      return;
   memcpy(dev->cache, path, sizeof(path));
}

static void
mm_cache_path(const struct mm_device *dev, const blake3_hash key, char *out, size_t size)
{
   char hex[BLAKE3_HEX_LEN];
   _mesa_blake3_format(hex, key);
   snprintf(out, size, "%s/%s.bin", dev->cache, hex);
}

/* B2L: the process's copy of an entry (dev->entries), by the key's first 8 bytes, the whole key checked */
struct mm_mem_entry {
   blake3_hash key;
   struct pan_shader_info info;
   struct pan_varying_layout layout;
   uint32_t size;
   uint8_t code[];
};

static void
mm_mem_entry_put(struct mm_device *dev, const blake3_hash key, const struct pan_shader_info *info,
                 const struct pan_varying_layout *layout, const void *code, uint32_t size)
{
   uint64_t k;
   memcpy(&k, key, sizeof(k));
   struct mm_mem_entry *e = malloc(sizeof(*e) + size);
   if (!e)
      return;
   memcpy(e->key, key, sizeof(blake3_hash));
   e->info = *info;
   e->layout = *layout;
   e->size = size;
   memcpy(e->code, code, size);
   /* the newest wins: a store after an upgrade (P7) replaces the entry read before it */
   pthread_mutex_lock(&dev->code_lock);
   struct mm_mem_entry *old = _mesa_hash_table_u64_search(dev->entries, k);
   _mesa_hash_table_u64_insert(dev->entries, k, e);
   pthread_mutex_unlock(&dev->code_lock);
   free(old);
}

static bool
mm_mem_entry_get(struct mm_device *dev, const blake3_hash key, struct pan_shader_info *info,
                 struct pan_varying_layout *layout, struct util_dynarray *code)
{
   uint64_t k;
   memcpy(&k, key, sizeof(k));
   pthread_mutex_lock(&dev->code_lock);
   const struct mm_mem_entry *e = _mesa_hash_table_u64_search(dev->entries, k);
   const bool hit = e && !memcmp(e->key, key, sizeof(blake3_hash));
   if (hit) {
      *info = e->info;
      *layout = e->layout;
      util_dynarray_append_array(code, uint8_t, e->code, e->size);
      dev->entry_hits++;
   }
   pthread_mutex_unlock(&dev->code_lock);
   return hit;
}

/*
 * B2L: the image's own entries, read-only, after the process's cache directory: <the directory libmali_metal.dylib is in>/
 * mali-metal-cache (on the phone /hakios/lib/HakiosMetal.bundle/mali-metal-cache), or $MALI_METAL_CACHE_RO. The writable
 * directory is under /private/var, a memory filesystem the phone's init fills from etc/var.skel at every boot -- and init
 * reads the first 16 KB of var.skel only (hakios-s10 init/init.c, mount_writable: "142 directories, 49 files" from a var.skel
 * of 345 cache lines): none of the precompiled entries listed there reached /var. The image's directory needs neither
 * var.skel nor RAM. Found once, at the first look-up.
 */
static char mm_ro_dir[512];
static pthread_once_t mm_ro_once = PTHREAD_ONCE_INIT;

static void
mm_cache_ro_find(void)
{
   const char *env = getenv("MALI_METAL_CACHE_RO");
   if (env) {
      if (*env && strlen(env) < sizeof(mm_ro_dir))
         strcpy(mm_ro_dir, env);
      return; /* (set and empty: none) */
   }
   Dl_info di;
   if (!dladdr((const void *)mm_cache_ro_find, &di) || !di.dli_fname)
      return;
   const char *slash = strrchr(di.dli_fname, '/');
   if (!slash)
      return;
   snprintf(mm_ro_dir, sizeof(mm_ro_dir), "%.*s/mali-metal-cache", (int)(slash - di.dli_fname), di.dli_fname);
}

/* tests: another directory (NULL: none) in place of the one found */
void
mm_cache_ro_override(const char *dir)
{
   pthread_once(&mm_ro_once, mm_cache_ro_find);
   snprintf(mm_ro_dir, sizeof(mm_ro_dir), "%s", dir ? dir : "");
}

const char *
mm_cache_ro_dir(void)
{
   pthread_once(&mm_ro_once, mm_cache_ro_find);
   return mm_ro_dir[0] ? mm_ro_dir : NULL;
}

/* one entry file, checked whole (magic, version, sizes, key, the sum of what follows); the code into `code` */
static bool
mm_cache_read(const char *path, const blake3_hash key, struct pan_shader_info *info, struct pan_varying_layout *layout,
              void **code_out, uint32_t *code_size)
{
   FILE *f = fopen(path, "rb");
   if (!f)
      return false;
   struct mm_cache_header h;
   bool ok = fread(&h, sizeof(h), 1, f) == 1 && !memcmp(h.magic, mm_cache_magic, sizeof(h.magic)) &&
             h.version == MM_CACHE_VERSION && h.info_size == sizeof(*info) && h.layout_size == sizeof(*layout) &&
             h.code_size > 0 && h.code_size < (64u << 20) && !memcmp(h.key, key, sizeof(blake3_hash));
   void *code_bytes = ok ? malloc(h.code_size) : NULL;
   ok = ok && code_bytes && fread(info, sizeof(*info), 1, f) == 1 && fread(layout, sizeof(*layout), 1, f) == 1 &&
        fread(code_bytes, h.code_size, 1, f) == 1 && fgetc(f) == EOF;
   fclose(f);
   if (ok) {
      struct mesa_blake3 b;
      blake3_hash sum;
      _mesa_blake3_init(&b);
      _mesa_blake3_update(&b, info, sizeof(*info));
      _mesa_blake3_update(&b, layout, sizeof(*layout));
      _mesa_blake3_update(&b, code_bytes, h.code_size);
      _mesa_blake3_final(&b, sum);
      ok = !memcmp(sum, h.sum, sizeof(sum));
   }
   if (!ok) {
      free(code_bytes);
      memset(info, 0, sizeof(*info));
      memset(layout, 0, sizeof(*layout));
      return false;
   }
   *code_out = code_bytes;
   *code_size = h.code_size;
   return true;
}

/*
 * Entries in one file, made by tools/ios27/metal2/pack-mali-metal-cache.py: "mmpack3\0", u32 version, sizes of info and
 * layout, count, u64 MM_COMPILER_ID, then count records sorted by key, then each distinct body once, raw deflate. A body
 * is an entry file from its `sum` on. Many keys share one: constants that do not reach the code are in the key.
 * Two are read: <the read-only directory>.pack, the image's, and MM_PACK_FILE, which the owner replaces over USB. A pack
 * of another compiler is not read (a new library beside an old file); one cut off or damaged costs a compile.
 */
struct mm_pack_record {
   blake3_hash key;
   uint32_t offset, packed, size;
};
#define MM_PACK_HEAD 32
#define MM_PACK_FILE "/private/var/local/shader-pack"
static struct mm_pack {
   char path[600]; /* what was looked for; a file that comes later is for the next process */
   const uint8_t *map;
   size_t size;
} mm_packs[2];
static const char *mm_pack_file = MM_PACK_FILE;
static pthread_mutex_t mm_pack_lock = PTHREAD_MUTEX_INITIALIZER;

static const uint8_t *
mm_pack_open(struct mm_pack *p, const char *path, size_t *size)
{
   pthread_mutex_lock(&mm_pack_lock);
   if (strcmp(p->path, path)) {
      struct stat st;
      snprintf(p->path, sizeof(p->path), "%s", path);
      p->map = NULL; /* (one before, a test's, stays mapped: another thread may read it) */
      const int fd = open(path, O_RDONLY | O_CLOEXEC);
      if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= MM_PACK_HEAD) {
         const uint8_t *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
         if (m != MAP_FAILED) {
            uint32_t head[4];
            uint64_t compiler;
            memcpy(head, m + 8, sizeof(head));
            memcpy(&compiler, m + 24, sizeof(compiler));
            if (!memcmp(m, "mmpack3", 8) && head[0] == MM_CACHE_VERSION && head[1] == sizeof(struct pan_shader_info) &&
                head[2] == sizeof(struct pan_varying_layout) && compiler == MM_COMPILER_ID &&
                head[3] <= ((size_t)st.st_size - MM_PACK_HEAD) / sizeof(struct mm_pack_record)) {
               p->map = m;
               p->size = (size_t)st.st_size;
            } else {
               mm_log("mali-metal: the shader pack %s is not this driver's (compiler %016llx, this one %016llx): not read",
                           path, (unsigned long long)compiler, (unsigned long long)MM_COMPILER_ID);
               munmap((void *)m, (size_t)st.st_size);
            }
         }
      }
      if (fd >= 0)
         close(fd);
   }
   const uint8_t *m = p->map;
   *size = p->size;
   pthread_mutex_unlock(&mm_pack_lock);
   return m;
}

/* tests: another file than MM_PACK_FILE, or NULL: that one again */
void
mm_pack_file_override(const char *path)
{
   mm_pack_file = path ? path : MM_PACK_FILE;
}

static bool
mm_pack_read(struct mm_pack *pack, const char *path, const blake3_hash key, struct pan_shader_info *info, struct pan_varying_layout *layout,
             void **code_out, uint32_t *code_size)
{
   size_t total;
   const uint8_t *m = mm_pack_open(pack, path, &total);
   const size_t head = sizeof(blake3_hash) + sizeof(*info) + sizeof(*layout);
   uint32_t lo = 0, hi = 0;
   if (!m)
      return false;
   memcpy(&hi, m + 20, 4);
   while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      struct mm_pack_record rec;
      memcpy(&rec, m + MM_PACK_HEAD + (size_t)mid * sizeof(rec), sizeof(rec));
      const int c = memcmp(key, rec.key, sizeof(rec.key));
      if (c < 0) {
         hi = mid;
      } else if (c > 0) {
         lo = mid + 1;
      } else {
         if (rec.size <= head || rec.size > (64u << 20) || rec.offset > total || rec.packed > total - rec.offset)
            return false;
         uint8_t *body = malloc(rec.size);
         z_stream z = {.next_in = (Bytef *)(m + rec.offset), .avail_in = rec.packed, .next_out = body,
                       .avail_out = rec.size};
         bool ok = body && inflateInit2(&z, -15) == Z_OK;
         if (ok) {
            ok = inflate(&z, Z_FINISH) == Z_STREAM_END && z.avail_out == 0;
            inflateEnd(&z);
         }
         struct mesa_blake3 b;
         blake3_hash sum;
         void *code = NULL;
         if (ok) {
            _mesa_blake3_init(&b);
            _mesa_blake3_update(&b, body + sizeof(sum), rec.size - sizeof(sum));
            _mesa_blake3_final(&b, sum);
            ok = !memcmp(sum, body, sizeof(sum)) && (code = malloc(rec.size - head));
         }
         if (ok) {
            memcpy(info, body + sizeof(sum), sizeof(*info));
            memcpy(layout, body + sizeof(sum) + sizeof(*info), sizeof(*layout));
            memcpy(code, body + head, rec.size - head);
            *code_out = code;
            *code_size = (uint32_t)(rec.size - head);
         }
         free(body);
         return ok;
      }
   }
   return false;
}

static bool
mm_cache_load(struct mm_device *dev, const blake3_hash key, struct pan_shader_info *info,
              struct pan_varying_layout *layout, struct util_dynarray *code)
{
   if (mm_mem_entry_get(dev, key, info, layout, code)) {
      dev->cache_hits++;
      return true;
   }
   char path[600], hex[BLAKE3_HEX_LEN];
   void *bytes = NULL;
   uint32_t size = 0;
   bool ok = false;
   /* the image's entry before this device's own: one an older driver compiled wrong stays in its cache for ever */
   const char *ro = mm_cache_ro_dir();
   if (ro) {
      snprintf(path, sizeof(path), "%s.pack", ro);
      ok = mm_pack_read(&mm_packs[0], path, key, info, layout, &bytes, &size);
      if (!ok) {
         _mesa_blake3_format(hex, key);
         snprintf(path, sizeof(path), "%s/%s.bin", ro, hex);
         ok = mm_cache_read(path, key, info, layout, &bytes, &size);
      }
   }
   ok = ok || mm_pack_read(&mm_packs[1], mm_pack_file, key, info, layout, &bytes, &size);
   dev->ro_hits += ok;
   if (!ok && dev->cache[0]) {
      mm_cache_path(dev, key, path, sizeof(path));
      ok = mm_cache_read(path, key, info, layout, &bytes, &size);
   }
   if (!ok)
      return false;
   util_dynarray_append_array(code, uint8_t, bytes, size);
   mm_mem_entry_put(dev, key, info, layout, bytes, size);
   dev->cache_hits++;
   free(bytes);
   return true;
}

static void
mm_cache_store(struct mm_device *dev, const blake3_hash key, const struct pan_shader_info *info,
               const struct pan_varying_layout *layout, const struct util_dynarray *code)
{
   mm_mem_entry_put(dev, key, info, layout, code->data, (uint32_t)code->size);
   if (!dev->cache[0])
      return;
   struct mm_cache_header h = {
      .version = MM_CACHE_VERSION,
      .info_size = sizeof(*info),
      .layout_size = sizeof(*layout),
      .code_size = code->size,
   };
   memcpy(h.magic, mm_cache_magic, sizeof(h.magic));
   memcpy(h.key, key, sizeof(blake3_hash));
   struct mesa_blake3 b;
   _mesa_blake3_init(&b);
   _mesa_blake3_update(&b, info, sizeof(*info));
   _mesa_blake3_update(&b, layout, sizeof(*layout));
   _mesa_blake3_update(&b, code->data, code->size);
   _mesa_blake3_final(&b, h.sum);

   char path[600], tmp[640];
   mm_cache_path(dev, key, path, sizeof(path));
   /* the process's and this store's: two threads storing one key (pipelines are made on several) write two files */
   static unsigned stores;
   snprintf(tmp, sizeof(tmp), "%s.%d.%u.tmp", path, (int)getpid(), __atomic_add_fetch(&stores, 1, __ATOMIC_RELAXED));
   FILE *f = fopen(tmp, "wb");
   if (!f)
      return;
   bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(info, sizeof(*info), 1, f) == 1 &&
             fwrite(layout, sizeof(*layout), 1, f) == 1 && fwrite(code->data, code->size, 1, f) == 1;
   ok = fclose(f) == 0 && ok;
   if (ok && rename(tmp, path) == 0)
      dev->cache_stores++;
   else
      unlink(tmp);
}

/* ---- compiling ------------------------------------------------------------------------------------------- */

static bool
lower_viewport(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   (void)data;
   unsigned offset;
   if (intr->intrinsic == nir_intrinsic_load_viewport_scale)
      offset = 0;
   else if (intr->intrinsic == nir_intrinsic_load_viewport_offset)
      offset = 16;
   else if (intr->intrinsic == nir_intrinsic_load_raw_vertex_offset_pan)
      offset = 12; /* [[vertex_id]] on v6: the hardware's id from the job's offset_start, plus offset_start */
   else if (intr->intrinsic == nir_intrinsic_load_base_instance)
      offset = 28; /* [[instance_id]] and [[base_instance]]: Metal's instance id counts from the base instance */
   else
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def_replace(&intr->def, nir_load_push_constant(b, intr->def.num_components, intr->def.bit_size,
                                                      nir_imm_int(b, offset)));
   return true;
}

/* Framebuffer fetch (Metal's `[[color(n)]]`): Bifrost reads the tile buffer with LD_TILE, converting from target n's
 * format by the descriptor load_rt_conversion_pan asks for. The pipeline knows its targets' formats, so the
 * descriptor is an immediate, as Gallium's RT_CONVERSION sysval holds it (pan_blend_get_internal_desc's high word).
 * A fetch of a target the pipeline does not have is refused by name rather than read as format NONE.
 *
 * Of several samples Mesa's lowering reads the first: here each thread, which the encoder runs once a sample, reads its
 * own (the location's low byte, pan_nir_tile_rt_sample). */
struct mm_rt_conv {
   const enum pipe_format *rt_formats;
   unsigned samples;
   int missing; /* the target asked for that the pipeline lacks, -1: none */
};

static bool
lower_rt_conversion(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   struct mm_rt_conv *conv = data;
   if (intr->intrinsic == nir_intrinsic_load_tile_pan && conv->samples > 1) {
      b->cursor = nir_before_instr(&intr->instr);
      nir_src_rewrite(&intr->src[0], nir_ior(b, intr->src[0].ssa, nir_load_sample_id(b)));
      return true;
   }
   if (intr->intrinsic != nir_intrinsic_load_rt_conversion_pan)
      return false;
   const unsigned rt = nir_intrinsic_base(intr);
   const unsigned size = nir_alu_type_get_type_size(nir_intrinsic_src_type(intr));
   if (rt >= MM_MAX_COLORS || !conv->rt_formats || conv->rt_formats[rt] == PIPE_FORMAT_NONE) {
      conv->missing = (int)rt;
      return false;
   }
   b->cursor = nir_before_instr(&intr->instr);
   const uint32_t word = (uint32_t)(GENX(pan_blend_get_internal_desc)(conv->rt_formats[rt], rt, size, false) >> 32);
   nir_def_replace(&intr->def, nir_imm_int(b, (int)word));
   return true;
}

/* Metal's SIMD-group functions (simd_sum, simd_ballot, simd_shuffle, quad_*...) as NIR has them. */
static bool
mm_simd_group_intrinsic(nir_intrinsic_op op)
{
   switch (op) {
   case nir_intrinsic_load_subgroup_size:
   case nir_intrinsic_load_subgroup_invocation:
   case nir_intrinsic_load_subgroup_id:
   case nir_intrinsic_load_num_subgroups:
   case nir_intrinsic_ballot:
   case nir_intrinsic_ballot_relaxed:
   case nir_intrinsic_vote_all:
   case nir_intrinsic_vote_any:
   case nir_intrinsic_vote_feq:
   case nir_intrinsic_vote_ieq:
   case nir_intrinsic_elect:
   case nir_intrinsic_read_invocation:
   case nir_intrinsic_read_first_invocation:
   case nir_intrinsic_shuffle:
   case nir_intrinsic_shuffle_up:
   case nir_intrinsic_shuffle_down:
   case nir_intrinsic_shuffle_xor:
   case nir_intrinsic_reduce:
   case nir_intrinsic_inclusive_scan:
   case nir_intrinsic_exclusive_scan:
   case nir_intrinsic_quad_broadcast:
   case nir_intrinsic_quad_swap_horizontal:
   case nir_intrinsic_quad_swap_vertical:
   case nir_intrinsic_quad_swap_diagonal:
      return true;
   default:
      return false;
   }
}

/* One load for all that a function reads, at constant offsets, of the same 16 bytes of a constant buffer: where the paths
 * to the loads part, and as wide as they are together. A load costs one message whatever its width up to 16 bytes, and the
 * arms of an `if` without a load become a select. (Core Animation reads a matrix a column a time, one component in each arm:
 * 33 loads of 13 places.) A constant buffer's load has no effect and reads 0 past the end, so it may run on any path. */
struct mm_ubo_slot {
   uint32_t ubo, slot, lo, hi, count; /* slot: offset / 16; lo..hi: the bytes read */
   nir_block *lca;
   nir_instr *first; /* the first of the loads that is in lca itself, or NULL */
   bool join;
   nir_def *def;
};

/* The words of joined loads a function may hold: they live as long as their last use, and a register file of 64 spills a
 * large function that joins them all (Core Animation's fixed_frag_lph_cpf, unspecialized) */
#define MM_UBO_JOIN_WORDS 24
/* and a function that reads more places than this is one of those: left alone (its compile takes seconds as it is) */
#define MM_UBO_JOIN_SLOTS 48

static bool
mm_ubo_slot_key(nir_instr *instr, uint32_t *ubo, uint32_t *at, uint32_t *end)
{
   if (instr->type != nir_instr_type_intrinsic)
      return false;
   nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
   if (intr->intrinsic != nir_intrinsic_load_ubo || !nir_src_is_const(intr->src[0]) || !nir_src_is_const(intr->src[1]) ||
       intr->def.bit_size < 16)
      return false;
   const uint64_t offset = nir_src_as_uint(intr->src[1]);
   const uint32_t size = intr->def.num_components * intr->def.bit_size / 8;
   if (offset > UINT32_MAX - 32 || offset / 16 != (offset + size - 1) / 16 || offset % (intr->def.bit_size / 8))
      return false;
   *ubo = nir_src_as_uint(intr->src[0]);
   *at = offset;
   *end = offset + size;
   return true;
}

bool
mm_nir_join_ubo_loads(nir_shader *nir)
{
   bool any = false;
   nir_foreach_function_impl(impl, nir) {
      bool progress = false;
      struct util_dynarray slots;
      util_dynarray_init(&slots, NULL);
      nir_metadata_require(impl, nir_metadata_block_index | nir_metadata_dominance_lca);
      uint32_t ubo, at, end;
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (!mm_ubo_slot_key(instr, &ubo, &at, &end))
               continue;
            struct mm_ubo_slot *s = NULL;
            util_dynarray_foreach(&slots, struct mm_ubo_slot, i)
               if (i->ubo == ubo && i->slot == at / 16)
                  s = i;
            if (!s) {
               const struct mm_ubo_slot n = {.ubo = ubo, .slot = at / 16, .lo = at, .hi = end, .count = 1, .lca = block, .first = instr};
               util_dynarray_append(&slots, n);
               continue;
            }
            nir_block *lca = nir_dominance_lca(s->lca, block);
            s->first = lca == s->lca ? s->first : NULL; /* blocks come in order: none before was in the new one */
            s->lca = lca;
            s->lo = MIN2(s->lo, at);
            s->hi = MAX2(s->hi, end);
            s->count++;
         }
      }
      const bool many = util_dynarray_num_elements(&slots, struct mm_ubo_slot) > MM_UBO_JOIN_SLOTS;
      for (uint32_t words = many ? 0 : MM_UBO_JOIN_WORDS;;) { /* the ones that save the most loads first */
         struct mm_ubo_slot *best = NULL;
         util_dynarray_foreach(&slots, struct mm_ubo_slot, i)
            if (!i->join && i->count > (best ? best->count : 1) && DIV_ROUND_UP(i->hi - (i->lo & ~3u), 4) <= words)
               best = i;
         if (!best)
            break;
         best->join = true;
         words -= DIV_ROUND_UP(best->hi - (best->lo & ~3u), 4);
      }
      nir_foreach_block(block, impl) {
         nir_foreach_instr_safe(instr, block) {
            if (!mm_ubo_slot_key(instr, &ubo, &at, &end))
               continue;
            struct mm_ubo_slot *s = NULL;
            util_dynarray_foreach(&slots, struct mm_ubo_slot, i)
               if (i->ubo == ubo && i->slot == at / 16)
                  s = i;
            if (!s || !s->join)
               continue;
            const uint32_t lo = s->lo & ~3u;
            nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
            if (!s->def) {
               nir_builder b = nir_builder_at(s->first ? nir_before_instr(s->first)
                                                       : nir_after_block_before_jump(s->lca));
               s->def = nir_load_ubo(&b, DIV_ROUND_UP(s->hi - lo, 4), 32, nir_imm_int(&b, ubo), nir_imm_int(&b, lo),
                                     .align_mul = 16, .align_offset = lo % 16, .range = ~0);
               s->first = NULL;
            }
            nir_builder b = nir_builder_at(nir_before_instr(instr));
            nir_def_replace(&intr->def, nir_extract_bits(&b, &s->def, 1, (at - lo) * 8, intr->def.num_components,
                                                         intr->def.bit_size));
            progress = true;
         }
      }
      util_dynarray_fini(&slots);
      any |= nir_progress(progress, impl, nir_metadata_control_flow);
   }
   return any;
}

/* What this path does not bind yet, found before the Bifrost compiler asserts on it: refused instead. Constant
 * buffers are bound (the encoder's uniform buffer table, by Metal buffer index): *ubo_mask is the ones read. */
static const char *
mm_air_unsupported(nir_shader *nir, uint32_t *ubo_mask)
{
   *ubo_mask = 0;
   const bool images = nir->info.stage == MESA_SHADER_COMPUTE && nir->info.num_images <= MM_MAX_TEXTURES;
   if (nir->info.num_images && !images)
      return "texture writes and read-write textures (v6 has them as attribute images, which the encoder binds for "
             "kernels only)";
   if (nir->info.num_ssbos)
      return "device buffers left after their lowering to the driver's table";
   if (nir->info.num_ubos > MM_MAX_BUFFERS)
      return "a constant buffer past Metal's 31";
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type == nir_instr_type_intrinsic) {
               nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
               if (mm_simd_group_intrinsic(intr->intrinsic))
                  return "SIMD-group functions (Bifrost's groups are 4 threads, and a kernel written for Apple's 32 "
                         "sizes its arrays by that)";
               if (images && (intr->intrinsic == nir_intrinsic_image_load ||
                              intr->intrinsic == nir_intrinsic_image_store)) {
                  const enum glsl_sampler_dim dim = nir_intrinsic_image_dim(intr);
                  if (!nir_src_is_const(intr->src[0]) || nir_src_as_uint(intr->src[0]) >= MM_MAX_TEXTURES)
                     return "a written texture chosen at run time";
                  if (dim == GLSL_SAMPLER_DIM_BUF || dim == GLSL_SAMPLER_DIM_MS)
                     return "writes to a texture buffer or a multisample texture";
               } else if (nir_intrinsic_infos[intr->intrinsic].name &&
                          strstr(nir_intrinsic_infos[intr->intrinsic].name, "image")) {
                  return "texture atomics";
               }
               if (intr->intrinsic == nir_intrinsic_load_constant)
                  return "constant data left after its lowering to a uniform buffer";
               if (intr->intrinsic == nir_intrinsic_load_ubo) {
                  if (!nir_src_is_const(intr->src[0]))
                     return "a constant buffer chosen at run time";
                  *ubo_mask |= BITFIELD_BIT(nir_src_as_uint(intr->src[0]));
               }
            }
            if (instr->type == nir_instr_type_tex) {
               nir_tex_instr *tex = nir_instr_as_tex(instr);
               /* mm_lower_tex_queries lowers them all; one left is a bug, not a feature */
               if (tex->op == nir_texop_txs || tex->op == nir_texop_query_levels ||
                   tex->op == nir_texop_texture_samples)
                  return "a texture size query left after its lowering to the driver's table";
            }
         }
      }
   }
   return NULL;
}

/* Where output `i` of a vertex function goes: its own slot, or, for a function with more outputs than the 32 slots NIR
 * has (the Mercury posters' torus: 40 to 55 of them, most one float), a place packed with others of its kind. Metal
 * allows 124 components, 31 slots' worth. False when they do not fit. */
static bool
mm_varying_place(const struct air_shader_info *vs, unsigned i, unsigned *slot, unsigned *component)
{
   *slot = vs->varyings[i].slot;
   *component = 0;
   if (vs->num_varyings <= 32)
      return true;
   struct { unsigned bits, used; bool is_float; } s[32] = {0};
   for (unsigned v = 0; v <= i; v++) {
      const struct air_varying *a = &vs->varyings[v];
      unsigned k = 0;
      while (k < 32 && s[k].used && (s[k].bits != a->bits || s[k].is_float != a->is_float || s[k].used + a->components > 4))
         k++;
      if (k == 32)
         return false;
      *slot = VARYING_SLOT_VAR0 + k;
      *component = s[k].used;
      s[k].bits = a->bits;
      s[k].is_float = a->is_float;
      s[k].used += a->components;
   }
   return true;
}

/* The vertex outputs the fragment function reads [[center_no_perspective]] (or any no_perspective qualifier), as
 * bits from VARYING_SLOT_VAR0 of the vertex function's slots: what Bifrost's pan_nir_lower_noperspective_vs asks for
 * with load_noperspective_varyings_pan, and what PanVK inlines from the linked fragment shader (panvk_vX_shader.c,
 * nir_inline_sysval). Metal's qualifiers are the fragment function's, linked by name. */
static uint32_t
mm_noperspective_mask(const struct mm_air_function *vs_fn, const struct mm_air_function *fs_fn)
{
   uint32_t mask = 0;
   if (!fs_fn)
      return 0;
   for (unsigned i = 0; i < fs_fn->info.num_varyings; i++) {
      const struct air_varying *f = &fs_fn->info.varyings[i];
      if (!f->no_perspective || f->flat || !f->name)
         continue;
      for (unsigned j = 0; j < vs_fn->info.num_varyings; j++) {
         const struct air_varying *v = &vs_fn->info.varyings[j];
         unsigned slot, component;
         if (v->name && !strcmp(v->name, f->name) && mm_varying_place(&vs_fn->info, j, &slot, &component))
            mask |= BITFIELD_BIT(slot - VARYING_SLOT_VAR0);
      }
   }
   return mask;
}

/* how many of the fragment function's inputs the vertex function does not write */
unsigned
mm_air_varyings_missing(const struct mm_air_function *vs, const struct mm_air_function *fs)
{
   unsigned missing = 0;
   for (unsigned i = 0; i < fs->info.num_varyings; i++) {
      const struct air_varying *f = &fs->info.varyings[i];
      bool found = f->slot < VARYING_SLOT_VAR0;
      for (unsigned j = 0; j < vs->info.num_varyings && !found; j++)
         found = f->name && vs->info.varyings[j].name && !strcmp(f->name, vs->info.varyings[j].name);
      missing += !found;
   }
   return missing;
}

/* What Metal gives a kernel at dispatch time, from the driver's table (MM_KT_*): the threadgroup size and the grid,
 * which Bifrost has only as the job's INVOCATION fields, and each `device` buffer's address and length. nir_lower_ssbo
 * has made every device access a global one at load_ssbo_address(index) + offset. */
struct mm_kernel_lower {
   int table;
   uint32_t buffers;
   bool dynamic_index;
};

static bool
lower_kernel_table(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   struct mm_kernel_lower *st = data;
   unsigned offset, comps, bits;
   switch (intr->intrinsic) {
   case nir_intrinsic_load_workgroup_size:
      offset = MM_KT_GROUP_SIZE, comps = 3, bits = 32;
      break;
   case nir_intrinsic_load_num_workgroups:
      offset = MM_KT_GROUPS, comps = 3, bits = 32;
      break;
   case nir_intrinsic_load_ssbo_address:
   case nir_intrinsic_get_ssbo_size: {
      if (!nir_src_is_const(intr->src[0])) {
         st->dynamic_index = true;
         return false;
      }
      const unsigned index = nir_src_as_uint(intr->src[0]);
      if (index >= MM_MAX_BUFFERS) {
         st->dynamic_index = true;
         return false;
      }
      st->buffers |= BITFIELD_BIT(index);
      const bool address = intr->intrinsic == nir_intrinsic_load_ssbo_address;
      offset = MM_KT_BUFFERS + 16 * index + (address ? 0 : 8), comps = 1, bits = address ? 64 : 32;
      if (address && !(nir_src_is_const(intr->src[1]) && nir_src_as_uint(intr->src[1]) == 0)) {
         st->dynamic_index = true; /* nir_lower_ssbo without native offsets gives 0 */
         return false;
      }
      break;
   }
   default:
      return false;
   }
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *v = nir_load_ubo(b, comps, bits, nir_imm_int(b, st->table), nir_imm_int(b, offset), .align_mul = 16,
                             .align_offset = offset % 16, .range_base = 0, .range = MM_KT_BYTES);
   if (intr->def.num_components != comps || intr->def.bit_size != bits) {
      if (intr->def.bit_size != bits)
         v = nir_u2uN(b, v, intr->def.bit_size);
      v = nir_trim_vector(b, v, intr->def.num_components);
   }
   nir_def_replace(&intr->def, v);
   return true;
}

/* A kernel's write into an sRGB texture: the attribute unit that stores it has no sRGB encoding (Vulkan and Gallium
 * offer none either), Metal encodes. The texture is bound as its linear twin and the colour encoded here where the
 * table says the bound one is sRGB (AegirPoster's compute_convert_xrsrgb_to_p3 writes an RGBA8Unorm_sRGB one). */
static bool
lower_srgb_write(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   if (intr->intrinsic != nir_intrinsic_image_store ||
       nir_alu_type_get_base_type(nir_intrinsic_src_type(intr)) != nir_type_float || intr->src[3].ssa->num_components < 3)
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *mask = nir_load_ubo(b, 1, 32, nir_imm_int(b, *(const int *)data), nir_imm_int(b, MM_KT_SRGB_WRITES),
                                .align_mul = 16, .align_offset = MM_KT_SRGB_WRITES % 16, .range_base = 0,
                                .range = MM_KT_BYTES);
   nir_def *srgb = nir_ine_imm(b, nir_iand_imm(b, nir_ushr(b, mask, nir_u2u32(b, intr->src[0].ssa)), 1), 0);
   nir_def *v = intr->src[3].ssa, *c[4];
   nir_def *e = nir_f2fN(b, nir_format_linear_to_srgb(b, nir_f2f32(b, nir_trim_vector(b, v, 3))), v->bit_size);
   for (unsigned i = 0; i < v->num_components; i++)
      c[i] = i < 3 ? nir_bcsel(b, srgb, nir_channel(b, e, i), nir_channel(b, v, i)) : nir_channel(b, v, i);
   nir_src_rewrite(&intr->src[3], nir_vec(b, c, v->num_components));
   return true;
}

/* A write to a level the kernel computes (MercuryPoster's blur makes its own mipmaps). An image record is one level, so
 * such a texture has a record a level past the textures' own: MM_MAX_TEXTURES + 16 x its place + the level
 * (mm_emit_images). `levels`: the texture + 1 at each place, 8 bits each. */
static bool
lower_level_write(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   uint32_t *levels = data;
   if (intr->intrinsic != nir_intrinsic_image_store || (nir_src_is_const(intr->src[4]) && !nir_src_as_uint(intr->src[4])))
      return false;
   const uint32_t texture = nir_src_as_uint(intr->src[0]) + 1;
   unsigned at = 0;
   while (at < 3 && (*levels >> 8 * at & 0xff) && (*levels >> 8 * at & 0xff) != texture)
      at++;
   if (at == 3) {
      *levels = ~0u;
      return false;
   }
   *levels |= texture << 8 * at;
   b->cursor = nir_before_instr(&intr->instr);
   nir_src_rewrite(&intr->src[0], nir_iadd_imm(b, nir_umin_imm(b, intr->src[4].ssa, 15), MM_MAX_TEXTURES + 16 * at));
   nir_src_rewrite(&intr->src[4], nir_imm_int(b, 0));
   return true;
}

/* MTLPipelineOptionFailOnBinaryArchiveMiss with archives listed (objects.c): this thread's creation may use what the
 * shader cache holds and nothing else; a function it would have to compile is a miss (a failure, not a refusal),
 * which the caller answers as Metal does: nil and an error, after which CoreAnimation makes the pipeline again
 * without the option (N7.1's journal: each miss followed by the plain creation). */
static _Thread_local bool mm_cache_only, mm_cache_missed;

void
mm_set_cache_only(bool on)
{
   mm_cache_only = on;
   mm_cache_missed = false;
}

bool
mm_cache_only_missed(void)
{
   return mm_cache_missed;
}

static bool
mm_cache_only_miss(const struct mm_air_function *fn)
{
   if (!mm_cache_only)
      return false;
   mm_cache_missed = true;
   mm_set_error("mali-metal: a binary archive miss: function %s is not in the shader cache", fn->entry);
   return true;
}

/* Texture size queries (Metal's get_width/get_height/get_depth/get_array_size/get_num_mip_levels/get_num_samples:
 * NIR's txs, query_levels, texture_samples). Bifrost v6 has no instruction for them: PanVK's v6 path reads the
 * fields out of the TEXTURE descriptor in memory (panvk_vX_nir_lower_descriptors.c, load_tex_size/load_tex_levels),
 * Gallium's pushes them as PAN_SYSVAL_TEXTURE_SIZE. Here they are words of the driver's table (MM_KT_TEXTURES), which
 * the encoder fills for the textures it binds: width, height, depth or layer count, level count. A query at a level
 * shifts the size as the hardware's would (at least 1). The sample count is 1 (MSAA targets refuse). */
struct mm_tex_query_lower {
   int table;          /* the table's uniform buffer, assigned on the first query */
   uint32_t textures;  /* bit n: texture n queried */
   bool dynamic_index; /* a texture chosen at run time */
};

/* texture `index`'s words of the table */
static nir_def *
tex_query_entry(nir_builder *b, struct mm_tex_query_lower *st, unsigned index)
{
   st->textures |= BITFIELD_BIT(index);
   return nir_load_ubo(b, 4, 32, nir_imm_int(b, st->table), nir_imm_int(b, MM_KT_TEXTURES + 16 * index),
                       .align_mul = 16, .align_offset = 0, .range_base = 0, .range = MM_KT_BYTES);
}

static nir_def *
tex_query_size(nir_builder *b, nir_def *e, enum glsl_sampler_dim dim, bool is_array, nir_def *lod, unsigned comps)
{
   const unsigned dims = glsl_get_sampler_dim_coordinate_components(dim);
   nir_def *c[4];
   unsigned n = 0;
   for (unsigned i = 0; i < dims && i < 3; i++) {
      nir_def *v = nir_channel(b, e, i);
      if (lod)
         v = nir_umax(b, nir_ushr(b, v, nir_u2u32(b, lod)), nir_imm_int(b, 1));
      c[n++] = v;
   }
   if (is_array)
      c[n++] = nir_channel(b, e, 2); /* the layer count: not shifted by the level */
   nir_def *res = nir_vec(b, c, MIN2(n, comps));
   return res->num_components < comps ? nir_pad_vector_imm_int(b, res, 0, comps) : res;
}

/* the same questions about a texture the kernel writes (NIR's image_size, image_levels, image_samples) */
static bool
lower_image_query(nir_builder *b, nir_intrinsic_instr *intr, struct mm_tex_query_lower *st)
{
   if (intr->intrinsic != nir_intrinsic_image_size && intr->intrinsic != nir_intrinsic_image_levels &&
       intr->intrinsic != nir_intrinsic_image_samples)
      return false;
   if (!nir_src_is_const(intr->src[0]) || nir_src_as_uint(intr->src[0]) >= MM_MAX_TEXTURES) {
      st->dynamic_index = true;
      return false;
   }
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *res;
   if (intr->intrinsic == nir_intrinsic_image_samples) {
      res = nir_imm_int(b, 1);
   } else {
      nir_def *e = tex_query_entry(b, st, nir_src_as_uint(intr->src[0]));
      res = intr->intrinsic == nir_intrinsic_image_levels
               ? nir_channel(b, e, 3)
               : tex_query_size(b, e, nir_intrinsic_image_dim(intr), nir_intrinsic_image_array(intr),
                                intr->src[1].ssa, intr->def.num_components);
   }
   nir_def_replace(&intr->def, nir_u2uN(b, res, intr->def.bit_size));
   return true;
}

static bool
lower_tex_query(nir_builder *b, nir_instr *instr, void *data)
{
   struct mm_tex_query_lower *st = data;
   if (instr->type == nir_instr_type_intrinsic)
      return lower_image_query(b, nir_instr_as_intrinsic(instr), st);
   if (instr->type != nir_instr_type_tex)
      return false;
   nir_tex_instr *tex = nir_instr_as_tex(instr);
   if (tex->op != nir_texop_txs && tex->op != nir_texop_query_levels && tex->op != nir_texop_texture_samples)
      return false;
   b->cursor = nir_before_instr(&tex->instr);
   if (tex->op == nir_texop_texture_samples) {
      nir_def_replace(&tex->def, nir_imm_intN_t(b, 1, tex->def.bit_size));
      return true;
   }
   if (nir_tex_instr_src_index(tex, nir_tex_src_texture_offset) >= 0 ||
       nir_tex_instr_src_index(tex, nir_tex_src_texture_deref) >= 0 ||
       nir_tex_instr_src_index(tex, nir_tex_src_texture_handle) >= 0 || tex->texture_index >= MM_MAX_TEXTURES) {
      st->dynamic_index = true;
      return false;
   }
   nir_def *e = tex_query_entry(b, st, tex->texture_index);
   nir_def *res = tex->op == nir_texop_query_levels
                     ? nir_channel(b, e, 3)
                     : tex_query_size(b, e, tex->sampler_dim, tex->is_array, nir_steal_tex_src(tex, nir_tex_src_lod),
                                      tex->def.num_components);
   if (res->bit_size != tex->def.bit_size)
      res = nir_u2uN(b, res, tex->def.bit_size);
   nir_def_replace(&tex->def, res);
   return true;
}

/* Runs the lowering above with `*table` the driver table's uniform buffer, or, when there is none yet (-1), the next
 * one past the shader's; false and the reason in mm_set_error when a query cannot be lowered. */
static bool
mm_lower_tex_queries(nir_shader *nir, const char *entry, int *table, uint32_t *textures)
{
   struct mm_tex_query_lower q = {.table = *table >= 0 ? *table : (int)nir->info.num_ubos};
   bool progress = false;
   NIR_PASS(progress, nir, nir_shader_instructions_pass, lower_tex_query, nir_metadata_control_flow, &q);
   if (q.dynamic_index) {
      mm_set_error("mali-metal: not supported: function %s: a texture size query of a texture chosen at run time",
                   entry);
      return false;
   }
   *textures = q.textures;
   if (q.textures && *table < 0) {
      *table = q.table;
      nir->info.num_ubos = q.table + 1;
   }
   (void)progress;
   return true;
}


/* The shader cache's key of a render function (mm_compile_air's, and mm-cachekeys' on the host): everything the
 * binary depends on. `linked` is the other function of the pipeline (a vertex function's fragment function, for its
 * noperspective inputs; a fragment function's vertex function), vs_layout the vertex function's varying layout (a
 * fragment function's), rt_formats the targets' formats (a fragment function's, or NULL). */
void
mm_air_cache_key(uint64_t gpu_id, const struct mm_air_function *fn, const struct mm_air_function *linked,
                 const struct pan_varying_layout *vs_layout, const enum pipe_format *rt_formats, unsigned samples,
                 uint8_t out[32])
{
   const mesa_shader_stage stage = fn->stage;
   const struct mm_air_function *vs_fn = linked;
   const uint32_t noperspective = stage == MESA_SHADER_VERTEX ? mm_noperspective_mask(fn, vs_fn) : 0;
   struct mesa_blake3 b;
   const uint32_t sizes[3] = {MM_CACHE_VERSION, sizeof(struct pan_shader_info), sizeof(struct pan_varying_layout)};
   _mesa_blake3_init(&b);
   _mesa_blake3_update(&b, "mali-metal air", 14);
   _mesa_blake3_update(&b, sizes, sizeof(sizes));
   _mesa_blake3_update(&b, &gpu_id, sizeof(gpu_id));
   _mesa_blake3_update(&b, &stage, sizeof(stage));
   _mesa_blake3_update(&b, fn->entry, strlen(fn->entry) + 1);
   _mesa_blake3_update(&b, fn->bitcode, fn->size);
   if (fn->info.computed_indices) /* entries from before the indices were computed read every one as 0 */
      _mesa_blake3_update(&b, "indices", 7);
   if (fn->num_linked)
      _mesa_blake3_update(&b, fn->link_hash, sizeof(fn->link_hash));
   if (fn->specialized) {
      _mesa_blake3_update(&b, "specialized", 11);
      _mesa_blake3_update(&b, fn->fc_hash, sizeof(fn->fc_hash));
   } else {
      for (unsigned i = 0; i < fn->num_constants; i++) {
         _mesa_blake3_update(&b, &fn->constants[i].index, sizeof(fn->constants[i].index));
         _mesa_blake3_update(&b, &fn->constants[i].bits, sizeof(fn->constants[i].bits));
      }
   }
   if (stage == MESA_SHADER_VERTEX)
      _mesa_blake3_update(&b, &noperspective, sizeof(noperspective));
   if (stage == MESA_SHADER_FRAGMENT) {
      /* the targets' formats: a framebuffer fetch converts from them in the binary */
      enum pipe_format formats[MM_MAX_COLORS] = {0};
      static const enum pipe_format none[MM_MAX_COLORS - 4];
      if (rt_formats)
         memcpy(formats, rt_formats, sizeof(formats));
      _mesa_blake3_update(&b, formats, 4 * sizeof(formats[0]));
      if (memcmp(&formats[4], none, sizeof(none))) /* the entries of at most four targets keep the key they had */
         _mesa_blake3_update(&b, formats, sizeof(formats));
      if (samples > 1)
         _mesa_blake3_update(&b, &samples, sizeof(samples));
      _mesa_blake3_update(&b, vs_layout, sizeof(*vs_layout));
      for (unsigned i = 0; i < vs_fn->info.num_varyings; i++) {
         const struct air_varying *v = &vs_fn->info.varyings[i];
         _mesa_blake3_update(&b, v->name ? v->name : "", v->name ? strlen(v->name) + 1 : 1);
         _mesa_blake3_update(&b, &v->slot, sizeof(v->slot));
      }
   }
   _mesa_blake3_final(&b, out);
}

/* The function's AIR (the host's cache tools). */
const void *
mm_air_function_bitcode(const struct mm_air_function *f, size_t *size)
{
   *size = f->size;
   return f->bitcode;
}

/* Mesa counts as many samplers as textures (pan_compiler.c), and a function's own (constexpr) samplers come after the
 * bound ones, past that count: RenderBox's resolve_sample_fragment reads one texture with sampler 1, its uber_fragment
 * four with sampler 6, and the GPU ended each such job with an address range fault. The last sampler named + 1; after
 * the cache, whose entries keep Mesa's count. */
static void
mm_count_samplers(const struct mm_air_function *fn, struct pan_shader_info *info)
{
   for (unsigned i = 0; i < fn->info.num_resources; i++) {
      const struct air_resource *r = &fn->info.resources[i];
      if (r->kind == AIR_RESOURCE_SAMPLER)
         info->sampler_count = MAX2(info->sampler_count, r->index + 1);
   }
}

#include <mach/mach.h>
/* B2L: this thread's user and kernel CPU time in ms (the kernel's share is the trapped instructions' cost) */
static void
b2l_thread_times(double *user, double *sys)
{
   thread_basic_info_data_t info;
   mach_msg_type_number_t n = THREAD_BASIC_INFO_COUNT;
   mach_port_t t = mach_thread_self();
   if (thread_info(t, THREAD_BASIC_INFO, (thread_info_t)&info, &n) == KERN_SUCCESS) {
      *user = info.user_time.seconds * 1e3 + info.user_time.microseconds / 1e3;
      *sys = info.system_time.seconds * 1e3 + info.system_time.microseconds / 1e3;
   }
   mach_port_deallocate(mach_task_self(), t);
}

/* A resource the function reads out of an argument buffer has a slot of its own (nir_air.h) that no encoder fills yet:
 * it would read a null texture, and draw black without a word. */
static bool
mm_argument_buffer_ok(const struct mm_air_function *fn)
{
   for (unsigned i = 0; i < fn->info.num_resources; i++) {
      const struct air_resource *r = &fn->info.resources[i];
      if (r->argbuf_set != ~0u && !r->absent) {
         mm_set_error("mali-metal: not supported: %s reads %s out of the argument buffer at index %u", fn->entry,
                      r->name ? r->name : "a resource", r->argbuf_set);
         return false;
      }
   }
   return true;
}

/* The back end's part of a render function's compile */
struct mm_back_end {
   struct pan_compile_inputs *inputs;
   uint32_t noperspective;
   const enum pipe_format *rt_formats;
   unsigned samples;
   int missing;            /* out: a colour attachment it reads and the pipeline does not have (then no code), or -1 */
   struct mm_ubo_ext *ext; /* out, unless NULL */
};

static void
mm_compile_nir_as_is(nir_shader *nir, struct mm_back_end *be, struct util_dynarray *binary, struct pan_shader_info *info)
{
   pan_postprocess_nir(nir, be->inputs, info);
   if (nir->info.stage == MESA_SHADER_VERTEX) {
      /* Bifrost asks every vertex shader that writes position.w which outputs are noperspective (it has no such
       * interpolation: it multiplies them by w here and divides in the fragment shader); a sysval left in the
       * shader is an intrinsic the back end cannot emit (N5's replay: "Unhandled intrinsic
       * load_noperspective_varyings_pan"). The pipeline knows: inline it, as PanVK does. */
      NIR_PASS(_, nir, nir_inline_sysval, nir_intrinsic_load_noperspective_varyings_pan, be->noperspective);
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_viewport, nir_metadata_control_flow, NULL);
   } else {
      struct mm_rt_conv conv = {.rt_formats = be->rt_formats, .samples = be->samples, .missing = -1};
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_rt_conversion, nir_metadata_control_flow, &conv);
      be->missing = conv.missing;
      if (conv.missing >= 0)
         return;
   }
   if (be->ext)
      mm_nir_ubo_extents(nir, be->ext);
   pan_shader_compile(nir, be->inputs, binary, info);
}

/* With its constant loads joined, unless the values it then holds cost more: spills, or half the threads (more than 32
 * registers) for less than a quarter of the cycles. */
static void
mm_compile_nir(nir_shader *nir, struct mm_back_end *be, struct util_dynarray *binary, struct pan_shader_info *info)
{
   nir_shader *plain = nir_shader_clone(ralloc_parent(nir), nir);
   if (!mm_nir_join_ubo_loads(nir)) {
      mm_compile_nir_as_is(nir, be, binary, info);
      return;
   }
   const struct pan_shader_info before = *info;
   mm_compile_nir_as_is(nir, be, binary, info);
   if (be->missing >= 0 || (info->work_reg_count <= 32 && !info->tls_size))
      return;
   struct mm_ubo_ext ext;
   struct mm_back_end other = *be;
   other.ext = be->ext ? &ext : NULL;
   struct pan_shader_info other_info = before;
   struct util_dynarray code;
   util_dynarray_init(&code, NULL);
   mm_compile_nir_as_is(plain, &other, &code, &other_info);
   const struct bifrost_stats *a = &info->stats.bifrost, *b = &other_info.stats.bifrost;
   if (a->spills + a->fills > b->spills + b->fills || (a->threads < b->threads && a->cycles > b->cycles * 0.75f)) {
      util_dynarray_clear(binary);
      util_dynarray_append_dynarray(binary, &code);
      *info = other_info;
      if (be->ext)
         *be->ext = ext;
   }
   util_dynarray_fini(&code);
}

bool
mm_compile_air(struct mm_device *dev, const struct mm_air_function *fn, const struct mm_air_function *vs_fn,
               const struct pan_varying_layout *vs_layout, struct pan_varying_layout *vs_layout_out,
               const enum pipe_format *rt_formats, struct mm_shader *out)
{
   return mm_compile_air_ms(dev, fn, vs_fn, vs_layout, vs_layout_out, rt_formats, 1, out);
}

bool
mm_compile_air_ms(struct mm_device *dev, const struct mm_air_function *fn, const struct mm_air_function *vs_fn,
                  const struct pan_varying_layout *vs_layout, struct pan_varying_layout *vs_layout_out,
                  const enum pipe_format *rt_formats, unsigned samples, struct mm_shader *out)
{
   const uint64_t gpu_id = dev->gpu->gpu_id;
   const mesa_shader_stage stage = fn->stage;
   /* a vertex function's linked function is its fragment function (or none): its no_perspective inputs */
   const uint32_t noperspective = stage == MESA_SHADER_VERTEX ? mm_noperspective_mask(fn, vs_fn) : 0;
   if (stage != MESA_SHADER_VERTEX && stage != MESA_SHADER_FRAGMENT) {
      mm_set_error("mali-metal: not supported: %s functions in a render pipeline (%s)",
                   stage == MESA_SHADER_COMPUTE ? "kernel" : "library", fn->entry);
      return false;
   }
   if (stage == MESA_SHADER_FRAGMENT && (!vs_fn || !vs_layout)) {
      mm_set_error("mali-metal: a fragment function is compiled against its vertex function");
      return false;
   }

   if (!mm_argument_buffer_ok(fn))
      return false;

   /* The key: everything the binary depends on. */
   blake3_hash key;
   mm_air_cache_key(gpu_id, fn, vs_fn, vs_layout, rt_formats, samples, key);

   struct util_dynarray binary;
   util_dynarray_init(&binary, NULL);
   struct pan_varying_layout layout;
   memset(out, 0, sizeof(*out));
   memset(&layout, 0, sizeof(layout));

   const uint64_t b2l_t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);   /* B2L: where a pipeline's time goes */
   double b2l_user0 = 0, b2l_sys0 = 0;
   b2l_thread_times(&b2l_user0, &b2l_sys0);
   bool hit = mm_cache_load(dev, key, &out->info, &layout, &binary);
   if (hit && !mm_cache_only) {
      /* P7: an entry from before the extents (P6 and earlier) of a function that reads a constant buffer through a
       * pointer: compiled again, once, and stored with them, or every draw of it copies 64 KiB a buffer. P8: the same
       * for a vertex function's device buffers (from before P8), or every draw of it syncs the rest of the buffer. */
      struct mm_ubo_ext uext;
      struct mm_dev_ext dext;
      bool has_ubo, has_dev;
      const uint32_t code = mm_entry_code(&binary, &uext, &has_ubo, &dext, &has_dev);
      uint32_t buffers = 0;
      if (binary.size >= 20)
         memcpy(&buffers, (const uint8_t *)binary.data + binary.size - 16, 4);
      const bool want_ubo = mm_ubo_mutation != 2 && mm_ubo_ext_wanted(fn, out->info.ubo_mask);
      const bool want_dev = mm_dev_mutation != 2 && stage == MESA_SHADER_VERTEX && buffers;
      if (!code || (want_ubo && !has_ubo) || (want_dev && !has_dev)) {
         util_dynarray_clear(&binary);
         memset(&out->info, 0, sizeof(out->info));
         memset(&layout, 0, sizeof(layout));
         dev->cache_hits--;
         dev->cache_upgrades++;
         hit = false;
      }
   }
   if (!hit) {
      if (mm_cache_only_miss(fn))
         goto fail;
      void *ctx = ralloc_context(NULL);
      const char *err = NULL;
      /* fold_through_scratch: Bifrost's postprocess turns scratch back into values anyway; doing it inside the
       * function-constant folding lets a flag that went through a stack struct fold its branches before panfrost
       * optimises the dead ones (QuartzCore's fixed_frag: about 1.9 s a pipeline to about 1.1 s on an x86 host) */
      struct air_to_nir_options opts = {.fold_through_scratch = true, .linked = fn->linked, .num_linked = fn->num_linked};
      struct air_shader_info info;
      nir_shader *nir;
      if (fn->specialized) {
         nir = air_to_nir_specialized(ctx, fn->bitcode, fn->size, fn->entry, &opts, mm_air_nir_options(stage), &info,
                                      fn->fc_values, fn->num_fc_values, &err);
      } else {
         opts.constants = fn->constants;
         opts.num_constants = fn->num_constants;
         nir = air_to_nir(ctx, fn->bitcode, fn->size, fn->entry, &opts, mm_air_nir_options(stage), &info, &err);
      }
      if (!nir) {
         mm_set_error("mali-metal: not supported: function %s: %s", fn->entry, err ? err : "untranslatable");
         goto fail_ctx;
      }

      if (stage == MESA_SHADER_VERTEX) {
         /* NIR base = Metal attribute index: the encoder's ATTRIBUTE record n is the vertex descriptor's n. */
         nir_foreach_shader_in_variable(var, nir)
            var->data.driver_location = var->data.location - VERT_ATTRIB_GENERIC0;
         nir_foreach_shader_out_variable(var, nir) {
            for (unsigned i = 0; i < info.num_varyings; i++) {
               unsigned slot, component;
               if (var->data.location != (int)info.varyings[i].slot)
                  continue;
               if (!mm_varying_place(&info, i, &slot, &component)) {
                  mm_set_error("mali-metal: not supported: function %s: its %u outputs do not fit 32 slots of 4 components",
                               fn->entry, info.num_varyings);
                  goto fail_ctx;
               }
               var->data.location = slot;
               var->data.location_frac = component;
               break;
            }
         }
      } else {
         /* Fragment inputs take the slots of the vertex outputs of the same name. */
         unsigned from[128], to[128], frac[128], n = 0;
         uint32_t perspective = 0;
         for (unsigned i = 0; i < info.num_varyings && n < 128; i++) {
            const struct air_varying *v = &info.varyings[i];
            unsigned j = 0;
            while (j < vs_fn->info.num_varyings &&
                   (!v->name || !vs_fn->info.varyings[j].name || strcmp(v->name, vs_fn->info.varyings[j].name)))
               j++;
            if (j == vs_fn->info.num_varyings) {
               mm_set_error("mali-metal: the fragment function %s reads %s, which the vertex function %s does not "
                            "write",
                            fn->entry, v->name ? v->name : "(unnamed)", vs_fn->entry);
               goto fail_ctx;
            }
            from[n] = v->slot;
            if (!mm_varying_place(&vs_fn->info, j, &to[n], &frac[n]))
               goto fail_ctx; /* the vertex function was refused for it */
            if (!v->no_perspective || v->flat)
               perspective |= BITFIELD_BIT(to[n] - VARYING_SLOT_VAR0);
            n++;
         }
         if (perspective & mm_noperspective_mask(vs_fn, fn)) { /* the vertex side multiplies by w slot by slot */
            mm_set_error("mali-metal: not supported: function %s: inputs with and without perspective packed in one slot",
                         fn->entry);
            goto fail_ctx;
         }
         nir_foreach_shader_in_variable(var, nir) {
            for (unsigned i = 0; i < n; i++) {
               if (var->data.location == (int)from[i]) {
                  var->data.location = to[i];
                  var->data.location_frac = frac[i];
                  break;
               }
            }
         }
      }

      air_lower_panfrost_nir(nir);
      /* Constant data (a module's constant arrays): one more uniform buffer, past the function's own, which the
       * encoder binds to the blob kept with the binary. */
      const int const_ubo = air_lower_constant_data_to_ubo(nir, &info);
      /* `device` buffers (N5's fixed_vert_lph_spc reads one per vertex): global memory at an address the driver's
       * table gives, one more uniform buffer past the constant data's, as a kernel's (lower_kernel_table). */
      struct mm_kernel_lower kl = {.table = -1};
      struct mm_dev_ext dext;
      if (stage == MESA_SHADER_VERTEX) {
         uint32_t sizes[MM_MAX_BUFFERS], unsized;
         mm_air_constant_sizes_raw(fn, sizes, &unsized);
         uint32_t by_vertex = mm_nir_vertex_constants(nir, unsized, false);
         if (by_vertex)
            NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_vertex_constants, nir_metadata_control_flow, &by_vertex);
      }
      const bool with_dev = mm_dev_mutation != 2 && stage == MESA_SHADER_VERTEX && nir->info.num_ssbos;
      if (with_dev)
         mm_nir_dev_extents(nir, &dext); /* P8: out of the accesses as the translator made them */
      if (nir->info.num_ssbos) {
         kl.table = (int)nir->info.num_ubos;
         NIR_PASS(_, nir, nir_lower_ssbo, NULL);
         NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_kernel_table, nir_metadata_control_flow, &kl);
         if (kl.dynamic_index) {
            mm_set_error("mali-metal: not supported: function %s: a device buffer chosen at run time", fn->entry);
            goto fail_ctx;
         }
         if (kl.buffers)
            nir->info.num_ubos = kl.table + 1;
         else
            kl.table = -1; /* declared, never read (QuartzCore's fixed_frag_lph_cph): no table */
         nir->info.num_ssbos = 0;
      }
      uint32_t tex_sizes = 0;
      if (!mm_lower_tex_queries(nir, fn->entry, &kl.table, &tex_sizes))
         goto fail_ctx;
      uint32_t ubo_mask;
      const char *unsupported = mm_air_unsupported(nir, &ubo_mask);
      if (unsupported) {
         mm_set_error("mali-metal: not supported: function %s: %s", fn->entry, unsupported);
         goto fail_ctx;
      }

      struct pan_compile_inputs inputs = {
         .gpu_id = gpu_id,
         .no_idvs = true, /* as the built-in shaders: a VERTEX job and a TILER job */
      };
      if (stage == MESA_SHADER_FRAGMENT)
         mm_clip_fragment(nir, vs_layout);
      pan_preprocess_nir(nir, gpu_id);
      if (stage == MESA_SHADER_VERTEX) {
         pan_varying_collect_formats(&layout, nir, gpu_id, false, false);
         pan_build_varying_layout_compact(&layout, nir, gpu_id);
         inputs.varying_layout = &layout;
         inputs.fau.reserved = MM_VS_FAU_WORDS;
      } else {
         inputs.varying_layout = vs_layout;
         inputs.fau.reserved = MM_FS_FAU_WORDS;
      }
      /* P7: the constant buffers' extents, from the NIR as the compiler takes it (offsets folded) */
      struct mm_ubo_ext ext;
      const bool with_ext = mm_ubo_mutation != 2 && mm_ubo_ext_wanted(fn, ubo_mask);
      struct mm_back_end be = {.inputs = &inputs, .noperspective = noperspective, .rt_formats = rt_formats,
                               .samples = samples, .missing = -1, .ext = with_ext ? &ext : NULL};
      mm_compile_nir(nir, &be, &binary, &out->info);
      if (be.missing >= 0) {
         mm_set_error("mali-metal: not supported: function %s reads colour attachment %d ([[color(%d)]]), which "
                      "the pipeline does not have", fn->entry, be.missing, be.missing);
         goto fail_ctx;
      }
      out->info.ubo_mask = ubo_mask; /* the compiler's is every UBO when it pushes none: the encoder binds these */
      if (binary.size == 0) {
         mm_set_error("mali-metal: the Bifrost compiler gave no code for %s", fn->entry);
         goto fail_ctx;
      }
      /* The binary's trailer, cached with it: the constant data, its size and its uniform buffer (-1: none). */
      const uint32_t csize = const_ubo >= 0 ? info.constant_data_size : 0;
      const int32_t cubo = csize ? const_ubo : -1;
      /* P8: the device extents, past the code, before the UBO extents (where P7's build looks for those) */
      if (with_dev && kl.buffers)
         util_dynarray_append_array(&binary, uint8_t, &dext, sizeof(dext));
      /* P7: the extents, past the code (a build before them uploads them as code it never reaches) */
      if (with_ext)
         util_dynarray_append_array(&binary, uint8_t, &ext, sizeof(ext));
      if (csize)
         util_dynarray_append_array(&binary, uint8_t, info.constant_data, csize);
      util_dynarray_append(&binary, kl.table);
      util_dynarray_append(&binary, kl.buffers);
      util_dynarray_append(&binary, tex_sizes);
      util_dynarray_append(&binary, csize);
      util_dynarray_append(&binary, cubo);
      ralloc_free(ctx);
      mm_cache_store(dev, key, &out->info, &layout, &binary);
      dev->air_compiles++;
      {
         /* B2L: each real compile (a cache miss), its time and size, to find the 1-3 s frames */
         static unsigned b2l_said;
         const double ms = (double)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - b2l_t0) / 1e6;
         double user = 0, sys = 0;
         b2l_thread_times(&user, &sys);
         if (b2l_said++ < 200)
            mm_log("mali-metal: B2L compiled %s %s in %.0f ms (this thread: %.0f ms user, %.0f ms in the kernel; "
                   "bitcode %zu B, code %u B; %u compiles, %u cache hits, %u of them from %s)",
                   stage == MESA_SHADER_VERTEX ? "vertex" : "fragment", fn->entry, ms, user - b2l_user0, sys - b2l_sys0,
                   (size_t)fn->size, (unsigned)binary.size, dev->air_compiles, dev->cache_hits, dev->ro_hits,
                   mm_cache_ro_dir() ? mm_cache_ro_dir() : "no image directory");
      }
      goto compiled;
   fail_ctx:
      ralloc_free(ctx);
      goto fail;
   }
compiled:
   if (stage == MESA_SHADER_VERTEX && vs_layout_out)
      *vs_layout_out = layout;
   /* The trailer: the driver's table's uniform buffer (-1: none), the device buffers, the textures whose sizes are
    * queried, the constant data's size and its uniform buffer (-1: none). */
   uint32_t csize, buffers, tex_sizes;
   int32_t cubo, table;
   if (binary.size < 20)
      goto fail;
   memcpy(&table, (const uint8_t *)binary.data + binary.size - 20, 4);
   memcpy(&buffers, (const uint8_t *)binary.data + binary.size - 16, 4);
   memcpy(&tex_sizes, (const uint8_t *)binary.data + binary.size - 12, 4);
   memcpy(&csize, (const uint8_t *)binary.data + binary.size - 8, 4);
   memcpy(&cubo, (const uint8_t *)binary.data + binary.size - 4, 4);
   if (csize > binary.size - 20 || (csize && (cubo < 0 || cubo >= (int32_t)out->info.ubo_count)) ||
       table < -1 || table >= (int32_t)out->info.ubo_count || (table < 0) != !(buffers | tex_sizes) ||
       (tex_sizes >> MM_MAX_TEXTURES)) {
      mm_set_error("mali-metal: the binary of %s has a broken trailer", fn->entry);
      goto fail;
   }
   out->table_ubo = table;
   out->device_buffers = buffers;
   out->texture_sizes = tex_sizes;
   mm_air_constant_sizes(fn, out->ubo_read);
   struct mm_ubo_ext ext;
   struct mm_dev_ext dext;
   bool has_ubo, has_dev;
   uint32_t code_size = mm_entry_code(&binary, &ext, &has_ubo, &dext, &has_dev);
   if (has_ubo) {
      /* P7: a constant buffer with no air.buffer_size is cut to what the loads reach (16 bytes at least) */
      if (mm_ubo_mutation != 2) {
         u_foreach_bit(i, mm_ubo_ext_wanted(fn, out->info.ubo_mask) & ext.known)
            out->ubo_read[i] = MAX2(ext.read[i], 16u);
      }
   }
   if (has_dev && stage == MESA_SHADER_VERTEX && mm_dev_mutation != 2) {
      /* P8: a vertex function's device buffers, bounded by the vertices a draw shades (mm_pass_draw) */
      out->dev_known = dext.known & buffers;
      memcpy(out->dev_kmin, dext.kmin, sizeof(dext.kmin));
      memcpy(out->dev_kmax, dext.kmax, sizeof(dext.kmax));
      memcpy(out->dev_cmin, dext.cmin, sizeof(dext.cmin));
      memcpy(out->dev_end, dext.end, sizeof(dext.end));
   }
   out->const_ubo = csize ? cubo : -1;
   out->const_size = csize;
   if (csize) {
      struct pan_ptr cd = pan_pool_alloc_aligned(&dev->state.base, ALIGN_POT(csize, 16), 16);
      if (!cd.cpu)
         goto fail;
      memset(cd.cpu, 0, ALIGN_POT(csize, 16));
      memcpy(cd.cpu, (const uint8_t *)binary.data + code_size, csize);
      out->const_data = cd.gpu;
   }
   if (!(out->code = mm_code_upload(dev, binary.data, code_size)))
      goto fail;
   out->code_size = code_size;
   util_dynarray_fini(&binary);
   if (stage == MESA_SHADER_VERTEX) {
      /* The renderer state's attribute count bounds the index an LD_ATTR may use. The records keep Metal's holes (NIR
       * base = attribute index, above), but pan_shader_update_info counts the attributes read: QuartzCore's
       * fixed_vert_lph_spc reads 0, 1 and 3, so the count said 3 and the load of attribute 3 was past it -- N10's
       * hung vertex job (job 4 of every frame, never completed). The last index read + 1, PanVK's patch of the
       * same count (panvk_vX_shader.c: "We leave holes in the attribute locations"). After the cache, as the
       * count is not part of the binary. */
      out->info.attribute_count =
         util_last_bit64((out->info.attributes_read & VERT_BIT_GENERIC_ALL) >> VERT_ATTRIB_GENERIC0);
   }
   mm_count_samplers(fn, &out->info);
   pan_pack(&out->rsd, RENDERER_STATE, cfg) {
      pan_shader_prepare_rsd(&out->info, out->code, &cfg);
   }
   return true;
fail:
   util_dynarray_fini(&binary);
   return false;
}

/* ---- kernels (M3) ------------------------------------------------------------------------------------------ */

#define MM_KERNEL_TRAILER 7 /* words: table ubo, device buffers, static bytes, threadgroup argument (0/1), its base,
                             * the textures whose sizes are queried, those written at a level it computes */

bool
mm_compile_air_kernel(struct mm_device *dev, const struct mm_air_function *fn, struct mm_kernel *out)
{
   const uint64_t gpu_id = dev->gpu->gpu_id;
   memset(out, 0, sizeof(*out));
   out->dev = dev;
   if (fn->stage != MESA_SHADER_COMPUTE) {
      mm_set_error("mali-metal: %s is not a kernel function", fn->entry);
      return false;
   }
   if (!mm_argument_buffer_ok(fn))
      return false;

   blake3_hash key;
   struct mesa_blake3 b;
   const uint32_t sizes[4] = {MM_CACHE_VERSION, sizeof(struct pan_shader_info), MM_KT_BYTES, MM_KERNEL_TRAILER};
   const mesa_shader_stage stage = MESA_SHADER_COMPUTE;
   _mesa_blake3_init(&b);
   _mesa_blake3_update(&b, "mali-metal air kernel", 21);
   for (unsigned i = 0; i < fn->info.num_resources; i++) {
      if (fn->info.resources[i].kind == AIR_RESOURCE_IMAGE) { /* entries from before lower_srgb_write do not encode */
         _mesa_blake3_update(&b, "srgb writes", 11);
         break;
      }
   }
   _mesa_blake3_update(&b, sizes, sizeof(sizes));
   _mesa_blake3_update(&b, &gpu_id, sizeof(gpu_id));
   _mesa_blake3_update(&b, &stage, sizeof(stage));
   _mesa_blake3_update(&b, fn->entry, strlen(fn->entry) + 1);
   _mesa_blake3_update(&b, fn->bitcode, fn->size);
   if (fn->info.computed_indices) /* entries from before the indices were computed read every one as 0 */
      _mesa_blake3_update(&b, "indices", 7);
   if (fn->specialized) {
      _mesa_blake3_update(&b, "specialized", 11);
      _mesa_blake3_update(&b, fn->fc_hash, sizeof(fn->fc_hash));
   } else {
      for (unsigned i = 0; i < fn->num_constants; i++) {
         _mesa_blake3_update(&b, &fn->constants[i].index, sizeof(fn->constants[i].index));
         _mesa_blake3_update(&b, &fn->constants[i].bits, sizeof(fn->constants[i].bits));
      }
   }
   _mesa_blake3_final(&b, key);

   struct util_dynarray binary;
   util_dynarray_init(&binary, NULL);
   struct pan_varying_layout layout;
   memset(&layout, 0, sizeof(layout));

   if (!mm_cache_load(dev, key, &out->cs.info, &layout, &binary)) {
      if (mm_cache_only_miss(fn))
         goto fail;
      void *ctx = ralloc_context(NULL);
      const char *err = NULL;
      /* fold_through_scratch: Bifrost's postprocess turns scratch back into values anyway; doing it inside the
       * function-constant folding lets a flag that went through a stack struct fold its branches before panfrost
       * optimises the dead ones (QuartzCore's fixed_frag: about 1.9 s a pipeline to about 1.1 s on an x86 host) */
      struct air_to_nir_options opts = {.fold_through_scratch = true, .image_store_lod = true,
                                         .linked = fn->linked, .num_linked = fn->num_linked};
      struct air_shader_info info;
      nir_shader *nir;
      if (fn->specialized) {
         nir = air_to_nir_specialized(ctx, fn->bitcode, fn->size, fn->entry, &opts, mm_air_nir_options(stage), &info,
                                      fn->fc_values, fn->num_fc_values, &err);
      } else {
         opts.constants = fn->constants;
         opts.num_constants = fn->num_constants;
         nir = air_to_nir(ctx, fn->bitcode, fn->size, fn->entry, &opts, mm_air_nir_options(stage), &info, &err);
      }
      if (!nir) {
         mm_set_error("mali-metal: not supported: function %s: %s", fn->entry, err ? err : "untranslatable");
         goto fail_ctx;
      }
      /* Metal sizes the threadgroup at dispatch: the binary reads the size from the table, not from the shader. */
      nir->info.workgroup_size_variable = true;
      nir->info.shared_size = info.threadgroup_bytes;
      air_lower_panfrost_nir(nir);
      uint32_t sizes[MM_MAX_BUFFERS], unsized;
      mm_air_constant_sizes_raw(fn, sizes, &unsized);
      uint32_t indexed = mm_nir_vertex_constants(nir, unsized, true);
      if (indexed)
         NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_vertex_constants, nir_metadata_control_flow, &indexed);
      const int const_ubo = air_lower_constant_data_to_ubo(nir, &info);
      struct mm_kernel_lower kl = {.table = (int)nir->info.num_ubos};
      NIR_PASS(_, nir, nir_lower_ssbo, NULL);
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_kernel_table, nir_metadata_control_flow, &kl);
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_srgb_write, nir_metadata_control_flow, &kl.table);
      if (kl.dynamic_index) {
         mm_set_error("mali-metal: not supported: function %s: a device buffer chosen at run time", fn->entry);
         goto fail_ctx;
      }
      nir->info.num_ubos = kl.table + 1;
      nir->info.num_ssbos = 0;
      uint32_t tex_sizes = 0;
      if (!mm_lower_tex_queries(nir, fn->entry, &kl.table, &tex_sizes))
         goto fail_ctx;
      uint32_t ubo_mask, levels = 0;
      const char *unsupported = mm_air_unsupported(nir, &ubo_mask);
      if (!unsupported) {
         NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_level_write, nir_metadata_control_flow, &levels);
         if (levels == ~0u)
            unsupported = "more than three textures written at a level it computes";
      }
      if (unsupported) {
         mm_set_error("mali-metal: not supported: function %s: %s", fn->entry, unsupported);
         goto fail_ctx;
      }
      struct pan_compile_inputs inputs = {.gpu_id = gpu_id};
      pan_preprocess_nir(nir, gpu_id);
      pan_postprocess_nir(nir, &inputs, &out->cs.info);
      pan_shader_compile(nir, &inputs, &binary, &out->cs.info);
      out->cs.info.ubo_mask = ubo_mask;
      if (binary.size == 0) {
         mm_set_error("mali-metal: the Bifrost compiler gave no code for %s", fn->entry);
         goto fail_ctx;
      }
      const uint32_t csize = const_ubo >= 0 ? info.constant_data_size : 0;
      const int32_t cubo = csize ? const_ubo : -1;
      if (csize)
         util_dynarray_append_array(&binary, uint8_t, info.constant_data, csize);
      const uint32_t trailer[MM_KERNEL_TRAILER] = {(uint32_t)kl.table, kl.buffers, info.threadgroup_bytes,
                                                   info.has_threadgroup_arg, info.threadgroup_arg_base,
                                                   tex_sizes, levels};
      util_dynarray_append_array(&binary, uint32_t, trailer, MM_KERNEL_TRAILER);
      util_dynarray_append(&binary, csize);
      util_dynarray_append(&binary, cubo);
      ralloc_free(ctx);
      mm_cache_store(dev, key, &out->cs.info, &layout, &binary);
      dev->air_compiles++;
      goto compiled;
   fail_ctx:
      ralloc_free(ctx);
      goto fail;
   }
compiled:;
   uint32_t csize;
   int32_t cubo;
   const uint32_t tail = 8 + 4 * MM_KERNEL_TRAILER;
   if (binary.size < tail)
      goto broken;
   memcpy(&csize, (const uint8_t *)binary.data + binary.size - 8, 4);
   memcpy(&cubo, (const uint8_t *)binary.data + binary.size - 4, 4);
   uint32_t trailer[MM_KERNEL_TRAILER];
   memcpy(trailer, (const uint8_t *)binary.data + binary.size - tail, sizeof(trailer));
   if (csize > binary.size - tail || (csize && (cubo < 0 || cubo >= (int32_t)out->cs.info.ubo_count)) ||
       trailer[0] >= out->cs.info.ubo_count || trailer[3] > 1 || (trailer[5] >> MM_MAX_TEXTURES) ||
       (trailer[6] >> 24))
      goto broken;
   out->table_ubo = (int)trailer[0];
   out->device_buffers = trailer[1];
   out->static_wls = trailer[2];
   out->tg_arg = trailer[3];
   out->tg_arg_base = trailer[4];
   out->texture_sizes = trailer[5];
   out->level_writes = trailer[6];
   if (out->level_writes)
      out->cs.info.attribute_count = MM_MAX_TEXTURES + 16 * DIV_ROUND_UP(util_last_bit(out->level_writes), 8);
   mm_air_constant_sizes(fn, out->cs.ubo_read);
   for (unsigned i = 0; i < MM_MAX_BUFFERS; i++) /* what could reach further is a `device` buffer by now */
      out->cs.ubo_read[i] = out->cs.ubo_read[i] ? out->cs.ubo_read[i] : 4096 * 16;
   const uint32_t code_size = binary.size - tail - csize;
   out->cs.const_ubo = csize ? cubo : -1;
   out->cs.table_ubo = -1; /* the kernel's own (out->table_ubo) is filled at dispatch */
   out->cs.const_size = csize;
   if (csize) {
      struct pan_ptr cd = pan_pool_alloc_aligned(&dev->state.base, ALIGN_POT(csize, 16), 16);
      if (!cd.cpu)
         goto fail;
      memset(cd.cpu, 0, ALIGN_POT(csize, 16));
      memcpy(cd.cpu, (const uint8_t *)binary.data + code_size, csize);
      out->cs.const_data = cd.gpu;
   }
   out->cs.code = mm_code_upload(dev, binary.data, code_size);
   struct pan_ptr rsd = pan_pool_alloc_desc(&dev->state.base, RENDERER_STATE);
   if (!out->cs.code || !rsd.cpu)
      goto fail;
   out->cs.code_size = code_size;
   util_dynarray_fini(&binary);
   mm_count_samplers(fn, &out->cs.info);
   /* panvk_shader_upload's RSD of a compute shader */
   pan_pack(&out->cs.rsd, RENDERER_STATE, cfg) {
      pan_shader_prepare_rsd(&out->cs.info, out->cs.code, &cfg);
   }
   memcpy(rsd.cpu, &out->cs.rsd, pan_size(RENDERER_STATE));
   out->rsd = rsd.gpu;
   return true;
broken:
   mm_set_error("mali-metal: the binary of %s has a broken trailer", fn->entry);
fail:
   util_dynarray_fini(&binary);
   return false;
}
