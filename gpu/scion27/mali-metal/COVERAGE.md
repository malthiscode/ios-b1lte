# What mali-metal announces and what it does

As of 23 December 2026. "Test" names the host test in `tests/`; a host test decodes the job the driver wrote, it draws
nothing. "Phone" means seen on the Galaxy S10+. Everything refused has a log line `mali-metal: not supported: ...`.

## Announced, and done

| Metal | Limit or detail | Test | Phone |
|---|---|---|---|
| Colour attachments | 8 (`maxColorAttachments`), 2D, a slice, a cube face, a plane of a 3D texture | test_objects, test_n8 | yes |
| Memoryless targets, `[[color(n)]]` | `supportsMemorylessRenderTargets`, `isFramebufferReadSupported` | test_objects, test_encoder | yes |
| Samples | 1, 2 and 4; 2 are drawn as 4 (Bifrost has 1, 4, 8, 16) | test_encoder, test_objects | 2: iOS 27 posters |
| Resolve; store and resolve | averaged by the GPU, formats it can average; the second takes a pass more | test_encoder, test_objects | resolve only |
| Alpha to coverage, alpha to one | several samples only; alpha to one not with a blend shader | test_encoder | no |
| Blending | all of Metal's factors and operations | test_encoder | yes |
| Depth, stencil | Depth16Unorm, Depth32Float, Stencil8 and both; cleared, loaded, stored, sampled, compared, copied, viewed (X32_Stencil8) | test_n8, test_encoder, test_m3 | in the tile buffer only |
| Depth bias, visibility results | counting: every sample | test_m3 | no |
| Pipelines without a fragment function | | test_m3 | no |
| Textures | 1D, 2D, arrays (2048), cubes and their arrays, 3D (2048 a side), 16384 a side, levels, views, swizzle | test_n8, test_n71 | yes |
| ASTC (2D), YCbCr over an IOSurface, extended range | | test_n11, test_n11_xr | yes |
| Textures a function takes as an array, at a computed index | read only | test_compute | Photos |
| Textures and samplers in a vertex function | 16 of each, its own tables | test_n8 | no; MapKit's snapshots ask |
| Clip distances | up to 8, dropped pixel by pixel in the fragment function: no smoothed edge with several samples | test_n8 | no; 19 vertex functions of VectorKit |
| Buffers, `setBytes`, no-copy buffers | 31 a stage; constant buffers of up to 64 KiB | test_objects, test_drm | yes |
| Vertex descriptor | 8 attributes, 4 buffers, per vertex | test_encoder, test_objects | yes |
| Kernels | 256 threads a group, one threadgroup buffer of 32 KiB, texture writes | test_compute | yes |
| Indirect draws and dispatches | the arguments are read once the passes before are done: such a pass waits for them | test_n8 | no; nobody seen asking |
| Heaps, events, fences, purgeable state, mipmaps, blits | | test_m3, test_n8, test_objects | yes |
| Stitched functions, linked functions (render) | | test_n5 | yes |
| Function constants, binary archives | archives hold nothing: every look-up misses | test_n5, test_m3 | yes |

## Announced through a GPU family, and refused

`supportsFamily:` says Apple1 to Apple3 and Common1 to Common2, because the system takes its only working paths through
them (Core Image needs Apple2; QuartzCore splits its frames without Apple3). What those families have and we refuse:

| Metal | What happens | Who asks here |
|---|---|---|
| Depth or stencil resolved; Depth32Float_Stencil8 to or from a buffer | pass or copy refused | nobody seen |
| Argument buffers (tier 1 is Metal's least answer) | no encoder is made, logged; a function that reads one is refused | 4 functions of ClothPhysics, Vista and Metal's debug tools |
| Per-instance vertex attributes, more than 8 attributes or 4 vertex buffers | refused | nobody seen |
| Passes of several layers, several viewports | refused | nobody seen |
| Constant buffers past 64 KiB | refused | functions of the system's libraries, none seen on the phone |
| A second threadgroup buffer | refused | the same |
| Float formats resolved | refused where the GPU cannot average | nobody seen |
| 1D texture arrays, PVRTC, ETC2 | refused | nobody seen |

## Not announced, and refused

| Metal | Answer we give |
|---|---|
| Tile shaders, imageblocks | `supportsTileShaders`, `supportsImageBlocks` no; a function that only touches tile memory behind a false function constant is made (test_n8) |
| SIMD-group functions | `supportsSIMDGroup`, `supportsSIMDReduction`, `supportsSIMDShuffleAndFill` no |
| Tessellation, ray tracing, mesh shaders, amplification | families above, or a count of 0 or 1 |
| Raster order groups, programmable sample positions | no |
| Textures read and written in one function | tier none |
| Non-uniform threadgroups | families from Apple4 on |
| Rasterization rate maps | no |

## The six host tests that fail

`test_n5` 1371 and 1454 compare with cache entries of the Mali-G72 build. `test_n8` (one), `test_n9` (one) and
`test_n11_xr` (two) expect the refusals and row pitches of Bifrost v6. All six were written for that GPU; that none of
them shows a fault on v7 is read from their messages, not proven.
