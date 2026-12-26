# iOS 27 on the Samsung Galaxy S10

An open kernel, loader and drivers that start iOS 27.2 (24B119) on a Galaxy S10 (SM-G973F, `beyond1lte`, Exynos 9820,
Mali-G76). The kernel is Apple's open-source XNU with the [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel) work
on top, and the S10's own drivers added here.

This is a research project, not a daily phone. It can crash, there is no mobile network, and installing it erases
Android's data. No file of Apple's or Samsung's is in this repository: you need your own.

## What works

State of 26 December 2026, image `boot-hw48`. "Works" means seen on a real S10.

| Part | State |
| --- | --- |
| Start to the home screen, data kept after a restart | works |
| Screen, touch, brightness (by hand and automatic), buttons, vibration | works |
| Wi-Fi (joins again by itself after a restart) | works; WPA3-only networks are refused |
| Bluetooth sound | works; pairing is lost at each restart |
| Speaker, microphone, battery level, clock | works |
| Installing an unencrypted `.ipa` over USB | works |
| Files, Safari, Photos, Maps, Settings | open and draw |
| Interface drawn by the GPU | works, not smooth enough yet: see below |
| Torch | partly |
| Processor | 6 of 8 cores |
| Hardware video decoding (H.264) | works, seen in Safari |
| Rear camera | 30 frames a second, photographs, 1x and 2x; wrong proportions up to `boot-hw48`, colours still off, made by the processor (no ISP) |
| Front, wide and tele cameras | not there |
| Metal games | partly: 4x smoothing of `rgba16Float` pictures is refused |
| Mobile data, calls, SMS, GPS, NFC, fingerprint, rotation, SD card, real sleep | not there |

Measured on the phone: a scrolling list runs at 59 frames a second, Control Center at about 48, a screen full of Liquid
Glass at about 30. The goal is 60 everywhere. Known fault: the screen can flash when much glass is shown.

## What is where

| Where | What |
| --- | --- |
| `drivers/board/s10_*.c`, `mali.c`, `ufs.c`, `sec_ts.c`, `sec_keys.c` | the S10's drivers |
| `drivers/iokit/` | what iOS talks to: display, surfaces, GPU, Wi-Fi |
| `arch/arm64/boot/` | the loader; the S10's board is in `dts/beyond1lte/` |
| `device/samsung/beyond1lte/` | the S10's product files; `image/` makes and flashes its image |
| `fs/apfs/`, `tools/apfs/` | the APFS file system, and the tool that makes a RAM disk |
| `kernel/` | the patches to Apple's release and the build |
| `Documentation/` | HakiOS' documents, and the S10's (`s10-*.md`, `OPEN_QUESTIONS-*.md`) |
| branch `ios-27` | the Metal driver for the Mali, the UEFI firmware's changes, the USB tools |

## Building

Everything we wrote is here or on the branch `ios-27`. What is Apple's or Samsung's you take from your own files: iOS
27.2 for iPhone12,1 (Apple's IPSW), and the Wi-Fi, Bluetooth and sound firmware of your own phone.

The steps below were run on a Mac with Xcode, clang, `lld-link` and Python 3.12. They expect the folders side by side:
this branch, a second clone on `ios-27`, and `ios27`, the unpacked iOS.

1. **Kernel and boot payload**, on this branch
   ([what they need](Documentation/building.md), [the kernel's own page](kernel/README.md)):

   ```sh
   kernel/assemble.sh ../xnu-12377-hakios      # Apple's release + the overlay + the patches
   kernel/build.sh
   source ./envsetup.sh && lunch hakios_beyond1lte-userdebug && mka bootimage
   ```

2. **Metal driver**, on `ios-27`: `gpu/scion27/b2l/mk-panvk-b2l.sh`. Its first lines say what it needs. The shaders
   compiled in advance are made from Apple's and are not published: without them the phone compiles its own at first use.
3. **RAM disk**, on this branch: `darwin/userland/root26-darwin.sh` prepares iOS' files, then `tools/apfs/mkapfs.py` makes
   `root26-darwin.apfs` from them and the Metal driver.
4. **UEFI firmware and the image**. `MU` is the Mu-Silicium tree that `python3 tools/srctree.py boot/firmware/mu assemble`
   makes on `ios-27`:

   ```sh
   export MU=... OUT=...
   device/samsung/beyond1lte/image/firmware.sh
   device/samsung/beyond1lte/image/image.sh        # OUT/boot.img
   ```

5. **On the phone**, in TWRP. This writes the BOOT partition at once, without asking:

   ```sh
   device/samsung/beyond1lte/image/flash.sh OUT/boot.img
   ```

The system itself goes to the `userdata` partition, which erases Android's data. There is no script for that step here yet.
The whole path was never followed from two empty clones; steps 1 to 5 are how the images are made day to day.

**Do not share an image you made**: it holds Apple's files and an identity made for your phone.

## Licence and credits

New code is MIT; what extends Apple's kernel or comes from HakiOS is APSL 2.0. The list is in [NOTICE.md](NOTICE.md).

The base is the work of the HakiOS team. The S10's firmware starts from Project Silicium's Mu-Silicium and orhunnx's
[beyond2lte](https://github.com/orhunnx/beyond2lte-ios) ports.
