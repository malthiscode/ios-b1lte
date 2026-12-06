# macOS 27 dual boot: status

**Experimental, builds B1L-0386..0472.** The same B2L XNU tree is also built with `PLATFORM=MacOSX` and boots macOS 27.2 (26B123) from its own HFS slice of USERDATA. iOS 26 stays on the same phone. The approach follows ios-guacamole's `macos27` branch (OnePlus 7 Pro); the plan and the steps M0..M9 are in [dual-boot.md](dual-boot.md) (French).

## What exists
- **Boot menu** (B1L-0386, `uefi/XnuLoader`): two kernels in BOOT, iOS 26 or macOS 27. The default OS is chosen at build time (`b1l-build.sh --default-os=macos|ios`, B1L-0395).
- **Root** (B1L-0387): `macos27-root.sparseimage`, journaled HFSX `B2LMACROOT`, 64 GiB written at 64..128 GiB of USERDATA; the kernel finds it through the `rd=` slice selector (`b2l_ufs_root_slice`, `tests/test-ufs-aux.c`).
- **Signature checks**: the dyld cache's signature check is bypassed as on guacamole; a code-signature blob is still attached so that `csops` answers (B1L-0428/0430).
- **Login**: a local account logs in automatically without a Secure Enclave (OpenDirectory `PlistFile` patched, B1L-0461/0462). What is turned off and why: [disabled-features.md](disabled-features.md) (French).
- **Display and input**: WindowServer runs on the Mali through the same Metal driver as iOS (macOS build `scripts/build-metal-macos.sh`, B1L-0422..0471); touch drives the pointer (`B2LHID.cpp`, B1L-0467..0470); the kernel can draw the pointer layer itself (`sysctl kern.b2l_fb_cursor=1`, off by default, B1L-0472).
- GPU plan for macOS: [gpu-plan.md](gpu-plan.md) (French).

## Not known / not done
- No build notes were written for B1L-0388..0472: what works on the desktop at 0472 is not recorded beyond the logs.
- Builds after the refactor (B1L-0473..) were tested on iOS only; the macOS kernel and its Metal set were not rebuilt.
- No Wi-Fi, audio, battery or brightness under macOS; no Mac identity; Android is not chained.
