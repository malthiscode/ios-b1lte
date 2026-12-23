/*
 * Copyright © 2026 The Scion authors
 * SPDX-License-Identifier: MIT
 */

#include "air_private.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "util/mesa-blake3.h"

/* Metal MTLDataType scalar/vector mapping (Apple Metal headers / NativeBridgeMetalFrontend). */
struct fc_type_desc {
   const char *air_name;
   uint32_t mtl_type;
   uint32_t scalar_bytes;
   uint32_t lanes;
   bool is_bool;
};

static const struct fc_type_desc fc_types[] = {
   { "float",   3,  4, 1, false }, { "float2",  4,  4, 2, false },
   { "float3",  5,  4, 3, false }, { "float4",  6,  4, 4, false },
   { "half",    16, 2, 1, false }, { "half2",   17, 2, 2, false },
   { "half3",   18, 2, 3, false }, { "half4",   19, 2, 4, false },
   { "int",     29, 4, 1, false }, { "int2",    30, 4, 2, false },
   { "int3",    31, 4, 3, false }, { "int4",    32, 4, 4, false },
   { "uint",    33, 4, 1, false }, { "uint2",   34, 4, 2, false },
   { "uint3",   35, 4, 3, false }, { "uint4",   36, 4, 4, false },
   { "short",   37, 2, 1, false }, { "short2",  38, 2, 2, false },
   { "short3",  39, 2, 3, false }, { "short4",  40, 2, 4, false },
   { "ushort",  41, 2, 1, false }, { "ushort2", 42, 2, 2, false },
   { "ushort3", 43, 2, 3, false }, { "ushort4", 44, 2, 4, false },
   { "char",    45, 1, 1, false }, { "char2",   46, 1, 2, false },
   { "char3",   47, 1, 3, false }, { "char4",   48, 1, 4, false },
   { "uchar",   49, 1, 1, false }, { "uchar2",  50, 1, 2, false },
   { "uchar3",  51, 1, 3, false }, { "uchar4",  52, 1, 4, false },
   { "bool",    53, 1, 1, true  }, { "bool2",   54, 1, 2, true  },
   { "bool3",   55, 1, 3, true  }, { "bool4",   56, 1, 4, true  },
   { "long",    81, 8, 1, false }, { "long2",   82, 8, 2, false },
   { "long3",   83, 8, 3, false }, { "long4",   84, 8, 4, false },
   { "ulong",   85, 8, 1, false }, { "ulong2",  86, 8, 2, false },
   { "ulong3",  87, 8, 3, false }, { "ulong4",  88, 8, 4, false },
   { "bfloat",  121, 2, 1, false }, { "bfloat2", 122, 2, 2, false },
   { "bfloat3", 123, 2, 3, false }, { "bfloat4", 124, 2, 4, false },
};

static const struct fc_type_desc *
fc_desc_by_name(const char *name)
{
   if (!name)
      return NULL;
   for (unsigned i = 0; i < ARRAY_SIZE(fc_types); i++) {
      if (!strcmp(fc_types[i].air_name, name))
         return &fc_types[i];
   }
   return NULL;
}

static const struct fc_type_desc *
fc_desc_by_mtl(uint32_t type)
{
   for (unsigned i = 0; i < ARRAY_SIZE(fc_types); i++) {
      if (fc_types[i].mtl_type == type)
         return &fc_types[i];
   }
   return NULL;
}

static const struct air_named_md *
fc_named_md(const struct air_module *m, const char *name)
{
   for (unsigned i = 0; i < m->num_named_md; i++) {
      if (!strcmp(m->named_md[i].name, name))
         return &m->named_md[i];
   }
   return NULL;
}

static const char *
fc_md_str(const struct air_md *node, unsigned i)
{
   if (!node || i >= node->num_ops || !node->ops[i] ||
       node->ops[i]->kind != AIR_MD_STRING)
      return NULL;
   return air_md_string(node->ops[i]);
}

static bool
fc_md_int(const struct air_md *node, unsigned i, uint64_t *out)
{
   if (!node || i >= node->num_ops || !node->ops[i] ||
       node->ops[i]->kind != AIR_MD_VALUE)
      return false;
   return air_const_uint(node->ops[i]->value, out);
}

static bool
parse_fc_node(const struct air_md *node, struct air_fc_resolved *out)
{
   if (!node || node->kind != AIR_MD_NODE)
      return false;
   memset(out, 0, sizeof(*out));
   const char *type_str = NULL;
   const char *name_str = NULL;
   for (unsigned k = 0; k < node->num_ops; k++) {
      const char *str = fc_md_str(node, k);
      if (str) {
         if (!type_str)
            type_str = str;
         else
            name_str = str;
         continue;
      }
      uint64_t idx;
      if (fc_md_int(node, k, &idx)) {
         out->index = (uint32_t)idx;
         uint64_t req = 0;
         out->required = fc_md_int(node, k + 1, &req) && req != 0;
         out->name = name_str;
         const struct fc_type_desc *desc = fc_desc_by_name(type_str);
         out->type = desc ? desc->mtl_type : 0;
         return true;
      }
   }
   return false;
}

static unsigned
parse_module_fcs(void *mem_ctx, const struct air_module *m,
                 struct air_fc_resolved **out)
{
   const struct air_named_md *n = fc_named_md(m, "air.function_constants");
   *out = NULL;
   if (!n || !n->num_ops)
      return 0;
   struct air_fc_resolved *arr = rzalloc_array(mem_ctx, struct air_fc_resolved, n->num_ops);
   unsigned num = 0;
   for (unsigned i = 0; i < n->num_ops; i++) {
      struct air_fc_resolved item;
      if (parse_fc_node(n->ops[i], &item)) {
         if (item.name)
            item.name = ralloc_strdup(mem_ctx, item.name);
         arr[num++] = item;
      }
   }
   *out = arr;
   return num;
}

static bool
resolve_fc_values(void *err_ctx, struct air_fc_resolved *decls, unsigned num_decls,
                  const struct air_to_nir_options *options, char *err_buf, size_t err_size)
{
   if (options && options->num_fc_values && !options->fc_values) {
      snprintf(err_buf, err_size,
               "interface: NULL function constant array with count %u",
               options->num_fc_values);
      return false;
   }

   if (options && options->num_fc_values) {
      for (unsigned k = 0; k < options->num_fc_values; k++) {
         const struct air_function_constant_value *v = &options->fc_values[k];
         const struct fc_type_desc *vdesc = fc_desc_by_mtl(v->type);
         if (!vdesc) {
            snprintf(err_buf, err_size,
                     "interface: unsupported function constant MTLDataType %u", v->type);
            return false;
         }
         struct air_fc_resolved *dst = NULL;
         for (unsigned j = 0; j < num_decls; j++) {
            if (v->name) {
               if (decls[j].name && !strcmp(decls[j].name, v->name)) {
                  dst = &decls[j];
                  break;
               }
            } else if (decls[j].index == v->index) {
               dst = &decls[j];
               break;
            }
         }
         if (!dst)
            continue; /* Metal ignores values for constants not declared by this function */

         if (dst->type && dst->type != v->type) {
            snprintf(err_buf, err_size,
                     "interface: function constant '%s' (index %u) expects MTLDataType %u, got %u",
                     dst->name ? dst->name : "(unnamed)", dst->index, dst->type, v->type);
            return false;
         }
         if (!dst->type)
            dst->type = v->type;

         unsigned nbytes = vdesc->scalar_bytes * vdesc->lanes;
         memset(dst->bytes, 0, sizeof(dst->bytes));
         memcpy(dst->bytes, v->bytes, MIN2(nbytes, sizeof(dst->bytes)));
         if (vdesc->is_bool) {
            for (unsigned b = 0; b < vdesc->lanes; b++)
               dst->bytes[b] = dst->bytes[b] ? 1 : 0;
         }
         dst->supplied = true;
      }
   } else if (options && options->constants) {
      for (unsigned k = 0; k < options->num_constants; k++) {
         const struct air_constant_value *v = &options->constants[k];
         for (unsigned j = 0; j < num_decls; j++) {
            if (decls[j].index == v->index) {
               memset(decls[j].bytes, 0, sizeof(decls[j].bytes));
               memcpy(decls[j].bytes, &v->bits, sizeof(v->bits));
               decls[j].supplied = v->supplied;
               break;
            }
         }
      }
   }

   if (options && options->require_function_constants) {
      for (unsigned j = 0; j < num_decls; j++) {
         if (decls[j].required && !decls[j].supplied) {
            snprintf(err_buf, err_size,
                     "interface: required function constant '%s' (index %u) was not supplied",
                     decls[j].name ? decls[j].name : "(unnamed)", decls[j].index);
            return false;
         }
      }
   }
   (void)err_ctx;
   return true;
}

bool
air_fc_resolve(struct air_ctx *c)
{
   c->num_fc_resolved = parse_module_fcs(c->mem_ctx, c->m, &c->fc_resolved);
   char err[256] = {0};
   if (!resolve_fc_values(c->mem_ctx, c->fc_resolved, c->num_fc_resolved,
                          c->options, err, sizeof(err))) {
      air_error(c, "%s", err);
      return false;
   }
   return true;
}

/* The one store into a program-scope variable, in the module's air.static_init; NULL when there is none, or more
 * than one, or one from the body. */
static const struct air_inst *
fc_static_store(const struct air_module *m, const struct air_value *global)
{
   const struct air_inst *store = NULL;
   for (unsigned f = 0; f < m->num_functions; f++) {
      const struct air_function *fn = m->functions[f];
      for (unsigned b = 0; b < fn->num_blocks; b++) {
         for (unsigned i = 0; i < fn->blocks[b].num_insts; i++) {
            const struct air_inst *in = fn->blocks[b].insts[i];
            if (in->op != AIR_OP_STORE || in->operands[1] != global)
               continue;
            if (store || !fn->section || strcmp(fn->section, "air.static_init"))
               return NULL;
            store = in;
         }
      }
   }
   return store;
}

/* The variable behind a cast of its address (`i8*` for air.is_function_constant_defined, in typed-pointer AIR). */
static const struct air_value *
fc_strip_cast(const struct air_value *v)
{
   const struct air_constant *k = air_value_as_constant(v);
   return k && k->ckind == AIR_CONST_EXPR && k->expr_op == AIR_OP_CAST && k->num_operands ? k->operands[0] : v;
}

/* The value of the function constant held in this global, or NULL. */
static const struct air_fc_resolved *
fc_of_global(const struct air_ctx *c, const struct air_value *global)
{
   const struct air_named_md *n = fc_named_md(c->m, "air.function_constants");
   global = fc_strip_cast(global);
   for (unsigned i = 0; n && i < n->num_ops; i++) {
      const struct air_md *node = n->ops[i];
      struct air_fc_resolved decl;
      if (!node || node->kind != AIR_MD_NODE || !node->num_ops || !node->ops[0] ||
          node->ops[0]->kind != AIR_MD_VALUE || node->ops[0]->value != global || !parse_fc_node(node, &decl))
         continue;
      for (unsigned j = 0; j < c->num_fc_resolved; j++)
         if (c->fc_resolved[j].index == decl.index)
            return &c->fc_resolved[j];
   }
   return NULL;
}

/* Component LANE of an integer V as the static initializers compute it from the function constants, with no NIR made:
 * the interface asks before there is a body to fold (a `[[color(n)]]` whose n is an expression, an argument behind
 * `[[function_constant(p)]]`). A pointer to a program-scope variable stands for the variable's value. False for what
 * is not a constant of the pipeline, and for an operation not in here. */
bool
air_fc_eval(const struct air_ctx *c, const struct air_value *v, unsigned lane, unsigned depth, uint64_t *out)
{
   uint64_t a, b, k;
   if (!v || depth > 64)
      return false;
   if (air_const_uint(v, out))
      return true;
   const struct air_constant *cst = air_value_as_constant(v);
   if (cst) {
      if (cst->ckind == AIR_CONST_NULL && v->type->kind == AIR_TYPE_VECTOR)
         return *out = 0, true;
      if (cst->ckind == AIR_CONST_DATA && lane < cst->num_elems)
         return *out = cst->data[lane], true;
      return cst->ckind == AIR_CONST_AGGREGATE && lane < cst->num_elems &&
             air_fc_eval(c, cst->elems[lane], 0, depth + 1, out);
   }
   if (v->kind == AIR_VALUE_GLOBAL) {
      const struct air_global *g = (const struct air_global *)v;
      if (!g->externally_initialized) {
         const struct air_inst *store = fc_static_store(c->m, v);
         return store && store->operands[0]->type == g->value_type &&
                air_fc_eval(c, store->operands[0], lane, depth + 1, out);
      }
      const struct air_fc_resolved *r = fc_of_global(c, v);
      const struct air_type *t = air_type_scalar(g->value_type);
      const unsigned bytes = t->kind == AIR_TYPE_INT ? DIV_ROUND_UP(t->bits, 8) : 0;
      if (!r || !bytes || bytes > 8 || (lane + 1) * bytes > sizeof(r->bytes))
         return false;
      *out = 0;
      memcpy(out, r->bytes + lane * bytes, bytes);
      return true;
   }
   const struct air_inst *in = air_value_as_inst(v);
   if (!in)
      return false;
   const struct air_type *t = air_type_scalar(in->base.type);
   if (t->kind != AIR_TYPE_INT || t->bits > 64)
      return false;
   const uint64_t mask = t->bits == 64 ? ~0ull : (1ull << t->bits) - 1;
   switch (in->op) {
   case AIR_OP_LOAD: {
      const struct air_value *p = in->operands[0];
      return p->kind == AIR_VALUE_GLOBAL && ((const struct air_global *)p)->value_type == in->base.type &&
             air_fc_eval(c, p, lane, depth + 1, out);
   }
   case AIR_OP_EXTRACTELT:
      return air_const_uint(in->operands[1], &k) && k < 16 && air_fc_eval(c, in->operands[0], (unsigned)k, depth + 1, out);
   case AIR_OP_FREEZE:
      return air_fc_eval(c, in->operands[0], lane, depth + 1, out);
   case AIR_OP_SELECT:
      return in->operands[0]->type->kind == AIR_TYPE_INT && air_fc_eval(c, in->operands[0], 0, depth + 1, &k) &&
             air_fc_eval(c, in->operands[k ? 1 : 2], lane, depth + 1, out);
   case AIR_OP_CAST: {
      const struct air_type *from = air_type_scalar(in->operands[0]->type);
      if (from->kind != AIR_TYPE_INT || from->bits > 64 || !air_fc_eval(c, in->operands[0], lane, depth + 1, &a))
         return false;
      if (in->sub == AIR_CAST_SEXT)
         a = (uint64_t)util_sign_extend(a, from->bits);
      else if (in->sub != AIR_CAST_TRUNC && in->sub != AIR_CAST_ZEXT)
         return false;
      return *out = a & mask, true;
   }
   case AIR_OP_CALL: {
      const char *name = in->operands[0]->kind == AIR_VALUE_FUNCTION ? in->operands[0]->name : NULL;
      if (!name || in->num_operands != 2)
         return false;
      if (!strncmp(name, "air.is_function_constant_defined", 32)) {
         const struct air_fc_resolved *r = fc_of_global(c, in->operands[1]);
         return r ? (*out = r->supplied, true) : false;
      }
      if (strncmp(name, "air.normalize_function_constant_predicate", 41) ||
          !air_fc_eval(c, in->operands[1], lane, depth + 1, &a))
         return false;
      return *out = a != 0, true;
   }
   case AIR_OP_BINOP:
   case AIR_OP_CMP:
      break;
   default:
      return false;
   }
   const struct air_type *ot = air_type_scalar(in->operands[0]->type);
   if (ot->kind != AIR_TYPE_INT || ot->bits > 64 || !air_fc_eval(c, in->operands[0], lane, depth + 1, &a) ||
       !air_fc_eval(c, in->operands[1], lane, depth + 1, &b))
      return false;
   if (ot->bits < 64) { /* a negative literal comes sign-extended */
      a &= (1ull << ot->bits) - 1;
      b &= (1ull << ot->bits) - 1;
   }
   const int64_t sa = util_sign_extend(a, ot->bits), sb = util_sign_extend(b, ot->bits);
   if (in->op == AIR_OP_CMP) {
      switch (in->sub) {
      case AIR_ICMP_EQ:  *out = a == b; return true;
      case AIR_ICMP_NE:  *out = a != b; return true;
      case AIR_ICMP_UGT: *out = a > b; return true;
      case AIR_ICMP_UGE: *out = a >= b; return true;
      case AIR_ICMP_ULT: *out = a < b; return true;
      case AIR_ICMP_ULE: *out = a <= b; return true;
      case AIR_ICMP_SGT: *out = sa > sb; return true;
      case AIR_ICMP_SGE: *out = sa >= sb; return true;
      case AIR_ICMP_SLT: *out = sa < sb; return true;
      case AIR_ICMP_SLE: *out = sa <= sb; return true;
      default: return false;
      }
   }
   switch (in->sub) {
   case AIR_BINOP_ADD: a += b; break;
   case AIR_BINOP_SUB: a -= b; break;
   case AIR_BINOP_MUL: a *= b; break;
   case AIR_BINOP_AND: a &= b; break;
   case AIR_BINOP_OR:  a |= b; break;
   case AIR_BINOP_XOR: a ^= b; break;
   case AIR_BINOP_SHL:
   case AIR_BINOP_LSHR:
   case AIR_BINOP_ASHR:
      if (b >= ot->bits)
         return false; /* poison */
      a = in->sub == AIR_BINOP_SHL ? a << b : in->sub == AIR_BINOP_LSHR ? a >> b : (uint64_t)(sa >> b);
      break;
   default:
      return false;
   }
   return *out = a & mask, true;
}

bool
air_fc_is_defined(const struct air_ctx *c, unsigned index)
{
   for (unsigned i = 0; i < c->num_fc_resolved; i++) {
      if (c->fc_resolved[i].index == index)
         return c->fc_resolved[i].supplied;
   }
   for (unsigned i = 0; c->options && i < c->options->num_constants; i++) {
      if (c->options->constants[i].index == index)
         return c->options->constants[i].supplied;
   }
   return false;
}

nir_def *
air_fc_load(struct air_ctx *c, struct air_ptr ptr, unsigned comps,
            unsigned bits, bool as_bool)
{
   const struct air_fc_resolved *r = NULL;
   for (unsigned i = 0; i < c->num_fc_resolved; i++) {
      if (c->fc_resolved[i].index == ptr.binding) {
         r = &c->fc_resolved[i];
         break;
      }
   }

   uint8_t fallback[32] = {0};
   const uint8_t *src_bytes = NULL;
   bool supplied = false;
   const char *fcname = NULL;
   bool required = false;

   if (r) {
      src_bytes = r->bytes;
      supplied = r->supplied;
      fcname = r->name;
      required = r->required;
   } else if (c->options && c->options->constants) {
      for (unsigned i = 0; i < c->options->num_constants; i++) {
         if (c->options->constants[i].index == ptr.binding) {
            memcpy(fallback, &c->options->constants[i].bits, sizeof(uint64_t));
            src_bytes = fallback;
            supplied = c->options->constants[i].supplied;
            break;
         }
      }
   }

   if (!src_bytes)
      return air_error(c, "interface: function constant %u has no value", ptr.binding), NULL;

   if (!supplied && !(c->options && c->options->require_function_constants)) {
      air_note(c, "the function constant %s (index %u, %s) is read and no pipeline "
                  "supplied a value, so it was taken as zero",
               fcname ? fcname : "(unnamed)", ptr.binding,
               required ? "i1 true, which Metal obliges a pipeline to supply"
                        : "i1 false, so absent is legal");
   }

   unsigned out_bits = as_bool ? 8 : bits;
   unsigned elem_bytes = out_bits / 8;
   if (elem_bytes == 0 || comps * elem_bytes > sizeof(fallback)) {
      return air_error(c, "interface: a function constant load of %u x %u bits exceeds %zu bytes",
                       comps, out_bits, sizeof(fallback)), NULL;
   }

   uint64_t byte_off = 0;
   if (ptr.offset) {
      if (!nir_src_is_const(nir_src_for_ssa(ptr.offset))) {
         if (comps != 1 || !r || !r->type) {
            return air_error(c, "interface: dynamic offset into function constant %u", ptr.binding), NULL;
         }
         const struct fc_type_desc *desc = fc_desc_by_mtl(r->type);
         if (!desc || desc->scalar_bytes != elem_bytes || desc->lanes == 0)
            return air_error(c, "interface: dynamic offset into function constant %u", ptr.binding), NULL;
         nir_const_value cv[NIR_MAX_VEC_COMPONENTS] = {0};
         for (unsigned i = 0; i < desc->lanes; i++) {
            uint64_t v = 0;
            memcpy(&v, src_bytes + i * elem_bytes, elem_bytes);
            cv[i].u64 = v;
         }
         nir_def *vec = nir_build_imm(&c->b, desc->lanes, out_bits, cv);
         nir_def *idx = nir_udiv_imm(&c->b, ptr.offset, elem_bytes);
         return nir_vector_extract(&c->b, vec, idx);
      }
      byte_off = nir_src_as_uint(nir_src_for_ssa(ptr.offset));
   }

   if (byte_off + (uint64_t)comps * elem_bytes > sizeof(fallback)) {
      return air_error(c, "interface: function constant %u offset %" PRIu64 " out of range",
                       ptr.binding, byte_off), NULL;
   }

   nir_const_value cv[NIR_MAX_VEC_COMPONENTS] = {0};
   for (unsigned i = 0; i < comps; i++) {
      uint64_t v = 0;
      memcpy(&v, src_bytes + byte_off + i * elem_bytes, elem_bytes);
      cv[i].u64 = v;
   }
   return nir_build_imm(&c->b, comps, out_bits, cv);
}

unsigned
air_module_function_constants(void *mem_ctx, const void *bitcode, size_t size,
                              struct air_constant_value **out)
{
   void *ctx = ralloc_context(mem_ctx);
   const char *err = NULL;
   struct air_module *m = air_module_shared(ctx, bitcode, size, &err);
   if (out)
      *out = NULL;
   if (!m || !out) {
      ralloc_free(ctx);
      return 0;
   }
   struct air_fc_resolved *decls = NULL;
   unsigned num = parse_module_fcs(ctx, m, &decls);
   if (num) {
      *out = rzalloc_array(mem_ctx, struct air_constant_value, num);
      for (unsigned i = 0; i < num; i++)
         (*out)[i].index = decls[i].index;
   }
   ralloc_free(ctx);
   return num;
}

unsigned
air_module_function_constant_info(void *mem_ctx, const void *bitcode, size_t size,
                                   struct air_function_constant_info **out,
                                   const char **error)
{
   if (out)
      *out = NULL;
   if (error)
      *error = NULL;
   void *ctx = ralloc_context(mem_ctx);
   const char *err = NULL;
   struct air_module *m = air_module_shared(ctx, bitcode, size, &err);
   if (!m) {
      if (error)
         *error = ralloc_asprintf(mem_ctx, "reader: %s", err ? err : "unreadable");
      ralloc_free(ctx);
      return 0;
   }
   struct air_fc_resolved *decls = NULL;
   unsigned num = parse_module_fcs(ctx, m, &decls);
   if (num && out) {
      *out = rzalloc_array(mem_ctx, struct air_function_constant_info, num);
      for (unsigned i = 0; i < num; i++) {
         (*out)[i].name = decls[i].name ? ralloc_strdup(mem_ctx, decls[i].name) : NULL;
         (*out)[i].index = decls[i].index;
         (*out)[i].type = decls[i].type;
         (*out)[i].required = decls[i].required;
      }
   }
   ralloc_free(ctx);
   return num;
}

nir_shader *
air_to_nir_specialized(void *mem_ctx, const void *bitcode, size_t size,
                       const char *entry_point,
                       const struct air_to_nir_options *options,
                       const nir_shader_compiler_options *nir_options,
                       struct air_shader_info *info,
                       const struct air_function_constant_value *values,
                       unsigned count,
                       const char **error)
{
   struct air_to_nir_options opts = options ? *options : (struct air_to_nir_options){0};
   opts.fc_values = values;
   opts.num_fc_values = count;
   opts.require_function_constants = true;
   return air_to_nir(mem_ctx, bitcode, size, entry_point, &opts, nir_options, info, error);
}

static int
cmp_fc_by_index(const void *a, const void *b)
{
   const struct air_fc_resolved *fa = a;
   const struct air_fc_resolved *fb = b;
   if (fa->index < fb->index)
      return -1;
   if (fa->index > fb->index)
      return 1;
   return 0;
}

static const char *
resolve_entry_name(const struct air_module *m, const char *entry_point, char *err, size_t esize)
{
   static const char *const stage_md[] = {
      "air.vertex", "air.fragment", "air.kernel", "air.visible",
   };
   const struct air_md *entry = NULL;
   for (unsigned i = 0; i < ARRAY_SIZE(stage_md); i++) {
      const struct air_named_md *n = fc_named_md(m, stage_md[i]);
      if (n && n->num_ops >= 1 && n->ops[0] && n->ops[0]->kind == AIR_MD_NODE) {
         entry = n->ops[0];
         break;
      }
   }
   if (!entry) {
      snprintf(err, esize, "stage: no entry point metadata");
      return NULL;
   }
   if (!entry->num_ops || !entry->ops[0] || entry->ops[0]->kind != AIR_MD_VALUE ||
       !entry->ops[0]->value || entry->ops[0]->value->kind != AIR_VALUE_FUNCTION) {
      snprintf(err, esize, "stage: entry point metadata without a function");
      return NULL;
   }
   const struct air_function *fn = (const struct air_function *)entry->ops[0]->value;
   const char *name = fn->base.name ? fn->base.name : "";
   if (entry_point && strcmp(entry_point, name) != 0) {
      snprintf(err, esize, "stage: this module's entry point is %s", fn->base.name);
      return NULL;
   }
   return name;
}

bool
air_function_constants_hash(void *mem_ctx, const void *bitcode, size_t size,
                            const char *entry_point,
                            const struct air_function_constant_value *values,
                            unsigned count,
                            uint8_t out_hash[32],
                            const char **error)
{
   if (error)
      *error = NULL;
   if (!bitcode || !size || !out_hash) {
      if (error)
         *error = ralloc_strdup(mem_ctx, "interface: invalid arguments to air_function_constants_hash");
      return false;
   }

   void *ctx = ralloc_context(mem_ctx);
   const char *read_err = NULL;
   struct air_module *m = air_module_shared(ctx, bitcode, size, &read_err);
   if (!m) {
      if (error)
         *error = ralloc_asprintf(mem_ctx, "reader: %s", read_err ? read_err : "unreadable");
      ralloc_free(ctx);
      return false;
   }

   char err[256] = {0};
   const char *resolved_entry = resolve_entry_name(m, entry_point, err, sizeof(err));
   if (!resolved_entry) {
      if (error)
         *error = ralloc_strdup(mem_ctx, err);
      ralloc_free(ctx);
      return false;
   }

   struct air_fc_resolved *decls = NULL;
   unsigned num = parse_module_fcs(ctx, m, &decls);
   struct air_to_nir_options opts = {
      .fc_values = values,
      .num_fc_values = count,
      .require_function_constants = true,
   };
   if (!resolve_fc_values(ctx, decls, num, &opts, err, sizeof(err))) {
      if (error)
         *error = ralloc_strdup(mem_ctx, err);
      ralloc_free(ctx);
      return false;
   }

   if (num > 1)
      qsort(decls, num, sizeof(*decls), cmp_fc_by_index);

   struct mesa_blake3 b;
   _mesa_blake3_init(&b);
   _mesa_blake3_update(&b, "air-fc-v1", 9);
   uint64_t bc_len = size;
   _mesa_blake3_update(&b, &bc_len, sizeof(bc_len));
   _mesa_blake3_update(&b, bitcode, size);
   _mesa_blake3_update(&b, resolved_entry, strlen(resolved_entry) + 1);
   _mesa_blake3_update(&b, &num, sizeof(num));
   for (unsigned i = 0; i < num; i++) {
      const struct fc_type_desc *desc = fc_desc_by_mtl(decls[i].type);
      uint32_t nbytes = desc ? desc->scalar_bytes * desc->lanes : 0;
      uint8_t sup = decls[i].supplied ? 1 : 0;
      _mesa_blake3_update(&b, &decls[i].index, sizeof(decls[i].index));
      _mesa_blake3_update(&b, &decls[i].type, sizeof(decls[i].type));
      _mesa_blake3_update(&b, &sup, sizeof(sup));
      _mesa_blake3_update(&b, &nbytes, sizeof(nbytes));
      if (nbytes)
         _mesa_blake3_update(&b, decls[i].bytes, MIN2(nbytes, sizeof(decls[i].bytes)));
   }
   _mesa_blake3_final(&b, out_hash);
   ralloc_free(ctx);
   return true;
}
