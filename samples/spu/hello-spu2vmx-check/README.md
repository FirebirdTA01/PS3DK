# hello-spu2vmx-check

Verifies GCC's C++ PPU `<spu2vmx.h>` emulations against real SPU
`<spu_intrinsics.h>` execution across 15 computable SPU intrinsics:

- `spu_absd` (`vec_uchar16`)
- `spu_avg` (`vec_uchar16`)
- `spu_cmpabseq` (`vec_float4`, `vec_double2`)
- `spu_eqv` (`vec_uint4`)
- `spu_genbx` (`vec_uint4`, `vec_int4`)
- `spu_gencx` (`vec_uint4`, `vec_int4`)
- `spu_maskh` (`int -> vec_ushort8`)
- `spu_maskw` (`int -> vec_uint4`)
- `spu_mhhadd` (`vec_short8` + `vec_int4`, `vec_ushort8` + `vec_uint4`)
- `spu_mulsr` (`vec_short8`)
- `spu_nmadd` (`vec_double2`)
- `spu_orx` (`vec_uint4`)
- `spu_rlqw` (`vec_uint4`, `int`)
- `spu_rlqwbytebc` (`vec_uint4`, `int`)
- `spu_sumb` (`vec_uchar16`)

Note: `spu_mulhh` is not part of the public IBM SPU C/C++ Language Extensions
specification (`spu_mule` and `si_mpyhh`/`si_mpyhhu` are the standard names)
and is not tested here.  Channel, stop, sync, and interrupt forms are SPU-only.

## How it works

1. The PPU fills a 16-byte-aligned input block (`CheckInputs`) with edge cases
   and deterministic pseudo-random vectors for all 19 overload groups (16 cases
   each = 304 vector evaluations).
2. The PPU runs `run_all_checks()` using GCC's C++ `<spu2vmx.h>`.
3. An embedded SPU thread DMAs the same input block into local store, runs the
   exact same `run_all_checks()` using `<spu_intrinsics.h>`, DMAs its
   `CheckOutputs` back to main memory, and exits.
4. The PPU joins the SPU thread and compares every lane of every case, printing
   `SPU2VMX_OK` on full agreement or `SPU2VMX_FAIL <name> <lane>` with the
   mismatched values and inputs on any discrepancy.
