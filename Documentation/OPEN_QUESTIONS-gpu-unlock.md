# Open questions: unlock time, wallpaper, lock screen clock

- Mercury: why it draws nothing with `metal=1` is not known. On boot-hw2 its process was idle in its run loop, with no
  refusal from the driver. `poster_collections=1` goes around it.
- BackgroundShortcutRunner used 52 to 95 % of a core on boot-hw1 and boot-hw2. Its samples show Swift concurrency
  workers that sleep and wake; which task does it is not known.
- cameracaptured started 20 times or so in one boot, up to 32 % of a core. Why it ends is not known.
- The GPU governor's 300 ms hold (S10_GOV_GPU_HOLD) is a choice, not a measured optimum.
- mali-metal: a private (not memoryless) depth texture is accepted without memory; a pass that loads or stores it is
  refused. No program was seen doing that yet.
- mali-metal: 4-sample textures are still refused.

## The stretch by the GPU (`fb_gpu=1`)

- Not run on the phone yet. To compare: the `stretched (fb_gpu=N)` line with 0 and with 1 on the same screen.
- A job that times out while the GPU runs it may still write to the scanout buffer afterwards: a torn frame at worst, by
  the code; not seen or measured.
- Up to four surfaces of 828x1792 stay held by the slots (about 24 MB). Whether that matters under memory pressure is
  not known.
