# hello-spu-camera-raw

PlayStation Eye RAW8 (Bayer) frames demosaiced on four SPU threads and shown,
checked byte for byte against the PPU demosaic of `hello-ppu-camera-raw`.

## What it does

- **SPU threads.** Each of four threads (`spu/source/spu_raw.c`) owns 120
  rows. Per frame, the PPU posts one mailbox word,
  `(sequence << 2) | Bayer order`, to every thread.
- **Per thread.** Each thread demosaics its band eight rows at a time. Every
  round DMAs the ten source rows it needs: the eight, plus one above and one
  below, mirrored at the frame edges. The thread then posts the word and its
  decrementer ticks to its own status line.
- **Arithmetic.** `bayer.c`'s exactly: bilinear, integer, mirrored borders.
- **Generated frames.** 16 pseudo-random RAW frames, four in each Bayer order.
  Every one is compared with the PPU's `bayer_rgba`.
- **Camera.** RAW8 VGA at 60 fps. 300 frames are demosaiced in the Eye's
  measured order (BGGR, see `hello-ppu-camera-raw`) and shown. Every 10th
  frame is also demosaiced on the PPU and compared.
- **Teardown.** `hello-spu-camera-convert`'s `convert_core.c`: the group is
  joined only after every thread posts that it is exiting, and the buffers are
  released only once no thread can run.

With no camera attached (RPCS3), only the generated frames run.

## Output

- `SPU_RAW_SYNTHETIC` / `SPU_RAW_CAMERA`: frames, verified, mismatched, the
  SPU wall time and the slowest thread's busy time per frame.
- `SPU_RAW_MISMATCH`: the first differing byte, if any.
- `SPU_RAW_CLEANUP`: the teardown result.
- `SPU_RAW_LIVE`: frames shown and the frame rate.
- `SPU_RAW_OK`, `SPU_RAW_NO_CAMERA`, `SPU_RAW_QUIT`, or `SPU_RAW_FAIL` with the
  reason.

## Status

Measured on a retail PS3 with the PlayStation Eye (2026-12-06): `SPU_RAW_OK`.

| | Result |
|---|---|
| Generated frames | 16/16 byte-exact, all four orders |
| Camera frames | 300 demosaiced; 30 verified against the PPU, 0 mismatches |
| SPU demosaic | 4.5 ms a frame on four threads (PPU `bayer_rgba`: 22.8 ms) |
| Live rate | 49.9 fps (the PPU-demosaic sample: 30 fps) |
| Teardown | clean (join cause 2, status 0) |

The demosaic loop is scalar C, kept bit-identical to `bayer.c`. The live rate
is limited by the serial frame loop, not by the SPUs alone: wait for a frame,
demosaic, convert for display and wait for the flip, plus the PPU check on
every 10th frame. A SIMD demosaic and an overlapped display would be the next
steps towards the camera's 60 fps.

RPCS3 attaches no camera: the generated frames match byte for byte
(`SPU_RAW_NO_CAMERA`). Its timings are not meaningful.

## Build

```sh
cmake -S samples/vision/hello-spu-camera-raw -B "$PS3_BUILD_ROOT/eye-spu-raw" -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/ps3-ppu-toolchain.cmake"
cmake --build "$PS3_BUILD_ROOT/eye-spu-raw" --parallel 2
```

`bayer.c` comes from `../hello-ppu-camera-raw/source`, `convert_core.c` from
`../hello-spu-camera-convert/source`, and `eye_yuv.c` / `eye_display.c` from
`../hello-ppu-camera/source`.
