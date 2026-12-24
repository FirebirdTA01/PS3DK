# Differential Value-Based Shader Compiler Generator

`tests/shader-compiler/diffgen/` generates pairs of semantically equivalent Cg
shaders (both `sce_vp_rsx` and `sce_fp_rsx`) and evaluates their outputs
numerically with the in-repo microcode evaluators (`vp_pow_vector_check.py`,
`fp_eval.py`, and `diffgen/fp_eval_ext.py`). No external compiler is required.

- **Form A** exercises the language construct under test.
- **Form B** computes the same result using plain `float4` variables and scalar
  arithmetic.
- **Expected values** come from Python and not from either shader. Both forms are
  built with the same helpers, so a fault there changes both alike and only a
  value from elsewhere shows it.

## Layout

| File | Role |
|---|---|
| `tests/shader-compiler/shader-differential-generator-test.sh` | CI entry point (invoked by `.github/workflows/ci.yml`). |
| `tests/shader-compiler/diffgen/run_diffgen.py` | Runner, deterministic CI subset selector, bidirectional judge, and self-tests. |
| `tests/shader-compiler/diffgen/write_cases.py` | Half 1: writes and assignments (`TARGET x WRITE x PLACE x TYPE x PROFILE`). |
| `tests/shader-compiler/diffgen/diffgen_expected.py` | Expected values of the write cases, computed from the case name. Shares no code with `write_cases.py`. |
| `tests/shader-compiler/diffgen/expr_cases.py` | Half 2: reads and expressions (`SOURCE x OPERATION x USE x TYPE x PROFILE`), plus 5 planted wrong-result mutants. |
| `tests/shader-compiler/diffgen/fp_eval_ext.py` | FP uniform-constant patcher and the `RSQ`/`NRM`/`DIVRSQ` opcodes for `fp_eval.py`. |
| `tests/shader-compiler/diffgen/known_faults.json` | Seed, CI subset size, pinned refusal counts, and known open faults with card IDs. |

## Running

```bash
# Default CI mode: fixed-seed subset (280 pairs) + 15 planted wrong results + self-tests
bash tests/shader-compiler/shader-differential-generator-test.sh tools/rsx-cg-compiler/build/rsx-cg-compiler

# Full matrix (8,733 pairs across both halves)
python3 tests/shader-compiler/diffgen/run_diffgen.py tools/rsx-cg-compiler/build/rsx-cg-compiler --full --jobs 4

# Optional JSON report for before/after comparisons
python3 tests/shader-compiler/diffgen/run_diffgen.py tools/rsx-cg-compiler/build/rsx-cg-compiler --full --report report.json
```

## Known faults and pinned refusal counts

`known_faults.json` enforces these checks:

1. **No regressions:** any `WRONG`, `unmodelled`, `crash`, or oracle error whose
   case ID is not listed in `known_faults.json` fails the run.
2. **No stale entries:** any listed case that now evaluates `same` fails the
   run, prompting the fix PR to remove the repaired case(s) from
   `known_faults.json`.
3. **No quiet refusals of known faults:** any listed case that stops compiling
   (`refused`) fails the run instead of silently passing.
4. **No silent new refusals:** total `refused` pairs must match
   `expected_refused["ci"]` (or `expected_refused["full"]` in `--full` mode), and
   `refused_digest` pins which cases they are.
5. **No lost cases:** every listed ID must be generated, and every selected case
   must have a result.

Every run also tests the judge and the evaluator without the compiler, checks that
the inputs show an `if` that is always or never taken, and plants 15 wrong results
that must all be caught. Five of them change both forms alike.

## How to add a new construct

### 1. Adding a write/assignment construct (`write_cases.py`)

1. If adding a new **target**, **write form**, **control-flow place**, or
   **type**, extend the corresponding table/builder in `gen_standard_case()` or
   `gen_special_cases()` in `tests/shader-compiler/diffgen/write_cases.py`.
2. Provide both `a_src` (the construct under test) and `b_src` (an equivalent
   plain `float4` shader using only simple whole assignments and scalar/vector
   arithmetic). In `if_else`, the two arms must give different results.
3. Add the expected values to `diffgen_expected.py`: a new axis value in
   `standard()`, a case with a body of its own in `SPECIAL`. Work them out from
   what the case is meant to do, not from the generated source.
4. Use a stable, descriptive `id` following `<stage>__<target>__<write>__<place>__<type>`.
5. Choose `tol` to match the precision of the type (`1e-4` for `float`/`int`/`bool`,
   `5e-3` for `half`/`fixed`, and set `'small': True` for `fixed` so values stay
   inside `[-1.75, 1.75]`).

### 2. Adding a read/expression construct (`expr_cases.py`)

1. To add a new **source**, add a branch in `make_source_setup()`.
2. To add a new **operation**, add a branch in `build_op_formA_and_scalarB()`
   returning `(a_expr, out_dim, out_base, scalar_b_exprs4, py_fn, extra_tol)`.
   Both `scalar_b_exprs4` (Form B) and `py_fn` (Python reference) are checked
   against each other automatically, so any typo in Form B or `py_fn` fails
   immediately as `oracle_mismatch`.
3. To add a standalone special pattern (such as matrix ops or mixed-precision
   constructors), append it in `gen_matrix_and_special_cases()`.
4. Wire the new axis value into `build_all_cases()`. `select_ci_subset()` in
   `run_diffgen.py` automatically pulls at least one case per distinct axis
   value into the CI subset.

### 3. Updating `known_faults.json`

1. Run both CI mode and `--full` mode against the current compiler:
   ```bash
   python3 tests/shader-compiler/diffgen/run_diffgen.py <compiler>
   python3 tests/shader-compiler/diffgen/run_diffgen.py <compiler> --full
   ```
2. If the new construct passes (`same`), no change to `known_faults` is needed.
   If any intentionally unsupported cases are refused, update
   `expected_refused` and `refused_digest` to the measured values (`--report`
   writes them).
3. If the new construct exposes an open compiler fault, open a tracking card
   and add a group in `known_faults.json` with `"card"`, `"fault"`,
   `"expected_status"`, `"summary"`, and the exact failing case IDs. When the
   fix PR lands, CI will flag those IDs as stale until they are removed.
