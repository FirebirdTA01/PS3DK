# SPU GCC 16: keeping the object on split quadword accesses (work in progress)

Status: prototype, not merged. Two benchmark kernels get slower, so it does
not meet the rule that nothing at `-O2` or `-O3` may get slower.

## The regression

`hello-spu-codegen-bench` `copy_words` at `-O3` runs 23% slower with SPU
GCC 16.1.0 than with 9.5.0 and 7.2.0 (34896 ticks against 28241 and 28436).

- **What the code does:** each of the ten word copies runs one after
  another: load, rotate, xor, store. GCC 9.5 issues all ten source loads
  first and overlaps the rest (dual-issue pairs in the function: 67 against
  94).
- **Why:** the scheduler's dependence graph has a true memory dependence
  from each destination store to the next source load. The critical path of
  the copy block is 170 cycles against 116 in 9.5.
- **Root cause:** GCC 10 and later `find_base_term` (`alias.cc`) returns no
  base for `(plus reg reg)`, where GCC 9 picked the operand marked as a
  pointer. The SPU addresses every scalar access as a reg+reg quadword, and
  `spu_expand_load`, `spu_split_load` and `spu_split_store` build those
  quadword MEMs with `change_address`, which drops `MEM_EXPR`. Neither the
  base-term check nor the tree alias oracle can then tell the source object
  from the destination.
- **Ruled out:** alias sets (equal in both), `__restrict` on the copy helper,
  `-fpic`, every scheduler flag, vectorizer and peeling flags.

## The prototype

[`spu-keep-object.diff`](spu-keep-object.diff), against `gcc/config/spu/spu.cc`
after patches 0001-0041. `spu_keep_object` copies the original `MEM_EXPR` onto
the quadword MEM, with offset and size made unknown; the alias set stays
as the caller sets it (0 for the read-modify-write store). Applied to the
two loads in `spu_expand_load`, the unsplit paths of `spu_split_load` and
`spu_split_store`, and the read and write MEMs of the store split.

Soundness argument and its gap: SPU `DATA_ALIGNMENT` and `LOCAL_ALIGNMENT`
give every object at least 16 bytes of alignment, so one object's quadword
never holds another object's bytes. A variable with a user `aligned`
attribute below 16 skips `DATA_ALIGNMENT` and can share a quadword; the
prototype does not guard that yet. The `SPU_ME_GUARD` environment switch in
the diff is an experiment (keep the object only when `get_object_alignment`
proves 16 bytes) and loses the whole gain, so it is not the answer.

## Measured (retail PS3, best of five decrementer ticks, checksums equal)

Release 16.1.0 against the prototype, same kernel source; 9.5.0 for reference.

| Kernel | -O2 release | -O2 prototype | -O3 release | -O3 prototype | 9.5 -O3 |
|---|---|---|---|---|---|
| copy_words | 46045 | 46045 | 34896 | 28114 (-19.4%) | 28241 |
| particles | 259515 | 259515 | 169585 | 164653 (-2.9%) | 165413 |
| entity_flags | 123004 | 125950 (+2.4%) | 109451 | 110907 (+1.3%) | 127601 |
| record_gather | 107763 | 107724 | 114932 | 115447 (+0.4%) | 115547 |
| state_machine | 19839 | 19839 | 19839 | 19839 | 19349 |
| crc32, sort, ray_box, lz_decode, mat4_transform | equal | equal | equal | equal | |

## Version 2: one object tree per pointer

[`spu-keep-object-v2.diff`](spu-keep-object-v2.diff) replaces version 1.

- **Why `entity_flags` got slower in version 1:** it gained six quadword
  loads (18 to 24 at `-O2`). RTL PRE (`gcse.cc`) merges two loads only when
  their memory attributes are equal (`exp_equiv_p` with `for_gcse`, then
  `mem_attrs_eq_p`). Version 1 recorded each access's own expression
  (`MEM[(int *)p + 4B]`, `+ 8B`, ...), so loads of the same quadword through
  the same pointer no longer matched, and PRE stopped removing the repeats.
  Recording only the base address was not enough: GIMPLE `MEM_REF` and
  `TARGET_MEM_REF` bases keep the field offset, and fields of different
  types build `MEM_REF`s of different types that `operand_equal_p` rejects.
- **Version 2:** for a pointer base (`MEM_REF`, or `TARGET_MEM_REF` without
  an index) record `MEM[(char *)ptr]` with offset 0: one canonical tree per
  pointer. Declarations stay as the `VAR_DECL`. The RTL alias set is
  unchanged, so type-based aliasing is unaffected.
- **Static check (Spark, same source, against release 16.1.0):** at `-O2`
  nine of ten kernels compile to identical code (`record_gather` differs);
  at `-O3` eight are identical (`copy_words` keeps 91 dual-issue pairs
  against 67; `particles` differs). `entity_flags` is identical at both
  levels, back to 18 loads at `-O2` and 14 at `-O3`.

## Soundness: where the risk is

All objects the SPU backend lays out get 16-byte alignment (`DATA_ALIGNMENT`,
`LOCAL_ALIGNMENT`), so two objects share a quadword only when one has a user
`aligned` attribute below 16 (which skips `DATA_ALIGNMENT`) or comes from code
built elsewhere.

- **A plain load moved across another object's store:** harmless. A
  scalar store is a read-modify-write of the quadword that writes the other
  bytes back unchanged, so the load reads the same value in either order.
- **Two read-modify-write stores interleaved:** the hazard. If the second
  store's re-read of the quadword moves above the first store, the first
  update is lost. Recording a different object on each re-read and store
  lets the scheduler do exactly that when the objects share a quadword.
- **Version 3 (measured statically):** leave the re-read without an object.
  This is sound for shared quadwords and keeps the `copy_words` gain, but
  brings back `entity_flags`' six extra loads: store-to-load reuse needs
  the re-read and the previous store to have equal attributes.
- **Options:** (a) version 2 plus documenting that objects with user
  alignment below 16 are unsupported; (b) record the object on the re-read
  and store only when it is proven isolated (a declaration with 16-byte
  alignment, or a pointer whose points-to set holds only such declarations),
  else leave both without one; (c) version 3 and accept `entity_flags` at the
  release's speed minus the reuse.
- **Option (b) measured, and it is not sound:** version 4 records the object on
  the re-read and store only for a declaration with 16-byte alignment, or a
  pointer whose points-to set holds only such declarations. Code is identical
  to version 2 except `record_gather -O2`, which returns to release code. But
  a negative check shows the per-object test is not enough: in a test unit
  with `int na, nb;` and `int sa __attribute__((aligned(4))), sb ...;`, `na`
  sits at 0x10 (16-aligned) and `sb` at 0x14, in the same quadword. A normal
  variable can share its quadword with a following under-aligned one, and
  with `-fdata-sections` that neighbour can come from another unit. GCC
  applies `DATA_ALIGNMENT` and `DATA_ABI_ALIGNMENT` only when
  `DECL_USER_ALIGN` is clear, so the backend cannot raise them. Safety is a
  property of the whole program (no variable with user alignment below 16),
  not of one access.
- **GCC 9.5 and 7.2 had this exposure:** their `find_base_term` picked the
  pointer operand of reg+reg, so distinct symbols never conflicted.
- **Decision asked of the director:** (A) ship it (matching 9.5) plus a
  compiler warning for SPU variables with user alignment below 16 and a
  known-issues note; (B) ship without the warning; (C) do not ship.
  **Director chose A (2026-12-12 20:36).**

## Patch 0042 (version 2 plus the warning)

`patches/spu/gcc-16.x/0042-spu-keep-the-object-on-quadword-accesses.patch`.
Its spu.cc output is byte-identical to version 2 on the benchmark at `-O2`
and `-O3`. `-Wsub-quadword-align` (on by default) warns about the
definition of an emitted static variable aligned below 16; not about
locals (LOCAL_ALIGNMENT raises them to 16), extern declarations, or unused
statics that are never emitted. Our SPU sources and newlib's have no such
variable once `samples/spu/hello-spu-dma` uses `aligned(16)` for its DMA
list.

Console, version 2 against release 16.1.0 (best ticks, checksums equal):

| Kernel | `-O2` release | `-O2` v2 | `-O3` release | `-O3` v2 |
|---|---|---|---|---|
| copy_words | 46045 | 46045 | 34896 | **28114 (-19.4%)** |
| state_machine | 19839 | 19839 | 19839 | 19839 |
| crc32 | 49160 | 49160 | 49159 | 49160 |
| sort | 99079 | 99079 | 99079 | 99079 |
| ray_box | 64570 | 64570 | 55242 | 55242 |
| particles | 259516 | 259515 | 169585 | **164653 (-2.9%)** |
| lz_decode | 30549 | 30549 | 31235 | 31235 |
| mat4_transform | 10585 | 10585 | 2566 | 2566 |
| record_gather | 107763 | 107763 | 114933 | 115342, see below |
| entity_flags | 123005 | 123004 | 109451 | 109451 |

`record_gather -O3` at +0.4% was placement, not code: its own bytes are
identical, but `bench_setup` shrank 8 bytes, which moved `memcpy` (called
twice per record) from 0x4400 to 0x43f8. A control with 8 bytes of padding at
the end of `bench_setup` puts `memcpy` back at 0x4400 and measures 114933
against the release's 114932.

Four SPU programs of a large game port, `.text` bytes, release against 0042: `-O2` 204592 to
204560 (-32), `-O3` 293504 to 294024 (+520, +0.18%); no
`-Wsub-quadword-align` warnings.


## Open

1. Why `entity_flags` (and `record_gather` at `-O3`) get slower when loads
   may move past stores.
2. A sound condition for user-aligned objects that keeps the gain.
3. Then: restored `gcc.target/spu` tests, benchmark checksums, game-port SPU
   sizes, and a full console A/B before a PR.

## Review fixes (PR #448)

- **Named sections:** the first narrowing exempted every object with a
  `section` attribute; two writable `aligned(4)` variables in one named
  section share a quadword (measured: `s2` at 0, `s1` at 4) with no warning.
  Now only the linker-collected pointer lists (`.ctors`, `.dtors`,
  `.init_array`, `.fini_array`, `.tm_clone_table`) are exempt.
- **`restrict`:** `void pair (int *restrict p, int *restrict q, ...)
  { *p = x; *q = y; }` called with `&a[0], &a[1]` is valid C, but points-to
  separates the two restrict pointers, and with the object kept the
  compiler emitted `lqd lqd stqd stqd`, losing the first store. The
  read-modify-write re-read and store now keep no object when the pointer
  carries restrict information; the order is `lqd stqd lqd stqd`. Plain
  loads keep the object (a load moved above another word's read-modify-write
  reads the same value). The benchmark compiles to the same code as before,
  so the console numbers stand. Test: a compiler with the guard removed
  fails the new order check (exit 1); restored, it passes.
