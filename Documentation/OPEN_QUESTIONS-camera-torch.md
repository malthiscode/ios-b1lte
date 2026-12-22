# Open questions: the Galaxy S10's camera and flashlight

For `drivers/board/s10_torch.c`, `drivers/board/s10_camera.c` and `components/camera`. Nothing below was settled on the phone
under this kernel; what the old iOS port showed on the phone is said as such.

## cameracaptured

- Proven, from the crash stacks of a boot of the S10: the abort (`functionGraphs[0].nodes[0].name cannot be nil`) comes from
  `FigCapturePreloadShaders`, CoreImage building a stitched Metal function through our Metal driver. `inject_capture.c` leaves
  that preload out. The old port's daemon stayed up with the same change; this one has not run yet.
- The cause under it is open: a function of CoreImage's has no name in our Metal driver. A filter that needs the same graph
  at capture time (portrait, a photographic style) would meet it again.

## Flashlight

- The registers, the currents and the button worked on the old port. Control Center's button needs the loader's `torch=3`
  here; not tried.
- No time limit and no temperature check, at up to 100 mA.

## Rear camera (S5K2L4)

- The ring is mapped cached and flushed before each read; the old port's was ordinary kernel memory. A picture with stale
  stripes of 64 bytes would mean that this does not hold in the loader's window.
- Which way up: `upside_down` is 0, as nothing tells. A picture on its head needs 1.
- Black level 64: assumed, as on the old port. No colour matrix (`fw/camera-s5k2l4.isp` does not exist): colours will be off.
- The sensor runs at 2016x1512, so a photo is that picture enlarged to 4032x3024 (camera_device.c), not 12 megapixels.
- The CPU copies and packs each frame. The old port measured about 48 ms of CPU a frame for its whole chain; not measured here.
- The lens (AK7374, `s10_cam_focus=1`): never addressed on a phone, by either port.
- CMU_TOP's ISPPRE bus is put back at the stop, which the old port did not do: a second start is untried.
- The tele (S5K3M3), the ultra-wide (S5K3P9) and the front sensor are not driven.
