; mm_kconst_cs: a kernel that indexes a `constant` pointer by its thread, beside one it reads at a fixed offset, as
; QuartzCore's kernels do with 87 KB bound (a uniform buffer holds 64 KiB) -- the LLVM IR a Metal compiler would emit for
;
;     kernel void mm_kconst_cs(constant float4 *table [[buffer(0)]], constant float4 *one [[buffer(1)]],
;                              device float4 *out [[buffer(2)]], uint i [[thread_position_in_grid]])
;     { out[i] = table[i] + one[1]; }
;
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_kconst_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define void @mm_kconst_cs(ptr addrspace(2) %table, ptr addrspace(2) %one, ptr addrspace(1) %out, i32 %i) local_unnamed_addr {
  %n = zext i32 %i to i64
  %tp = getelementptr inbounds <4 x float>, ptr addrspace(2) %table, i64 %n
  %t = load <4 x float>, ptr addrspace(2) %tp, align 16
  %kp = getelementptr inbounds <4 x float>, ptr addrspace(2) %one, i64 1
  %k = load <4 x float>, ptr addrspace(2) %kp, align 16
  %v = fadd <4 x float> %t, %k
  %op = getelementptr inbounds <4 x float>, ptr addrspace(1) %out, i64 %n
  store <4 x float> %v, ptr addrspace(1) %op, align 16
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_kconst_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6, !7, !8}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"table"}
!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"one"}
!7 = !{i32 2, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!8 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
