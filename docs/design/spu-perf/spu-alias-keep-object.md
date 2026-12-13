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

## Open

1. Why `entity_flags` (and `record_gather` at `-O3`) get slower when loads
   may move past stores.
2. A sound condition for user-aligned objects that keeps the gain.
3. Then: restored `gcc.target/spu` tests, benchmark checksums, Halo SPU
   sizes, and a full console A/B before a PR.
