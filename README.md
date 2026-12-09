# beyond2lte-ios

Boot Apple's open source XNU kernel, iOS 27 and macOS 27 on the Samsung Galaxy S10
(SM-G973F, `beyond1lte`, Exynos 9820). The board code is shared with the S10+
(`beyond2lte`, abbreviated **B2L**), where the port started.

This is an experimental bring-up. iOS 27 reaches its home screen with GPU
acceleration, but service stability, icon rendering and hardware coverage are
incomplete. An IPSW is needed for iOS userspace; no Apple file is in this repository.

## Boot chain

`Samsung S-Boot → BootShim → beyond2lte UEFI → embedded XnuLoader → XNU`

The [beyond2lte UEFI port](https://github.com/orhunnx/beyond2lte-uefi) is an
external firmware dependency. This repository holds the XNU board changes, the
EFI loader and boot menu, and the packaging and host scripts. U-Boot is not used.

The loader's menu ([boot menu](docs/boot-menu.md)) offers:

1. **Boot iOS**: iOS 27, chosen after 5 s without a key;
2. **Boot macOS 27** (test): the second kernel in BOOT;
3. stay in the menu, reboot to recovery, reboot.

## Storage layout

Nothing is repartitioned: every system lives in existing partitions.

| Where | What |
| --- | --- |
| BOOT (55 MiB) | UEFI firmware, loader, iOS kernel and macOS kernel (`B2LXNU02` payload trailers) |
| SYSTEM, HFS | `b2l-cache-2.bin`, iOS 27's native-code cache (`b2l_native_cache=2`); drivers' files (Wi-Fi, Bluetooth, audio, Metal); a 16 MiB kernel log at its end |
| USERDATA 0..32 GiB | the former iOS 26 root, no longer booted |
| USERDATA 64..128 GiB | macOS 27 root (HFS) |
| USERDATA 128..160 GiB | iOS 27 root (journaled HFSX, `b2l_root_off_gib=128 b2l_root_gib=32`) |

## iOS 27 on the S10

iOS 27.2 (24B119) of the iPhone17,2, prepared as described in
[docs/ios27.md](docs/ios27.md):

| Component | Status on the S10 (build 0495, 9 December 2026) |
| --- | --- |
| Boot to SpringBoard | Works |
| Display and Liquid Glass | Works; no artifacts or tearing |
| GPU (Mali-G76 through Mesa/Panfrost) | Active for backboardd and apps; each program's tiler heap now takes 32 MB of the shared 4 GB GPU address space, not 128 MB (0495) |
| Touch, keyboard | Work; the keyboard is fluid since dictation is turned off in UIKit (0493) |
| Wi-Fi | Works: networks join and the Internet answers (0494) |
| Bluetooth | Turns on and pairs (0494, bluetoothd's platform forced) |
| Speaker | Works without stutter with HakiOS's current HAL plug-in (0495) |
| Bluetooth audio | Plays, but stutters |
| Microphone | Does not work: the S10 kernel has no capture driver (`/dev/hakios-mic`) |
| Safari | Pages load, drawn by the CPU (WebKit's GPU process gets no GPU, no JIT); downloads stop at the end (`WebKitBlobResource` error 1) |
| News | Loads |
| Weather | Opens without crashing since 0495, but finds no place |
| Stocks, App Store | Load forever |
| Calendar | Stays black |
| Screenshots | Taken, but never saved to Photos (`DCIM` stays empty) |
| Geometry Dash (OpenGL ES) | Runs, but the screen shows a frozen picture; the right picture appears only in the closing animation |
| Control Center symbols | Only their antialiased edge is drawn, not the fill ([GPU notes](docs/gpu/ARCHITECTURE.md), [iOS 27 notes](docs/ios27.md)) |
| Settings | Opens; killed by FrontBoard's watchdog (`0x8badf00d`) a few times |
| Battery, brightness | Worked on iOS 26; not yet checked on iOS 27 |
| Security | Development only: kernel-emulated ARM64e PAC, no SEP, unencrypted HFS |

## Building and installing iOS 27

All phone writes are made from TWRP, only with the owner's approval, and read back.

1. **Kernel**: `python3 tools/srctree.py kernel assemble --force`, then
   `scripts/build-kernel.sh` ([build notes](docs/build.md)).
2. **BOOT**: build the loader and firmware in a disposable Mu tree
   (`scripts/build-efi.sh`), then `scripts/package-boot.py` with `--kernel`,
   `--kernel-macos`, `--loader` and `--max-image-bytes 57671680`
   ([packaging](docs/packaging.md)); flash it with `flash-boot.sh IMG SHA256`.
3. **dyld cache**: translate the 24B119 cache with `nc-static apply`
   (corecrypto excluded) into `static-work/out-ios27`.
4. **Root**: `sudo bash tools/host/build-ios-root.sh` writes
   `out/ipsw/ios27-userdata.hfs.img` (32 GiB).
5. **USERDATA**: write only the changed 4 MiB blocks at 128 GiB:
   `OFFSET_BLOCKS=32768 tools/host/flash-delta.sh IMG userdata /dev/block/sda34 <partition bytes>`.
6. **Native cache**: create `b2l-cache-2.bin` on SYSTEM, bound to the root's
   first 4096 bytes: `ADD_CMD="bash tools/host/add-native-cache2.sh HEADER BYTES" tools/host/system-add-fast.sh native-cache2`.

Logs: `scripts/pull-b2l-log.py --serial S --output F` from TWRP (kernel log on
SYSTEM), `tools/host/b2l-usb.py log` over the USB console while iOS runs.

## Source baseline

- [XNU `rel/xnu-12377`](https://github.com/apple-oss-distributions/xnu/tree/rel/xnu-12377),
  pinned to `ac9718fb1af618d5ce8678d0dc6e8a58f252216f`.
- Explicit generic ARMv8-A with crypto instructions, PAN and 4 KiB pages.
  The current target enables all eight Exynos 9820 CPUs; 0082 device output and
  the recovered runtime log verify per-CPU timers and bidirectional SGI1.
- GICv2 at `0x10101000` / `0x10102000`; virtual timer INTID 27.
- Actual architected counter frequency read at runtime; expected 26 MHz.
- Apple PAC, BTI, SPTM and PPL are not used by this initial B2L target.

See [0082](docs/build-0082.md), [0083](docs/build-0083.md) and the
[automatic native cache](docs/native-cache.md) for the current CPU target,
latest fixes, read-only EFI staging and journal-safe pre-init code-page reuse.

## Bring-up history (S10+, iOS 26)

Earlier milestones, kept as they were written; the build notes in `docs/` hold the details.

### Build and package status

The standalone ARM64 kernel, debugging symbols, EFI loader and external 4 MiB
firmware profile build locally. Packaging produces a single Android v1
`boot.img` with the firmware and a bounded XNU payload trailer. The embedded
loader reads that payload through the existing firmware UFS service from GPT
partition `BOOT`; no separate ESP or SYSTEM/USERDATA transfer is required.

**Physical-device progress now includes native read/write HFS, iOS userspace,
visible SpringBoard UI and verified eight-core startup. Stable, responsive
home-screen use remains unverified.** The table above is the current support
snapshot; the chronological notes below document earlier bring-up milestones.

[Build 0004](docs/build-0004.md) supplies the required 256-byte seed; its
device result identified the next DT contract gap. [Build 0005](docs/build-0005.md)
adds the required /chosen/memory-map and /defaults containers.
[Build 0006](docs/build-0006.md) adds allocator RNG and real kernel PRNG startup;
its device test passes PRNG registration and exposes the console lifecycle gap.
[Build 0007](docs/build-0007.md) restores initialized console locks and the real
display-control backend while preserving early text. Its device test passes
console attachment and reaches the missing Image4 provider.
[Build 0008](docs/build-0008.md) adapts the A5/SWEET 0015 unavailable-provider
handling to the current trust-cache APIs. Its BOOT-only installation is verified;
the device photograph confirms progress into BSD startup and real IRQ proof.
[Build 0009](docs/build-0009.md) links and registers the matching open-source
libpthread kernel provider. Its device test passes into network initialization;
the next failure identifies the absent AES mode provider.
[Build 0010](docs/build-0010.md) adds real portable AES CBC/ECB and rejects
unavailable GCM operations safely. Its device test passes into BSD autoconfiguration
and exposes a missing boot-policy property.
[Build 0011](docs/build-0011.md) supplies the explicit existing non-CTRR policy
in the Apple device tree. Its device photograph confirms the root-device wait
without the previous panic.
[Build 0012](docs/build-0012.md) adds native read-only UFS transport and bounded
BSD disk/GPT access, adapted from the working UEFI driver. Its BOOT-only
installation and physical native UFS capacity/GPT/signature reads are verified.
The subsequent authorized [empty SYSTEM HFS+ image](docs/system-hfs.md) is a
separate storage preparation step.
[Build 0013](docs/build-0013.md) links the real OSS HFS provider, selects the
validated SYSTEM root and adds bounded SYSTEM writes with real cache flushing.
The device photograph verifies the read/write HFS root mount and a completed
native write/cache flush. Startup then exposes a separate absent-AMFI entitlement
helper fault; the empty volume contains no init or iOS userspace.
[Build 0014](docs/build-0014.md) handles unavailable AMFI entitlement callbacks
without granting privileges. Its device test initially stopped on the dirty
non-journaled volume left by the prior panic. SYSTEM was then
[repaired and converted to Journaled HFS+](docs/system-journal.md), with only the
changed blocks written back. The subsequent 0014 device photograph confirms
another successful read/write root mount, progress past the AMFI fault and an
attempt to load `/sbin/launchd`. The final ENOENT panic is expected because that
file and iOS userspace are not present.
[Build 0015](docs/build-0015-arm64e.md) selects the populated USERDATA root.
Its device photograph confirms the read/write mount and a launchd load attempt,
ending with errno 86 (EBADARCH). Recovery instruction probes catch PACIA as
SIGILL on every core; a coherent ARM64e execution and dyld/cache implementation
is required before this iOS userspace can run.
[Build 0016](docs/build-0016.md) adds a resident kernel ARM64e compatibility
PoC, with scalar assembly control-flow handling, software QARMA5 PACGA and
16 KiB cache-slide / 4 KiB VM support. Full kernel/EFI/BOOT builds and focused
host tests pass. BOOT installation was readback-verified and reboot accepted;
physical EL0 execution remains unverified. Signed execution and other iOS
services remain follow-on work.
Subsequent device tests through [0027](docs/build-0027.md) demonstrate real
ARM64e launchd and shared-cache execution, followed by a startup assertion.
[Build 0028](docs/build-0028.md) adds A5-style development Sandbox, work-interval
and AMFI XML/platform metadata support. Its first device test exposed a late
policy-registration fault; [0028b](docs/build-0028b.md) moves registration before
lockdown. [0029](docs/build-0029.md) adds the boot-task identifier query after
0028b reaches real launchd boot tasks. See the [shim audit](docs/shim-audit.md)
for confirmed gaps and the distinction between local tests and runtime proof.
The 0029 device subsequently reaches keybagd; [0030](docs/build-0030.md) adds a
scoped [volatile development KeyStore](docs/development-keystore.md) for this
no-passcode HFS bring-up.
[0031](docs/build-0031.md) adds framed SYSTEM console persistence, a reserved-range
aware larger RAM profile and the launchd development cache boot option.
BOOT writes retain the original Android backup and are readback-verified.
[Build 0002](docs/build-0002.md) uses a dynamic 1–2 GiB RAM arena within the
unchanged firmware memory guards. [Build 0003](docs/build-0003.md) adds XNU-owned
text from assembly entry through C and the normal printf/kprintf console.
It does not contain an iOS root filesystem. Progress after the scheduler may
stop while looking for a root device; that is separate from initial kernel
entry and interrupt bring-up.

Local artifacts are placed under ignored `out/` directories. Firmware binaries,
SDKs, KDKs, IPSWs and local upstream source checkouts are not committed.

## Build workflow

1. Fetch the pinned source with `scripts/fetch-xnu.sh`.
2. Apply the board changes with `scripts/prepare-xnu.sh`.
3. Prepare external dependencies described in [build notes](docs/build.md),
   then run `scripts/build-kernel.sh`.
4. Build the standalone EFI applications and external firmware profile using
   `scripts/build-boot-firmware.sh` in a disposable Mu work tree.
5. Create the image with `scripts/package-boot.py` as described in
   [packaging](docs/packaging.md).

## Verification and device boundary

```sh
scripts/test-loader.sh
scripts/inspect-kernel.sh /path/to/mach.development.b2l
python3 scripts/package-boot.py --verify /path/to/boot.img
```

Host checks cover malformed Mach-O input, Apple device-tree bounds, the exact
XNU boot ABI and BOOT container arithmetic. Packaging also verifies that the
actual compressed firmware volume contains the selected EFI loader.

No phone partition is written by these build/package commands. The user's
explicit approval is required before an ADB BOOT write. The connected device
must first be verified as beyond2lte and its real BOOT capacity checked.

See [the boot contract](docs/boot-contract.md),
[EFI handoff](docs/efi-xnu-loader.md) and
[runtime milestones](docs/runtime-bringup.md) for execution details and the
screen output needed to establish a successful device test. Native disk/root
prerequisites are recorded in [storage next steps](docs/storage-next.md).

[0032](docs/build-0032.md) integrates a bounded two-core startup experiment,
with per-core timer and bidirectional remote-IPI proof before publishing 2/2 CPUs.
The known single-core 0031 package is retained as rollback.

[Build 0036](docs/build-0036.md) adds bounded crash reasons and user backtraces
after the recovered 0035 log confirmed repeated service aborts. BOOT readback
and reboot are verified; a working graphical session remains unverified.

[Build 0037](docs/build-0037.md) targets the recovered SpringBoard
platform-status assertion and adds the missing development IOWatchdog service.
BOOT readback and reboot are verified; runtime confirmation is pending.

[Build 0038](docs/build-0038.md) adds missing-only persona metadata initialization
after the recovered daemon log identifies ENOENT for its manifest. BOOT readback
and reboot are verified; daemon startup and UI remain runtime tests.

[Build 0039](docs/build-0039.md) supplies original DER entitlement metadata
through the iOS 26 SecTask query interface, targeting shared-container and lsd
failures. BOOT readback and reboot are verified; the recovered log still shows
lsd aborts, so that failure remains unresolved.

[Build0040](docs/build-0040.md) reintroduces SMP for the four A55 and two A75
cores, using a fresh MAX_CPUS6 build and per-core early startup diagnostics.
M4 cores remain absent. The single cache worker is retained until real per-core
timer/IPI proof and sustained runtime have been confirmed on the device.

[Build0041](docs/build-0041.md) separates provider arrival from ordered CPU0-first
registration after0040's rapid reset. Fine-grained early registration/scheduler
markers are added; six-core hardware proof remains pending.

[Build0042](docs/build-0042.md) uses an EFI-allocated low physical secondary
trampoline after0041 reaches CPU_ON with a high entry before resetting. The
kernel stays in its existing high arena; reservation descriptors are unchanged.
Hardware CPU_ON acceptance and six-core proof remain pending.
