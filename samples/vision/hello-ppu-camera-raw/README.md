# hello-ppu-camera-raw

The PlayStation Eye's RAW8 format: one byte per pixel, a Bayer mosaic. libcamera
documents RAW8 for the Eye but not the mosaic's colour order, so the sample
measures it and then shows live RAW frames demosaiced on the PPU.

## What it does

0. **JPEG probe:** asks the Eye for `CELL_CAMERA_JPG` at VGA and QVGA (30 fps)
   and records what it answers. libcamera lists only RAW8 and YUV422 for the
   Eye.
1. **YUV picture:** captures a YUV422 VGA frame and converts it to RGBA.
2. **RAW frame:** reopens the camera in `CELL_CAMERA_RAW8`, VGA, 60 fps, and
   takes one frame.
3. **Scoring:** demosaics that frame in each of the four orders (RGGB, GRBG,
   GBRG, BGGR) and scores each against the YUV picture in two ways (`bayer.c`):
   - **channel score:** the sum of the normalised cross-correlations of R, G
     and B, at most 3000. It shows that the frames line up and where green
     is.
   - **colour-difference score:** the same for R−G and B−G, at most 2000. It
     tells red from blue.
4. **Orientation:** tries the YUV picture as captured, mirrored, flipped and
   both. Each order keeps its best total over all four orientations.
5. **Decision:** the order with the highest total wins if the frames line up
   (channel score at least 1500), the scene has enough colour (R−B spread at
   least 8), and it leads the best *different* order by at least 100. A scene
   that matches two orders equally in two orientations is ambiguous. The
   decision is made before the live view, and a dark, grey, misaligned or
   ambiguous result fails the run even if an exit is requested afterwards.
6. **Live view:** shows 300 live RAW frames in that order.

With no camera attached (RPCS3), a generated picture is mosaicked in each
order and the finder must recover all four.

`-DCAMERA_RAW_DUMP=ON` builds a diagnostic variant that also writes the YUV
and RAW frames to `/dev_hdd0/tmp/camraw_yuv422.bin` and
`/dev_hdd0/tmp/camraw_raw8.bin`, for analysis on a PC.

## Output

- `CAMERA_RAW_SELF_CHECK`: one line per order.
- `CAMERA_RAW_JPG_PROBE`: the buffer-size and open results for each JPEG
  mode.
- `CAMERA_RAW_TYPE` and `CAMERA_RAW_OPEN`: the camera type and the opened
  modes.
- `CAMERA_RAW_ORIENTATION`: the scores for each orientation.
- `CAMERA_RAW_PATTERN`: the winning order, its orientation, its margin over
  the best different order, and the colour spread.
- `CAMERA_RAW_LIVE`: the frames shown, the frame rate and the demosaic time.
- One verdict:
  - `CAMERA_RAW_OK` with the order;
  - `CAMERA_RAW_NO_CAMERA`;
  - `CAMERA_RAW_QUIT`;
  - `CAMERA_RAW_FAIL` with the reason. A scene too grey to tell red from blue
    is named as such.

## Status

Measured on a retail PS3 with the PlayStation Eye (2026-12-06), in a lit room:
`CAMERA_RAW_OK Bayer order BGGR`.

| | Result |
|---|---|
| Camera | Type 2 (PlayStation Eye) |
| RAW8 | 640x480, 307200-byte frames, opened at 60 fps |
| Alignment | As captured. The other orientations score near 0 on channels. |
| Latest run | BGGR, margin 1174 over the next order, colour spread 41 |
| Channel score | RGGB 2102, GRBG 2221, GBRG 2220, BGGR 2220 |
| Colour-difference score | RGGB −1057, GRBG 57, GBRG 84, BGGR 1093 |
| Live | 300 frames at 30 fps; the PPU demosaic takes 22.8 ms a frame, which limits the rate |

The order was checked independently on the frames themselves, fetched with the
diagnostic variant:

- **Green:** the two off-diagonal sites of each 2x2 cell read alike (means
  30.1 and 30.4) and correlate 0.988 with each other.
- **Blue:** the top-left site is the darkest (mean 14.0, blue under warm room
  light with no white balance) and follows the YUV picture's blue most.
- **Red:** the bottom-right site is the brightest (33.1), with the strongest
  R−G correlation.

The RAW frame sits about 12 pixels horizontally from the YUV frame.

**JPEG:** the Eye refuses it. `cellCameraGetBufferSize` returned 0x80990004
(not a code the libcamera documentation lists) for `CELL_CAMERA_JPG` at both
VGA/30 and QVGA/30, so no open was attempted. Only those two Eye modes were
probed; other camera models and modes were not tested here.

**A dark room cannot decide the order.** With the room lights off, the RAW
frame averaged 2.4 of 255, the channel scores stayed near 900, and the order
was undecided. Light the scene before relying on the result.

RPCS3 attaches no camera; the self-check recovers all four orders
(`CAMERA_RAW_NO_CAMERA`).

## Build

Build out of source using the normal PPU CMake toolchain and an installed SDK:

```sh
cmake -S samples/vision/hello-ppu-camera-raw -B "$PS3_BUILD_ROOT/eye-raw" -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/ps3-ppu-toolchain.cmake"
cmake --build "$PS3_BUILD_ROOT/eye-raw" --parallel 2
```

`eye_yuv.c` and `eye_display.c` are built from `../hello-ppu-camera/source`.
`tests/sdk/camera-raw-bayer-test.sh` checks `bayer.c` on the host, including
the decision across orientations (a mirror-symmetric scene is refused as
ambiguous) and the final verdict (a measured failure outranks a later exit).
