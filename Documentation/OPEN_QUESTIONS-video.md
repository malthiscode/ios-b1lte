# Open questions: the Galaxy S10's video decoder and encoder

For `drivers/board/s10_mfc.c`, `drivers/iokit/S10MfcSurface.cpp` and `components/video/inject_video.c`. Seen on the
phone (boot-hw40): the firmware starts (version 0x1300, dated 21-07-20), and 30 pictures of H.264 at 640x368 are decoded
bit for bit, in one piece of memory and through the SysMMU. **No program has had a video decoded by it yet.**

- **The end of a drain.** The S9's firmware answers COMPLETE_SEQ; this one goes on answering that it has no picture, 100000 times
  on boot-hw40. The driver now takes the first such answer for the end: not run on the phone yet.
- **The version register** reads 0x1284b807 before the firmware runs, 0x1300 after: it is the firmware that writes it.
- **HEVC and 1080p** have not been decoded on the phone.
- **The clock.** With `s10_mfc=12` the rate is asked of the APM's firmware, vclk 14, among those of `mfc_qos_table` in the phone's
  device tree: 134 MHz below 255325 macroblocks a second, 267 below 1099667 (1080p at 60), 400 below 1706525, then 666. Not run on the
  phone. The same table raises the bus and the memory (INT, MIF) with it: not done here, and not known what they run at. With
  `s10_mfc=2` nothing sets it: what the bootloader left, 133 MHz by CMU_TOP's mux and divider.
- **Off when idle.** With `s10_mfc=12` the clocks and the power domain go off 10 s after the last client, as Samsung's CAL does it. Not run
  on the phone: that EL3, behind the hypervisor, answers the firewall's save and restore for this domain (SMC 0x82000410 with
  0x18820204) is the doubt; a refusal is seen and nothing is then touched. With `s10_mfc=2` they stay on after the first use. What that costs
  the battery is not measured.
- **Spare bytes of a plane.** 256, as Samsung's driver has them; the S9+ was seen to need 64.
- **HEVC and still pictures.** With `s10_mfc=3` VideoToolbox may also give the block the tiles of HEIC photos, each a small
  stream of its own. Not known whether the block takes them, or whether it is slower than software. Hence `2`, H.264 only.
- **A program's session after a failure.** VideoToolbox is told of a malfunction; that each program then opens another
  session, which goes to software, is assumed.
- **A refused unit** drops its picture; those after it are shown as the firmware conceals them, until the next sync picture.
- **videocodecd's sandbox** may forbid opening `/dev/hakios-mfc`. cameracaptured opens its device; this one was not tried.
- **The encoder** has never run on the phone. Its registers, context (0x19000) and reference sizes are those of Samsung's 9820 sources. The
  S9+'s driver also writes the size to 0xF770 and 0xF774: Samsung's 9820 header has no name for them, so they are not written here.
  Taken from the S9+ and not found in Samsung's: the rate control's mode (0xF7A4 = 0x12), its quantizers' bounds, 0xFBAC = 0x78.
- **One user at a time** of the whole block: while a video is held open by a player, the camera's encoder is told EBUSY, and the reverse.
  That VideoToolbox then takes a software H.264 encoder is assumed.
- **4K** is not encoded (the memory window holds 1080p's references).
- **Not done:** more than 8 bits, VP9, interlaced streams (software), two sessions at once (the second is software's),
  the interrupt (the driver looks every 250 microseconds).
