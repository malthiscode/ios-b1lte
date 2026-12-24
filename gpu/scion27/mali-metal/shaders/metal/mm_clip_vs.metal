// SPDX-License-Identifier: MIT
// mm_clip_vs: a vertex function with six clip distances, as VectorKit's Flyover functions.
//   xcrun metal -std=metal3.2 -x metal -c -o mm_clip_vs.air - < mm_clip_vs.metal   (from stdin: no path inside)
#include <metal_stdlib>
using namespace metal;
struct Out {
   float4 position [[position]];
   float clip [[clip_distance]] [6];
};
vertex Out mm_clip_vs(uint v [[vertex_id]])
{
   const float2 uv = float2(v & 1, v >> 1);
   Out o;
   o.position = float4(uv * 2 - 1, 0, 1);
   for (int i = 0; i < 6; i++)
      o.clip[i] = uv.x - 0.1 * i;
   return o;
}
