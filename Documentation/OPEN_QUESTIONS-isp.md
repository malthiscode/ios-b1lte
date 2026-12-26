# Open questions: the Exynos 9820's camera ISP

Question: can the chip's own ISP make the rear camera's pictures (S5K2L4) instead of the processor? A study of sources and
files; **nothing here was tried on a phone and no driver was written.** Marks: [V] read in a source or a file, [M] measured on
the phone before this study, [G] a guess.

Sources: LineageOS `android_kernel_samsung_exynos9820` @ d6b3f0e3, `drivers/media/platform/exynos/fimc-is2` (below: `is2/`),
the phone's device tree, and the owner's own `fimc_is_lib.bin` (looked at for its strings and addresses only).

## Answer

| Way | Answer | Cost |
|---|---|---|
| Whole ISP from public registers | **No** | the registers are not published |
| Whole ISP with Samsung's library in our kernel | Possible on paper, **not advised now** | 4 to 8 weeks [G], may fail |
| MCSC alone (scaler and conversion) | Would work, **no gain** | 3 to 5 days [G] |
| Raw frames packed by the camera's DMA | **Yes, first**: saves up to about 20 ms a frame | half a day and one test [G] |
| Picture made by the GPU | **Yes, second**: takes the 40 ms of processor away | 1 to 2 weeks [G] |

So there is no `drivers/board/s10_isp.c`: it would switch on blocks that cannot be told what to do.

## Where the time goes today [M]

hw41, preview 1654x1240, 60-frame averages (`camera: timing:`), the last of four lines:

| Step | Time a frame |
|---|---|
| read of the frame (`s10_camera_read_locked`: cache flush, 16 bits to RAW10, copy), one core | 21.5 ms |
| statistics | 0.8 ms |
| the picture, 4 cores | 18.0 ms (41.5 ms of processor) |
| sum, one after the other | 40.3 ms, 24.8 a second |

More than half of a frame's time is not picture making: it is the kernel packing 16-bit pixels into RAW10, which
`camera_isp.c` then unpacks. Without it a frame would take about 19 ms, enough for 30 a second (a calculation, not measured).

## Why not from public registers

- The chain is CSIS -> 3AA (black level, lens shading, white balance, statistics) -> ISPLP or ISPHQ (demosaic, noise, colour,
  gamma) -> MCSC (scaling, NV12 to memory). [V] The order; what each block holds is common knowledge of the family. [G]
- `is2/hardware/fimc-is-hw-3aa.c` and `fimc-is-hw-isp.c` write no register: every action is a call into the library
  (`chain_create`, `object_create`, `set_param`, `shot`, ...). Without it `open` answers EINVAL. [V]
- `is2/hardware/sfr/` has register headers for MCSC, VRA and older scalers. For the ISP there is one, for another version
  (v310), with four crop registers. None for this 3AA or ISP. [V]
- Known without the library: addresses (3AA 0x17190000 and 0x172A0000, ISPLP 0x17430000, ISPHQ 0x17730000, MCSC 0x17440000),
  power domains (PMU +0x2500, +0x2480, +0x2400, each with its secure call), clocks, SysMMUs, interrupts. [V] Enough to switch
  the blocks on, not to make a picture.
- The registers could be found by watching the library work. That needs the library running first.

## Samsung's library

What speaks for it:
- Its interface is public (`is2/interface/fimc-is-interface-ddk.h`: 20 functions, the parameter structures), and it takes raw
  frames from memory (`dma_input` of `taa_param_set` and `isp_param_set`), so the sensor's timing would not matter. [V]
- The owner's phone has `fimc_is_lib.bin` (4.4 MB, S5E9820, April 2021) and the sensor's tuning `setfile_2l4.bin` (4.1 MB). [V]

What speaks against it:
- It is code for the main processor, not firmware for a separate one: it would run **inside our kernel with every right**, and a
  fault in it is a panic. (The video block's firmware runs on that block's own processor.) [V]
- It is linked at one fixed address, 0xFFFFFF80FA000000 (some 11,400 pointers in the file point there). [V] Whether our
  kernel can map that address was not checked.
- It wants 59 functions of Linux's from us: tasks, timers, semaphores, locks, interrupts, memory for the devices. It uses
  floating point, in tasks and at its start. [V] XNU's rules for those differ.
- 62 MB of heap plus device memory. [V]
- Exposure and white balance are in a second library (`fimc_is_rta.bin`, 4 MB). Whether ours could be handed in instead
  through `set_ctrl` is not known.
- The structures must match this build of the library to the byte (`struct camera2_shot` is large). The kernel source is not
  proven to be the one this file was built with.
- Neither file may be committed. They would come from the owner's phone, as the video block's firmware does.

The signature after the library is checked by the hypervisor on Samsung's kernels; nothing in the driver's own loader checks
it. [V] That it does not matter to us is a guess.

## MCSC alone

- It can read from memory: `in_dma` is supported on this chip (v5.0), up to six outputs, scaling, NV12 out. [V]
- Its input is YUV 4:2:2 or grey. No raw and no RGB input was found. So the processor would still do everything before it. [V]
- The Camera app asks for one picture a frame here (PrimaryScaler, SecondaryScaler 0) [M]: nothing is left to scale.
- If a second size is needed (video beside the preview), MSCL (0x18B10000) does it: the old port scaled 1440x1920 to 720x960 in
  2.6 ms against 27 ms. [M, old port] It is far simpler to drive. It takes RGB too, not raw. [V]

## What to do instead

1. **Packed raw frames.** The format register of the camera's DMA (`DMA_FORMAT`, +0x04) has `DMA_N_PACK10`, bit 6, on chips
   after the first revision, and `STORAGE_MODE`, bit 4, which stores a packet's bytes as they came. [V] The second should be
   MIPI RAW10, exactly what `/dev/hakios-camera` gives. [G] Samsung's driver sets neither for a RAW10 sensor. [V]
   Test: one frame with each, compared with a 16-bit one of a still scene. To find out: the order of the bits, the length of a
   line in memory, whether `DMA_SIZE` counts pixels or bytes. The smaller frame cannot overrun its slot in the ring (five
   bytes for four pixels against eight), unless the size's unit changes: keep the slots at 16-bit size for the test.
   Then `read()` is a flush and a copy of 3.8 MB instead of 6.1 MB repacked.
   If neither works: give the reader the 16-bit pixels as they are and let `camera_isp.c` take them (its format 1 is RAW10, so
   a second format).
2. **The GPU makes the picture.** One pass over the picture: the cell's four values, black level, shading grid, gains, matrix,
   curve, out as NV12. About 2 million pixels at 1654x1240, a small load for a Mali-G76. [G] No block of the chip has to be
   discovered. Open: the compute or render path of our Metal driver inside `cameracaptured` (CoreImage's stitched functions
   fail there, OPEN_QUESTIONS-camera-torch.md; a plain function was not tried), and what it costs the interface's own frames.
   It needs the camera's and the Metal driver's owners together.
3. **The library**, only if the pictures' quality, not their speed, becomes the problem: that is what it alone would bring
   (Samsung's noise reduction and tuning).
