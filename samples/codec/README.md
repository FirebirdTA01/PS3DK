# codec/

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-adec` | `cellAdec` (audio-decoder) framework validation: Init / QueryAttr / Open / Close round-trip requesting an LPCM decoder |  |
| `hello-ppu-atrac3multi` | `cellAtracMulti` (`<cell/codec/libatrac3multi.h>`) decoder validation: load + the ATRAC3-mux surface |  |
| `hello-ppu-atrac3plus` | `cellAtrac` (ATRAC3+) validation: minimal init / query / create / delete round-trip |  |
| `hello-ppu-celp8enc` | `cellCelp8Enc` (`<cell/codec/celpenc8.h>`) validation: QueryAttr to Open to Close |  |
| `hello-ppu-celpenc` | `cellCelpEnc` (`<cell/codec/celpenc.h>`) validation: QueryAttr to Open to Close |  |
| `hello-ppu-dmux` | `cellDmux` + PAMF demux chain: the PAMF message-callback dispatches `DEMUX_DONE` / `FATAL_ERR` / `PROG_END_CODE` through the SPRX |  |
| `hello-ppu-gifdec` | `cellGifDec` (`<cell/codec/gifdec.h>`) validation: Create / Open / Close |  |
| `hello-ppu-jpg-dec` | decode a JPEG via `cellJpgDec` and display it via RSX; the full libjpgdec lifecycle |  |
| `hello-ppu-jpgenc` | buffer-only `cellJpgEnc` regression sample: generate a small RGB test image in memory and encode it |  |
| `hello-ppu-pamf` | `cellPamf` container-parser validation: feed the SPRX a minimal PAMF-magic buffer; check the unsupported-version refusal |  |
| `hello-ppu-pngenc` | `cellPngEnc` validation: QueryAttr to Open to Close |  |
| `hello-ppu-sail` | `cellSail` player: adapters, a parameter set and read back, boot with its completion event, a descriptor |  |
| `hello-ppu-sail-rec` | `cellSail` recorder: SPURS, feeders, a composer, boot with its completion event |  |
| `hello-ppu-vpost` | `cellVpost` (post-processing) validation: converts one 1920x1080 YUV picture to RGBA and checks the pixels |  |
