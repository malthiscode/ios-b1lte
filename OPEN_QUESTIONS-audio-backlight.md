# Open questions: S10 audio and backlight (s10_audio.c, s10_backlight.c)

## Audio
- Assumes S-Boot leaves pd-aud on, PLL_AUD0 locked and the ABOX clocks open, as the old port measured (B1L-0211/0212)
  when booted the old way. Under HakiOS's loader this is not verified; if not, the driver logs "abox skipped" /
  "uaif1 skipped" and does nothing (it never powers pd-aud or the PLL on: the old port never did either).
- The ring must be physically below 4 GB (RDMA addresses are 32 bit): kmem_alloc_contig with max_pnum 4 GB.
  Not verified that this HakiOS kernel has free contiguous RAM there; if not, "beep skipped (no contiguous ring below 4 GB)".
- The ABOX SysMMU is assumed in bypass (never enabled), as in the old port. Unknown under HakiOS's loader.
- The volume is polled from hakios_audio_volume() every 10 ms (old port: called from the ioctl); same values.
- Headphone codec CS47L93 (spi@10470000), earpiece (rcv@41 output), microphones (old B2LMic.h): not ported
  (the old port only drove the loudspeaker; the mic was out of the task's scope).

## Backlight
- board/backlight.c has no backend for an Exynos DSIM; s10_backlight.c reads hw.backlight.level / power, and
  hw.backlight.shown when automatic brightness is on. By hand, the thermal cap is still not followed.
- Mapping HakiOS level (0..1000, perceptual) -> nits: chosen here as 1 + 1059 * level^2.2 nits (backlight_core.h's
  curve); the old port took nits directly from CoreBrightness. To be checked by eye.
- Display off (power 0) goes to the darkest AOR (2 nits), not black: the closed command list has no 0 and no
  display-off; turning the panel fully dark needs a command the old port never validated.
- Top luminance is set by the bootloader's gamma (old shortcut); if 1060 nits looks too dim, the gamma would need driving.
- Assumes S-Boot leaves DSIM0 in command mode (checked at start; the driver stops if not).

## Light sensor (s10_ssp.c)
- Never run on a phone: the pins, the clocks, the hub's answers and its firmware are from Samsung's sources, the live
  device tree and the owner's boot image. SCION saw the same hub work on a Galaxy S9, Jesvi on a Galaxy S20.
- The panel's light, which Samsung tells the hub so that it can take it off the reading: the AOR's ratio is Samsung's own
  sum; the brightness beside it is worked out for a gamma left at 420 nits, which is what S-Boot is thought to leave.
  How the hub's firmware uses either is not known. A reading that rises with our own brightness in a dark room would
  mean one of them is wrong (the curve would then feed itself: `sysctl hw.backlight.auto=0` stops it).
- The curve is backlight.c's for every phone, not made for this panel or this sensor's window. To be checked by eye.
- Motion, compass, pressure and proximity are behind the same hub and are not started.

## Darwin 27 (iPhone12,1) on top of these drivers
- Real-time threads: Darwin asks for them in ticks of Apple's 24 MHz timebase (audiomxd's I/O thread: 1200 = 50 us).
  The S10 counts at 26 MHz, so the kernel now raises a computation under its 50 us least to that least
  (kernel/patches/0004-mach.patch, thread_policy.c). Every other request is still read in 26 MHz ticks, 8% shorter than
  Darwin meant. Should the board scale all time constraints by 26/24? Nothing seen breaks from it so far.
- Silent mode: Control Center showed "Silent Mode: On", and system sounds (keyboard clicks, lock sound) were written as
  silence (peak 0%). The S10 has no ringer switch. Where Darwin 27 keeps that state for an iPhone 11 without its switch
  service is not known, so nothing forces it.
- The first write of each play loses about 24 ms ("the sink was full"): the HAL writes further ahead than the 170 ms
  RDMA ring holds. The sink drops those frames and does not wait.
- Control Center's DisplayModule learns whether its brightness slider may be used only from CoreBrightness's
  CBBrightnessControlAvailable notification. libhakios-brightness answers true. How Darwin would compute it itself (an
  AppleARMBacklight service, as the old port published under AppleCLCD with N104's /backlight values) is not ported.
- Only the dictionary's Brightness is taken; Commit/CommitType (a drag's steps vs its end) are not looked at: every
  step goes to the panel.
- Keyboard clicks were not confirmed by ear (the lock sound was); with Silent Mode on, system sounds are silence.
- SpringBoard was seen at 100% of a core, its footprint growing to 3 GB within about 10 minutes, with mtl2.log refusing
  the same texture (format 260, 636x199) again and again. That is GPU work, not these drivers'. It ends in a
  SpringBoard/backboardd restart (boot spinner) after some use.

## Microphone (s10_mic=1, not run yet)
- WDMA1's CTRL0 fields (format, burst, bit 5) are RDMA0's: Samsung's header names only ENABLE for a WDMA.
- NSRC0's sample bank is given a size of 512 bytes and keeps its start; the old port set a start too (an inference).
- UAIF0's CTRL1 word (0x0984f000), the pins' functions and the route are the old port's; none has carried a sample.
- The codec, its clock and its 1.2 V stay on for the whole run: the battery's share is not measured.
- The +8 dB on IN3L is the old port's guess; nobody has heard it.
