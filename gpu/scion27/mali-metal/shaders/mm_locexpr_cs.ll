; mm_locexpr_cs: texture indices that are expressions of function constants, and a texture that is not there, as
; VideoToolbox's VTMTSComputeFunction declares its 45 (a location index that names a global a static initializer fills):
;
;     constant int s [[function_constant(0)]], d [[function_constant(1)]], u [[function_constant(2)]];
;     constant bool hasU = is_function_constant_defined(u);
;     constant int uIndex = hasU ? u : -1;
;     kernel void mm_locexpr_cs(texture2d<float, access::sample> src [[texture(s)]],
;                               texture2d<uint, access::write> alt   [[texture(uIndex), function_constant(hasU)]],
;                               texture2d<float, access::write> dst  [[texture(d + 1)]],
;                               uint2 gid [[thread_position_in_grid]])
;     { float4 c = src.read(gid); dst.write(c, gid); if (hasU) alt.write(uint4(1), gid); }
;
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_locexpr_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

@s.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
@d.MTL_FC_INIT_1 = internal addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
@u.MTL_FC_INIT_2 = internal addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
@s_index = internal addrspace(2) global i32 0, align 4
@d_index = internal addrspace(2) global i32 0, align 4
@u_index = internal addrspace(2) global i32 0, align 4
@has_u = internal addrspace(2) global i8 0, align 1
@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }] [{ i32, ptr, ptr } { i32 65535, ptr @_GLOBAL__sub_I_mm_locexpr, ptr null }]

declare i1 @air.is_function_constant_defined(ptr addrspace(2))
declare i8 @air.normalize_function_constant_predicate.i8(i8)
declare ptr addrspace(2) @air.get_read_sampler()
declare { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x i32>, <2 x i32>, i32, i32)
declare void @air.write_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, <4 x float>, i32, i32)
declare void @air.write_texture_2d.u.v4i32(ptr addrspace(1), <2 x i32>, <4 x i32>, i32, i32)

define internal void @_GLOBAL__sub_I_mm_locexpr() section "air.static_init" {
  %s = load i32, ptr addrspace(2) @s.MTL_FC_INIT_0, align 4
  store i32 %s, ptr addrspace(2) @s_index, align 4
  %d = load i32, ptr addrspace(2) @d.MTL_FC_INIT_1, align 4
  %d1 = add i32 %d, 1
  store i32 %d1, ptr addrspace(2) @d_index, align 4
  %u = load i32, ptr addrspace(2) @u.MTL_FC_INIT_2, align 4
  %h = tail call i1 @air.is_function_constant_defined(ptr addrspace(2) @u.MTL_FC_INIT_2)
  %ui = select i1 %h, i32 %u, i32 -1
  store i32 %ui, ptr addrspace(2) @u_index, align 4
  %neg = lshr i32 %ui, 31
  %nb = trunc i32 %neg to i8
  %hb = xor i8 %nb, 1
  %p = tail call i8 @air.normalize_function_constant_predicate.i8(i8 %hb)
  store i8 %p, ptr addrspace(2) @has_u, align 1
  ret void
}

define void @mm_locexpr_cs(ptr addrspace(1) %src, ptr addrspace(1) %alt, ptr addrspace(1) %dst, <2 x i32> %gid) local_unnamed_addr {
  %smp = tail call ptr addrspace(2) @air.get_read_sampler()
  %r = tail call { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) %src, ptr addrspace(2) %smp, <2 x i32> %gid, <2 x i32> zeroinitializer, i32 0, i32 1)
  %c = extractvalue { <4 x float>, i8 } %r, 0
  tail call void @air.write_texture_2d.v4f32(ptr addrspace(1) %dst, <2 x i32> %gid, <4 x float> %c, i32 0, i32 2)
  %h = load i8, ptr addrspace(2) @has_u, align 1
  %t = icmp ne i8 %h, 0
  br i1 %t, label %w, label %e

w:
  tail call void @air.write_texture_2d.u.v4i32(ptr addrspace(1) %alt, <2 x i32> %gid, <4 x i32> <i32 1, i32 1, i32 1, i32 1>, i32 0, i32 2)
  br label %e

e:
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}
!air.function_constants = !{!10, !11, !12}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_locexpr_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6, !7, !8}
!5 = !{i32 0, !"air.texture", !"air.location_index", ptr addrspace(2) @s_index, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"src"}
!6 = !{i32 1, !"air.function_constant", !9, !"air.texture", !"air.location_index", ptr addrspace(2) @u_index, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<uint, write>", !"air.arg_name", !"alt"}
!7 = !{i32 2, !"air.texture", !"air.location_index", ptr addrspace(2) @d_index, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<float, write>", !"air.arg_name", !"dst"}
!8 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
!9 = !{ptr addrspace(2) @has_u, !"bool", !"hasU"}
!10 = !{ptr addrspace(2) @s.MTL_FC_INIT_0, !"int", !"s", i32 0, i1 true}
!11 = !{ptr addrspace(2) @d.MTL_FC_INIT_1, !"int", !"d", i32 1, i1 true}
!12 = !{ptr addrspace(2) @u.MTL_FC_INIT_2, !"int", !"u", i32 2, i1 false}
