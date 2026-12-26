# Open questions: the Galaxy S10's video decoder

For `drivers/board/s10_mfc.c`, `drivers/iokit/S10MfcSurface.cpp` and `components/video/inject_video.c`. Seen on the
phone (boot-hw40): the firmware starts (version 0x1300, dated 21-07-20), and 30 pictures of H.264 at 640x368 are decoded
bit for bit, in one piece of memory and through the SysMMU. **No program has had a video decoded by it yet.**

- **The end of a drain.** The S9's firmware answers COMPLETE_SEQ; this one goes on answering that it has no picture, 100000 times
  on boot-hw40. The driver now takes the first such answer for the end: not run on the phone yet.
- **The version register** reads 0x1284b807 before the firmware runs, 0x1300 after: it is the firmware that writes it.
- **HEVC and 1080p** have not been decoded on the phone.
- **The clock.** Nothing sets the block's rate; it runs at what the bootloader left. The log of a test has the time in the block and
  its longest picture. 1080p at 60 a second needs under 16 ms each. (At 640x368 the longest took 2.4 ms, up to 0.25 ms of it the driver's polling.) Samsung's table asks 134 MHz for 1080p at 30.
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
