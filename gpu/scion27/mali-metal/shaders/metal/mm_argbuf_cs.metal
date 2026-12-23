// SPDX-License-Identifier: MIT
// mm_argbuf_cs: a texture read out of an argument buffer, which no encoder fills yet: refused by name.
//   xcrun metal -std=metal3.2 -x metal -c -o mm_argbuf_cs.air - < mm_argbuf_cs.metal   (from stdin: no path inside)
#include <metal_stdlib>
using namespace metal;
struct Set {
   texture2d<float> t [[id(0)]];
   sampler s [[id(1)]];
};
kernel void mm_argbuf_cs(constant Set &set [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
   out[i] = set.t.sample(set.s, float2(i, 0), level(0));
}
