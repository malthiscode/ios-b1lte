# Galaxy S10 (SM-G973F, Exynos 9820): what is left to bring up, and how

Research of 2026-12-22 for the iOS 27.2 (24B119, iPhone12,1 identity) port. Reading only: nothing here was run on the
phone for this document. No proposal here writes the EFS partition or touches the IMEI.

**Marks.** **[V]** read in the source named, by the author of this page. **[R]** reported by another project as measured
or working on its phone, not repeated here. **[A]** assumed: an inference, or a fact of another phone, still to be proven.
Effort figures are all [A], in working days of one developer with the phone at hand.

**Sources**, short names (local paths are under `~/Developer/s10-port/`):

| Name | What | Licence |
|---|---|---|
| SOC-DTS | `ref-samsung/k9820/arch/arm64/boot/dts/exynos/exynos9820.dts` | GPL-2.0, facts only |
| BOARD-DTS | `ref-dts/exynos9820-beyond1lte_eur_open_26.dts` (board revision 26) | GPL-2.0, facts only |
| LOS | [LineageOS android_kernel_samsung_exynos9820](https://github.com/LineageOS/android_kernel_samsung_exynos9820/tree/d6b3f0e3657286d2b7591bd7a204a4d3bce4c152) at d6b3f0e3 | GPL-2.0, facts only |
| SCION | `ref-scion/hackios-xnu-kernel` a6f4bc38, Galaxy S9 (Exynos 9810), iOS 16.5 | kernel APSL-2.0, userland MIT |
| STARLTE | `ref-scion/hakios-starlte` 3ab8689, the S9's notes | see its LICENSE |
| JESVI | `ref-jesvi/Jesvi-iOS` 1b41d5b, Galaxy S20 (Exynos 990), iOS 16.5, [github](https://github.com/jesvi-eulah/Jesvi-iOS) | kernel APSL-2.0, rest MIT; `tools/cellular` also has a GPL-2.0 licence file: check each file |
| OLD | `beyond2lte-ios-refactor`, our old port | per file |
| ALIOTH | [edi194/hakios-alioth27](https://github.com/edi194/hakios-alioth27), Redmi K40, iOS 27.2, commit 38f72034 | no repository licence; per file |
| HAKIOS | this tree | per file |

## 0. Three findings that change the plan

1. **The two M4 cores already run.** The log of 22 December (`bootcpu=6 cpus=8`, scratchpad `boot-hw6.txt`) registers
   cores 0x101, 0x100, 0x500, 0x400, 0x300, 0x200: both M4, both A75, two A55. The missing two are **A55** cores. [V]
   `gpu-frame-chain.md:58` ("the two M4 cores are not brought up") is wrong. See 5.
2. **The thermal governor puts the M4s in the A55 group.** `drivers/board/mali.c` (line 2839 at dfd6f032) takes the
   cluster from `(phys_id >> 8) & 0xff`, which is 1 for 0x100/0x101, so group 0. [V] All 24 `s10_thermal` lines of the
   same log show M4 load 0 while the M4 zone is at 83-86 C. [V] See 5.
3. **The MFC power domain is on, not off.** For this SoC's MFC, on is bit 0, not 0xF. The `conf=1 status=1` read by
   build B1L-0496 means powered. [V] The test in OLD `drivers/media/B2LMfc.h` is what was wrong. See 1.

## 1. Video decode (MFC), scaler (MSCL), JPEG

### 1.1 The block

- `mfc@188D0000`, 0x10000 long, SPI 0x152, `ip_ver` 0x1300 (MFC 13.0), 134 to 666 MHz, 10-bit P010 output listed. Two
  SysMMUs, 0x18890000 and 0x188B0000. [V] SOC-DTS 5002-5088.
- Power: PMU 0x15860000, `+0x2600` CONFIGURATION bit 0, `+0x2604` STATUS bit 0. [V] LOS
  `drivers/soc/samsung/cal-if/exynos9820/flexpmu_cal_local_exynos9820.h:896-965`. The domain wants a secure call when it
  is switched (`need_smc = 0x18820204`). [V] SOC-DTS 4044. As it is already on, the first steps need not switch it. [A]
- Clocks: CMU_MFC 0x18800000 (user mux `+0x100`, bus divider `+0x1804`); CMU_TOP mux `+0x109C`, divider `+0x188C`, gate
  `+0x20A8`. [V] `ref-kernel/mscl9820/cmucal-sfr.c`. The S9's divider and gate are elsewhere (0x1898, 0x20A4): do not
  copy them.

### 1.2 Drivers

| Driver | State | Licence |
|---|---|---|
| LOS `drivers/media/platform/exynos/mfc/` | the S10's own, complete | GPL-2.0 |
| SCION `drivers/gpu/hakios.exynos_mfc.c` (1365 lines) | works on the S9 [R] | APSL-2.0: **can be ported with its notice** |
| mainline `s5p-mfc` | firmware v6 to v12 only | GPL-2.0 |
| proposed mainline [Exynos-MFC](https://lkml.iu.edu/hypermail/linux/kernel/2509.3/04344.html) | firmware v13 on, but named for Exynos Auto V920 and a new firmware message format; not merged as of that thread | GPL-2.0 [A] |

The main result: **every MFC register offset SCION's S9 driver uses exists in the 9820's `mfc_regs.h` with the same
meaning** (compared by script). [V] What changes: base addresses, clocks, power bit, SysMMUs and memory. The behaviour of
the 9820's firmware behind these registers is [A] the same until a frame decodes.

SCION reports on the S9: H.264 1080p at 225 frames/s in its test program; AVPlayer 1080p30 with `mediaserverd` at 17 % of
a core instead of 63 %; video in Safari seen smooth. Limits: 8-bit H.264 and HEVC, one session at a time, and its
zero-copy path had 30 wrong frames of 300 in HEVC. [R] header of the driver, STARLTE CHANGELOG. No figure of the S10 exists.

### 1.3 Firmware

`mfc_fw.bin`, loaded into 1 MB of contiguous memory. [V] LOS `mfc_common.h:70`. It lies in the phone's VENDOR partition
under `firmware/` [A: true of the S9]. No secure call is made on the plain (not DRM) path. [V] LOS `mfc.c:368`,
`mfc_pm.c:77`. Read it from the phone at run time or stage it privately; never commit it.

### 1.4 What iOS 27 expects

- An iPhone 11 has AppleAVD: `VideoToolbox` opens `AppleAVDUserClient`. The cache holds AppleAVD, AppleAVDUserClient,
  AppleJPEGDriver and AppleM2ScalerCSCDriver strings. [V] `dsc-24B119`
- **Do not imitate AppleAVD.** Apple's decoder runs its own Cortex-M3 firmware behind a private interface. Asahi's notes
  ([progress report 7.1](https://asahilinux.org/2026/06/progress-report-7-1/),
  [clee/avd](https://github.com/clee/avd)) describe the hardware below it, not a user client we could answer. [A]
- **Do what SCION does**: a VideoToolbox decoder plug-in registered in-process with `VTRegisterVideoDecoderWithInfo`
  (`userland/src/mfc_decoder.c`, 597 lines, MIT) speaking to `/dev/hakios-mfc` (`hakios.mfc.h`). [V] The function's name is
  in iOS 27.2's cache. [V]
- **New in iOS 27: the process differs.** iOS 16.5 decodes in `mediaserverd`. iOS 27.2 has `/usr/libexec/videocodecd`,
  which owns `com.apple.coremedia.videocodecd.decompressionsession`, and the feature flag
  `CoreMedia/SeparateCodecProcess` is on. [V] its launchd plist, `FeatureFlags/Domain/CoreMedia.plist`. It is in our image
  (`ios27/image-tree-bt/usr/libexec/videocodecd`, `ios27/jobs26`). [V] So the plug-in goes into **videocodecd**. [A]
  Its sandbox lists Apple's user clients by name (`AppleAVDUserClient`, `IOSurfaceRootUserClient`...), so a `/dev` node may
  be refused; look at that first if `open` fails. [V] the list, [A] the refusal.
- SCION read the plug-in's private function table in 16.5's VideoToolbox (20F66). **It must be read again in 24B119.**
  This is the largest unknown of the whole subject. [A]
- Whether Safari's media path reaches videocodecd here, or decodes in WebKit's GPU process, is not checked. [A]

### 1.5 What HakiOS and others have

HAKIOS has no hardware decoder: `userland/userland/src/inject_media.c` says so and registers only a software HEVC
encoder. [V] No iOS 27 port was found that decodes in hardware: five READMEs read (iTensor, degas, rodin, perseus,
alioth), none says it does. [V] The S9 is the only one found.

### 1.6 MSCL and JPEG

- MSCL `scaler@18B10000`, SPI 0x10C. **Already ours**: OLD `drivers/media/B2LMscl.h` scaled 1440x1920 to 720x960 in
  2.6 ms against 27 ms on the CPU (build B1L-0529), NV12, up to 4x down. [V] the file's record. To port, not to research.
  Uses: camera pictures, video to the panel's size, NV12 to RGB [A: not tried].
- JPEG `smfc@18B00000`, SPI 0x10B, LOS `drivers/media/platform/exynos/smfc/`. [V] SOC-DTS. Low value: software decodes a
  photo well enough, and iOS's AppleJPEGDriver interface would have to be imitated. [A] Leave it.

### 1.7 First step, risk, blockers

- **First step:** boot-arg `mfc=1`: log PMU `+0x2600/+0x2604` and the clock registers; only if on and clocked, `mfc=2`
  reads the version register (`+0xF028`) and logs it, 0x1300 expected. Then `mfc=3`: firmware loaded, its date and version
  logged. `mfc=4`: SCION's built-in stream of six frames, CRC against ffmpeg's. **Step 4 proves the decoder with no iOS.**
- **Risk:** reading a block without clock hangs the bus (a reboot). Nothing permanent. [A]
- **Blocker 1, memory:** SCION takes 128 MB of contiguous memory below 4 GB. The S10's low-DMA window (0xC1000000,
  128 MB) already serves Wi-Fi, sound and the display. [V] `boot-hw6.txt`, `drivers/board/s10_audio.c:120`. Either a
  second reserved window, or the MFC's SysMMU in translation; the window is the quicker.
- **Blocker 2:** the private function table (1.4).
- **Effort:** 3-5 days to step 4; 5-10 more to Safari. Difficulty medium.

## 2. Modem

### 2.1 The block

- Shannon 5000 (`s5000ap`), **on the SoC's own die**, linked by shared memory: SIPC5 messages, SBD ring buffers
  (`link_attrs` 0x7C9). [V] BOARD-DTS 4402-4822.
- Memory: modem 0xF0000000 (0xB900000 long), its log 0xFB900000 (0x2000000), spare 0xD0000000 (0x1600000). [V] same. This
  window starts just under HakiOS's RAM log at 0xFD910000 and must be left free by every other proposal here.
- Mailbox 0x15920000, SPI 0x29. Power: PMU `+0x3000`, `+0x3004`, `+0x3014`, `+0x3024`. [V] LOS `pmucal_cp_exynos9820.h`.
- Secure boot: the trusted firmware checks the image; calls 0x82000700 and 0x82001011. [V] LOS
  `drivers/misc/modem_v1/link_device_shmem.c:2576-2597`, `modem_v1.h:31-32`. So only Samsung's signed firmware runs.
- Driver: LOS `drivers/misc/modem_v1/` and `mcu_ipc/`, GPL-2.0. Firmware: the phone's own RADIO partition. [V] the TOC
  layout in STARLTE `docs/modem-plan.md`.

### 2.2 What iOS expects, and why it is the wrong door

- iPhone 11's baseband is Intel: the 24B119 image wants `ICE19-8.00.00.Release.bbfw`. [V] `ios27/BuildManifest.plist`. Its
  protocol is Apple's ARI, not Qualcomm's QMI. [A] (`com.apple.commcenter.ari.rt.xpc` is in CommCenter's plist. [V])
- `com.apple.CommCenter` is loaded only if the device tree has `baseband`; otherwise the `-noncellular` job. [V] plists.
- ALIOTH, on iOS 27.2 with **our same N104AP identity**, runs the **native CommCenter**: it announces a Qualcomm
  baseband (`baseband-chipset = mav20`) and publishes AppleBaseband, AppleBasebandPCI*, a PDP manager and
  AppleIPAppender from a 172 KB kernel bridge. It registers on LTE with signal bars; **data does not work yet**. [R]
  README and `Documentation/alioth-external-modem.md`.
- That works because the Redmi has a real Qualcomm modem speaking QMI. On the S10 the same door would need a QMI modem
  **written in software** in front of Samsung's IPC. Possible, months, uncertain. [A]
- Reusable from HAKIOS: `drivers/board/cell.c` (an `en1` interface carrying IP to a modem) for data; `qmi.c`, `nas.c`,
  `mpss.c`, `ipa.c` are Qualcomm's and do not apply. [V]

### 2.3 What the S20 proves

JESVI, same Samsung protocol family but an external modem on PCIe: LTE data in all apps, SMS in Messages, signal in the
status bar, airplane mode, and VoLTE calls both ways. It leaves CommCenter aside: its own daemon, a tunnel interface,
hooks into Messages and CallKit, and an IMS client of its own. [R] `docs/SHIPPING.md`, `docs/devices/x1slte/calls.md`.
Tested on one carrier, Jio, only; no emergency calls, no echo cancelling. [R] It opens the EFS partition **read-only**, and
keeps the modem's writes in a private copy. [R] `cellular/provisioning.md`.

### 2.4 Frankly

| Function | Realistic? | Why |
|---|---|---|
| Data (LTE) | **Yes**, 4-8 weeks | the S20 does it; boot and transport must be rewritten for shared memory |
| SMS | Probably, 1-3 weeks after data | over IMS or the modem, as the carrier wants |
| Calls | Only VoLTE in software, uncertain | each carrier's IMS differs; no French carrier tested by anybody found |
| Emergency calls | **No**: never rely on this phone for them | not done by the S20 either |
| 5G | No | the S10 (SM-G973F) has none [A] |
| Stock CommCenter and Settings' cellular pages | Unlikely | 2.2 |

- **First step (read-only):** log the PMU's CP registers, the mailbox's shared registers, and the RADIO partition's table
  of contents (section names, sizes, CRC state; no contents). Second: load BOOT into the modem's window, the secure
  call, wait for the CP's start message.
- **Safety, every step:** EFS, SEC_EFS and CPEFS opened read-only or not at all; the modem's file-service writes answered
  from RAM and dropped; no NV or IMEI command sent; IMEI, IMSI, ICCID and numbers masked in every log. A radio that
  transmits with wrong calibration is a real hazard: use only the phone's own NV, never another's. [A]
- **Blockers:** the CP's firmware crash dumps are opaque; the owner's SIM and carrier are needed from registration on.
  Difficulty very high.

## 3. Sensors

- **The hub is inside the Broadcom GPS chip.** `ssp` node, compatible `ssp,BCM4773`, on `spi_17` = `spi@10970000`
  (SPI 0x1AA), 25 MHz, mode 3, chip select gph0-3. Lines: request gpa1-7 and gpg4-1, response gpg4-2, interrupt gpa4-0,
  power standby by GPIO. Supply S2MPS19 **LDO21** `vdd_mcu_1p8`. [V] BOARD-DTS 93-113, 5618, 7706-7711; SOC-DTS 8591.
- Behind it: accelerometer and gyroscope LSM6DSO, magnetometer AK0991x, light and proximity TMD4910, barometer
  LPS22H; also SX9330 (grip) and MAX86915 (heart rate). [V] LOS defconfig of beyond1lte.
- Firmware: not in a partition but a C table in the GPL tree, `drivers/sensorhub/brcm/bbdpl/r_os/bbd_patch_file_beyond.h`:
  445 094 bytes, `AsicVersion 0x004775B0`, name `bcm_sensorhub_a1`. [V] Other tables exist for older hardware. [V] Which
  one this phone needs must come from the chip's own version, never a guess. Samsung's licence for the blob is not
  stated in what was read: stage it privately, do not commit it.

| Port | State |
|---|---|
| JESVI `xnu/files/bsd/dev/redwood_ssp.c` | all sensors work on the S20, same PMIC family, same LDO21 [R]; **closest start** |
| SCION `drivers/input/hakios.ssp.c`, `hakios.bcm_shub.h` | works on the S9: 3069 frames, 1 bad [R] STARLTE `SENSORS.md` |
| HAKIOS `drivers/board/imu.c`, `ssc.c` | other buses; **reuse** `sensor_axes_core.h`, `orientation_core.h` and the way samples reach `backboardd` [V] |

- iOS side: HID services on page 0xFF00: usage 3 accelerometer, 4 light, 8 proximity, 9 gyroscope. [R] `SENSORS.md`.
  HAKIOS already gives backboardd orientation and motion on other phones through `hw.sensors.*`. [V] `boot-args.md:119-122`
- **First step:** log LDO21, the pins and the SPI block's clock; then the chip's boot ROM sync and version (0x4775
  family expected) without loading anything. Next: patch load, then the hub's WHOAMI (0x55 on the S9 [R]).
- Risk low: the patch goes to RAM. [A] Do not power the chip off if the GPS is to be used. Effort 5-8 days, medium.
- Blocker: on the S9 the response line never rose, and the driver skips that handshake. [R] May be the same here.

## 4. Battery and charging

- MAX77705 on `hsi2c_45`, by hand on pins gpm12-0 / gpm13-0: 0x36 fuel gauge, 0x69 charger, 0x66 top. Gauge resistor code
  2, capacity codes 0xCC9 and 0xBB8. Wireless charging is a separate IDT chip at 0x3B. [V] BOARD-DTS 846-1075, 1380.
- **Done once already**: OLD `drivers/battery/B2LBattery.h` (BSD-2) reads it and gave `powerd` an IOPMPowerSource. [V]
- HAKIOS has the iOS side ready: `drivers/iokit/BoardBattery.cpp` publishes the IOPMPowerSource, `drivers/board/battery.c`
  feeds it, from other phones' firmware. The S10 boots with `battery=0`. [V] So the work is an S10 reader under it.
- Mainline Linux knows the gauge as well (`maxim,max77705-battery` in
  [max17042_battery.c](https://github.com/torvalds/linux/blob/master/drivers/power/supply/max17042_battery.c), GPL-2.0+). [V]
- Reads needed, all 16-bit at 0x36: 0x06 charge in 1/256 %, 0x09 voltage in 78.125 uV, 0x0A current, 0x05 capacity
  left. At 0x69: 0xB2-0xB4 charger state. [R] JESVI `redwood_max77705.c`.
- **The bus is shared with the vibration motor** (`drivers/board/s10_haptic.c`): the two must take one lock. [V] Another
  agent's new `drivers/board/s10_i2c.h` (uncommitted today) is the helper to use.

**Dangerous writes: none is needed, so write none.**

| Write | What it can do |
|---|---|
| 0x69: float voltage, charge or input current | overcharge or overheat a lithium cell: **fire**. Never |
| 0x69: charger watchdog on (LOS `max77705_charger.c:979`) | charging stops unless kicked |
| 0x69: OTG boost, mode | 5 V driven out of the USB port against a charger |
| 0x36: gauge reset, model, capacity (LOS `max77705_fuelgauge.c:95-112, 868-931`) | wrong percentage, lasting until relearned |
| 0x66 / USB-C firmware | can leave USB, so also Download mode, dead |

- Charging already happens: the chip charges by itself on S-Boot's settings. [A] from OLD; confirm by the sign of the
  current with the cable in. It then also has no software temperature guard, as Samsung's kernel had. [A] So **show the
  temperature, and warn above 45 C**, before anybody leaves the phone charging unattended.
- **First step:** one line with percentage, voltage and current, compared with what Android or TWRP shows.
- Effort 1-2 days, low difficulty. Fast charging: leave out.

## 5. Processor cores and sleep

### 5.1 Which cores run

| Core | MPIDR | State |
|---|---|---|
| A55 0 | 0x000 | loader stays on it |
| A55 1 | **0x100** | runs with `core_twin=1` only: same number as M4 0 (5.3) |
| A55 2, 3 | 0x200, 0x300 | run |
| A75 0, 1 | 0x400, 0x500 | run |
| M4 0 | 0x100 | runs |
| M4 1 | 0x101 | runs, the boot core |

[V] `boot-hw6.txt`, `dqmdbg-run6.bin` ("cores for the kernel... 101 100 500 400 300 200", then "6 cpu"), and
`arch/arm64/boot/dts/beyond1lte/soc.dtsi` (its list omits 0x100 as an A55). Today's log does
not print the identity of core 0x100, but in our old port the same number, started through PSCI, answered MIDR 0x531F0030,
an M4. [V] OLD `docs/build-0081.md`, `build-0082.md`. One log line of `MIDR_EL1` per core would settle it here (A55
0x411FD050, A75 0x412FD0A1, M4 0x531F0030: [V] OLD `docs/build-0076.md`).

### 5.2 The governor

The mistake first described here (the M4s counted with the A55s, so that their rate never followed their load) is repaired:
the `s10_thermal` lines give the M4s a load and a rate of their own. [V] `boot-hw38.txt`. Left to try, with
`tools/s10-measure.py` before and after:

- `kern.hakios.s10_gov_floor=N` (live): while the interface moves, the A75s and M4s no slower than N % of what the throttle
  allows. Bit 0x4 of `kern.hakios.s10_gov_move` holds the M4s at the top instead, which costs more heat. Neither is measured. [A]
- The A55s hardly work: 0 to 7 % busy while the A75s are at 56 to 58 % and 2210 MHz (hw38). [V] `park_small` (on by default,
  `cpufreq.c`) keeps them out until every big core is 85 % busy, and every bucket of the scheduler prefers the performance
  cluster, as nothing here does CLPC's part. `park_small=0 sched_bg_e=1` lets them run and sends background work there.
  Whether that is cooler, and as smooth, is not measured: parking was chosen for smoothness, on another phone. [A]

### 5.3 The other two A55s

- **A55 1** runs with the boot argument `core_twin=1` (the loader's, off by default; not tried on a phone yet). It and M4 0
  both read MPIDR 0x100: OLD builds 80 and 81 read 0x80000100 on the M4 that PSCI 0x100 started, and builds 76 to 85 ran all
  eight cores by telling the two apart by MIDR. [V] Here the loader names it 0x600, a number no core reads, and gives its real
  MPIDR and the maker and part of its MIDR; the reset vector and `psci_smp_phys_id_of()` translate. The kernel logs each core's
  MIDR, MPIDR and GIC target bit ("gic: v2, cpu N"): a GIC-400 has no redistributors and so no GICR_TYPER, and the target bit
  is what tells the cores apart there. If it does not come up, the boot goes on, 5 seconds later, but the scheduler is never
  told that all cores are there (`cpusReady()`) and the system does not sleep: take the argument out again.
- **A55 0** cannot be handed over yet. The loader on it is the phone's storage: with `ufs=2` each read and write of the flash
  is a request that UEFI's UFS driver serves on that core, and it feeds the watchdog. [V] `run_on_other_cpu()`. It needs a
  native driver for the Exynos UFS controller first; `ufshc.c` is for Qualcomm's and never writes, and OLD
  `docs/native-ufs-transport.md` has one for this phone, made for another file system. That driver writes the owner's data, so
  it is work of its own. The core sleeps in WFE between requests; it is not lost to heat. [A]

### 5.4 Sleep

- PSCI 0.1 style node: `cpu_on` 0xC4000003, `cpu_off` 0x84000002, `cpu_suspend` 0xC4000001. [V] SOC-DTS 5669. Core idle state
  parameter 0x10000, cluster 0x80, SoC idle 0x100, system sleep 0x400. [V] LOS `exynos-cpupm.c`, `exynos-pm.c`.
- HAKIOS `arch/arm64/kernel/psci_smp.c`: at sleep the other cores do CPU_OFF and the last waits in WFI. The boot-arg
  `sleep_wake_after=N` wakes it after N seconds, made for this test. [V]
- Stages: (a) panel, touch and GPU off, screen dark, all cores idle; (b) CPU_OFF of five cores; (c) deeper core idle
  (0x10000); (d) real system sleep 0x400, which loses the state of most blocks, so every driver must save and restore, and
  the power manager (ACPM) must agree. (d) is weeks. [A] (a)+(b) is where most of the gain is likely, unmeasured. [A]
- **First step:** `sleep_wake_after=10`, no Wi-Fi: log which cores went off and came back. Watch: the code asks
  PSCI_AFFINITY_INFO, which an old-style PSCI may not have. [A]
- Risk: a phone that does not wake; the power key held restarts it. Nothing permanent. Effort: (a)+(b) 3-6 days, medium.

## 6. Upscaling by the display controller

- Six DPPs feed the DECON. Two can enlarge, up to 8x: **VGRFS** (channel 1: IDMA 0x19076000, DPP 0x19026000) and **VGS**
  (channel 5: IDMA 0x19074000, DPP 0x19025000). [V] SOC-DTS 6556-6655 (`scale_up`), LOS `cal_9820/decon_reg.c` channel map.
- Needed: 1440/828 = 1.739 and 3040/1792 = 1.696. Within limits (1/2 to 8x). [V] LOS `dpp_drv.c:254-259`. The two differ by
  2.5 %, as with today's stretch: no new distortion.
- Compressed (block) buffers and scaling do not go together. [V] LOS `dpp_drv.c:406`. Ours is linear. [A]
- The scaler's registers are at the same offsets as on the 9810 (compared header to header): input size 0x18, output
  0x2C, ratios 0x44/0x48, coefficients 0x200/0x290. [V] So SCION `drivers/gpu/hakios.exynos_dpu.c` (`fb_dpp=1`), with its
  smooth-filter coefficients and its fall back on error, fits after changing addresses and channel. Its result **was not
  confirmed on the S9**. [R]
- HAKIOS `drivers/iokit/MiniIOMobileFramebuffer.cpp` already finds the active channel and flips buffers in low memory. [V]
- No IOKit change: iOS keeps seeing 828x1792. The panel's stream (DSC) is unchanged, since the window leaves the DPP at
  1440x3040. [A]
- Beyond the CPU time saved: the GPU could draw straight into the 828x1792 buffer the DPP reads. It must lie below 4 GB
  or behind the display's SysMMU. [A]
- **Overlap:** commit e1e3750 of OLD ("the kernel's job that stretches a frame over the panel") does the same job on the
  GPU. If it works, the DPP is a second improvement (it frees GPU time and memory traffic), not an urgent one. [A]
- **First step:** log the attributes, the current channel and the error register (DPP `+0xD08`) for all six, reading only;
  then one test frame through channel 1 for five seconds, and back.
- Risk: a black or torn picture until restart; use the fall back. Nothing permanent. Effort 2-4 days, low to medium.

## 7. The rest, short

| | GPS | SD card | NFC | Fingerprint |
|---|---|---|---|---|
| Part | Broadcom 4775, the sensor hub's chip [V] | `dwmmc2@13D00000`, SPI 0xFA, detect gpa1-5; LDO2 (signals), LDO15 (card) [V] | `sec-nfc@27`, hsi2c_20, supply LDO22 [V] | `qcom,qbt2000`, ultrasonic, SPI owned by the secure world [V] |
| Open driver | LOS `bbdpl/` carries bytes only; positions come from Broadcom's closed `gpsd` | LOS `dw_mmc-exynos.c`; JESVI `redwood_sdcard.c` | LOS `sec_nfc.c`; mainline `s3fwrn5` | LOS `qbt2000_common.c`, transport only |
| Others | S20: fixes only with the closed daemon in a lab [R] | S20: exFAT read and write in Files [R] | none found | S20: enrols, never matches [R] |
| iOS side | locationd; HAKIOS `components/location` [V] | Files | AppleStockholmControl, an NXP part [A] | Touch ID with Apple's secure enclave [A] |
| First step | after 3: count position messages | log detect pin and card's CID | log chip's answer at 0x27 | none |
| Risk | none | a wrong write harms the card's data: start read-only | none | none |
| Effort | 10+ days, may fail | 3-5 days | 10+ days, little use | not reasonable: needs Samsung's trusted app |

For a position without GPS, Wi-Fi location through Apple's service may already work once Wi-Fi has internet. [A]

## 8. Not verified

- No register was read on the phone for this page; every address is from source.
- The place of `mfc_fw.bin` on the S10, and the function table of iOS 27's VideoToolbox.
- Whether iOS 27.2's Safari decodes through videocodecd.
- The licence of each JESVI file under `tools/cellular`, and whether the shipped daemons match their sources.
- Whether board revision 26 is this phone's revision (pins and sensors may differ).
- Search on the web was limited: "none found" is not "none exists".

## 9. Ranking: value to the owner against effort

Order: what to do first. The owner's first wish is video; the three small jobs above it cost about a week together.

| # | Subject | Value | Effort [A] | Hardware risk | Blocked by |
|---|---|---|---|---|---|
| 1 | Governor counts M4 as A55 (5.2) | high | hours | none | `mali.c` in another agent's hands |
| 2 | Battery level, reading only (4) | high | 1-2 days | none if read-only | lock shared with vibration |
| 3 | Display upscale by DPP (6) | high, medium if the GPU job works | 2-4 days | none lasting | nothing |
| 4 | **Video decode, MFC** (1) | **very high** | 8-15 days | none lasting | low memory; iOS 27's private table |
| 5 | MSCL scaler, port of ours (1.6) | medium | 1-2 days | none lasting | nothing |
| 6 | Sensors: rotation, light, proximity (3) | high | 5-8 days | low | firmware table's version |
| 7 | Sleep, stages a and b (5.4) | high | 3-6 days | none lasting | drivers' stop and restart |
| 8 | Modem: data, then SMS (2) | very high | 5-11 weeks | low if EFS stays read-only | modem boot; SIM and carrier tests |
| 9 | SD card (7) | medium | 3-5 days | card's data | nothing |
| 10 | Calls over VoLTE (2.4) | high | months, may fail | low | 8, and the carrier's IMS |
| 11 | GPS (7) | medium | 10+ days, may fail | none | 6; Broadcom's closed daemon |
| 12 | System sleep 0x400 (5.4) | medium | weeks | none lasting | every driver |
| 13 | JPEG, NFC, two more A55, fingerprint | low | large | none | not advised |
