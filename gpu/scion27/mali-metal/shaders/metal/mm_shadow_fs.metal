// SPDX-License-Identifier: MIT
// mm_shadow_fs: a depth texture compared (a shadow map's use) and a stencil read.
//   xcrun metal -std=metal3.2 -x metal -c -o mm_shadow_fs.air - < mm_shadow_fs.metal   (from stdin: no path inside)
#include <metal_stdlib>
using namespace metal;
struct In {
   float4 position [[position]];
   float2 uv;
};
fragment float4 mm_shadow_fs(In in [[stage_in]], depth2d<float> d [[texture(0)]], texture2d<uint> st [[texture(1)]])
{
   constexpr sampler cmp(filter::linear, compare_func::less);
   return float4(d.sample_compare(cmp, in.uv, 0.5), d.sample(sampler(filter::nearest), in.uv),
                 float(st.read(uint2(in.position.xy)).x), 1);
}
