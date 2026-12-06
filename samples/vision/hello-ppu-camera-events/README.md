# hello-ppu-camera-events

PlayStation Eye capture driven by libcamera's event queue instead of polling,
in both read modes. The picture is shown centred on screen while it runs.

## What it does

1. Creates an IPC-keyed event queue and registers it with
   `cellCameraSetNotifyEventQueue2(key, SYS_EVENT_PORT_NO_NAME,
   CELL_CAMERA_EFLAG_FRAME_UPDATE)`. Attach and detach events are always
   reported; the flag adds `CELL_CAMERA_FRAME_UPDATE`.
2. **Function-call phase** (`CELL_CAMERA_READ_FUNCCALL`): the camera is
   opened at VGA YUV422 30 fps; each frame-update event (`data2` = device
   number) is answered with `cellCameraReadEx` into the library's buffer.
3. **Direct phase** (`CELL_CAMERA_READ_DIRECT`): the camera is reopened in
   direct mode. Each frame-update event names the frame:

   | Field | Bits | Meaning |
   |---|---|---|
   | `data2` | 63..32 | byte size of the image |
   | `data2` | 31..16 | buffer number (0 or 1, into `info.pbuf[]`) |
   | `data2` | 15..0 | device number |
   | `data3` | all | timestamp |

   The application reads that buffer itself and returns it with
   `cellCameraReadComplete(0, buffer, 0)`. `cellCameraRead` / `ReadEx` are
   not used in this mode.
4. Unregisters the queue (`cellCameraRemoveNotifyEventQueue2`), destroys it,
   and ends the library.

The queue is waited on with a 100 ms timeout so the system callbacks (XMB
exit) are still serviced. Every pending event is taken at once, and only the
newest frame of a batch is converted and shown. In direct mode every notified
buffer is handed back, whether it was shown or not. Each phase shows 150
frames. A phase fails if 3 s pass without a frame event, if the camera is
detached, or if an event is malformed.

Each camera open sizes its memory container from `cellCameraGetBufferSize`.

## Output

- `CAMERA_EVENTS_QUEUE`: the queue key and depth.
- `CAMERA_EVENTS_OPEN`: one line per phase, with the returned format, the
  buffer, and `pbuf[]`.
- `CAMERA_EVENTS_PHASE`: per phase:
  - `events`, `frame_updates`, `shown`;
  - `skipped`: older frames in a batch;
  - `empty` and `bad`;
  - `buffers=n0/n1`: direct-mode buffer use;
  - `ts_backwards`, `complete_fail`;
  - `update_fps_milli`: the frame-event rate;
  - `ts_span`: the timestamp range.
- `CAMERA_EVENTS_OK`, `CAMERA_EVENTS_FAIL` with the reason,
  `CAMERA_EVENTS_QUIT`, or `CAMERA_EVENTS_NO_CAMERA`.

### Pass conditions

Both phases must show 150 frames with no malformed event, no backwards
timestamp and no failed `cellCameraReadComplete`, and the direct phase must
have used both buffers.

### Without a camera

With no camera attached, the sample waits up to 3 s for an attach event. It
then reports `CAMERA_EVENTS_NO_CAMERA`, after checking that the queue
registered and unregistered cleanly.

## Status

Not yet run.

## Build

Build out of source using the normal PPU CMake toolchain and an installed SDK:

```sh
cmake -S samples/vision/hello-ppu-camera-events -B "$PS3_BUILD_ROOT/eye-events"   -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/ps3-ppu-toolchain.cmake"
cmake --build "$PS3_BUILD_ROOT/eye-events" --parallel 2
```

`eye_yuv.c` and `eye_display.c` are built from `../hello-ppu-camera/source`.
