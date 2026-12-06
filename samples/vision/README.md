# vision/

Camera (Eye) capture and GCM presentation.

[`hello-ppu-camera`](hello-ppu-camera/README.md) captures 120 Eye
frames at VGA/30fps in packed YUV422, converts them on the PPU using integer
byte accesses, and presents a centered image through GCM. Its bounded run
reports capture and cleanup errors. RPCS3's Fake camera may supply no image
bytes; on a retail PS3 with the Eye it captured and displayed a live picture.

[`hello-ppu-camera-settings`](hello-ppu-camera-settings/README.md) shows the
Eye's picture with an on-screen panel of its settings (gain, exposure,
colour gains, auto modes, LED, mirror and more), each adjustable with the
controller and read back from the camera.

[`hello-ppu-camera-events`](hello-ppu-camera-events/README.md) captures
from the Eye on libcamera's event queue instead of polling: frame-update
events drive `cellCameraReadEx` in function-call mode, then the direct read
mode, where each event names the double buffer to read and hand back.

[`hello-ppu-camera-raw`](hello-ppu-camera-raw/README.md) uses the Eye's
RAW8 (Bayer) mode: it measures the mosaic's colour order against a YUV frame
of the same scene (BGGR on the Eye), then shows live RAW frames demosaiced on
the PPU.

[`hello-spu-camera-raw`](hello-spu-camera-raw/README.md) demosaics the
Eye's RAW8 (Bayer) frames on four SPU threads, byte-exact against the PPU
demosaic, and shows them.

[`hello-spu-camera-convert`](hello-spu-camera-convert/README.md) converts
Eye frames on four SPU threads (YUV422 to RGBA and to planar Y/U/V, SIMD,
double-buffered DMA) and checks every frame byte for byte against the PPU
converter, timing both.

| Sample | Validates | Status |
|---|---|---|
| [`hello-ppu-camera`](hello-ppu-camera/README.md) | `cellCamera` 640x480 30fps YUV422 capture, integer BT.601 conversion to RGBA, and GCM presentation | retail PS3 + Eye: `EYE_OK`, 120 fresh frames, live picture seen (2026-12-05) |
| [`hello-ppu-camera-settings`](hello-ppu-camera-settings/README.md) | `cellCameraGetAttribute` / `SetAttribute` for 14 settings, live on screen with controller input | retail PS3 + Eye: `CAMERA_SETTINGS_OK`, 14/14 round-trip (2026-12-05) |
| [`hello-ppu-camera-events`](hello-ppu-camera-events/README.md) | `cellCameraSetNotifyEventQueue2` frame-update events; function-call (`cellCameraReadEx`) and direct (`pbuf[]` + `cellCameraReadComplete`) read modes | retail PS3 + Eye: `CAMERA_EVENTS_OK`, 150 + 150 frames, direct buffers 75/75 (2026-12-05) |
| [`hello-ppu-camera-raw`](hello-ppu-camera-raw/README.md) | `CELL_CAMERA_RAW8` capture, Bayer order measured against a YUV frame, PPU demosaic | retail PS3 + Eye: `CAMERA_RAW_OK`, order BGGR, 300 live frames at 30 fps (2026-12-06) |
| [`hello-spu-camera-raw`](hello-spu-camera-raw/README.md) | RAW8 Bayer demosaic on an SPU thread group (mailbox word carries the order), byte-exact against the PPU | retail PS3 + Eye: `SPU_RAW_OK`, 4.5 ms per frame on 4 SPUs vs 22.8 ms on the PPU, 49.9 fps live (2026-12-06) |
| [`hello-spu-camera-convert`](hello-spu-camera-convert/README.md) | SPU thread group conversion of camera frames (mailbox per frame, DMA, SIMD), byte-exact against the PPU converter | retail PS3 + Eye: `SPU_CONVERT_OK`, 166 frames byte-exact, 0.30 ms per frame on 4 SPUs vs 9.7 ms on the PPU (2026-12-05) |
