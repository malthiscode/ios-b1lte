# beyond1lte: Samsung Galaxy S10 (SM-G973F), Exynos 9820

Started by S-Boot as a Linux arm64 Image (boot image v1, page 2048). S-Boot reads only the kernel and the
ramdisk of the boot image and gives its own device tree, so OpenDuet runs as the kernel and HakiOS's payload
(XNUP) rides as the ramdisk (`Booter > Fastboot > PayloadInRamDisk`), found through `/chosen linux,initrd-start`.

| Block | Where | State |
| --- | --- | --- |
| GIC-400 (GICv2) | dist 0x10101000, cpu 0x10102000 | ported (kernel gic_v3_irq.c v2 mode, loader gic node); untested |
| Arch timer | 26 MHz, virtual PPI 27 | the kernel's, unchanged; untested |
| PSCI | smc | CPU0 only (boot cpus = 1) |
| Framebuffer | 0xCA000000, 1440x3040x32 | OpenDuet GOP over S-Boot's; untested |
| Payload | 0x8E000000, 128 MiB | below secure_camera (0x96000000); 0xF0000000 is modem_if here |
| UFS, USB, touch, PMIC | | not ported |
