# SPU GCC 16: comparisons of vectors

Patch `patches/spu/gcc-16.x/0054`, test `tests/sdk/spu-vector-compare-test.sh`.

## The fault

GCC 15 removed the `vcond` patterns.  A backend now describes a comparison of
vectors with `vec_cmp` and `vec_cmpu`, which make a mask, and a choice with
`vcond_mask`.  The SPU backend comes from GCC 9.5 and had only `vcond`.  The
compiler therefore took each comparison apart into its elements: `a < b` on
two vectors needed 22 to 135 instructions in place of 1 to 4.  Nothing warned
about it, and the results were correct.  Loops with a condition in them, such
as a minimum, a clamp or a count, were not vectorised at any level.

Code that uses the intrinsics (`spu_cmpgt`, `spu_sel`) was not affected.

## The change

- `vec_cmp`, `vec_cmpu` and `vcond_mask` for every vector type, on the
  function that made the masks for `vcond` before.
- `smin`, `smax`, `umin` and `umax` for vectors of integers: one comparison
  and one `selb`.
- `cbranch` for vectors means "any element differs" now, as loops that end
  early need it: `orx` puts the four words together, then a normal branch.
  The old pattern had the name but made an instruction that does not exist.

## Cycles on the PS3

`-O3`, per element, old and new compiler in one program; all results equal.

| Loop | Before | After |
|---|---|---|
| clamp a `float` array | 24.1 | 4.1 |
| maximum of two `int` arrays | 25.1 | 4.3 |
| count bytes above a limit | 18.1 | 1.8 |
| replace values in a `short` array | 26.1 | 2.1 |
| clamp `vector float` with `<` and `?:` | 10.4 | 5.1 |

The 11 kernels of `samples/spu/hello-spu-codegen-bench`, at `-O2` and `-O3`:
21 of the 22 times are the same, the sort at `-O3` needs 3 % fewer cycles.

## Code size

103 SPU source files of the SDK and the samples: 3 % smaller at `-O2` and
`-Os`.  At `-O3`, 1 % larger, because more loops are vectorised.
