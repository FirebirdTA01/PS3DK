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

### Error handling

The loop, teardown and verdict live in `events_core.c`. It reaches the camera,
the queue, the display and the clock only through function pointers, so
`tests/sdk/camera-events-core-test.sh` can run it on the host against a mock.

- **Deadline:** checked on every round. Only a frame shown counts as
  progress, so unrelated events, malformed frames or empty reads cannot keep a
  phase alive.
- **Other devices:** events naming another device are counted and ignored. A
  buffer is handed back only for device 0, and only device 0's detach fails
  the run.
- **Failure versus quit:** a failure in a phase or its teardown (stop, close,
  draining the queue, releasing the container) fails the run even if an exit
  is requested afterwards. So does a malformed frame, a backwards timestamp or
  a failed hand-back. The direct phase never starts after a function-call
  failure. `CAMERA_EVENTS_QUIT` means a clean cancellation only: a short frame
  count alone is not a failure then.
- **Bounded drain:** emptying the queue after a phase is bounded, and a queue
  that does not empty is a teardown failure.

## Output

- `CAMERA_EVENTS_QUEUE`: the queue key and depth.
- `CAMERA_EVENTS_OPEN`: one line per phase, with the returned format, the
  buffer, and `pbuf[]`.
- `CAMERA_EVENTS_PHASE`: per phase:
  - `rc` and `cleanup`, with the first failure of each, and `quit`;
  - `events`, `frame_updates`, `shown`;
  - `foreign`: events for another device;
  - `skipped`: older frames in a batch;
  - `empty` and `bad`;
  - `buffers=n0/n1`: direct-mode buffer use;
  - `ts_backwards`, `complete_fail`;
  - `update_fps_milli`: frame events per second over the phase, including the camera open;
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

Measured on a retail PS3 with the PlayStation Eye (2026-12-05): `CAMERA_EVENTS_OK`.

| Phase | Shown | Frame events | Camera rate | Notes |
|---|---|---|---|---|
| Function-call | 150 | 152 | 30 fps (150 frames over 4.96 s of timestamps) | 2 empty reads before the first frame; one attach event (device 0) arrived after the open |
| Direct | 150 | 150 | 30 fps (150 frames over 4.96 s of timestamps) | buffers used 75 / 75 in turn; every buffer handed back; `pbuf[]` set and `buffer` null in this mode |

There were no malformed or foreign events and no backwards timestamps. Phase
teardown was clean, and the queue unregistered and was destroyed cleanly. The
build with the error-handling core (`events_core.c`) gave the same result. The
function-call container needed 1884160 bytes, and the direct one 1228800.

RPCS3 attaches no camera: `CAMERA_EVENTS_NO_CAMERA`, with the queue
registered and removed cleanly.

## Build

Build out of source using the normal PPU CMake toolchain and an installed SDK:

```sh
cmake -S samples/vision/hello-ppu-camera-events -B "$PS3_BUILD_ROOT/eye-events" -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/ps3-ppu-toolchain.cmake"
cmake --build "$PS3_BUILD_ROOT/eye-events" --parallel 2
```

`eye_yuv.c` and `eye_display.c` are built from `../hello-ppu-camera/source`.
