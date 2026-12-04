# Migration : où sont passés mes fichiers

Ce fichier est mis à jour à chaque déplacement. Le plan d'ensemble est dans `analysis/REFACTOR_PLAN.md` §3.

## Arborescence par thème (commits 4cbff28 « git mv » pur, puis 311bab3 chemins)

Le noyau assemblé (`xnu/`) n'a pas changé : `srctree.py kernel verify` donne le même arbre avant et après.
`kernel/places` dit où chaque dossier de thème, ou fichier isolé, arrive dans xnu.

| Ancien | Nouveau |
|---|---|
| `xnu-overlay/` (cœur du noyau : AMFI, sandbox, exec, HFS, pthread, crypto, arm64e, diag…) | `kernel/overlay/` (même disposition que xnu) |
| `xnu-overlay/iokit/Kernel/arm/B2L{CPU,PlatformExpert,ACPM,Thermal,Watchdog,Perf,MemoryIO}*`, `b2l_rtc.h`, `pexpert/…/B2L.h`, `b2l_ram.h`, `b2l_gic_target.h`, `b2l_cpu_affinity.h` | `platform/s10/kernel/` |
| `xnu-overlay/bsd/dev/b2l_ufs_*` | `drivers/ufs/` |
| `xnu-overlay/bsd/dev/{b2l_exynos9820_usb,b2l_usb_*,redwood_dwc3,redwood_usb_*}`, `B2LUsb.h` | `drivers/usb/` |
| `xnu-overlay/bsd/dev/b2l_hakios_*`, `b2l_wpa.c`, `bsd/sys/{b2l_wpa,hakios.net,hakios.sta}.h`, `B2LWifi.cpp`, `B2LHakiosWLAN.cpp` | `drivers/wifi/` |
| `B2LBluetooth.cpp`, `B2LAudio.h`, `B2LBattery.h`, `B2LHaptic.h`, `B2LPanel.h` | `drivers/{bluetooth,audio,battery,haptic,display}/` |
| `B2LInput.cpp`, `B2LSecTsParser.*`, `bsd/sys/redwood_input.h`, `iokit/Kernel/arm/hid/` | `drivers/input/` (et `drivers/input/hid/`) |
| `B2LMedia.cpp`, `B2LM2Scaler.cpp`, `bsd/dev/b2l_scaler.c` | `drivers/media/` |
| `B2LKeyStore.cpp`, `b2l_aks_core.*` | `drivers/keystore/` |
| `B2LMali*`, `B2LMetalAccel.cpp`, `B2LSurface.*`, `B2LFramebuffer.cpp`, `B2LBlit.h`, `bsd/dev/b2l_mali_core.c`, `hakios.mali_va.h` | `gpu/kernel/` |
| `uefi/` (`B2LXnuPkg.dsc`, `XnuLoader/`, `BootSurvey/`) | `boot/xnuloader/` |
| `common/cache` | `kernel/cache/` |
| `common/smp`, `common/memory` | `platform/s10/smp/`, `platform/s10/memory/` |
| `xnu-overlay/pexpert/pexpert/arm64/b2l_ram_ranges.h` (copie identique) | supprimé : `platform/s10/memory/b2l_ram_ranges.h` est placé dans xnu |
| `userspace/metal/` | `gpu/metal/` |
| `userspace/mesa/hakios-drm/`, `b2l-bicomp.c` | `gpu/mesa/hakios-drm/`, `gpu/mesa/b2l-bicomp.c` |
| `userspace/{b2l_eagl_app.m,b2l_accel_gles.c,graphics-compat.m}` | `gpu/gles/` |
| autres fichiers de `userspace/` | `userland/` |
| `userspace/mesa/air-b2l/apply.py` | supprimé : `gpu/mesa` (UPSTREAM + places + patches) |
| `userspace/wallpaper/` | `config/local/wallpaper.jpg` (ignoré, D3) |

Les tests qui prenaient un dossier entier de l'ancien overlay (`-I`, `arm=…`) lisent maintenant l'arbre assemblé `xnu/`.
Les anciennes notes de build (`docs/build-*.md`) gardent les anciens chemins : ce sont des archives.

## Noyau : `patches/NNNN-*.patch` et `scripts/prepare-xnu.sh` → `kernel/` (commit ec41e72)

- `scripts/prepare-xnu.sh` et `scripts/apply-board-patches.py` sont remplacés par `tools/srctree.py kernel assemble`.
- Les 73 patches numérotés sont remplacés par une série de patches par thème (`kernel/patches/series`). Chaque patch
  par thème est le diff réel, contre Apple, des fichiers de son thème. Pour un ancien patch, le tableau donne les
  patches qui portent aujourd'hui ses changements de fichiers Apple. Les fichiers neufs qu'il créait sont dans
  `xnu-overlay/`, au même chemin que dans xnu.
- Un ancien patch se relit avec `git show snapshot/pre-refactor-2026-12-04:patches/<nom>`.

| Ancien patch | Changements aujourd'hui dans |
|---|---|
| `patches/0001-b2l-machine-and-local-dependencies.patch` | `kernel/patches/arm64e.patch`, `kernel/patches/build.patch`, `kernel/patches/codesign.patch`, `kernel/patches/crypto.patch`, `kernel/patches/filesystem.patch`, `kernel/patches/ipc-diag.patch`, `kernel/patches/memory.patch`, `kernel/patches/platform.patch` |
| `patches/0002-b2l-builtin-hfs-root.patch` | `kernel/patches/build.patch`, `kernel/patches/filesystem.patch`, `kernel/patches/ipc-diag.patch` |
| `patches/0003-b2l-hfs-md5.patch` | `kernel/patches/build.patch`, `kernel/patches/crypto.patch` |
| `patches/0004-b2l-unavailable-amfi-entitlements.patch` | `kernel/patches/codesign.patch`, `kernel/patches/filesystem.patch` |
| `patches/0005-b2l-userdata-root.patch` | `kernel/patches/filesystem.patch` |
| `patches/0006-b2l-arm64e-compat.patch` | `kernel/patches/arm64e.patch`, `kernel/patches/build.patch`, `kernel/patches/codesign.patch` |
| `patches/0007-b2l-disable-signature-enforcement.patch` | `kernel/patches/codesign.patch` |
| `patches/0008-b2l-userspace-progress-trace.patch` | `kernel/patches/arm64e.patch`, `kernel/patches/codesign.patch`, `kernel/patches/ipc-diag.patch` |
| `patches/0009-b2l-first-compat-trap-stages.patch` | `kernel/patches/arm64e.patch` |
| `patches/0010-b2l-scalar-instruction-fetch.patch` | `kernel/patches/arm64e.patch` |
| `patches/0011-b2l-native-pan-copyio.patch` | `kernel/patches/arm64e.patch` |
| `patches/0012-b2l-unsigned-shared-cache.patch` | `kernel/patches/arm64e.patch`, `kernel/patches/codesign.patch` |
| `patches/0013-b2l-unsigned-executable-boothash.patch` | `kernel/patches/codesign.patch` |
| `patches/0014-b2l-arm64e-dyld-page-fixups.patch` | `kernel/patches/arm64e.patch` |
| `patches/0015-b2l-sandbox-container-query.patch` | `kernel/patches/sandbox.patch` |
| `patches/0016-b2l-registered-sandbox-policy.patch` | `kernel/patches/build.patch`, `kernel/patches/filesystem.patch` |
| `patches/0017-b2l-development-amfi-metadata.patch` | `kernel/patches/build.patch`, `kernel/patches/codesign.patch`, `kernel/patches/filesystem.patch` |
| `patches/0018-b2l-prelockdown-policy-registration.patch` | `kernel/patches/filesystem.patch`, `kernel/patches/sandbox.patch` |
| `patches/0019-b2l-unsigned-code-identity.patch` | `kernel/patches/codesign.patch` |
| `patches/0020-b2l-volatile-development-keystore.patch` | `kernel/patches/build.patch`, `kernel/patches/platform.patch` |
| `patches/0021-b2l-persistent-system-log.patch` | `kernel/patches/build.patch` |
| `patches/0022-b2l-two-core-startup.patch` | `kernel/patches/platform.patch` |
| `patches/0023-b2l-automatic-native-cache.patch` | `kernel/patches/build.patch`, `kernel/patches/filesystem.patch`, `kernel/patches/platform.patch` |
| `patches/0024-b2l-bounded-crash-backtrace.patch` | `kernel/patches/ipc-diag.patch` |
| `patches/0025-b2l-platform-status-and-watchdog.patch` | `kernel/patches/build.patch`, `kernel/patches/codesign.patch`, `kernel/patches/platform.patch` |
| `patches/0026-b2l-persona-manifest-bootstrap.patch` | `kernel/patches/build.patch`, `kernel/patches/filesystem.patch` |
| `patches/0027-b2l-der-entitlement-query.patch` | `kernel/patches/codesign.patch`, `kernel/patches/ipc-diag.patch` |
| `patches/0028-b2l-smp-startup-diagnostics.patch` | `kernel/patches/platform.patch` |
| `patches/0029-b2l-ordered-cpu-registration.patch` | `kernel/patches/platform.patch` |
| `patches/0030-b2l-cpu-startup-context.patch` | `kernel/patches/build.patch`, `kernel/patches/platform.patch` |
| `patches/0031-b2l-first-secondary-panic.patch` | `kernel/patches/build.patch`, `kernel/patches/platform.patch` |
| `patches/0032-b2l-reject-secondary-affinity-alias.patch` | `kernel/patches/arm64e.patch`, `kernel/patches/platform.patch` |
| `patches/0033-b2l-el1-affinity-translation.patch` | `kernel/patches/platform.patch` |
| `patches/0034-b2l-cdhash-metadata-query.patch` | `kernel/patches/codesign.patch` |
| `patches/0035-b2l-service-fault-detail.patch` | `kernel/patches/ipc-diag.patch` |
| `patches/0036-b2l-signature-presence-status.patch` | `kernel/patches/codesign.patch` |
| `patches/0037-b2l-hfs-regular-file-swap.patch` | `kernel/patches/filesystem.patch` |
| `patches/0038-b2l-owned-entitlement-query-bridges.patch` | `kernel/patches/codesign.patch` |
| `patches/0039-b2l-surface-framebuffer-hid-services.patch` | `kernel/patches/build.patch`, `kernel/patches/platform.patch` |
| `patches/0040-b2l-physical-gpio-touch-input.patch` | `kernel/patches/build.patch`, `kernel/patches/platform.patch` |
| `patches/0041-b2l-container-query-diagnostics.patch` | `kernel/patches/codesign.patch` |
| `patches/0042-b2l-targeted-ipc-wait-diagnostics.patch` | `kernel/patches/build.patch`, `kernel/patches/ipc-diag.patch` |
| `patches/0043-b2l-ipc-copyout-and-right-lifetime.patch` | `kernel/patches/ipc-diag.patch` |
| `patches/0044-b2l-service-exception-diagnostics.patch` | `kernel/patches/ipc-diag.patch` |
| `patches/0045-b2l-mach-provenance-diagnostics.patch` | `kernel/patches/ipc-diag.patch` |
| `patches/0046-b2l-anonymous-forward-connection-label.patch` | `kernel/patches/build.patch`, `kernel/patches/ipc-diag.patch` |
| `patches/0047-b2l-null-safe-debugger-entry.patch` | `kernel/patches/ipc-diag.patch` |
| `patches/0048-b2l-pinned-extension-cache-service.patch` | `kernel/patches/build.patch`, `kernel/patches/platform.patch` |
| `patches/0049-b2l-eight-cpu-m4-trial.patch` | `kernel/patches/build.patch`, `kernel/patches/platform.patch` |
| `patches/0050-b2l-m4-measured-identity.patch` | `kernel/patches/platform.patch` |
| `patches/0051-b2l-explicit-generic-cpu-target.patch` | `kernel/patches/build.patch` |
| `patches/0052-b2l-exact-detached-cache-admission.patch` | `kernel/patches/codesign.patch` |
| `patches/0053-b2l-three-tier-edge-scheduler.patch` | `kernel/patches/platform.patch`, `kernel/patches/scheduler.patch` |
| `patches/0054-b2l-isolate-storage-scheduling-group.patch` | `kernel/patches/scheduler.patch` |
| `patches/0055-b2l-discontiguous-owned-ram.patch` | `kernel/patches/build.patch`, `kernel/patches/memory.patch` |
| `patches/0056-b2l-scalar-pacga-siphash.patch` | `kernel/patches/build.patch` |
| `patches/0057-b2l-scoped-coregraphics-backtrace.patch` | `kernel/patches/codesign.patch` |
| `patches/0058-b2l-owned-launch-cache.patch` | `kernel/patches/codesign.patch` |
| `patches/0059-b2l-typed-critical-exit.patch` | `kernel/patches/ipc-diag.patch` |
| `patches/0100-b2l-installd-apfs-fstype.patch` | `kernel/patches/filesystem.patch` |
| `patches/0101-b2l-report-arm64e-host-subtype.patch` | `kernel/patches/arm64e.patch` |
| `patches/0102-b2l-hfs-decmpfs-zlib-stored.patch` | `kernel/patches/filesystem.patch` |
| `patches/0103-b2l-kernel-rename-excl.patch` | `kernel/patches/filesystem.patch` |
| `patches/0104-b2l-mali-service-build.patch` | `kernel/patches/build.patch` |
| `patches/0105-b2l-phys-cache-op-unowned-page.patch` | `kernel/patches/memory.patch` |
| `patches/0106-b2l-pmap-owned-ram-is-dram-and-ptoa.patch` | `kernel/patches/memory.patch` |
| `patches/0107-b2l-metal-accel-build.patch` | `kernel/patches/build.patch` |
| `patches/0108-b2l-el0-cache-maintenance.patch` | `kernel/patches/arm64e.patch` |
| `patches/0109-b2l-webkit-no-jit.patch` | `kernel/patches/arm64e.patch` |
| `patches/0110-b2l-hfs-purgeable-fsctl.patch` | `kernel/patches/filesystem.patch` |
| `patches/0111-b2l-hfs-purgeable-fsctl-all.patch` | `kernel/patches/filesystem.patch` |
| `patches/0112-b2l-zone-map-va.patch` | `kernel/patches/memory.patch` |
| `patches/0113-b2l-usb-vfs-helpers.patch` | `kernel/patches/filesystem.patch` |
