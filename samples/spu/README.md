# spu/

SPU toolchain, SPU intrinsics, and PPU/SPU interop (DMA, mailboxes,
signals).  Runs spu-elf-gcc on the SPU side with combined PPU/SPU build
machinery.

| Sample | Validates | Status |
|---|---|---|
| `hello-spu` | SPU toolchain + `spu_*`/`mfc_*` intrinsics + DMA write back to PPU | **green** |
| `hello-daisy` | `libdaisy` data streams: seven local / atomic / signal-notification stream checks across PPU and SPU threads |  |
| `hello-daisy-dataflow` | `libdaisy` `Glue`, `ScatterPipe` / `GatherPipe`, `StrideRemote` and memory readers and writers: a picture worked on by two and by three SPUs |  |
| `hello-ovis` | run two overlaid SPU programs (SPU image + overlay) and check their reports (size / fill / read-back) |  |
| `hello-ppu-ovis` | `cellOvis` overlay-table validation: query `cellOvisGetOverlayTableSize`, exercise the surface API |  |
| `hello-spu-dma` | the SPU writes a complete 16-byte DMA packet asynchronously to the PPU (mfc round-trip) |  |
| `hello-spu-simd` | SPU SIMD spin: vector math + a PPU-side check of the result |  |
| `hello-spu-math` | SPU vector math through `<math.h>` alone: `sincosf4`, `tanf4`, `atan2f4`, `sqrtf4` and scalar `sinf` on the SPU, checked lane by lane against the PPU's libm; prints `SPUMATH PASS` | RPCS3 run clean |
| `hello-spu2vmx-check` | C++ PPU `<spu2vmx.h>` emulation (at `-O0`) vs real SPU `<spu_intrinsics.h>` across 18 computable intrinsics (22 overload groups, 16 vectors each, incl. double FMA family); prints `SPU2VMX_OK` | |
| `hello-spu-sheap-internals` | SPU `libsheap.a` low-level internal primitives (`cellNodeStateTree*`, `mfc_memset`, `_cellSheapMemset`, `_cellSheapInitialize`, `_cellKeySheap*`) on SPU LS and PPU-allocated main memory; prints `SHEAP_INT_OK` | |
| `hello-vectormath-bench` | CPU-only math microbenchmarks (`mat4_mul`/`mat4_vec4`, SoA frustum cull, SoA particle integrate, `sincosf4`/`sincosf4fast`, `Vector3` normalize) comparing scalar C++, PPU VMX vectormath, and SPU vectormath with accuracy verification; prints `BENCH` lines + `VMBENCH_OK` | Console green (`VMBENCH_OK 20/20`) |
| `software-cache` | an SPU program that uses PPU data through `<cell/swcache.h>`: linked lists with `Pointer` members, objects patched in place, an object of odd size at an odd address, a 20 KB array, 300 blocks in a 24 KB heap, and virtual functions of PPU objects; the PPU then checks every byte; prints `software-cache: PASS` | RPCS3 and PS3 run clean |
| `hello-edge-dxt` | DXT1, DXT3 and DXT5 texture blocks on an SPU with `<edge/dxt/edgedxt.h>`: compresses and decompresses a picture, checks the error and prints the cycles for each block; prints `hello-edge-dxt: PASS` | RPCS3 and PS3, 32-bit and LP64 |
| `hello-edge-geom` | skinning and culling on an SPU with `<edge/geom/edgegeom.h>`: the SPU writes the draw commands into the command buffer; the picture must be equal to that of the RSX with its own culling |
| `hello-edge-geomtool` | a model cut into parts for the SPU with `<edge/libedgegeomtool/libedgegeomtool_wrap.h>`: compressed indexes, a blend shape and skinning, checked against a plain calculation on the PPU; prints `hello-edge-geomtool: PASS` |
| `hello-edge-anim` | two figures that walk, run and wave: animations blended and mirrored on an SPU with `<edge/anim/edgeanim_spu.h>`, checked against the same calculation on the PPU; prints `hello-edge-anim: PASS` | |
| `hello-edge-animtool` | animations made into files with `<edge/libedgeanimtool/libedgeanimtool_animation.h>` in all forms, and the difference of two; an SPU plays them, the PPU compares with the formulas of the keys; prints `hello-edge-animtool: PASS` |
| `hello-edge-post` | glow around bright lights: a workload of six stages, cut in tiles and shared by one and by four SPUs with `<edge/post/edgepost_framework_spu.h>`, checked against plain code on the PPU; prints `hello-edge-post: PASS` | |
| `hello-edge-tiled` | pictures in tiled memory of the RSX with `edgePostMakeRsxTiledImage`: the RSX copies a picture in, one and four SPUs make its negative in another region, the RSX copies it back; five cases, every pixel checked |
| `hello-spu-codegen-bench` | SPU code generation: ten plain-C kernels (short copy loops, a tokenizer state machine, CRC32, insertion sort, ray-box slabs, particle bounces, LZ decode, 4x4 transform, a run-time-length record copy, flag-driven entity updates) timed with the SPU decrementer (best of five) and checked by checksum; build it with two compilers and compare the `SPUCGBENCH` tick lines; prints `SPUCGBENCH_PASS` | RPCS3 run clean |
