; mm_first_cs: a kernel whose loop runs twice and leaves on a flag that is true the first time and false from then on, as
; the Metal compiler writes `for (uint i = 0; i < 2; i++)` (VideoToolbox's VTMTSComputeFunction), with a private array
; indexed by the counter: air_lower_nir.c's count_first_iterations. As the LLVM IR a Metal compiler would emit for
;
;     kernel void mm_first_cs(device uint *out [[buffer(0)]], constant uint &c [[buffer(1)]],
;                             uint gid [[thread_position_in_grid]])
;     {
;       uint a[8];
;       for (uint i = 0; i < 2; i++) { a[4 * i] = gid * (c + i); a[4 * i + 1] = gid; out[2 * gid + i] = f(a[4 * i] ^ a[4 * i + 1]); }
;     }
;
; f being a hash of 32 rounds in 64 bits, dear enough that Mesa does not unroll the loop on a guess at its turns.
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_first_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define void @mm_first_cs(ptr addrspace(1) %out, ptr addrspace(2) %c, i32 %gid) local_unnamed_addr {
entry:
  %a = alloca [8 x i32], align 4
  %cv = load i32, ptr addrspace(2) %c, align 4
  %g2 = shl i32 %gid, 1
  br label %loop

loop:
  %first = phi i1 [ true, %entry ], [ false, %loop ]
  %i = phi i32 [ 0, %entry ], [ 1, %loop ]
  %at = shl i32 %i, 2
  %at1 = or i32 %at, 1
  %ci = add i32 %cv, %i
  %v = mul i32 %gid, %ci
  %p = getelementptr inbounds [8 x i32], ptr %a, i32 0, i32 %at
  store i32 %v, ptr %p, align 4
  %p1 = getelementptr inbounds [8 x i32], ptr %a, i32 0, i32 %at1
  store i32 %gid, ptr %p1, align 4
  %r = load i32, ptr %p, align 4
  %r1 = load i32, ptr %p1, align 4
  %x0 = xor i32 %r, %r1
  %w = zext i32 %x0 to i64
  %m0 = mul i64 %w, 7046029254386353131
  %s0 = lshr i64 %m0, 29
  %h0 = xor i64 %m0, %s0
  %m1 = mul i64 %h0, 7046029254386353131
  %s1 = lshr i64 %m1, 29
  %h1 = xor i64 %m1, %s1
  %m2 = mul i64 %h1, 7046029254386353131
  %s2 = lshr i64 %m2, 29
  %h2 = xor i64 %m2, %s2
  %m3 = mul i64 %h2, 7046029254386353131
  %s3 = lshr i64 %m3, 29
  %h3 = xor i64 %m3, %s3
  %m4 = mul i64 %h3, 7046029254386353131
  %s4 = lshr i64 %m4, 29
  %h4 = xor i64 %m4, %s4
  %m5 = mul i64 %h4, 7046029254386353131
  %s5 = lshr i64 %m5, 29
  %h5 = xor i64 %m5, %s5
  %m6 = mul i64 %h5, 7046029254386353131
  %s6 = lshr i64 %m6, 29
  %h6 = xor i64 %m6, %s6
  %m7 = mul i64 %h6, 7046029254386353131
  %s7 = lshr i64 %m7, 29
  %h7 = xor i64 %m7, %s7
  %m8 = mul i64 %h7, 7046029254386353131
  %s8 = lshr i64 %m8, 29
  %h8 = xor i64 %m8, %s8
  %m9 = mul i64 %h8, 7046029254386353131
  %s9 = lshr i64 %m9, 29
  %h9 = xor i64 %m9, %s9
  %m10 = mul i64 %h9, 7046029254386353131
  %s10 = lshr i64 %m10, 29
  %h10 = xor i64 %m10, %s10
  %m11 = mul i64 %h10, 7046029254386353131
  %s11 = lshr i64 %m11, 29
  %h11 = xor i64 %m11, %s11
  %m12 = mul i64 %h11, 7046029254386353131
  %s12 = lshr i64 %m12, 29
  %h12 = xor i64 %m12, %s12
  %m13 = mul i64 %h12, 7046029254386353131
  %s13 = lshr i64 %m13, 29
  %h13 = xor i64 %m13, %s13
  %m14 = mul i64 %h13, 7046029254386353131
  %s14 = lshr i64 %m14, 29
  %h14 = xor i64 %m14, %s14
  %m15 = mul i64 %h14, 7046029254386353131
  %s15 = lshr i64 %m15, 29
  %h15 = xor i64 %m15, %s15
  %m16 = mul i64 %h15, 7046029254386353131
  %s16 = lshr i64 %m16, 29
  %h16 = xor i64 %m16, %s16
  %m17 = mul i64 %h16, 7046029254386353131
  %s17 = lshr i64 %m17, 29
  %h17 = xor i64 %m17, %s17
  %m18 = mul i64 %h17, 7046029254386353131
  %s18 = lshr i64 %m18, 29
  %h18 = xor i64 %m18, %s18
  %m19 = mul i64 %h18, 7046029254386353131
  %s19 = lshr i64 %m19, 29
  %h19 = xor i64 %m19, %s19
  %m20 = mul i64 %h19, 7046029254386353131
  %s20 = lshr i64 %m20, 29
  %h20 = xor i64 %m20, %s20
  %m21 = mul i64 %h20, 7046029254386353131
  %s21 = lshr i64 %m21, 29
  %h21 = xor i64 %m21, %s21
  %m22 = mul i64 %h21, 7046029254386353131
  %s22 = lshr i64 %m22, 29
  %h22 = xor i64 %m22, %s22
  %m23 = mul i64 %h22, 7046029254386353131
  %s23 = lshr i64 %m23, 29
  %h23 = xor i64 %m23, %s23
  %m24 = mul i64 %h23, 7046029254386353131
  %s24 = lshr i64 %m24, 29
  %h24 = xor i64 %m24, %s24
  %m25 = mul i64 %h24, 7046029254386353131
  %s25 = lshr i64 %m25, 29
  %h25 = xor i64 %m25, %s25
  %m26 = mul i64 %h25, 7046029254386353131
  %s26 = lshr i64 %m26, 29
  %h26 = xor i64 %m26, %s26
  %m27 = mul i64 %h26, 7046029254386353131
  %s27 = lshr i64 %m27, 29
  %h27 = xor i64 %m27, %s27
  %m28 = mul i64 %h27, 7046029254386353131
  %s28 = lshr i64 %m28, 29
  %h28 = xor i64 %m28, %s28
  %m29 = mul i64 %h28, 7046029254386353131
  %s29 = lshr i64 %m29, 29
  %h29 = xor i64 %m29, %s29
  %m30 = mul i64 %h29, 7046029254386353131
  %s30 = lshr i64 %m30, 29
  %h30 = xor i64 %m30, %s30
  %m31 = mul i64 %h30, 7046029254386353131
  %s31 = lshr i64 %m31, 29
  %h31 = xor i64 %m31, %s31
  %x = trunc i64 %h31 to i32
  %n = add i32 %g2, %i
  %o = getelementptr inbounds i32, ptr addrspace(1) %out, i32 %n
  store i32 %x, ptr addrspace(1) %o, align 4
  br i1 %first, label %loop, label %done

done:
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_first_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6, !7}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!6 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 4, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"c"}
!7 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
