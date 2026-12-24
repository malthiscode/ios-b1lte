# GPU frame chain (Galaxy S10, iOS 27 userland)

How a frame gets from Core Animation to the panel, where its time goes, and what to set and measure. Userland
sources are in beyond2lte-ios-refactor (branch ios-27, `gpu/scion27`); kernel sources are here.

## The path

1. **Core Animation** (backboardd, and apps through CA's server) encodes Metal command buffers. Metal is
   `/hakios/lib/HakiosMetal.bundle`: the frontend `StarbiteMetal` plus the native driver `libmali_metal.dylib`
   (mali-metal). It turns passes and draws into Bifrost job chains. Pipelines compile AIR -> NIR -> Bifrost on the
   CPU, on first use (see the shader cache below).
2. **Submit**: `BoardMali.cpp` (`kPanfrostSubmit`) hands the chains to `drivers/board/mali.c`. Each surface buffer
   in the job records its sequence number (`maliSeq`). The job ends on the GPU interrupt.
3. **Swap**: `MiniIOMobileFramebuffer.cpp` waits for the surface's GPU work (`MiniIOSurfaceDrawn` ->
   `HakiosMaliDrawn`). CA draws 828x1792, so the kernel scales it on the CPU into a 1440x3040 buffer in the lowdma
   window. Then `deconFlush` points DECON at it. DECON scans out only a panel-sized buffer; it has no scaler of its
   own here (the QSEED code is for the Qualcomm DPU).

### The stretch by the GPU (boot-arg `fb_gpu=1`, off by default)

`HakiosMaliScale` (`BoardMali.cpp`) has the Mali write the 1440x3040 buffer itself, with one fragment job: no vertices,
no tiler, a pre-frame shader that samples the frame bilinearly at every pixel. The job is made on the Mac by
`mm-scalejob` (beyond2lte-ios-refactor, `gpu/scion27/mali-metal/mmtest/scalejob.c`) and kept in
`drivers/iokit/hakios.mali_scale_job.h`; the kernel fills in three addresses. To make it again:

    make OUT=out/host-nosan SAN= out/host-nosan/bin/mm-scalejob     # in mali-metal
    out/host-nosan/bin/mm-scalejob 828 1792 1440 3040 > <hakios-s10>/drivers/iokit/hakios.mali_scale_job.h

It runs ahead of the queued jobs (`hakios_mali_urgent`), since its picture is already drawn. The panel's three buffers and
the last four frame surfaces stay in the GPU's tables. Swaps of several layers, a recording and other sizes still go
through the processors. Not done within 100 ms, or failed: the processors draw that frame. Both ways are reported by the
same line, `stretched (fb_gpu=N): ...`, every five seconds.

## Clocks (boot-arg `s10_dvfs`, off by default)

HakiOS sets no Exynos clock: `cpufreq.c` is for the Snapdragons' EPSS, and `mali.c` keeps the G3D at S-Boot's
260 MHz. The old port measured A55 1053, A75 1222, M4 1378 MHz as S-Boot leaves them; after its ACPM requests they
were 1456, 2210 and 2080, with the GPU just under 650 MHz. `s10_dvfs=` in `drivers/board/mali.c` sends the same
requests on ACPM channel 5.

| boot-arg | meaning |
|---|---|
| `s10_dvfs=1` / `2` / `3` | CPU clusters / GPU / both |
| `s10_cpu_khz0=` `1=` `2=` | A55, A75, M4 rates (default 1456000, 2210000, 2080000) |
| `s10_gpu_khz=` | the GPU gets the highest fvmap level strictly below this (default 650001) |

With `s10_dvfs` on, a thread also throttles on the TMU and follows the load (`s10_thermal=0` turns both off):

| boot-arg | meaning |
|---|---|
| `s10_thr_hi=` `s10_thr_lo=` `s10_thr_crit=` | degrees C: one level down from 83 (unless already cooling), back up at 80, the floor at 95 |
| `s10_gov=0` | no load governor: each group stays at its thermal cap |
| `s10_gov=2` | the processors' groups at the slowest level that holds their work (looked at every 10 ms, slower after 80 ms) |

The governor looks every 30 ms. A group whose busiest core is 70 % busy or more goes to its cap at once; under 30 % it
goes one level slower. The GPU follows its share of time in jobs. Log: `s10_thermal: ... at most N kHz` at each cap
change, and every 10 s the temperatures, rates, loads and the number of changes.

Six of the 8 cores run: the two M4 (MPIDR 0x100, 0x101), the two A75 (0x400, 0x500) and two A55 (0x200, 0x300). The other
two A55 are not started.

## Shader cache

mali-metal reads from, in order: the process's memory; `/var/local/m2v-cache/u501/mali-metal` (writable, but
`/private/var` is a memory filesystem, empty at every boot); and `/hakios/lib/HakiosMetal.bundle/mali-metal-cache`
(read-only, in the image). Do not put entries in `etc/var.skel`: init reads only its first 16 KB
(`init/init.c`, `skeleton[16384]`). How to rebuild the image's entries on the Mac is in `gpu/scion27/mali-metal/README.md`
(beyond2lte-ios-refactor). After changing them, re-sign the bundle with `codesign -f -s -`.

## Depth and stencil

RenderBox (SwiftUI's renderer, in SpringBoard, the widget renderer, Settings) draws with a memoryless
Depth32Float_Stencil8 texture. While mali-metal refused it, RenderBox asked again without end: 485 of 485 and 499 of 499
stack samples of one SpringBoard thread (boot-hw1, boot-hw2), a whole core. mali-metal now keeps depth and stencil in the
tile buffer: cleared or undefined at the start of a pass; loading, storing or sampling them is refused by name.
`mmtest depth W H` checks it on the GPU.

## Wallpaper

With `metal=1` PosterBoard keeps Mercury, which opened Metal and then made no texture and no pipeline (boot-hw2).
`poster_collections=1` takes the collections poster instead, with the system's own default wallpaper (7565, iOS 17), which
CoreAnimation draws. It is there for this screen class (414w-896h@2x). The owner saw the wallpaper with it on boot-hw4.

## What to measure

| log line | what it tells |
|---|---|
| `mali-metal: B2L compiled vertex/fragment NAME in N ms (... M of them from DIR)` | a compile on the phone. M counts the hits from the image's cache |
| backboardd `frame timing ... compiles ... slowest` | frames held by compiles |
| `s10_dvfs=N: ACPM channel 5: parse 0 ...`, `this core now at ~N MHz`, `G3D (vclk 10) asked for N kHz: 0` | the clock requests and the measured result |
| `N frames in N ms, N us each in the driver`, `fps:` | the CPU scaling cost per frame, and frame rate |
| SpringBoard in `ps` (CPU, memory) | the Depth32Float_Stencil8 refusals (`F tex xN` row) |
