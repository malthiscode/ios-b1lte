// SPDX-License-Identifier: MIT
// mm_handles_cs: an argument that is an array of textures, copied into a local struct and read at an index the thread
// computes, as Photos' fragment_main has it (Tungsten).
//   xcrun metal -std=metal3.2 -x metal -c -o mm_handles_cs.air - < mm_handles_cs.metal   (from stdin: no path inside)
// With -DCALLED (mm_handles_called_cs.air) the function that steps through the context is a call, and refused: what it
// changes there does not come back to its caller.
#include <metal_stdlib>
using namespace metal;
constexpr sampler near(coord::normalized, address::clamp_to_edge, filter::nearest);
struct Context {
   constant float4 *u;
   uint next;
   array<texture2d<float>, 3> t;
};
#ifdef CALLED
#define STEP [[clang::noinline]]
#else
#define STEP [[clang::always_inline]]
#endif
STEP static float4 step(thread Context &c, float2 q) { return c.t[c.next++].sample(near, q, level(0)) * *c.u++; }
kernel void mm_handles_cs(texture2d<float, access::write> out [[texture(0)]], array<texture2d<float>, 3> t [[texture(1)]],
                          constant float4 *u [[buffer(0)]], uint2 p [[thread_position_in_grid]])
{
   Context c = {u, p.x % 2, t};
   float2 q = (float2(p) + 0.5) / 64;
   float4 r = step(c, q);
   r += step(c, q.yx);
   out.write(r - t[p.y % 3].sample(near, q * 0.5, level(0)), p);
}
