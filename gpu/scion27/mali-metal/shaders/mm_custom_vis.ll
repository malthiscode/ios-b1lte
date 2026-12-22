; mm_custom_vis: a visible function a pipeline links (MTLLinkedFunctions) as mm_rtexpr_fs's mm_custom:
;
;     constant bool invert [[function_constant(0)]];
;     constant bool do_invert = invert;   (a static initializer fills it)
;     [[visible]] float4 mm_custom_vis(float4 c) { return do_invert ? 1 - c : c; }
;
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_custom_vis"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

@invert.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1
@do_invert = internal addrspace(2) global i8 0, align 1
@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }] [{ i32, ptr, ptr } { i32 65535, ptr @_GLOBAL__sub_I_mm_custom, ptr null }]

define internal void @_GLOBAL__sub_I_mm_custom() section "air.static_init" {
  %i = load i8, ptr addrspace(2) @invert.MTL_FC_INIT_0, align 1
  store i8 %i, ptr addrspace(2) @do_invert, align 1
  ret void
}

define <4 x float> @mm_custom_vis(<4 x float> %c) local_unnamed_addr {
  %i = load i8, ptr addrspace(2) @do_invert, align 1
  %t = icmp ne i8 %i, 0
  br i1 %t, label %inv, label %out

inv:
  %n = fsub <4 x float> <float 1.000000e+00, float 1.000000e+00, float 1.000000e+00, float 1.000000e+00>, %c
  br label %out

out:
  %r = phi <4 x float> [ %n, %inv ], [ %c, %0 ]
  ret <4 x float> %r
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.visible = !{!2}
!air.function_constants = !{!10}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_custom_vis, !3, !4}
!3 = !{!5}
!4 = !{!6}
!5 = !{!"air.arg_type_name", !"float4"}
!6 = !{i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"c"}
!10 = !{ptr addrspace(2) @invert.MTL_FC_INIT_0, !"bool", !"invert", i32 0, i1 true}
