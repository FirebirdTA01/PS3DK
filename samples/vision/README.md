# vision/

Camera (Eye) capture and GCM presentation.

[`hello-ppu-camera`](hello-ppu-camera/README.md) captures 120 Eye
frames at VGA/30fps in packed YUV422, converts them on the PPU using integer
byte accesses, and presents a centered image through GCM. Its bounded run
reports capture and cleanup errors. RPCS3's Fake camera may supply no image
bytes; PS3/Eye capture validation requires a separate hardware observation.

| Sample | Validates | Status |
|---|---|---|
| [`hello-ppu-camera`](hello-ppu-camera/README.md) | `cellCamera` 640x480 30fps YUV422 capture, integer BT.601 conversion to RGBA, and GCM presentation |  |
