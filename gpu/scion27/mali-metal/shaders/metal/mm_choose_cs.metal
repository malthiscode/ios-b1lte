// SPDX-License-Identifier: MIT
// mm_choose_cs: what no hand-written .ll can carry, because LLVM's assembler no longer writes typed pointers: functions
// called out of a table, with sincos's second result, and textures bound at program scope, one of them chosen by a pixel.
//   xcrun metal -std=metal3.2 -x metal -c -o mm_choose_cs.air - < mm_choose_cs.metal   (from stdin: no path inside)
// Without -DARGUMENTS the textures are program-scope; with it, arguments: the form Apple's own compiler runs on macOS.
#include <metal_stdlib>
using namespace metal;
constexpr sampler near(coord::normalized, address::clamp_to_edge, filter::nearest);
#ifndef ARGUMENTS
constant texture2d<float> lut0 [[texture(1)]];
constant texture2d<float> lut1 [[texture(2)]];
#define ARGS
#else
#define ARGS , texture2d<float> lut0 [[texture(1)]], texture2d<float> lut1 [[texture(2)]]
#endif
struct Mat { float3 c; float k; };
typedef Mat (*fn)(float3, constant float4 *, texture2d<float>, float2);
[[clang::noinline]] static Mat a(float3 p, constant float4 *u, texture2d<float> t, float2 q) { return {t.sample(near, q, level(0)).rgb + p, u[1].x}; }
[[clang::noinline]] static Mat b(float3 p, constant float4 *u, texture2d<float> t, float2 q) { return {p * 2, q.x}; }
[[clang::noinline]] static Mat c(float3 p, constant float4 *u, texture2d<float> t, float2 q) { Mat m = {p.zyx, 0}; for (int i = 0; i < 3; i++) m.k += p[i] * i; return m; }
[[clang::noinline]] static Mat d(float3 p, constant float4 *u, texture2d<float> t, float2 q) { return {fract(p * 7), u[2].y}; }
[[clang::noinline]] static float3 use(uint2 p, constant float4 *u, texture2d<float> t, thread fn *table, float2 q)
{
   float cs; float s = sincos(q.x * 6, cs);
   Mat m = table[(p.x / 4 + p.y) & 3](float3(q, s), u, t, q);
   Mat n = table[(p.y / 8) & 3](m.c, u, t, q.yx);
   return n.c * cs + m.k + n.k;
}
kernel void mm_choose_cs(texture2d<float, access::write> out [[texture(0)]], constant float4 *u [[buffer(0)]],
                  uint2 p [[thread_position_in_grid]], uint2 g [[threads_per_grid]] ARGS)
{
   fn table[4] = {a, b, c, d};
   float2 q = (float2(p) + 0.5) / 64;
   float3 r = use(p, u, lut0, table, q);
   texture2d<float> t = r.x < 0.5 ? lut0 : lut1;
   out.write(float4(r, t.sample(near, q.yx, level(0)).w), p);
}
