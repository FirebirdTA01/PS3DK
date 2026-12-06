# hello-vectormath-bench

CPU-only math microbenchmark suite comparing **scalar C++** (PPU, compiled with
`-O2 -fno-tree-vectorize`), **PPU vectormath / simdmath (VMX)** (`-O2 -maltivec`),
and **SPU vectormath / simdmath** (`-O2`) on five game-engine math loops:

| # | Loop | Elements | Variants | Accuracy check vs scalar |
|---|---|---|---|---|
| 1a | `mat4_mul` (`Matrix4 * Matrix4`) | 1,024 | scalar, PPU VMX, SPU | `max_err <= 1e-4` |
| 1b | `mat4_vec4` (`Matrix4 * Vector4`) | 1,024 | scalar, PPU VMX, SPU | `max_err <= 1e-4` |
| 2 | `frustum` (spheres vs 6 planes, SoA) | 4,096 | scalar, PPU SoA VMX, SPU SoA | exact visibility match (`0` mismatches) |
| 3 | `particles` (`pos += vel*dt; vel += g*dt`, SoA) | 8,192 | scalar, PPU SoA VMX, SPU SoA | `max_err <= 5e-4` after 16 steps |
| 4 | `sincos` (`sincosf4`, `sincosf4fast`, `sinf`/`cosf`) | 16,384 | scalar, PPU `f4`/`f4fast`, SPU `f4`/`f4fast` | `f4 <= 2e-6`, `f4fast <= 1e-5` over `[-pi/4, pi/4]` |
| 5 | `normalize` (`Vector3` normalize) | 4,096 | scalar (`sqrtf`/div), PPU VMX, SPU | `max_err <= 2e-5` |

## Timing and SPU Local Store layout

- **PPU:** `isync; mftb; isync` (79.8 MHz timebase).
- **SPU:** `SPU_WrDec` / `SPU_RdDec` (79.8 MHz decrementer, same tick unit as
  the PPU timebase).
- Core cycles per element are computed as `ticks * 40.0 / (elements * reps)`
  (Cell BE core clock 3.192 GHz = 40 × 79.8 MHz timebase).
- On the SPU, large arrays are streamed in 16 KiB-bounded DMA chunks into a
  shared 40 KiB Local Store workspace; decrementer ticks accumulate pure
  compute time over `reps` passes per chunk, and all output elements are DMA'd
  back to main memory so the PPU verifies every lane against scalar C++.

## Output

Emits one `BENCH` line per loop+variant and ends with `VMBENCH_OK` or
`VMBENCH_FAIL`.

## Status

Retail PS3 console run (`tb_freq=79800000`, `core_per_tb=40`): **`VMBENCH_OK checks=20`** (`rc 0`).

| Loop | Variant | Elements | Reps | Ticks | Cycles / elem | Max err | Tol | Status |
|---|---|---:|---:|---:|---:|---:|---:|---|
| `mat4_mul` | `scalar` | 1024 | 16 | 333781 | 814.90 | 0.000e+00 | 0.0e+00 | OK |
| `mat4_mul` | `ppu_vmx` | 1024 | 16 | 268326 | 655.09 | 9.537e-07 | 1.0e-04 | OK |
| `mat4_mul` | `spu` | 1024 | 16 | 17756 | 43.35 | 1.907e-06 | 1.0e-04 | OK |
| `mat4_vec4` | `scalar` | 1024 | 16 | 84287 | 205.78 | 0.000e+00 | 0.0e+00 | OK |
| `mat4_vec4` | `ppu_vmx` | 1024 | 16 | 97731 | 238.60 | 9.537e-07 | 1.0e-04 | OK |
| `mat4_vec4` | `spu` | 1024 | 16 | 12841 | 31.35 | 1.907e-06 | 1.0e-04 | OK |
| `frustum` | `scalar` | 4096 | 32 | 1823786 | 556.58 | 0.000e+00 | 0.0e+00 | OK |
| `frustum` | `ppu_vmx` | 4096 | 32 | 416413 | 127.08 | 0.000e+00 | 0.0e+00 | OK |
| `frustum` | `spu` | 4096 | 32 | 244226 | 74.53 | 0.000e+00 | 0.0e+00 | OK |
| `particles` | `scalar` | 8192 | 16 | 2284451 | 697.16 | 0.000e+00 | 0.0e+00 | OK |
| `particles` | `ppu_vmx` | 8192 | 16 | 343464 | 104.82 | 1.221e-04 | 5.0e-04 | OK |
| `particles` | `spu` | 8192 | 16 | 22306 | 6.81 | 1.221e-04 | 5.0e-04 | OK |
| `sincos` | `scalar` | 16384 | 8 | 2345192 | 715.70 | 0.000e+00 | 0.0e+00 | OK |
| `sincos` | `ppu_f4` | 16384 | 8 | 125703 | 38.36 | 1.192e-07 | 2.0e-06 | OK |
| `sincos` | `ppu_f4fast` | 16384 | 8 | 73685 | 22.49 | 1.192e-07 | 1.0e-05 | OK |
| `sincos` | `spu_f4` | 16384 | 8 | 69701 | 21.27 | 1.192e-07 | 2.0e-06 | OK |
| `sincos` | `spu_f4fast` | 16384 | 8 | 34476 | 10.52 | 1.788e-07 | 1.0e-05 | OK |
| `normalize` | `scalar` | 4096 | 32 | 1190965 | 363.45 | 0.000e+00 | 0.0e+00 | OK |
| `normalize` | `ppu_vmx` | 4096 | 32 | 755579 | 230.58 | 1.788e-07 | 2.0e-05 | OK |
| `normalize` | `spu` | 4096 | 32 | 226231 | 69.04 | 1.788e-07 | 2.0e-05 | OK |

### Caveats
- **One run:** figures above come from a single retail PS3 console run (no multi-run variance estimate).
- **SPU timing excludes DMA:** decrementer ticks measure compute inside the Local Store chunk workspace after DMA-in and before DMA-out.
- **PPU includes cache traffic:** PPU timebase windows run directly over the full main-memory arrays, so L1/L2 cache misses and streaming bandwidth are included.
- **RPCS3 timings not meaningful:** RPCS3 is used for functional and accuracy verification (`VMBENCH_OK checks=20`), not performance numbers.
