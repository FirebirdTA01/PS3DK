# fw/

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-fw-gcm-text` | GCM-backed FW text rendering: `FWGCMApplication` owns a real `FWCellGCMWindow` over cellGcm; `FWGCMDebugFontRenderer` adapts to `libdbgfont`; emits visible text every frame for 60 frames |  |
| `hello-ppu-fw-headers` | header-only FW compatibility surface validation: macro / config / typedef shape (no runtime calls) |  |
| `hello-ppu-fw-input` | FW input validation: the Tier 4 sample input facade over the FW app lifecycle |  |
| `hello-ppu-fw-null-lifecycle` | Null FW lifecycle + debug-font facade: the no-op shim path through the FW app / renderer interfaces |  |
