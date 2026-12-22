// Kernels that write textures, for mmtest's texw: xcrun metal -std=metal3.0 -target air64-apple-ios16.0 -o mm_texw.metallib
// SPDX-License-Identifier: MIT
#include <metal_stdlib>
using namespace metal;

kernel void texw_fill(texture2d<half, access::write> out [[texture(0)]], uint2 p [[thread_position_in_grid]])
{
   out.write(half4(half(p.x & 255) / 255, half(p.y & 255) / 255, half((p.x ^ p.y) & 255) / 255, 1), p);
}

// a read of what the dispatch before wrote, another format, the size asked of both textures
kernel void texw_copy(texture2d<float, access::read> in [[texture(0)]], texture2d<float, access::write> out [[texture(3)]],
                      uint2 p [[thread_position_in_grid]])
{
   if (p.x < min(in.get_width(), out.get_width()) && p.y < min(in.get_height(), out.get_height()))
      out.write(in.read(p).bgra, p);
}

// texture(1) read and written in place: the pixel's number, added to what is there
kernel void texw_add(texture2d<uint, access::read_write> t [[texture(1)]], uint2 p [[thread_position_in_grid]])
{
   t.write(t.read(p) + p.y * t.get_width() + p.x, p);
}
