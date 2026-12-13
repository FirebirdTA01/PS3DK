# hello-spu-codegen-bench

Times SPU code generation.  Eleven kernels in plain C
(`spu/source/kernels.c`) run on one SPU thread:

| Kernel | Shape |
|---|---|
| `copy_words` | a 10-word copy inlined in three places (short fixed-trip loops) |
| `state_machine` | a byte tokenizer: a switch inside a loop |
| `crc32` | table-driven CRC: load, xor, shift |
| `sort` | insertion sort: data-dependent branches and short inner loops |
| `ray_box` | ray against box slab tests with early exits (float) |
| `particles` | integration with wall bounces (float, branches) |
| `lz_decode` | literal runs and back-references, variable-length byte copies |
| `mat4_transform` | 4x4 matrix times vector, straight-line float math |
| `record_gather` | a copy of a run-time number of words into a local record (the loop a closed SPU GCC experiment, PR #443, kept scalar at `-O2`) |
| `entity_flags` | updates with early returns and repeated tests of the same result flags (the code a closed SPU GCC experiment, PR #444, limited jump threading on) |
| `bulk_copy` | copy and clear loops over run-time lengths from 1 KB to 8 KB (at `-O3` GCC may call `memcpy` and `memset` for them) |

Each timed kernel is its own function, never inlined, starting on a 128-byte
boundary, so a compiler change to one kernel cannot shift another kernel's
code and change its timing through instruction alignment.

Each kernel runs five times.  Its setup is not timed; the run is timed with
the SPU decrementer, and the lowest tick count is kept.  The SPU sends one
row per kernel back to the PPU, which prints:

```
SPUCGBENCH kernel ticks check verdict
SPUCGBENCH copy_words         127415 0x3b5fc603 ok
...
SPUCGBENCH_PASS
```

- `ok`: the checksum matches the value computed on the host from the same
  source (the eight integer kernels; `tests/host/spu-codegen-bench-kernels-test.sh`
  keeps the constants in `source/main.c` in step).
- `ok-float`: a float kernel.  SPU single precision rounds toward zero, so
  these are not checked against constants; compare them between two builds.
- `WRONG` or `UNSTABLE` (the checksum changed between runs) fails the run.

Ticks are SPU decrementer ticks, 79.8 MHz on a retail PS3 (about 40 core
cycles per tick).  Only timings from the console count: RPCS3 does not
model SPU timing.

## Comparing compilers

Build the sample once with each SPU compiler (or each `-O` level), run both
on the console, and compare the `SPUCGBENCH` lines: the checksums must be
equal, and the ticks column is the speed.  The SPU image's `.text`
(`spu-elf-size` on `spu/hello_spu_codegen_bench/hello_spu_codegen_bench.bin`
in the build directory) is the size.

```
cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PS3DK/cmake/ps3-ppu-toolchain.cmake
cmake -S . -B build-os -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PS3DK/cmake/ps3-ppu-toolchain.cmake -DSPU_CGBENCH_OPT=-Os
```
