# iOS 27 on the Samsung Galaxy S10

An open kernel, loader and drivers that start iOS 27.2 (24B119) on a Galaxy S10 (SM-G973F, `beyond1lte`, Exynos 9820,
Mali-G76). The kernel is Apple's open-source XNU with the [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel) work
on top, and the S10's own drivers added here.

This is a research project, not a daily phone. It can crash, there is no mobile network, and installing it erases
Android's data. No file of Apple's or Samsung's is in this repository: you need your own.

## What works

State of 24 December 2026, image `boot-hw38`. "Works" means seen on a real S10.

| Part | State |
| --- | --- |
| Start to the home screen, data kept after a restart | works |
| Screen, touch, brightness, buttons, vibration | works |
| Wi-Fi (joins again by itself after a restart) | works; WPA3-only networks are refused |
| Bluetooth sound | works; pairing is lost at each restart |
| Speaker, microphone, battery level, clock | works |
| Installing an unencrypted `.ipa` over USB | works |
| Files, Safari, Photos, Maps, Settings | open and draw |
| Interface drawn by the GPU | works, not smooth enough yet: see below |
| Torch | partly |
| Processor | 6 of 8 cores |
| Camera, hardware video decoding | drivers written, not tried on the phone |
| Mobile data, calls, SMS, GPS, NFC, fingerprint, rotation, SD card, real sleep | not there |

Measured on the phone: a scrolling list runs at 59 frames a second, Control Center at about 48, a screen full of Liquid
Glass at about 30. The goal is 60 everywhere. Known fault: the screen can flash when much glass is shown.

## What is where

| Where | What |
| --- | --- |
| `drivers/board/s10_*.c`, `mali.c`, `ufs.c`, `sec_ts.c`, `sec_keys.c` | the S10's drivers |
| `drivers/iokit/` | what iOS talks to: display, surfaces, GPU, Wi-Fi |
| `arch/arm64/boot/` | the loader; the S10's board is in `dts/beyond1lte/` |
| `device/samsung/beyond1lte/` | how its boot image is put together |
| `fs/apfs/`, `tools/apfs/` | the APFS file system, and the tool that makes a RAM disk |
| `kernel/` | the patches to Apple's release and the build |
| `Documentation/` | HakiOS' documents, and the S10's (`s10-*.md`, `OPEN_QUESTIONS-*.md`) |
| branch `ios-27` | the Metal driver for the Mali, the UEFI firmware's changes, the USB tools |

## Building

The kernel and the loader build from this branch, on macOS or Linux:

```sh
kernel/assemble.sh ../xnu-12377-hakios   # Apple's release + the overlay + the patches
kernel/build.sh
source ./envsetup.sh && lunch hakios_beyond1lte-userdebug && mka bootimage
```

What they need is in [Documentation/building.md](Documentation/building.md) and [kernel/README.md](kernel/README.md).

**This branch alone does not make an image that starts on the phone.** These parts are also needed:

- the UEFI firmware ([Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) with the changes kept on `ios-27`);
- the Metal driver, from `ios-27`;
- iOS 27.2 for iPhone12,1, from Apple's IPSW, prepared by `darwin/userland/`;
- the Wi-Fi, Bluetooth and sound firmware of your own phone;
- the script that joins them into one image, not published yet.

## Licence and credits

New code is MIT; what extends Apple's kernel or comes from HakiOS is APSL 2.0. The list is in [NOTICE.md](NOTICE.md).

The base is the work of the HakiOS team. The S10's firmware starts from Project Silicium's Mu-Silicium and orhunnx's
[beyond2lte](https://github.com/orhunnx/beyond2lte-ios) ports.
