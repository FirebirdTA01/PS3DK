# toolchain/

Validate the toolchain, `libsysbase` lv2 glue, and .sys_proc_param ABI.
These are the "does the compiler work" tier — don't touch RSX / sysutil.

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-c++17` | PPU C++17 front- and back-end, libstdc++ link, PPU thread id | **green** |
| `hello-ppu-abi-check` | `.sys_proc_param` 36-byte firmware-3.30+ layout; malloc/calloc/realloc through libsysbase `_sbrk_r`; printf through `_write_r` | **green** |
| `hello-ppu-backfill` | Batch link test — anchors one symbol from each of five stub archives (subdisplay / music / music_decode / music_export / imejp) so FNID + sceResident entries land in the ELF | **green** + RPCS3 runtime-verified |
| `compact-opd-probe` | proof-of-concept for 8-byte compact function descriptors (call through lwz/lwz/mtctr/bctrl inline asm) |  |
| `gcm-config-abi` | empirical kernel-ABI probe for `cellGcmGetConfiguration` (the `CellGcmConfig` widener) |  |
| `hello-cellcgb-parse` | `<cell/cgb.h>` / libCGB parser smoke test (parses a CGB file; the `file io failed` path is a distinct check) |  |
| `hello-ppu-c++17-oss` | C++17 `std::ostringstream<<int` crash isolation (a minimal repro of the integer-insertion fault) |  |
| `hello-ppu-dtoa-minimal` | newlib `dtoa` (float-to-string) minimal validation: a `printf("%g")` round-trip on a small set of floats |  |
| `hello-ppu-lp64-syscall-probe` | LP64 ABI bisect: `cellGcm` / `rsxMemalign` probes in a minimal program, stepped with `-DSTEP=N` |  |
| `hello-ppu-lp64-video-out-probe` | LP64 ABI bisect: `cellVideoOut` + `cellGcm` in a minimal program, stepped with `-DSTEP=N` (N = 1 to 4) |  |
| `hello-ppu-mlp64-tagged-pointer` | packs a 16-bit type tag into the unused high 16 bits of a 64-bit pointer and recovers it via mask + shift (works under `-mlp64`, not ILP32) | builds; LP64 artefact is produced at link time but currently cannot reach `main()` at runtime (ILP32-shape CRT objects; see the sample README) |
| `hello-ppu-mlp64-types` | probe: prints `sizeof` of every width-sensitive primitive + the state of `__LP64__` / `__ILP32__` (built twice so both ABI flavours ship) | builds; LP64 artefact is produced at link time but currently cannot reach `main()` at runtime (ILP32-shape CRT objects; see the sample README) |
| `hello-ppu-mt19937` | C++ `std::mt19937` deterministic sequence: known 32-bit values + a 100-iteration check |  |
| `hello-ppu-oss-int-midflight` | snapshot the `ostringstream` internal buffer before and after `oss << 1` to locate the corruption |  |
| `hello-ppu-oss-int-nobanner` | `ostringstream<<int` variant: no `printf` banner before the ostringstream block |  |
| `hello-ppu-oss-int-noctor` | `ostringstream<<int` variant: a global `ostringstream`, constructed far from use |  |
| `hello-ppu-oss-int-only` | `ostringstream<<int` variant: isolate integer-only insertion |  |
| `hello-ppu-oss-int-sigsegv` | `ostringstream<<int` variant: a SIGSEGV handler reads `oss+184` at fault time |  |
| `hello-ppu-oss-int-stack-vs-heap` | `ostringstream<<int` variant: stack vs heap allocation of the facet |  |
| `hello-ppu-oss-int-tracepoint` | `ostringstream<<int` variant: a runtime tracepoint to pin down the `oss+184` corruption timing |  |
| `hello-ppu-oss-layout` | memory-layout probe of `std::ostringstream` (a `sizeof` scan of the facet / buffer internals) |  |
| `hello-ppu-oss-manual-recipe` | replicate `_M_insert<long>` with an explicit vs implicit `ostreambuf_iterator` |  |
| `hello-ppu-oss-put-noargs` | `ostringstream` `put` variant: the facet reached through a const pointer (no-arg `put`) |  |
| `hello-ppu-oss-str-only` | `ostringstream` variant: isolate string-only insertion (`oss << "...") |  |
| `hello-ppu-ostream-iter-byval` | test `ostreambuf_iterator<char>` by-value through a virtual call (the sink + dummy check) |  |
| `hello-ppu-perf` | `<cell/perf/performance.h>` (`cellPerf*`) surface validation: `cellPerfGetVersion` / `Start` / `InsertCBEpmBookmark` / `Stop` |  |
| `ppu-codegen-workload` | artificial frame-based workload for comparing two builds by frame rate: six phases (text parsing, predicate sort, short counted loops, vector lane tests, SPRX import calls, C++ vector-aligned objects), each about 10-13 ms of fixed PPU work per frame on the console, flipped without waiting for vertical blank so the frame rate follows the work; prints fps, frame-time percentiles, PPU work time and a checksum per phase; `-DPS3_PROF_AUTO=ON` captures the whole run |  |
| `spu-codegen-workload` | SPU kernels for comparing two builds' SPU code generation on the console: float multiply-add, byte shuffles, branchy scalar code, a 4x4 transform, select-based min/max and a double-buffered DMA loop, each the best of 5 runs timed with the SPU decrementer; prints ticks, microseconds and a checksum per kernel and the SPU .text size |  |
| `ppu-speed-probe` | timebase speed probe for comparing two builds on hardware: library kernels (pixman, libpng, zlib, printf/strtod, libstdc++ containers, C++ exceptions) and code-generation microkernels (sign-extending loads, flag tests, stored comparisons, short counted loops, vector lane tests, SPRX import calls); prints min/median ticks and a checksum per kernel |  |
| `hello-ppu-struct-byval` | test by-value passing of an 8-byte aggregate through a virtual call |  |
| `hello-ppu-struct-byval-ret` | test by-value return of an 8-byte aggregate through a virtual call |  |
| `hello-ppu-sv-aggregate-min` | C++ `std::vector` aggregate round-trip: a vector of 16-byte structs, push / read / clear |  |
### PSGL (`toolchain/hello-psgl-*`, `toolchain/hello-psglu`)

OpenGL ES 1.1-style rendering through `libPSGL` / `libPSGLU` on top of GCM.

The 15 samples with a 900-frame render loop (blend, cg-binary, cmdbuf,
ffp-lit-bootstrap, ffp-quad, ffp-shaderlib, glsl-object, msaa, multitexture,
rotating-quad, shader-interface, spudraw, spudraw-triangle, textured-quad,
triangle) share
`psgl-common/psgl_sample_quit.h`:

- The viewport comes from `psglGetRenderBufferDimensions`, so it matches the
  display mode (hello-psgl-msaa queries the size itself).
- A sysutil callback is polled before every frame. *Quit* from the XMB ends
  the loop before the next draw and the sample prints `quit`. A failed
  registration or poll prints `fail` and exits nonzero. Otherwise it prints
  `done` after 900 frames.

`hello-psgl-clear` (60 frames) and `hello-psgl-cg-passthrough` (4 frames)
keep their short fixed loops; the other samples do not render.

Shaders reach a sample in one of four ways:

- **`ps3_add_cg_shader_rsxcgc`**: `.vcg` / `.fcg` compiled by
  `rsx-cg-compiler` at build time and embedded with `bin2s`.
- **Fixed GLSL templates**: `tools/psgl/glsl_subset_to_cg.py` checks the
  GLSL file for the tokens of one known vertex shape and one known fragment
  shape and emits the matching fixed Cg template; it does not parse or
  validate GLSL. `rsx-cg-compiler --emit-container` then builds the
  containers.
- **Fixed-function library**: `rsx-cg-compiler --psgl-ffp-library` builds a
  shader library from `state.txt`, loaded with `psglLoadShaderLibrary`. The
  sample needs no host C compiler or `psgl-shader-builder`; configure refuses
  an `rsx-cg-compiler` that lacks the mode (use the one from the same SDK).
- **Built-in**: the fixed-function samples use the runtime's own programs.

`cgCreateProgram` creates a program from an embedded `.vpo`/`.fpo` buffer
(see `hello-psgl-cg-binary`). `psglLoadShaderLibrary` takes a path, so
samples that load an embedded shader library, or shaders through
`cgCreateProgramFromFile`, first write them to `/dev_hdd0/tmp`.

| Sample | Validates |
|---|---|
| `hello-psgl-link` | `<PSGL/psgl.h>` compiles and links against `libPSGL` + `libPSGLU` (compile + link gate) |
| `hello-psgl-clear` | Device + context bring-up, display-sized viewport, clear and swap |
| `hello-psgl-triangle` | Cg vertex + fragment program through `cgGL`, VBO, one triangle |
| `hello-psgl-blend` | Two fragment programs, alpha blending over an opaque triangle |
| `hello-psgl-msaa` | `GL_MULTISAMPLING_2X_DIAGONAL_CENTERED_SCE` device and framebuffer mode |
| `hello-psgl-textured-quad` | Texture upload and a Cg fragment program that samples it |
| `hello-psgl-shader-interface` | Cg program parameter interface through `cgGL`, VBO-fed draw |
| `hello-psgl-cg-passthrough` | A hand-built `CgBinaryProgram` through the Cg runtime |
| `hello-psgl-cg-binary` | Offline-compiled `.vpo`/`.fpo` loaded with `cgCreateProgram` (from memory) and `cgCreateProgramFromFile` (from a file), with Cg error checks |
| `hello-psgl-glsl-object` | GLSL sources mapped to fixed Cg templates at build time |
| `hello-psgl-ffp-quad` | Fixed-function textured quad: texture upload, VBO with texcoords, orthographic projection |
| `hello-psgl-rotating-quad` | Fixed-function matrix stack animation |
| `hello-psgl-ffp-lit-bootstrap` | Fixed-function lighting: normals, one light, the built-in lit programs |
| `hello-psgl-ffp-shaderlib` | `--psgl-ffp-library` shader library + `psglLoadShaderLibrary`, textured quad |
| `hello-psgl-multitexture` | Fixed-function texturing on units 0-3: MODULATE, DECAL, ADD, BLEND and REPLACE, with a shader library for units 1-3 |
| `hello-psgl-vbo` | Buffer objects: create, size query, sub-data update, unmap, delete (no rendering) |
| `hello-psgl-cmdbuf` | Command-buffer record, call and return |
| `hello-psgl-spuhole` | Command-buffer hole sizing and alignment (no SPU) |
| `hello-psgl-spudraw` | SPU fills a command-buffer hole with NOPs; PPU replays it |
| `hello-psgl-spudraw-triangle` | SPU fills a hole with an indexed draw via `libspuPSGL` |
| `hello-psgl-fog-state` | Fog state set / query round trip (no rendering) |
| `hello-psgl-light-state` | Light, material and light-model state round trip (no rendering) |
| `hello-psglu` | `gluOrtho2Df`, `gluPerspectivef`, `gluLookAtf`, strings, `gluScaleImage` |
