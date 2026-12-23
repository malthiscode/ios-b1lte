// SPDX-License-Identifier: MIT
// mm_vtex_vs: a vertex function that samples texture 1 (with sampler 0 and one of its own) and asks for its size, as
// VectorKit's terrain functions do.
//   xcrun metal -std=metal3.2 -x metal -c -o mm_vtex_vs.air - < mm_vtex_vs.metal   (from stdin: no path inside)
#include <metal_stdlib>
using namespace metal;
struct Out {
   float4 position [[position]];
   float2 uv;
};
vertex Out mm_vtex_vs(uint v [[vertex_id]], texture2d<float> t [[texture(1)]], sampler s [[sampler(0)]])
{
   constexpr sampler own(filter::nearest);
   const float2 uv = float2(v & 1, v >> 1);
   const float4 h = t.sample(s, uv, level(0)) + t.sample(own, uv);
   return {float4(uv * 2 - 1, h.x / t.get_width(), 1), uv};
}
