/*
 * Copyright © 2026 The Scion authors
 * SPDX-License-Identifier: MIT
 */

#include "nir_air.h"

#include "compiler/glsl_types.h"
#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"

static unsigned
air_glsl_type_size(const struct glsl_type *type, bool bindless)
{
   (void)bindless;
   return glsl_count_attribute_slots(type, false);
}

static bool
widen_half_image_store(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   (void)data;
   if (intr->intrinsic != nir_intrinsic_image_store)
      return false;

   /* Bifrost's pan_nir_lower_image() asserts 32-bit image store source data
    * and relies on conversion descriptors to narrow in ST_CVT hardware.
    */
   nir_alu_type orig = nir_intrinsic_src_type(intr);
   if (nir_alu_type_get_type_size(orig) == 32)
      return false;

   b->cursor = nir_before_instr(&intr->instr);
   nir_alu_type base = nir_alu_type_get_base_type(orig);
   nir_def *val = nir_convert_to_bit_size(b, intr->src[3].ssa, base, 32);
   nir_src_rewrite(&intr->src[3], val);
   nir_intrinsic_set_src_type(intr, (nir_alu_type)(base | 32));
   return true;
}

/* Metal's [[position]] is at the pixel's centre. Panfrost makes load_frag_coord from the integer pixel, and leaves the
 * half to its caller (nir_lower_frag_coord_to_pixel_coord). Not nir_lower_wpos_center: with sample shading that gives
 * the sample's place, where Metal still gives the centre ("air.center"). */
static bool
centre_position(nir_builder *b, nir_intrinsic_instr *intr, UNUSED void *data)
{
   if (intr->intrinsic != nir_intrinsic_load_frag_coord)
      return false;
   b->cursor = nir_after_instr(&intr->instr);
   nir_def *centre = nir_fadd(b, &intr->def, nir_imm_vec4(b, 0.5f, 0.5f, 0.0f, 0.0f));
   nir_def_rewrite_uses_after(&intr->def, centre);
   return true;
}

/* The Metal compiler turns `for (i = 0; i < 2; i++)` into a loop that leaves on a flag which is true the first time and
 * false from then on: `%first = phi [true, entry], [false, loop]`. nir_loop_analyze sees no counter in it, so the loop
 * is never unrolled, and an array it indexes keeps ALL of the stack in memory (nir_lower_scratch_to_var makes one
 * variable of it). VideoToolbox's VTMTSComputeFunction did 647 loads and stores of the stack a thread this way, and
 * nothing of them is left once the loop is unrolled. The flag becomes the comparison of a counter, and the loop, which
 * runs twice at most, is marked to be unrolled. */
static bool
breaks_on(nir_loop *loop, nir_def *flag)
{
   foreach_list_typed(nir_cf_node, node, node, &loop->body) {
      if (node->type != nir_cf_node_if)
         continue;
      nir_if *nif = nir_cf_node_as_if(node);
      nir_def *cond = nif->condition.ssa;
      nir_alu_instr *alu = nir_src_as_alu(nif->condition);
      if (cond != flag && !(alu && alu->op == nir_op_inot && alu->src[0].src.ssa == flag))
         continue;
      const nir_instr *then_last = nir_block_last_instr(nir_if_last_then_block(nif));
      const nir_instr *else_last = nir_block_last_instr(nir_if_last_else_block(nif));
      if ((then_last && then_last->type == nir_instr_type_jump) || (else_last && else_last->type == nir_instr_type_jump))
         return true;
   }
   return false;
}

static bool
count_first_iterations(nir_function_impl *impl)
{
   bool progress = false;
   nir_builder b = nir_builder_create(impl);
   nir_foreach_block(block, impl) {
      nir_loop *loop = block->cf_node.parent && block->cf_node.parent->type == nir_cf_node_loop
                          ? nir_cf_node_as_loop(block->cf_node.parent) : NULL;
      if (!loop || nir_loop_first_block(loop) != block)
         continue;
      nir_block *before = nir_cf_node_as_block(nir_cf_node_prev(&loop->cf_node));
      nir_foreach_phi_safe(phi, block) {
         int first = -1, later = -1;
         bool constant = phi->def.bit_size == 1 && phi->def.num_components == 1;
         nir_foreach_phi_src(src, phi) {
            if (!constant || !nir_src_is_const(src->src)) {
               constant = false;
               break;
            }
            int *v = src->pred == before ? &first : &later, value = nir_src_as_bool(src->src);
            constant = *v < 0 || *v == value;
            *v = value;
         }
         if (!constant || first < 0 || later < 0 || first == later || !breaks_on(loop, &phi->def))
            continue;
         b.cursor = nir_before_block(nir_start_block(impl));
         nir_def *zero = nir_imm_int(&b, 0);
         nir_phi_instr *count = nir_phi_instr_create(b.shader);
         nir_def_init(&count->instr, &count->def, 1, 32);
         b.cursor = nir_after_phis(block);
         nir_def *next = nir_iadd_imm(&b, &count->def, 1);
         nir_def *flag = first ? nir_ieq_imm(&b, &count->def, 0) : nir_ine_imm(&b, &count->def, 0);
         nir_foreach_phi_src(src, phi)
            nir_phi_instr_add_src(count, src->pred, src->pred == before ? zero : next);
         nir_instr_insert(nir_before_block(block), &count->instr);
         nir_def_replace(&phi->def, flag);
         loop->control = nir_loop_control_unroll;
         progress = true;
      }
   }
   return nir_progress(progress, impl, nir_metadata_control_flow);
}

void
air_lower_panfrost_nir(nir_shader *nir)
{
   nir_lower_constant_to_temp(nir);
   NIR_PASS(_, nir, nir_lower_global_vars_to_local);
   NIR_PASS(_, nir, nir_split_var_copies);
   NIR_PASS(_, nir, nir_lower_var_copies);
   NIR_PASS(_, nir, nir_lower_system_values);
   if (nir->info.stage == MESA_SHADER_FRAGMENT)
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, centre_position, nir_metadata_control_flow, NULL);

   if (nir->info.stage == MESA_SHADER_COMPUTE) {
      nir_lower_compute_system_values_options cs_opts = {
         .shuffle_local_ids_for_quad_derivatives = true,
      };
      NIR_PASS(_, nir, nir_lower_compute_system_values, &cs_opts);
   }

   if (nir->info.stage == MESA_SHADER_VERTEX) {
      nir_assign_io_var_locations(nir, nir_var_shader_out);
   } else if (nir->info.stage == MESA_SHADER_FRAGMENT) {
      nir_assign_io_var_locations(nir, nir_var_shader_in);
      nir_assign_io_var_locations(nir, nir_var_shader_out);
   }

   NIR_PASS(_, nir, nir_lower_indirect_derefs_to_if_else_trees,
            nir_var_shader_in | nir_var_shader_out, UINT32_MAX);
   NIR_PASS(_, nir, nir_lower_io, nir_var_shader_in | nir_var_shader_out,
            air_glsl_type_size, nir_lower_io_use_interpolated_input_intrinsics);
   NIR_PASS(_, nir, nir_opt_constant_folding);
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, widen_half_image_store,
            nir_metadata_control_flow, NULL);
   nir_foreach_function_impl(impl, nir)
      count_first_iterations(impl);
   nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));
}

struct constant_to_ubo_state {
   unsigned ubo_idx;
   uint32_t range;
   bool lowered;
};

static bool
lower_constant_to_ubo(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   if (intr->intrinsic != nir_intrinsic_load_constant)
      return false;

   struct constant_to_ubo_state *state = data;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *off = nir_iadd_imm(b, intr->src[0].ssa, nir_intrinsic_base(intr));
   nir_def *val = nir_load_ubo(b, intr->def.num_components, intr->def.bit_size,
                               nir_imm_int(b, state->ubo_idx), off,
                               .align_mul = nir_intrinsic_align_mul(intr),
                               .align_offset = nir_intrinsic_align_offset(intr),
                               .range_base = 0,
                               .range = state->range);
   nir_def_replace(&intr->def, val);
   state->lowered = true;
   return true;
}

int
air_lower_constant_data_to_ubo(nir_shader *nir, struct air_shader_info *info)
{
   if (!nir || !nir->constant_data || nir->constant_data_size == 0) {
      if (info)
         info->constant_data_ubo = -1;
      return -1;
   }

   struct constant_to_ubo_state state = {
      .ubo_idx = nir->info.num_ubos,
      .range = nir->constant_data_size,
      .lowered = false,
   };
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_constant_to_ubo,
            nir_metadata_control_flow, &state);
   if (!state.lowered) {
      if (info)
         info->constant_data_ubo = -1;
      return -1;
   }

   nir->info.num_ubos = state.ubo_idx + 1;
   if (info) {
      /* The blob the UBO is read from is nir's as it is now: a pass between air_to_nir and here (Panfrost's
       * preprocessing, nir_opt_large_constants) may have rewritten it, at the same size or another. Always a copy,
       * owned where the one air_to_nir made was (else beside nir), so it outlives nir as nir_air.h promises. */
      void *owner = info->constant_data ? ralloc_parent(info->constant_data) : ralloc_parent(nir);
      info->constant_data = ralloc_memdup(owner, nir->constant_data, nir->constant_data_size);
      info->constant_data_size = nir->constant_data_size;
      info->constant_data_ubo = (int)state.ubo_idx;
   }
   return (int)state.ubo_idx;
}
