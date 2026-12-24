// SPDX-License-Identifier: MIT
// mm_tile_fs: a fragment function that reads and writes tile memory when function constant 0 says so, as VectorKit's
// Circle::circle_fragment. Without it, an ordinary function.
//   xcrun metal -std=metal3.2 -x metal -c -o mm_tile_fs.air - < mm_tile_fs.metal   (from stdin: no path inside)
#include <metal_stdlib>
using namespace metal;
constant bool tile [[function_constant(0)]];
struct View {
   float depth [[raster_order_group(0)]];
   half4 colour [[raster_order_group(0)]];
};
struct Out {
   half4 colour [[color(0)]];
   View view [[imageblock_data, function_constant(tile)]];
};
fragment Out mm_tile_fs(float4 p [[position]], View view [[imageblock_data, function_constant(tile)]])
{
   Out o;
   o.colour = half4(p);
   if (tile) {
      o.view = view;
      o.view.colour += o.colour;
   }
   return o;
}
