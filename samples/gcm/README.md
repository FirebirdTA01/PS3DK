# gcm/

The diagnostic samples `hello-ppu-gcm-swizzle` and
`hello-ppu-gcm-fp-control` check CPU texture conversion and private command
emission respectively. Their READMEs distinguish those checks from GPU
rendering. For build-time DXT1/3/5 assets, see the native host example in
[`tools/dxt-encoder`](../../tools/dxt-encoder/README.md).

[`hello-ppu-gcm-dxt`](hello-ppu-gcm-dxt/README.md) samples that example's
DXT1, DXT3 and DXT5 output on the RSX next to the uncompressed source, reads
frame 120 back and checks every source texel center (384 checks), and saves the
image and a receipt under `/dev_hdd0/tmp`. Its README gives the tolerances,
the PASS conditions and the bounded waits and exit drain.

RSX / cellGcm graphics.  Incremental: start at "clear the framebuffer",
grow toward shaders and full-pipeline samples.

### Host buffer

The host buffer passed to `cellGcmInit()` / `rsxInit()` holds the
command buffer and anything else the sample places in RSX-visible main
memory. Take it from LV2 with `gcm_host_buffer_alloc()` in
[`gcm/common/gcm_host_buffer.h`](common/gcm_host_buffer.h):

```
#include "../../common/gcm_host_buffer.h"

sys_addr_t host = 0;
if (gcm_host_buffer_alloc(HOST_SIZE, &host) != CELL_OK) return 1;
/* ... cellGcmInit(CB_SIZE, HOST_SIZE, (void *)(uintptr_t)host); ... */
```

Do not use `memalign(1 MiB, HOST_SIZE)`: the user sbrk arena is a fixed
64 MiB pool shared with the rest of the process, so a 16 or 32 MiB host
buffer from it costs the application that much heap. The 1 MiB LV2
pages are 1 MiB aligned, and the helper refuses sizes that are not a
multiple of 1 MiB. Once GCM has the buffer, keep it for the life of the
program; the RSX maps it and may still fetch from it. The pages still
count against the process's total memory; what the helper saves is
malloc arena space, not system memory.

Every sample and regression test that hands GCM a host buffer uses the
helper, including the FW framework, whose `destroy()` no longer frees
the mapped buffer. The upstream ports under `PSL1GHT/` keep their
original allocation.

[`hello-ppu-gcm-frame-pacing`](hello-ppu-gcm-frame-pacing/README.md)
demonstrates VSYNC, HSYNC and application-paced VSYNC with three finite
120-frame phases. Its text summaries report flip callbacks and interval
statistics; screenshots identify the phase. These measurements do not count
hardware dropped frames. See its README for the bounded waits, XMB exit and
the published v0.26.0 FIFO-sizing caveat.

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-rsx-clear` | RSX bring-up via PSL1GHT's native `rsx*` API; cycles 6 clear colors × 60 frames (~6 s), exits clean.  No shaders | **green** + RPCS3 runtime-verified |
| `hello-ppu-cellgcm-clear` | Same flow as `rsx-clear` but spelled with `cellGcm*` identifiers wherever a forwarder exists in `<cell/gcm.h>` / `<cell/gcm/gcm_command_c.h>`.  Bit-identical RSX command-stream bytes | **green** + RPCS3 runtime-verified |
| `hello-ppu-cellgcm-cursor` | `cellGcmInitCursor` / `SetCursor*` / `UpdateCursor` — allocates a 32×32 BGRA cursor at `CELL_GCM_CURSOR_ALIGN_OFFSET`, animates a Lissajous pattern for ~6 s | **green** + RPCS3 API-verified (HW cursor overlay not rendered by RPCS3 — separate scanout-time overlay emulator doesn't draw) |
| `hello-ppu-cellgcm-triangle` | Basic GCM flip_immediate: vertex + fragment shaders in `shaders/*.{vcg,fcg}` compiled with our `rsx-cg-compiler` (`ps3_add_cg_shader_rsxcgc`; the legacy `cgcomp` path is kept commented in its CMakeLists.txt), embedded with `bin2s`, rendered as a coloured triangle | **green** (RPCS3 runtime test pending) |
| `hello-ppu-cellgcm-flip` | 4-buffer flip_immediate demonstration.  No shaders / no geometry — animation is a scissor-rect stripe sweeping across a dark background so the flip-queue mechanics (VBlank handler → SetFlipImmediate, flip handler → IDLE release) are the only thing driving what's on screen | **green** (RPCS3 runtime test pending) |
| `hello-ppu-cellgcm-state-tour` | Self-checking tour of the native `cellGcm*` state calls: twenty-three groups (scissor, depth, stencil, blend, colour mask, logic op, cull, fog, user clip plane, zcull, zpass report, vertex data 4f and 1f, texture border, cache invalidation, AA and render enable, conditional label writes, transfer location / paranoid fetches / register count / vertex data base, a user command, inline transfers into the tile, vertex-program constants through the Pointer forms, a second fragment program bound by offset with its constant set from main memory, and a transfer without its mode packet) each render into a 64×64 tile and read probe pixels back against values computed from the state; prints `STATE_TOUR <group> PASS|FAIL expected=.. got=..` and `STATE_TOUR DONE pass=N fail=M`, exit 0 only when nothing fails | **builds** (hardware run pending) |
| `hello-ppu-prof-pixels` | Known answers for the RSX frame capture's passed samples per draw and zcull state: full- and half-screen quads, front-to-back and back-to-front depth pairs, a quad whose program kills half its samples, and a quad inside the app's own ZPASS occlusion query, with a zcull region bound over the depth buffer; requests a PIXELS, a plain and a BOTH \| PIXELS capture; `tools/check_pixels.py` checks them (host-tested) | **builds**, RPCS3 run matches (hardware run pending review) |
| `hello-ppu-prof-auto-verdicts` | Five 60-frame known-answer phases for automatic RSX profiler frame verdicts: RSX-bound (heavy fragment loops with `cellGcmSetWaitFlip`), PPU busy (~45 ms spin under HSYNC; the reader reports RSX not limiting, since a PPU-bound verdict needs PPU-busy evidence), pacing (VSYNC flip wait), RSX-bound flip-status polling, and RSX-bound label polling (`cellGcmSetWriteBackEndLabel` / `cellGcmIsLabelPassed`); prints `AUTOVERDICT phase <A|B|C|D|E> frame=<id>`, sealed with `PS3DK_PROF_AUTO_SEAL()` | **builds** (hardware run pending) |
| `hello-ppu-cellgcm-cube` | Rotating 3D cube.  8 vertices + 36-index buffer, per-PPU perspective × view × rotation matrix math, depth-test on so back-facing geometry occludes naturally | **green** (RPCS3 runtime test pending) |
| `hello-ppu-cellgcm-quad` | Textured quad.  4-vertex triangle strip, 64×64 procedural checker texture uploaded to RSX local memory, `cellGcmSetTexture` + sampler filter / address / control setup, fragment program with a `sampler2D` uniform bound to TEXUNIT0 | **green** (RPCS3 runtime test pending) |
| `hello-ppu-cellgcm-sysmenu` | Spinning triangle that pauses when the XMB system menu opens: the PPU freezes the rotation angle and overlays an animated "PAUSED" text strip (drifts + pulses via `cellDbgFont`); CLOSE resumes normal rendering, EXITGAME exits cleanly | **green** (RPCS3 runtime test pending) |
| `hello-ppu-dbgfont` | `cellDbgFont*` on-screen text overlay demo over a clear-loop background: multi-size / multi-colour text grid covering the whole screen, animated pulsing + drifting strings, per-frame counter | **green** (RPCS3 runtime test pending) |
| `hello-ppu-zcull-kil-probe` | Characterisation probe for RSX Zcull and KIL interaction: renders 1280×720 FP16 colour + Z24S8 depth across eight cases (visible vs occluded, heavy nokil vs heavy kil, zcull on vs off) measuring RSX ticks, ZPASS pixel count, and ZCULL_STATS reports; prints median ticks across three runs and `ZKP DONE` | **builds** (hardware measurement probe) |
| `hello-ppu-fp-register-bench` | Console cost of a fragment register: keeps six fragment programs' instructions fixed (ALU hardware loops of 128/256/512 instructions, four independent and four dependent texture fetches, a fetch-loop-fetch mix) and raises only the register count each declares (2..32), timing 16 full-surface 512×512 draws per row with GPU timestamps; prints `FRB` rows and `FRB-MED` medians. GCM setup is the state tour's, with its deviations listed in the source | RPCS3 run clean (hardware measurement probe) |
| `hello-ppu-gcm-label-reuse` | A2 label reuse probe (light): verifies memory safety when reusing vertex/texture buffers after completion labels | **green** |
| `hello-ppu-gcm-label-reuse-heavy` | A2 label probe (heavy): index, vertex, and texture poison across early, command-label, and back-end completion modes under pipeline-saturating workload | **builds** (hardware measurement probe) |
| [`hello-ppu-gcm-report-copy-b0`](hello-ppu-gcm-report-copy-b0/README.md) | B0 completed report to MAIN through the report DMA object (experimental input binding, 16-byte copy verification, omitted-copy control) | **builds** (hardware experiment; emulator checked) |
| [`hello-ppu-gcm-report-copy-ordering`](hello-ppu-gcm-report-copy-ordering/README.md) | Three separate executables (A1, A2, B2) measuring report-copy ordering edges: report-before-read, read-before-reuse, and publication | **builds** (hardware measurement probe) |
| [`hello-ppu-gcm-report-ring`](hello-ppu-gcm-report-ring/README.md) | Guarded report-copy feasibility probe derived from the state tour; independent report-before-copy, copy-before-reuse, addressability and publication controls; requires a reviewed launch packet | **builds** (RPCS3 baseline and addressability refusal checked; hardware unmeasured) |
| `hello-ppu-cellgcm-alpha-mask` | `rsx-cg-compiler` validation: FP alpha-mask if-else shape + implicit varying-binding inference through `cellGcmCg*` / `cellGcmSetFragmentProgram` |  |
| `hello-ppu-cellgcm-blend` | alpha-blend visual demo + `rsx-cg-compiler` emitter validation: three overlapping translucent quads |  |
| `hello-ppu-cellgcm-chain` | `rsx-cg-compiler` FP arithmetic-chain validation with per-draw runtime uniform patching |  |
| `hello-ppu-cellgcm-discard-blend` | `rsx-cg-compiler` validation: compound-discard + simple-discard + `VecConstruct` through the FP emitter |  |
| `hello-ppu-cellgcm-drawenv` | `setSurface` + `setDrawEnv` repro (mirrors the `cellgcm-clear` init / flip / clear loop) |  |
| `hello-ppu-cellgcm-global-uniforms` | rotating-cube textured sample: decodes `sdk/assets/ICON0.PNG` via `cellPngDec`, byte-shuffles to R8G8B8A8, samples it from a 3D cube |  |
| `hello-ppu-cellgcm-laneelision` | `rsx-cg-compiler` 3-unique-values lane-elision validation test |  |
| `hello-ppu-cellgcm-loops` | `rsx-cg-compiler` shader-feature validation (loops / control flow through the FP emitter) |  |
| `hello-ppu-cellgcm-render-to-texture` | render-target switch: after display init, allocate an offscreen surface, clear it, wait a fresh RSX completion label, read eight pixels back through the PPU mapping |  |
| `hello-ppu-cellgcm-sysinfo` | the GCM system-query surface, value-checked (the 28 `gcm_sys*` queries in `<rsx/gcm_sys.h>`) |  |
| `hello-ppu-cellgcm-textured-cube` | rotating cube, SDK ICON0 texture, canonical `flip_immediate`: decodes `ICON0.PNG` via `cellPngDec`, samples it from a 3D cube (24 vertices / 36 indices) |  |
| `hello-ppu-cellgcm-vp-loop` | basic GCM `flip_immediate` demo: `.cg` vertex + fragment shaders through `rsx-cg-compiler` |  |
| `hello-ppu-dbgrsx` | `cellDbgRsx` validation: `cellDbgRsxInit` + the debug resource-query surface |  |
| `hello-ppu-gcm-call-return` | GCM command segments: each frame's drawing is built into a small command segment and run via the CALL / RETURN segment APIs |  |
| [`hello-ppu-gcm-measure`](hello-ppu-gcm-measure/README.md) | Each frame is a command segment sized exactly from the commands' `cellGcm<X>MeasureSize` (surface, programs, clear, vertex arrays, draw, back-end label, return), written through a context that ends at that size, then CALLed; checks the end, the callback, guard words and every pixel; prints `MEASURE_SAMPLE_OK` |  |
| `hello-ppu-gcm-main-arena` | textured, indexed quad from vertices / 16-bit indices / a texture in a 1 MiB `cellGcmMapMainMemory` arena; the PPU rewrites the arena between 60-frame phases and reads back 128x128 windows |  |
| `hello-ppu-gcm-nested-call` | nested-CALL probe: a ring segment CALLs an outer segment that itself CALLs an inner segment |  |
| `hello-spu-gcm-clear` | GCM command lists built on the SPU: one SPU program builds six clear lists with `<cell/gcm_spu.h>` (libgcm_spu.a); the PPU checks them word for word against its own, CALLs one per frame and reads back the centre pixel of each colour (console only: RPCS3 reads 0 for any render-target readback) |  |
| `hello-ppu-gcm-ring-stress` | command-ring stress: a 256 KB ring wrapped about every ten frames, a CALL every 64 frames, a per-frame back-end label that must only move forward and reach the last frame; prints wraps and ring-wait time | **runs** (RPCS3 and hardware) |
| `hello-ppu-gcm-zcull-clip-border` | GCM command coverage: 4 screen-space vertices (NDC + UV) drawn against a zcull region + clip border |  |
| `hello-ppu-resc` | `cellResc` surface validation: load `CELL_SYSMODULE_RESC`, exercise the render-surface-query API, print return codes |  |
| `hello-spu-gcm-address` | The SPU GCM address helpers of `<cell/gcm_spu.h>` (label, notify and report addresses, address to RSX offset, 4-byte DMA parameters) checked against the PPU's `cellGcm*` answers: 256 labels, 8 notify records, 512 reports, 24 address probes, one DMA get and one put (retail PS3 and RPCS3: `SPU_GCM_ADDR_OK`) |  |
| `hello-spu-gcm-segment` | SPU-built GCM command segments: each frame an SPU job writes the frame's drawing into a main-memory segment the PPU submits |  |
| [`hello-ppu-gcm-dxt`](hello-ppu-gcm-dxt/README.md) | samples DXT1, DXT3 and DXT5 textures on RSX next to uncompressed source, reads frame 120 back and verifies texel centers |  |
| `hello-ppu-gcm-debug-check` | `CELL_GCM_DEBUG` with `libgcm_cmddbg.a`: the clear-and-flip flow with checking enabled (no diagnostic expected), plus one bad packet and one bad texture description on scratch data that never reaches the GPU (one diagnostic each); prints `GCMDBG_OK` | **runs** (RPCS3) |
| `hello-ppu-gcm-fp-control` | emits `cellGcmSetFragmentProgramControl` into a private command buffer, checking command header, word count, and guards (no GPU submission) |  |
| [`hello-ppu-gcm-frame-pacing`](hello-ppu-gcm-frame-pacing/README.md) | VSYNC, HSYNC and application-paced VSYNC with three finite 120-frame phases, reporting flip callbacks and interval statistics |  |
| `hello-ppu-gcm-swizzle` | CPU swizzle conversion via `cellGcmConvertSwizzleFormat`: default copy and `copyTexel` callback on an 8x4 rectangle into a 32x32 destination (no GPU submission) |  |
| `hello-ppu-gcm-getters` | prints what nine read-only getters of `<cell/gcm.h>` return, among them the current display buffer, the display info, the vertical-blank count and the default command buffer sizes |  |
| `hello-ppu-gcm-fp16-helpers` | `cellGcmGetFloatToHalf`, `cellGcmGetHalfToFloat` and `cellGcmSwap16Float32` checked on the PPU (`<cell/gcm.h>`) and an SPU (`<cell/gcm_spu.h>`) with the same code, including round-trip, clamp and PPU/SPU digest agreement |  |
| [`hello-ppu-gcm-label-retire`](hello-ppu-gcm-label-retire/README.md) | label retirement under a CALLed command segment: `CALL <segment>` + a per-use label write with two alternating slots, instanced quads via the frequency divider, the segment ending in RETURN |  |
