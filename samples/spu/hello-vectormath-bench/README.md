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
