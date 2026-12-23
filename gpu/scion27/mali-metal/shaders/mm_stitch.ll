; mm_stitch: visible functions for a stitched kernel, in the shapes CoreImage's have: an early out, a position, a struct
; of a texture, a sampler and a buffer's address handed from one node to the next, a write -- what a compiler emits for
;
;     [[visible]] bool st_out(uint2 p, uint2 size) { return any(p >= size); }
;     struct src { texture2d<float> t; sampler s; constant float4 *m; };
;     [[visible]] src st_src(texture2d<float> t, sampler s, constant float4 *m) { return { t, s, m }; }
;     [[visible]] float4 st_read(src s, float4 k, uint2 p) { return s.t.sample(s.s, float2(p) * s.m->xy) * k; }
;     [[visible]] void st_write(texture2d<float, access::write> o, float4 c, uint2 p) { o.write(c, p); }
;
; Hand-written, ours, MIT: only the SHAPE of the metadata is Apple's convention.
source_filename = "mm_stitch"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

%struct._texture_2d_t = type opaque
%struct._sampler_t = type opaque
%struct.src = type { ptr addrspace(1), ptr addrspace(2), ptr addrspace(2) }

define i1 @st_out(<2 x i32> %p, <2 x i32> %size) local_unnamed_addr {
  %c = icmp uge <2 x i32> %p, %size
  %x = extractelement <2 x i1> %c, i32 0
  %y = extractelement <2 x i1> %c, i32 1
  %r = or i1 %x, %y
  ret i1 %r
}

define %struct.src @st_src(ptr addrspace(1) %t, ptr addrspace(2) %s, ptr addrspace(2) %m) local_unnamed_addr {
  %a = insertvalue %struct.src poison, ptr addrspace(1) %t, 0
  %b = insertvalue %struct.src %a, ptr addrspace(2) %s, 1
  %c = insertvalue %struct.src %b, ptr addrspace(2) %m, 2
  ret %struct.src %c
}

declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)
declare <2 x float> @air.convert.f.v2f32.u.v2i32(<2 x i32>)
declare void @air.write_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, <4 x float>, i32, i32)

define <4 x float> @st_read(ptr addrspace(1) %t, ptr addrspace(2) %s, ptr addrspace(2) %m, <4 x float> %k, <2 x i32> %p) local_unnamed_addr {
  %f = tail call <2 x float> @air.convert.f.v2f32.u.v2i32(<2 x i32> %p)
  %row = load <4 x float>, ptr addrspace(2) %m, align 16
  %sc = shufflevector <4 x float> %row, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %uv = fmul <2 x float> %f, %sc
  %r = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %s, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c = extractvalue { <4 x float>, i8 } %r, 0
  %o = fmul <4 x float> %c, %k
  ret <4 x float> %o
}

define void @st_write(ptr addrspace(1) %o, <4 x float> %c, <2 x i32> %p) local_unnamed_addr {
  tail call void @air.write_texture_2d.v4f32(ptr addrspace(1) %o, <2 x i32> %p, <4 x float> %c, i32 0, i32 0)
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.visible = !{!2, !3, !4, !5}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @st_out, !10, !11, !20}
!3 = !{ptr @st_src, !10, !12, !21}
!4 = !{ptr @st_read, !10, !13, !22}
!5 = !{ptr @st_write, !10, !14, !23}
!10 = !{}
!11 = !{!30, !31}
!12 = !{!32, !33, !34}
!13 = !{!32, !33, !34, !35, !36}
!14 = !{!37, !38, !39}
!20 = !{!"air.stitching_info", null, !50, !50}
!21 = !{!"air.stitching_info", null, !51, !52, !53}
!22 = !{!"air.stitching_info", null, !54, !55, !50}
!23 = !{!"air.stitching_info", null, !56, !55, !50}
!30 = !{i32 0, !"air.visible_input", !"air.arg_type_name", !"uint2", !"air.arg_name", !"p"}
!31 = !{i32 1, !"air.visible_input", !"air.arg_type_name", !"uint2", !"air.arg_name", !"size"}
!32 = !{i32 0, !"air.visible_input", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!33 = !{i32 1, !"air.visible_input", !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!34 = !{i32 2, !"air.visible_input", !"air.arg_type_name", !"float4", !"air.arg_name", !"m"}
!35 = !{i32 3, !"air.visible_input", !"air.arg_type_name", !"float4", !"air.arg_name", !"k"}
!36 = !{i32 4, !"air.visible_input", !"air.arg_type_name", !"uint2", !"air.arg_name", !"p"}
!37 = !{i32 0, !"air.visible_input", !"air.arg_type_name", !"texture2d<float, write>", !"air.arg_name", !"o"}
!38 = !{i32 1, !"air.visible_input", !"air.arg_type_name", !"float4", !"air.arg_name", !"c"}
!39 = !{i32 2, !"air.visible_input", !"air.arg_type_name", !"uint2", !"air.arg_name", !"p"}
!50 = !{!"air.stitching_argument", !60, !"p"}
!51 = !{!"air.stitching_argument", !61, !"t"}
!52 = !{!"air.stitching_argument", !62, !"s"}
!53 = !{!"air.stitching_argument", !63, !"m"}
!54 = !{!"air.stitching_argument", !64, !"s"}
!55 = !{!"air.stitching_argument", !65, !"c"}
!56 = !{!"air.stitching_argument", !66, !"o"}
!60 = !{!"air.stitching_type", !70}
!61 = !{!"air.stitching_type", !71}
!62 = !{!"air.stitching_type", !72}
!63 = !{!"air.stitching_type", !73}
!64 = !{!"air.stitching_type", !74}
!65 = !{!"air.stitching_type", !75}
!66 = !{!"air.stitching_type", !76}
!70 = !{!"air.vector_type", i32 8, i32 8, null, !80, i32 2}
!71 = !{!"air.texture_2d_type", i32 8, i32 8, null, !81, !"sample"}
!72 = !{!"air.sampler_type", i32 8, i32 8, null}
!73 = !{!"air.lvalue_reference_type", i32 8, i32 8, null, !75}
!74 = !{!"air.struct_type", i32 24, i32 8, null, !"src", !82}
!75 = !{!"air.vector_type", i32 16, i32 16, null, !81, i32 4}
!76 = !{!"air.texture_2d_type", i32 8, i32 8, null, !81, !"write"}
!80 = !{!"air.uint_type", i32 4, i32 4, null}
!81 = !{!"air.float_type", i32 4, i32 4, null}
!82 = !{!83, !84, !85}
!83 = !{!"air.record_field", i32 0, i32 8, !71, !"t", null}
!84 = !{!"air.record_field", i32 8, i32 8, !72, !"s", null}
!85 = !{!"air.record_field", i32 16, i32 8, !73, !"m", null}
