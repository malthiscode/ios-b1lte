; mm_nullphi_fs: a buffer that a function constant can leave out, stepped round a loop (RenderBox's
; primitive_gradient_fragment): without it the loop's pointer is a null one, which is still a pointer.
;
;     constant bool has [[function_constant(0)]];
;     fragment float4 mm_nullphi_fs(float2 uv [[stage_in]], constant int &n [[buffer(0)]],
;                                   constant float *stops [[buffer(1), function_constant(has)]]) {
;        float s = 0; int i = 0;
;        do { float v = *stops; s += v; if (v > 0) stops++; } while (++i < n);
;        return has ? float4(s) : float4(0.25);
;     }
;
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_nullphi_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

@has.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1

define <4 x float> @mm_nullphi_fs(<2 x float> %uv, ptr addrspace(2) %np, ptr addrspace(2) %stops) local_unnamed_addr {
  %n = load i32, ptr addrspace(2) %np, align 4
  br label %loop

loop:
  %p = phi ptr addrspace(2) [ %stops, %0 ], [ %next, %loop ]
  %i = phi i32 [ 0, %0 ], [ %i1, %loop ]
  %s = phi float [ 0.0, %0 ], [ %s1, %loop ]
  %v = load float, ptr addrspace(2) %p, align 4
  %s1 = fadd float %s, %v
  %step = getelementptr inbounds float, ptr addrspace(2) %p, i64 1
  %pos = fcmp ogt float %v, 0.0
  %next = select i1 %pos, ptr addrspace(2) %step, ptr addrspace(2) %p
  %i1 = add i32 %i, 1
  %more = icmp slt i32 %i1, %n
  br i1 %more, label %loop, label %done

done:
  %fc = load i8, ptr addrspace(2) @has.MTL_FC_INIT_0, align 1
  %t = icmp ne i8 %fc, 0
  %r = select i1 %t, float %s1, float 0.25
  %r0 = insertelement <4 x float> undef, float %r, i64 0
  %rv = shufflevector <4 x float> %r0, <4 x float> undef, <4 x i32> zeroinitializer
  ret <4 x float> %rv
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!2}
!air.function_constants = !{!9}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_nullphi_fs, !3, !5}
!3 = !{!4}
!4 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!5 = !{!6, !7, !8}
!6 = !{i32 0, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!7 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"int", !"air.arg_name", !"n"}
!8 = !{i32 2, !"air.function_constant", !10, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"stops"}
!9 = !{ptr addrspace(2) @has.MTL_FC_INIT_0, !"bool", !"has", i32 0, i1 true}
!10 = !{ptr addrspace(2) @has.MTL_FC_INIT_0, !"bool", !"has"}
