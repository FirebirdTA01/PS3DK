# hello-spu-camera-convert

PlayStation Eye frames converted on four SPU threads. Each frame is converted
from packed YUV422 to byte RGBA, which is shown on screen, and to planar Y, U
and V. Every frame is checked byte for byte against the PPU converter.

## What it does

- **SPU threads:** four threads in one group (`spu/source/spu_yuv.c`), each
  owning a band of 120 rows. Per frame:
  1. The PPU posts a sequence number to every thread's inbound mailbox.
  2. Each thread converts its band eight rows at a time, with double-buffered
     DMA and four pixels per 32-bit-lane vector.
  3. Each thread writes the sequence number and the decrementer ticks it
     spent to its own 128-byte status line, after its data.
- **Mailbox protocol:** 0 asks a thread to exit. Before exiting it posts
  `0xFFFFFFFF`, and only then does the PPU join the group.
- **RGBA arithmetic:** the same integer BT.601 arithmetic as
  `hello-ppu-camera`'s `eye_yuv422_rgba`:

  ```
  luma = 298 * (Y - 16),  U' = U - 128,  V' = V - 128
  R = clamp(luma + 409 V' + 128)
  G = clamp(luma - 100 U' - 208 V' + 128)
  B = clamp(luma + 516 U' + 128)
  A = 255
  clamp(s) = 0 if s <= 0, 255 if s >= 65280, else s / 256
  ```

  The PPU therefore requires byte equality.
- **Planar output:** Y is 640x480, and U and V are 320x480 each: a plain split
  of the packed pairs.
- **Generated frames:** 16 frames go through the same path before the camera.
  Every Y and U byte value appears, and the second luma and V are
  pseudo-random, so both clamp ends are reached.
- **Camera frames:** 150 frames are captured in function-call mode through
  `hello-ppu-camera`'s capture loop. Each is converted on the SPUs, verified,
  and shown.
- **Timing:** per frame, the SPU wall time (mailbox to all done), the slowest
  thread's own busy time, and the PPU converter's time are measured and
  reported as averages.

## Output

- `SPU_CONVERT_SYNTHETIC` and `SPU_CONVERT_CAMERA` lines, each with:
  - `frames`, `rgba_mismatched`, `planar_mismatched`;
  - `spu_us_per_frame`, `spu_busy_us_per_frame`, `ppu_us_per_frame`.
- `SPU_CONVERT_MISMATCH`: the first differing byte, if any.
- `SPU_CONVERT_CLEANUP`: the group join.
- One verdict:
  - `SPU_CONVERT_OK`;
  - `SPU_CONVERT_NO_CAMERA`: the generated frames were verified and no camera
    is attached (RPCS3);
  - `SPU_CONVERT_QUIT`;
  - `SPU_CONVERT_FAIL` with the reason.

## Status

Measured on a retail PS3 with the PlayStation Eye (2026-12-05): `SPU_CONVERT_OK`.

| Frames | Mismatches (RGBA / planar) | SPU wall per frame | Slowest SPU busy | PPU converter per frame |
|---|---|---|---|---|
| 16 generated | 0 / 0 | 299 us | 286 us | 11183 us |
| 150 camera | 0 / 0 | 302 us | 286 us | 9650 us |

The four SPU threads convert a frame (RGBA and planar) about 32 times faster
than the PPU converter does (RGBA only). The group exited on request and
joined cleanly.

RPCS3 attaches no camera: the 16 generated frames matched byte for byte
(`SPU_CONVERT_NO_CAMERA`). Its timings are not meaningful.

## Build

Build out of source using the normal PPU CMake toolchain and an installed SDK
(the SPU compiler is needed for the embedded SPU image):

```sh
cmake -S samples/vision/hello-spu-camera-convert -B "$PS3_BUILD_ROOT/eye-spu" -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/ps3-ppu-toolchain.cmake"
cmake --build "$PS3_BUILD_ROOT/eye-spu" --parallel 2
```

`eye_capture.c`, `eye_yuv.c` and `eye_display.c` are built from
`../hello-ppu-camera/source`.
