; mm_wide_cs: shapes of iOS 27's own shaders that this driver refused or compiled wrong; each _got must be the same code as its
; _want, which says the same plainly (tests/test_compute.c, test_wide).
;   layer   RenderBox's displacementMap_v1: a local struct of a texture and five float2, the float2 filled in a loop
;   bits    popcount, clz, ctz, reverse_bits, extract_bits and insert_bits of ushort: NIR counts in 32 bits
;   units   what Bifrost's packing and scheduling refused with an assertion (and packed wrong without one): a swizzled ushort2
;           plus another swizzle, threadgroup atomics in a row; it only has to compile
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_wide_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

%layer = type { %tex, [5 x <2 x float>] }
%tex = type { ptr addrspace(1) }
%plain = type { [8 x i8], [5 x <2 x float>] }

declare ptr addrspace(2) @air.get_read_sampler()
declare { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x i32>, <2 x i32>, i32, i32)
declare i16 @air.popcount.i16(i16)
declare i16 @air.clz.i16(i16, i1)
declare i16 @air.ctz.i16(i16, i1)
declare i16 @air.reverse_bits.i16(i16)
declare i16 @air.extract_bits.u.i16(i16, i32, i32)
declare i16 @air.extract_bits.s.i16(i16, i32, i32)
declare i16 @air.insert_bits.u.i16(i16, i16, i32, i32)
declare i32 @air.atomic.local.add.u.i32(ptr addrspace(3), i32, i32, i32, i32, i1)

define void @layer_got(ptr addrspace(1) %out, ptr addrspace(2) %in, ptr addrspace(1) %tex, <2 x i32> %gid) local_unnamed_addr {
entry:
  %l = alloca %layer, align 8
  %tp = getelementptr inbounds %layer, ptr %l, i64 0, i32 0, i32 0
  store ptr addrspace(1) %tex, ptr %tp, align 8
  br label %loop

loop:
  %i = phi i32 [ 0, %entry ], [ %i1, %loop ]
  %ip = getelementptr inbounds <2 x float>, ptr addrspace(2) %in, i32 %i
  %v = load <2 x float>, ptr addrspace(2) %ip, align 8
  %x = zext i32 %i to i64
  %p = getelementptr inbounds %layer, ptr %l, i64 0, i32 1, i64 %x
  store <2 x float> %v, ptr %p, align 8
  %i1 = add i32 %i, 1
  %end = icmp eq i32 %i1, 5
  br i1 %end, label %done, label %loop

done:
  %g0 = extractelement <2 x i32> %gid, i64 0
  %gx = and i32 %g0, 3
  %gz = zext i32 %gx to i64
  %q = getelementptr inbounds %layer, ptr %l, i64 0, i32 1, i64 %gz
  %a = load <2 x float>, ptr %q, align 8
  %a0 = extractelement <2 x float> %a, i64 0
  %t = load ptr addrspace(1), ptr %tp, align 8
  %smp = tail call ptr addrspace(2) @air.get_read_sampler()
  %r = tail call { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %smp, <2 x i32> %gid, <2 x i32> zeroinitializer, i32 0, i32 1)
  %c = extractvalue { <4 x float>, i8 } %r, 0
  %c0 = extractelement <4 x float> %c, i64 0
  %s = fadd float %c0, %a0
  store float %s, ptr addrspace(1) %out, align 4
  ret void
}

define void @layer_want(ptr addrspace(1) %out, ptr addrspace(2) %in, ptr addrspace(1) %tex, <2 x i32> %gid) local_unnamed_addr {
entry:
  %l = alloca %plain, align 8
  br label %loop

loop:
  %i = phi i32 [ 0, %entry ], [ %i1, %loop ]
  %ip = getelementptr inbounds <2 x float>, ptr addrspace(2) %in, i32 %i
  %v = load <2 x float>, ptr addrspace(2) %ip, align 8
  %x = zext i32 %i to i64
  %p = getelementptr inbounds %plain, ptr %l, i64 0, i32 1, i64 %x
  store <2 x float> %v, ptr %p, align 8
  %i1 = add i32 %i, 1
  %end = icmp eq i32 %i1, 5
  br i1 %end, label %done, label %loop

done:
  %g0 = extractelement <2 x i32> %gid, i64 0
  %gx = and i32 %g0, 3
  %gz = zext i32 %gx to i64
  %q = getelementptr inbounds %plain, ptr %l, i64 0, i32 1, i64 %gz
  %a = load <2 x float>, ptr %q, align 8
  %a0 = extractelement <2 x float> %a, i64 0
  %smp = tail call ptr addrspace(2) @air.get_read_sampler()
  %r = tail call { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) %tex, ptr addrspace(2) %smp, <2 x i32> %gid, <2 x i32> zeroinitializer, i32 0, i32 1)
  %c = extractvalue { <4 x float>, i8 } %r, 0
  %c0 = extractelement <4 x float> %c, i64 0
  %s = fadd float %c0, %a0
  store float %s, ptr addrspace(1) %out, align 4
  ret void
}

define void @bits_got(ptr addrspace(1) %out) local_unnamed_addr {
  %p0 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 0
  %v0 = tail call i16 @air.popcount.i16(i16 -3855)
  %z0 = zext i16 %v0 to i32
  store i32 %z0, ptr addrspace(1) %p0, align 4
  %p1 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 1
  %v1 = tail call i16 @air.clz.i16(i16 240, i1 false)
  %z1 = zext i16 %v1 to i32
  store i32 %z1, ptr addrspace(1) %p1, align 4
  %p2 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 2
  %v2 = tail call i16 @air.ctz.i16(i16 256, i1 false)
  %z2 = zext i16 %v2 to i32
  store i32 %z2, ptr addrspace(1) %p2, align 4
  %p3 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 3
  %v3 = tail call i16 @air.ctz.i16(i16 0, i1 false)
  %z3 = zext i16 %v3 to i32
  store i32 %z3, ptr addrspace(1) %p3, align 4
  %p4 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 4
  %v4 = tail call i16 @air.reverse_bits.i16(i16 1)
  %z4 = zext i16 %v4 to i32
  store i32 %z4, ptr addrspace(1) %p4, align 4
  %p5 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 5
  %v5 = tail call i16 @air.extract_bits.u.i16(i16 -21555, i32 4, i32 8)
  %z5 = zext i16 %v5 to i32
  store i32 %z5, ptr addrspace(1) %p5, align 4
  %p6 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 6
  %v6 = tail call i16 @air.extract_bits.s.i16(i16 -21555, i32 4, i32 8)
  %z6 = zext i16 %v6 to i32
  store i32 %z6, ptr addrspace(1) %p6, align 4
  %p7 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 7
  %v7 = tail call i16 @air.insert_bits.u.i16(i16 -1, i16 0, i32 4, i32 8)
  %z7 = zext i16 %v7 to i32
  store i32 %z7, ptr addrspace(1) %p7, align 4
  ret void
}

define void @bits_want(ptr addrspace(1) %out) local_unnamed_addr {
  %p0 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 0
  store i32 9, ptr addrspace(1) %p0, align 4
  %p1 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 1
  store i32 8, ptr addrspace(1) %p1, align 4
  %p2 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 2
  store i32 8, ptr addrspace(1) %p2, align 4
  %p3 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 3
  store i32 16, ptr addrspace(1) %p3, align 4
  %p4 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 4
  store i32 32768, ptr addrspace(1) %p4, align 4
  %p5 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 5
  store i32 188, ptr addrspace(1) %p5, align 4
  %p6 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 6
  store i32 65468, ptr addrspace(1) %p6, align 4
  %p7 = getelementptr inbounds i32, ptr addrspace(1) %out, i32 7
  store i32 61455, ptr addrspace(1) %p7, align 4
  ret void
}

define void @units(ptr addrspace(1) %out, ptr addrspace(3) %tg, <2 x i16> %gid) local_unnamed_addr {
  %yx = shufflevector <2 x i16> %gid, <2 x i16> poison, <2 x i32> <i32 1, i32 0>
  %y = shufflevector <2 x i16> %gid, <2 x i16> poison, <2 x i32> <i32 1, i32 1>
  %a = add <2 x i16> %yx, %y
  %b = sub <2 x i16> %yx, <i16 7, i16 7>
  %c = mul <2 x i16> %a, %b
  %d = add <2 x i16> %c, %yx
  %w = bitcast <2 x i16> %d to i32
  %t1 = getelementptr inbounds i32, ptr addrspace(3) %tg, i32 1
  %t2 = getelementptr inbounds i32, ptr addrspace(3) %tg, i32 2
  %r0 = tail call i32 @air.atomic.local.add.u.i32(ptr addrspace(3) %tg, i32 %w, i32 0, i32 1, i32 0, i1 false)
  %r1 = tail call i32 @air.atomic.local.add.u.i32(ptr addrspace(3) %t1, i32 %r0, i32 0, i32 1, i32 0, i1 false)
  %r2 = tail call i32 @air.atomic.local.add.u.i32(ptr addrspace(3) %t2, i32 %r1, i32 0, i32 1, i32 0, i1 false)
  %s = add i32 %r2, %w
  store i32 %s, ptr addrspace(1) %out, align 4
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2, !3, !4, !5, !6}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @layer_got, !7, !8}
!3 = !{ptr @layer_want, !7, !8}
!4 = !{ptr @bits_got, !7, !9}
!5 = !{ptr @bits_want, !7, !9}
!6 = !{ptr @units, !7, !10}
!7 = !{}
!8 = !{!11, !12, !13, !14}
!9 = !{!11}
!10 = !{!11, !15, !16}
!11 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!12 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float2", !"air.arg_name", !"in"}
!13 = !{i32 2, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"tex"}
!14 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
!15 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 3, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"tg"}
!16 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"ushort2", !"air.arg_name", !"gid"}
