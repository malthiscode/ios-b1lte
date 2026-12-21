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
- board/backlight.c has no backend for an Exynos DSIM; s10_backlight.c reads hw.backlight.level / power instead of
  adding one. So automatic brightness and the thermal cap are not followed. A hook in backlight.c would fix it.
- Mapping HakiOS level (0..1000, perceptual) -> nits: chosen here as 1 + 1059 * level^2.2 nits (backlight_core.h's
  curve); the old port took nits directly from CoreBrightness. To be checked by eye.
- Display off (power 0) goes to the darkest AOR (2 nits), not black: the closed command list has no 0 and no
  display-off; turning the panel fully dark needs a command the old port never validated.
- Top luminance is set by the bootloader's gamma (old shortcut); if 1060 nits looks too dim, the gamma would need driving.
- Assumes S-Boot leaves DSIM0 in command mode (checked at start; the driver stops if not).
