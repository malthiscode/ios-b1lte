# Open questions: the Galaxy S10's video decoder

For `drivers/board/s10_mfc.c`, `drivers/iokit/S10MfcSurface.cpp` and `components/video/inject_video.c`. All of it compiles and
its host tests pass; **none of it has run on a phone**. Only one thing was seen there, under the old kernel: the block's power
domain is on after the bootloader.

- **Does the firmware answer as the Galaxy S9's?** The commands are that driver's and the registers are in Samsung's header
  for this chip, with the same meaning. `kern.hakios.mfc=2`, then `3`, tell.
- **The SysMMU.** Its page tables are written from Samsung's driver. `kern.hakios.mfc=13` decodes through it, `3` without it: if only
  `3` is right, the fault is there. Programs' pictures always go through it.
- **The clock.** Nothing sets the block's rate; it runs at what the bootloader left. The log of a test has the time in the block and
  its longest picture. 1080p at 60 a second needs under 16 ms each. Samsung's table asks 134 MHz for 1080p at 30.
- **Its clocks stay on** once the block was used, until the next boot. What that costs the battery is not measured.
- **Spare bytes of a plane.** 256, as Samsung's driver has them; the S9+ was seen to need 64.
- **HEVC and still pictures.** With `s10_mfc=3` VideoToolbox may also give the block the tiles of HEIC photos, each a small
  stream of its own. Not known whether the block takes them, or whether it is slower than software. Hence `2`, H.264 only.
- **A program's session after a failure.** VideoToolbox is told of a malfunction; that each program then opens another
  session, which goes to software, is assumed.
- **A refused unit** drops its picture; those after it are shown as the firmware conceals them, until the next sync picture.
- **videocodecd's sandbox** may forbid opening `/dev/hakios-mfc`. cameracaptured opens its device; this one was not tried.
- **Not done:** more than 8 bits, VP9, interlaced streams (software), encoding, two sessions at once (the second is software's),
  the interrupt (the driver looks every 250 microseconds).
