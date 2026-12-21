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
