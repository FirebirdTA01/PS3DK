# builtin-grid: mixed-width and mixed-type built-in overload sweep

`tools/builtin-grid/sweep.py` compares two builds of `rsx-cg-compiler` (`--old`
against `--new`) over Cg built-in functions called with mixed argument widths
(`1..4`) and scalar types (`float`, `half`, `fixed`, `int`, plus `bool` for
`any`/`all`) on both fragment (`sce_fp_rsx`) and vertex (`sce_vp_rsx`) profiles.
No external compiler is required.

## Why

Real shader corpora rarely exercise mixed scalar/vector overload combinations
such as `min(fixed3, half)` or `lerp(fixed, fixed3, fixed)`. Changes to
overload resolution or type conversion costs can leave every corpus shader
byte-identical while silently refusing or changing the result of mixed-width
built-in calls. Running `builtin-grid` against the previous release binary
before each release catches newly refused calls, crashes, timeouts, and value
changes directly.

## Classes and sum-check

Every call in the grid is wrapped in `pack4(float / float2 / float3 / float4)`
with sentinel lanes `(11.0, 22.0, 33.0)` so scalar and vector return types
compile cleanly and a change in return width appears immediately as a value
difference. Each call is placed into exactly one of ten classes:

- `BOTH_ACCEPTED_IDENTICAL` — both compilers exit 0 with identical non-empty container bytes
- `SAME_VALUE` — both exit 0 with different bytes, evaluated outputs agree (exact kind and sign for Inf/NaN; type tolerance for finite values only)
- `VALUE_CHANGED` — both exit 0 with different bytes, evaluated outputs differ (including finite vs Inf, opposite-sign Inf, or NaN kind/sign mismatch)
- `UNEVAL` — both exit 0 with different bytes, an instruction could not be evaluated
- `BOTH_REFUSED` — both exit 1 cleanly
- `NEWLY_REFUSED` — `--old` exited 0 with output and `--new` exited 1
- `NEWLY_ACCEPTED` — `--old` exited 1 and `--new` exited 0 with output
- `MISSING_OUTPUT` — either or both compilers exited 0 without writing a non-empty container file (fatal, even when both omit the file)
- `CRASH` — either compiler exited with a signal/abnormal status (`< 0`, `>= 128`, or non-1 non-zero)
- `TIMEOUT` — either compiler exceeded `--timeout`

The sum of all ten counts must equal `cases * stages` (`SUM-CHECK OK`).

## Exit status

`sweep.py` exits 0 only when `SUM-CHECK OK`, `MISSING_OUTPUT == 0`, `CRASH == 0`,
`TIMEOUT == 0`, unlisted `NEWLY_REFUSED == 0`, and unlisted `VALUE_CHANGED == 0`.
Known intentional changes (such as a repaired wrong value) can be listed in
`--allow-newly-refused` or `--allow-value-change` (one `<stage> <signature>`
per line).

## Usage

```
python3 tools/builtin-grid/sweep.py --old OLD_RSX_CG --new NEW_RSX_CG
python3 tools/builtin-grid/sweep.py --old OLD_RSX_CG --new NEW_RSX_CG --mode quick --jobs 4
python3 tools/builtin-grid/sweep.py --old OLD_RSX_CG --new NEW_RSX_CG --out /tmp/grid-out
bash tests/shader-compiler/builtin-grid-control-test.sh tools/rsx-cg-compiler/build/rsx-cg-compiler
```

- `--mode full` (default): 8,764 calls per stage (17,528 across FP + VP).
- `--mode quick`: compact high-signal subset (146 calls per stage, 292 across
  FP + VP) for fast spot checks and self-controls.
- `--out DIR`: optional; writes `SUMMARY.txt` and `results.jsonl`. Without
  `--out`, no persistent files are kept on disk. On Windows, `--emit-container`
  streams directly into an in-memory named pipe (`\\.\pipe\bgrid-...`) so no
  per-call container files are created or deleted on disk; on POSIX, a per-worker
  temporary file is used.
- `tools/builtin-grid/control.py` (invoked via
  `tests/shader-compiler/builtin-grid-control-test.sh`) proves all ten control
  scenarios against the real compiler and planted wrappers: identical = 0,
  newly refused = 1, allowlisted newly refused = 0, changed value = 1,
  crash = 1 (counted as `CRASH`, not `NEWLY_REFUSED`), timeout = 1,
  finite vs `+inf` and `+inf` vs `-inf` = 1 (`VALUE_CHANGED`), exit 0 without
  opening the container target (both sides or new side only) = 1
  (`MISSING_OUTPUT`), and exit 0 with a 0-byte container = 1 (`MISSING_OUTPUT`).
