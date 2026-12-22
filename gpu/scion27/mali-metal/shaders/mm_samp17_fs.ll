; mm_samp17_fs: 17 samplers, one bound and 16 of the shader's own (`constexpr sampler`) of three states: more than
; Metal's 16, which RenderBox's uber_fragment gets past because equal ones are one sampler.
;
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_samp17_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

@__air_sampler_state = internal addrspace(2) constant i64 34901797601036873, align 8
@__air_sampler_state.1 = internal addrspace(2) constant i64 34901797601036361, align 8
@__air_sampler_state.2 = internal addrspace(2) constant i64 34901797601034825, align 8
@__air_sampler_state.3 = internal addrspace(2) constant i64 34901797601036873, align 8
@__air_sampler_state.4 = internal addrspace(2) constant i64 34901797601036361, align 8
@__air_sampler_state.5 = internal addrspace(2) constant i64 34901797601034825, align 8
@__air_sampler_state.6 = internal addrspace(2) constant i64 34901797601036873, align 8
@__air_sampler_state.7 = internal addrspace(2) constant i64 34901797601036361, align 8
@__air_sampler_state.8 = internal addrspace(2) constant i64 34901797601034825, align 8
@__air_sampler_state.9 = internal addrspace(2) constant i64 34901797601036873, align 8
@__air_sampler_state.10 = internal addrspace(2) constant i64 34901797601036361, align 8
@__air_sampler_state.11 = internal addrspace(2) constant i64 34901797601034825, align 8
@__air_sampler_state.12 = internal addrspace(2) constant i64 34901797601036873, align 8
@__air_sampler_state.13 = internal addrspace(2) constant i64 34901797601036361, align 8
@__air_sampler_state.14 = internal addrspace(2) constant i64 34901797601034825, align 8
@__air_sampler_state.15 = internal addrspace(2) constant i64 34901797601036873, align 8

declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)

define <4 x float> @mm_samp17_fs(<2 x float> %uv, ptr addrspace(1) %t, ptr addrspace(2) %s) local_unnamed_addr {
  %a0 = fadd <4 x float> zeroinitializer, zeroinitializer
  %r0 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %s, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c0 = extractvalue { <4 x float>, i8 } %r0, 0
  %a1 = fadd <4 x float> %a0, %c0
  %r1 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c1 = extractvalue { <4 x float>, i8 } %r1, 0
  %a2 = fadd <4 x float> %a1, %c1
  %r2 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.1, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c2 = extractvalue { <4 x float>, i8 } %r2, 0
  %a3 = fadd <4 x float> %a2, %c2
  %r3 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.2, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c3 = extractvalue { <4 x float>, i8 } %r3, 0
  %a4 = fadd <4 x float> %a3, %c3
  %r4 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.3, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c4 = extractvalue { <4 x float>, i8 } %r4, 0
  %a5 = fadd <4 x float> %a4, %c4
  %r5 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.4, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c5 = extractvalue { <4 x float>, i8 } %r5, 0
  %a6 = fadd <4 x float> %a5, %c5
  %r6 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.5, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c6 = extractvalue { <4 x float>, i8 } %r6, 0
  %a7 = fadd <4 x float> %a6, %c6
  %r7 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.6, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c7 = extractvalue { <4 x float>, i8 } %r7, 0
  %a8 = fadd <4 x float> %a7, %c7
  %r8 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.7, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c8 = extractvalue { <4 x float>, i8 } %r8, 0
  %a9 = fadd <4 x float> %a8, %c8
  %r9 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.8, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c9 = extractvalue { <4 x float>, i8 } %r9, 0
  %a10 = fadd <4 x float> %a9, %c9
  %r10 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.9, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c10 = extractvalue { <4 x float>, i8 } %r10, 0
  %a11 = fadd <4 x float> %a10, %c10
  %r11 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.10, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c11 = extractvalue { <4 x float>, i8 } %r11, 0
  %a12 = fadd <4 x float> %a11, %c11
  %r12 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.11, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c12 = extractvalue { <4 x float>, i8 } %r12, 0
  %a13 = fadd <4 x float> %a12, %c12
  %r13 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.12, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c13 = extractvalue { <4 x float>, i8 } %r13, 0
  %a14 = fadd <4 x float> %a13, %c13
  %r14 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.13, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c14 = extractvalue { <4 x float>, i8 } %r14, 0
  %a15 = fadd <4 x float> %a14, %c14
  %r15 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.14, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c15 = extractvalue { <4 x float>, i8 } %r15, 0
  %a16 = fadd <4 x float> %a15, %c15
  %r16 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.15, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c16 = extractvalue { <4 x float>, i8 } %r16, 0
  %a17 = fadd <4 x float> %a16, %c16
  ret <4 x float> %a17
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_samp17_fs, !3, !5}
!3 = !{!4}
!4 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!5 = !{!6, !7, !8}
!6 = !{i32 0, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!7 = !{i32 1, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!8 = !{i32 2, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
