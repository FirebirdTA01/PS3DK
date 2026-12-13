# SPU GCC 16: branching on a word compare for byte compares

Patch `patches/spu/gcc-16.x/0044`. This note keeps both variants that were
tried, with their console numbers.

## The difference from 9.5

The `state_machine` kernel of the SPU code-generation benchmark
(`samples/spu/hello-spu-codegen-bench`) is a tokenizer: it loads a byte,
extracts it with `andi 0xff` and tests it against character constants.
GCC 16 narrows such a compare of a zero-extended byte to `QImode`, and the
SPU backend compared it with `ceqbi`/`clgtbi`.  A byte compare sets a mask
per byte, while `brz`/`brnz` test a word and `brhz`/`brhnz` a halfword, so
every test needed an `xsbh` before its branch.  GCC 9.5 compared the word
(`ceqi`/`clgti`) that the `andi` had already zero-extended.

| `k_state_machine_run` | byte compares | `xsbh` |
|---|---|---|
| 9.5.0 `-O2` | 0 | 4 |
| 16.1.0 + 0043 `-O2` | 7 | 7 |
| 16.1.0 + 0044 `-O2` | 0 | 0 |

## The change

`spu_emit_branch_or_set` widens both operands of a `QImode` compare that
feeds a branch to `SImode`: zero-extended for equality and unsigned
compares, sign-extended for signed ones, with a constant operand reduced to
the same range.  It leaves alone a compare against zero, a `HImode`
compare and a compare that produces a value.

## Measured (retail PS3, best of five decrementer ticks, 4 runs per side, checksums equal)

Against the 0043 compiler, same kernel source:

| Variant | state_machine `-O2` | state_machine `-O3` | other kernels |
|---|---|---|---|
| 0043 | 19839 | 19839 | |
| v1: `QImode` and `HImode`, every constant | 19430 (-2.06%) | 19430 (-2.06%) | `lz_decode` +0.24% (`-O2`), +0.17% (`-O3`); `entity_flags` `-O2` +0.23% |
| v2 (0044): `QImode`, not against zero | 19273 (-2.85%) | 19272 (-2.86%) | identical to the tick |

v1 also widened `HImode` compares, which branch with `brhz` on the
halfword result and need no extension, and byte tests against zero, where
`xsbh` + `brhz` cost the same as an extension + `brz`.  Both made
`lz_decode` and `entity_flags` slower and are left out of 0044.

For reference, 9.5.0 `-O3` measured 19349 on the same kernel
([spu-alias-keep-object.md](spu-alias-keep-object.md)); 0044 is 0.4% faster
than that.

## Code and size

- Only `k_state_machine_run` changes in the benchmark, at `-O2` and `-O3`
  (6 instructions fewer); `-Os` output is identical.
- `.text` totals over the four size corpora used for 0043 (SIMD maths
  library, the benchmark, the SPU samples, four SPURS jobs): the benchmark
  is 128 bytes smaller at `-O2` and `-O3` (section alignment); every other
  total, and every `-Os` total, is unchanged.
- `gcc.target/spu` (250 expected passes) is identical to 0043, line for
  line.

## Tests

`tests/host/spu-gcc16-opt-defaults-test.sh` checks the patch lines, and in
compiler mode compiles the benchmark kernels at `-O2` and `-O3` and wants
no byte compare and no `xsbh` in `k_state_machine_run` (the 0043 compiler
has 14 at each level).
