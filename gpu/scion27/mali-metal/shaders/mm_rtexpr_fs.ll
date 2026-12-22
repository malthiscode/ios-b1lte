; mm_rtexpr_fs: a colour attachment whose number is an expression of a function constant, read and written, one that is
; not there, and a visible function nobody links behind a constant that says so -- RenderBox's accumulator_color_fragment
; and primitive_color_fragment:
;
;     constant int n [[function_constant(0)]];
;     constant bool more [[function_constant(1)]], linked [[function_constant(2)]];
;     [[visible]] float4 mm_custom(float4);
;     struct Out { float4 a [[color(n)]]; float4 b [[color(1), function_constant(more)]]; };
;     fragment Out mm_rtexpr_fs(float2 uv, float4 dst [[color(n)]], float4 dst1 [[color(1), function_constant(more)]])
;     { float4 c = dst * uv.x + dst1; return {linked ? mm_custom(c) : c, c}; }
;
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_rtexpr_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

%Out = type { <4 x float>, <4 x float> }
@n.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
@more.MTL_FC_INIT_1 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1
@linked.MTL_FC_INIT_2 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1
@n_index = internal addrspace(2) global i32 0, align 4
@has_more = internal addrspace(2) global i8 0, align 1
@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }] [{ i32, ptr, ptr } { i32 65535, ptr @_GLOBAL__sub_I_mm_rtexpr, ptr null }]

declare i8 @air.normalize_function_constant_predicate.i8(i8)
declare <4 x float> @mm_custom.MTL_VISIBLE_FN_REF(<4 x float>)

define internal void @_GLOBAL__sub_I_mm_rtexpr() section "air.static_init" {
  %n = load i32, ptr addrspace(2) @n.MTL_FC_INIT_0, align 4
  store i32 %n, ptr addrspace(2) @n_index, align 4
  %m = load i8, ptr addrspace(2) @more.MTL_FC_INIT_1, align 1
  %p = tail call i8 @air.normalize_function_constant_predicate.i8(i8 %m)
  store i8 %p, ptr addrspace(2) @has_more, align 1
  ret void
}

define %Out @mm_rtexpr_fs(<2 x float> %uv, <4 x float> %dst, <4 x float> %dst1) local_unnamed_addr {
  %x = extractelement <2 x float> %uv, i32 0
  %x0 = insertelement <4 x float> undef, float %x, i32 0
  %xv = shufflevector <4 x float> %x0, <4 x float> undef, <4 x i32> zeroinitializer
  %m = fmul <4 x float> %dst, %xv
  %c = fadd <4 x float> %m, %dst1
  %l = load i8, ptr addrspace(2) @linked.MTL_FC_INIT_2, align 1
  %t = icmp ne i8 %l, 0
  br i1 %t, label %call, label %out

call:
  %v = tail call <4 x float> @mm_custom.MTL_VISIBLE_FN_REF(<4 x float> %c)
  br label %out

out:
  %a = phi <4 x float> [ %v, %call ], [ %c, %0 ]
  %r0 = insertvalue %Out undef, <4 x float> %a, 0
  %r1 = insertvalue %Out %r0, <4 x float> %c, 1
  ret %Out %r1
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!2}
!air.function_constants = !{!10, !11, !12}
!air.visible_function_references = !{!13}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_rtexpr_fs, !3, !5}
!3 = !{!4, !14}
!4 = !{!"air.render_target", ptr addrspace(2) @n_index, i32 0, !"air.arg_type_name", !"float4"}
!14 = !{!"air.function_constant", !9, !"air.render_target", i32 1, i32 0, !"air.arg_type_name", !"float4"}
!5 = !{!6, !7, !8}
!6 = !{i32 0, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!7 = !{i32 1, !"air.render_target", ptr addrspace(2) @n_index, !"air.arg_type_name", !"float4", !"air.arg_name", !"dst"}
!8 = !{i32 2, !"air.function_constant", !9, !"air.render_target", i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"dst1"}
!9 = !{ptr addrspace(2) @has_more, !"bool", !"more"}
!10 = !{ptr addrspace(2) @n.MTL_FC_INIT_0, !"int", !"n", i32 0, i1 true}
!11 = !{ptr addrspace(2) @more.MTL_FC_INIT_1, !"bool", !"more", i32 1, i1 true}
!12 = !{ptr addrspace(2) @linked.MTL_FC_INIT_2, !"bool", !"linked", i32 2, i1 true}
!13 = !{!"air.visible_function_reference", ptr @mm_custom.MTL_VISIBLE_FN_REF, !"mm_custom"}
