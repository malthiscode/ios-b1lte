; mm_scratchcf_fs: a flag on the stack, set from the function constant `tint`, that something may change before the
; branch on it: one of two edges, the loop round it, a store at an index known at run time, a function given its
; address. The branch must stay (both the sine and the cosine). In the last two, every path leaves it the same constant:
; one branch is left. What air_to_nir.c's scratch_known must not, and must, fold (tests/test_n5.c).
;
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_scratchcf_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

@tint.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1

declare float @air.fast_sin.f32(float)
declare float @air.fast_cos.f32(float)
define internal void @scf_clear(ptr %p, i8 %v, float %x) noinline {
  %c = fcmp ogt float %x, 5.000000e-01
  br i1 %c, label %a, label %b
a:
  store i8 %v, ptr %p, align 1
  br label %b
b:
  ret void
}

define internal void @scf_set(ptr %p, i8 %v) noinline {
  store i8 %v, ptr %p, align 1
  ret void
}

define <4 x float> @scf_edges(<2 x float> %uv) local_unnamed_addr {
  %x = extractelement <2 x float> %uv, i64 0
  %y = extractelement <2 x float> %uv, i64 1
  %on = load i8, ptr addrspace(2) @tint.MTL_FC_INIT_0, align 1
  %off = xor i8 %on, 1
  %c = fcmp ogt float %x, 5.000000e-01
  %f = alloca i8, align 1
  store i8 %on, ptr %f, align 1
  br i1 %c, label %a, label %choose
a:
  store i8 %off, ptr %f, align 1
  br label %choose
choose:
  %t = load i8, ptr %f, align 1
  %b = icmp ne i8 %t, 0
  br i1 %b, label %yes, label %no
yes:
  %s = call float @air.fast_sin.f32(float %x)
  br label %done
no:
  %k = call float @air.fast_cos.f32(float %y)
  br label %done
done:
  %v = phi float [ %s, %yes ], [ %k, %no ]
  %r = insertelement <4 x float> zeroinitializer, float %v, i64 0
  ret <4 x float> %r
}

define <4 x float> @scf_loop(<2 x float> %uv) local_unnamed_addr {
entry:
  %x = extractelement <2 x float> %uv, i64 0
  %y = extractelement <2 x float> %uv, i64 1
  %on = load i8, ptr addrspace(2) @tint.MTL_FC_INIT_0, align 1
  %off = xor i8 %on, 1
  %f = alloca i8, align 1
  store i8 %on, ptr %f, align 1
  %n = fptoui float %y to i32
  br label %choose
choose:
  %i = phi i32 [ 0, %entry ], [ %i1, %done ]
  %acc = phi float [ 0.000000e+00, %entry ], [ %sum, %done ]
  %t = load i8, ptr %f, align 1
  %b = icmp ne i8 %t, 0
  br i1 %b, label %yes, label %no
yes:
  %s = call float @air.fast_sin.f32(float %x)
  br label %done
no:
  %k = call float @air.fast_cos.f32(float %y)
  br label %done
done:
  %v = phi float [ %s, %yes ], [ %k, %no ]
  %sum = fadd float %acc, %v
  store i8 %off, ptr %f, align 1
  %i1 = add i32 %i, 1
  %go = icmp ult i32 %i1, %n
  br i1 %go, label %choose, label %out
out:
  %r = insertelement <4 x float> zeroinitializer, float %sum, i64 0
  ret <4 x float> %r
}

define <4 x float> @scf_index(<2 x float> %uv) local_unnamed_addr {
  %x = extractelement <2 x float> %uv, i64 0
  %y = extractelement <2 x float> %uv, i64 1
  %on = load i8, ptr addrspace(2) @tint.MTL_FC_INIT_0, align 1
  %off = xor i8 %on, 1
  %c = fcmp ogt float %x, 5.000000e-01
  %arr = alloca [4 x i8], align 4
  %f = getelementptr inbounds [4 x i8], ptr %arr, i64 0, i64 0
  store i8 %on, ptr %f, align 1
  %i = fptoui float %y to i32
  %j = and i32 %i, 3
  %p = getelementptr inbounds [4 x i8], ptr %arr, i64 0, i32 %j
  store i8 %off, ptr %p, align 1
  br label %choose
choose:
  %t = load i8, ptr %f, align 1
  %b = icmp ne i8 %t, 0
  br i1 %b, label %yes, label %no
yes:
  %s = call float @air.fast_sin.f32(float %x)
  br label %done
no:
  %k = call float @air.fast_cos.f32(float %y)
  br label %done
done:
  %v = phi float [ %s, %yes ], [ %k, %no ]
  %r = insertelement <4 x float> zeroinitializer, float %v, i64 0
  ret <4 x float> %r
}

define <4 x float> @scf_call(<2 x float> %uv) local_unnamed_addr {
  %x = extractelement <2 x float> %uv, i64 0
  %y = extractelement <2 x float> %uv, i64 1
  %on = load i8, ptr addrspace(2) @tint.MTL_FC_INIT_0, align 1
  %off = xor i8 %on, 1
  %c = fcmp ogt float %x, 5.000000e-01
  %f = alloca i8, align 1
  store i8 %on, ptr %f, align 1
  call void @scf_clear(ptr %f, i8 %off, float %x)
  br label %choose
choose:
  %t = load i8, ptr %f, align 1
  %b = icmp ne i8 %t, 0
  br i1 %b, label %yes, label %no
yes:
  %s = call float @air.fast_sin.f32(float %x)
  br label %done
no:
  %k = call float @air.fast_cos.f32(float %y)
  br label %done
done:
  %v = phi float [ %s, %yes ], [ %k, %no ]
  %r = insertelement <4 x float> zeroinitializer, float %v, i64 0
  ret <4 x float> %r
}

define <4 x float> @scf_same(<2 x float> %uv) local_unnamed_addr {
  %x = extractelement <2 x float> %uv, i64 0
  %y = extractelement <2 x float> %uv, i64 1
  %on = load i8, ptr addrspace(2) @tint.MTL_FC_INIT_0, align 1
  %off = xor i8 %on, 1
  %c = fcmp ogt float %x, 5.000000e-01
  %f = alloca i8, align 1
  store i8 %on, ptr %f, align 1
  br i1 %c, label %a, label %choose
a:
  store i8 %on, ptr %f, align 1
  br label %choose
choose:
  %t = load i8, ptr %f, align 1
  %b = icmp ne i8 %t, 0
  br i1 %b, label %yes, label %no
yes:
  %s = call float @air.fast_sin.f32(float %x)
  br label %done
no:
  %k = call float @air.fast_cos.f32(float %y)
  br label %done
done:
  %v = phi float [ %s, %yes ], [ %k, %no ]
  %r = insertelement <4 x float> zeroinitializer, float %v, i64 0
  ret <4 x float> %r
}

define <4 x float> @scf_callset(<2 x float> %uv) local_unnamed_addr {
  %x = extractelement <2 x float> %uv, i64 0
  %y = extractelement <2 x float> %uv, i64 1
  %on = load i8, ptr addrspace(2) @tint.MTL_FC_INIT_0, align 1
  %off = xor i8 %on, 1
  %c = fcmp ogt float %x, 5.000000e-01
  %f = alloca i8, align 1
  store i8 %on, ptr %f, align 1
  call void @scf_set(ptr %f, i8 %off)
  br label %choose
choose:
  %t = load i8, ptr %f, align 1
  %b = icmp ne i8 %t, 0
  br i1 %b, label %yes, label %no
yes:
  %s = call float @air.fast_sin.f32(float %x)
  br label %done
no:
  %k = call float @air.fast_cos.f32(float %y)
  br label %done
done:
  %v = phi float [ %s, %yes ], [ %k, %no ]
  %r = insertelement <4 x float> zeroinitializer, float %v, i64 0
  ret <4 x float> %r
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!10, !11, !12, !13, !14, !15}
!air.function_constants = !{!7}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!3 = !{!4}
!4 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!5 = !{!6}
!6 = !{i32 0, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!7 = !{ptr addrspace(2) @tint.MTL_FC_INIT_0, !"bool", !"tint", i32 0, i1 true}
!10 = !{ptr @scf_edges, !3, !5}
!11 = !{ptr @scf_loop, !3, !5}
!12 = !{ptr @scf_index, !3, !5}
!13 = !{ptr @scf_call, !3, !5}
!14 = !{ptr @scf_same, !3, !5}
!15 = !{ptr @scf_callset, !3, !5}
