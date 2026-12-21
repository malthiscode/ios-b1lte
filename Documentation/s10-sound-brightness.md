# Galaxy S10 (beyond1lte): loudspeaker and panel brightness under Darwin 27

This page covers how Darwin 27, running with the iPhone 11 identity (iPhone12,1), reaches the S10's loudspeaker
and the brightness of its panel. The hardware sequences come from the older port (B2LAudio.h, B2LPanel.h). The
side that faces Darwin is HakiOS's: the HAL plug-in, `/dev/hakios-audio`, `hw.backlight` and
`libhakios-brightness`. Open points are listed in [../OPEN_QUESTIONS-audio-backlight.md](../OPEN_QUESTIONS-audio-backlight.md).

## Sound

```
app / SpringBoard ── AudioQueue, system sounds ──> audiomxd (CoreAudio's HAL, VirtualAudio "Speaker" port)
  └─> HakiosAudio.driver (components/audio/audio_plugin.c): "hakios: audio: playing" / "stopped after ..."
        │  write() of 48 kHz s16 stereo frames, ioctl HAKIOS_AUDIO_SET_VOLUME
        ▼
  /dev/hakios-audio (drivers/board/audio.c): "hakios-audio: N s written at ... peak P% of full scale"
        │  hakios_audio_set_sink()
        ▼
  drivers/board/s10_audio.c: (L+R)/2 into the RDMA0 ring (170 ms), ABOX RDMA0 -> SPUS -> SIFS0 -> UAIF1 (6.144 MHz)
        └─> CS35L40 bot@0x40 (bit-banged I2C): powered up when non-silent samples arrive ("B2L AUDIO: ios-play
            amp=on"), down 3 s after the last ("ios-stop ... peak="). Level ceiling s10_audio_max (default 48 =
            -6 dB in 1/8 dB).
```

What made Darwin's sound reach the speaker: audiomxd's I/O thread asks for a real-time computation of 1200 ticks,
which is 50 us on Apple's 24 MHz timebase. The S10's timebase runs at 26 MHz, so 1200 ticks are 46 us, under
XNU's 50 us least, and the kernel refused the request. With the I/O thread refused, every start failed with -66681
(audiomxd: "thread_policy_set failed", "AQMEIO timed out after 3.000s"). `kernel/patches/0004-mach.patch`
(thread_policy.c) now raises such a request to the least.

System sounds (keyboard clicks, the lock sound) obey Silent Mode. While it is on (Control Center, the bell),
they are written as silence ("peak 0%").

## Microphone (s10_mic=1, off by default)

```
Voice Memos ── audiomxd ──> HakiosAudio.driver (device "Codec")
        │  read() of 48 kHz s16 mono, only while something records
        ▼
  /dev/hakios-mic (drivers/board/s10_mic.c)
        ▲  the ring, +80 MB of lowdma=
  digital microphone -> CS47L93 IN3L -> AIF1 -> ABOX UAIF0 -> NSRC0 -> SIFM0 -> WDMA1
```

The old port brought the codec up on the phone (ID 6371, FLL1 locked, IN3L on) but **never recorded any sound**. The
capture behind it is the Galaxy S9's and had not run on an S10 when this was written.

The loader's low-DMA window (`lowdma=0xc1000000 lowdma_mb=128`): display 0 to 34 MB, speaker ring at 64 MB (128 KB),
microphone ring at 80 MB, Wi-Fi at 96 MB (708 KB). Nothing enforces that split.

## Brightness

```
Control Center slider (DisplayModule) ── needs CBBrightnessControlAvailable = true to be usable
  └─> SpringBoard ── BrightnessSystemClient ──> backboardd's BrightnessSystem
        -setProperty:{ Brightness = 0.54; Commit = 0; CommitType = 0; } forKey:"DisplayBrightness"
  libhakios-brightness.dylib (components/brightness/inject_brightness.c, in SpringBoard, backboardd, Preferences):
        notifies CBBrightnessControlAvailable = true, answers it to copyPropertyForKey:,
        writes the dictionary's Brightness x 1000 to hw.backlight.level
        ▼
  drivers/board/backlight.c (hw.backlight.*, backend "s10-dcs")
        ▼
  drivers/board/s10_backlight.c: level -> nits -> AOR, DCS writes to the S6E3HA9 through DSIM0 (0x19080000):
        "s10_backlight: AOR xxxx (N steps)"
```

## Boot-args

`s10_audio=1` (the speaker sink), `s10_audio_max=N` (the ceiling, 1/8 dB under the top, at least 24),
`s10_mic=1` (the microphone), `s10_mic_stage=N` (its bring-up, 1 to 5),
`s10_audio_stage=6` (the audible 1 kHz bring-up beep; 7, the default, is silent), `s10_backlight=1` (the DCS
backend), `bl_trace=1` (every brightness key set or asked for, with its value, from libhakios-brightness).

## How to test

- Sound without Darwin: a line of rc.jobs, `/hakios/bin/sound_test level 0.2 raw 1`, writes a tone straight to
  `/dev/hakios-audio`.
- Sound through Darwin: `/hakios/bin/sound_test springboard route level 0.2 tone 1` (an AudioQueue). Expect
  "AudioQueueStart: 0", "hakios: audio: playing" and "B2L AUDIO: ios-play amp=on ... lost=0". For audiomxd's
  own errors, add `/hakios/bin/oslog (process=="audiomxd")&&(messageType==16||messageType==17) &`. init splits a
  line on spaces and has no quoting, so the predicate cannot contain spaces.
- Microphone: "s10_mic: ready" at boot, then record in Voice Memos, or a line of rc.jobs `/hakios/bin/record_test 5`.
  Expect "s10_mic: listening ... it writes" and, at the end, "s10_mic: stopped: ... peak N": a peak well above 0 that
  follows the voice is the proof.
- Brightness: with `bl_trace=1`, moving the slider gives "BrightnessSystem set DisplayBrightness ... Brightness =",
  then `sysctl hw.backlight.level` on the USB console changes and "s10_backlight: AOR" lines follow.
- A library put into the image must be signed (`ldid -Cadhoc -S`; `otool -l` shows LC_CODE_SIGNATURE).
  dyld skips an unsigned inserted library without a word.
