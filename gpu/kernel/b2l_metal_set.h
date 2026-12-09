/* SPDX-License-Identifier: BSD-2-Clause
 * The Metal set the kernel publishes and names (scripts/build-metal-scion.sh V=...): bump both together, or the old
 * plug-in stays loaded. Only #defines.
 */
#ifndef _PEXPERT_ARM64_B2L_METAL_SET_H
#define _PEXPERT_ARM64_B2L_METAL_SET_H
#define B2L_METAL_SET     "b2l-metal-v181"   /* its SYSTEM directory, and /usr/local/lib/<set> on iOS */
#define B2L_METAL_PLUGIN  "B2LMetalv181"     /* MetalPluginName, /System/Library/Extensions/<plugin>.bundle */
#endif
