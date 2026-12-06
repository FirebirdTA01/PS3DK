# hello-spu2vmx-check

Verifies GCC's C++ PPU `<spu2vmx.h>` emulations against real SPU
`<spu_intrinsics.h>` execution across 18 computable SPU intrinsics:

- `spu_absd` (`vec_uchar16`)
- `spu_avg` (`vec_uchar16`)
- `spu_cmpabseq` (`vec_float4`, `vec_double2`)
- `spu_eqv` (`vec_uint4`)
- `spu_genbx` (`vec_uint4`, `vec_int4`)
- `spu_gencx` (`vec_uint4`, `vec_int4`)
- `spu_madd` (`vec_double2`)
- `spu_maskh` (`int -> vec_ushort8`)
- `spu_maskw` (`int -> vec_uint4`)
- `spu_mhhadd` (`vec_short8` + `vec_int4`, `vec_ushort8` + `vec_uint4`)
- `spu_msub` (`vec_double2`)
- `spu_mulsr` (`vec_short8`)
- `spu_nmadd` (`vec_double2`)
- `spu_nmsub` (`vec_double2`)
- `spu_orx` (`vec_uint4`)
- `spu_rlqw` (`vec_uint4`, `int`)
- `spu_rlqwbytebc` (`vec_uint4`, `int`)
- `spu_sumb` (`vec_uchar16`)

Note: `spu_mulhh` is not part of the public IBM SPU C/C++ Language Extensions
specification (`spu_mule` and `si_mpyhh`/`si_mpyhhu` are the standard names)
and is not tested here.  Channel, stop, sync, and interrupt forms are SPU-only.

## Prerequisites

Requires a PPU toolchain carrying GCC patch `0092` (PR `#350`), which fixes
`si_dfma`, `si_dfms`, `si_dfnma`, and `si_dfnms` in `<si2vmx.h>` to use
`__builtin_fma` instead of uncontracted `a * b + c` expressions.  Toolchains
built without patch `0092` fail the four double-precision FMA groups at `-O0`
due to double rounding and lost `-0.0` signs.

## Compiler flags and rounding

The PPU target is deliberately compiled with **`-O0`**.  This is the strictest
check for `<spu2vmx.h>` / `<si2vmx.h>`: at `-O2`, GCC may contract plain
`a * b + c` expressions into PowerPC `fmadd`/`fmsub` and mask double-rounding
bugs that still fail at `-O0`.  Double-precision FMA comparisons are bit-exact
(including signed-zero cases where `a * b == c` or `a * b == -c`).

Real Cell SPU hardware is the authority for double-precision rounding (FPSCR
default round-to-nearest-even); RPCS3's SPU double-precision rounding can
differ by 1 ULP from hardware.

## How it works

1. The PPU fills a 16-byte-aligned input block (`CheckInputs`) with edge cases
   and deterministic pseudo-random vectors for all 22 overload groups (16 cases
   each = 352 vector evaluations).
2. The PPU runs `run_all_checks()` using GCC's C++ `<spu2vmx.h>`.
3. An embedded SPU thread DMAs the same input block into local store, runs the
   exact same `run_all_checks()` using `<spu_intrinsics.h>`, DMAs its
   `CheckOutputs` back to main memory, and exits.
4. The PPU joins the SPU thread and compares every lane of every case, printing
   `SPU2VMX_OK` on full agreement or `SPU2VMX_FAIL <name> <lane>` with the
   mismatched values and inputs on any discrepancy.
