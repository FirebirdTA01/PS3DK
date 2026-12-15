# ice-sweep: four-class compile sweep of the PPU compiler

`tools/ice-sweep/` runs the PPU compiler over the GCC testsuite's C sources
and classifies every compile into exactly one of four classes:

- `ACCEPT` — the compile succeeded (exit 0)
- `CERROR` — the compile failed with a diagnostic, not an ICE
- `ICE` — the compiler reported an internal compiler error
- `TIMEOUT` — the compile exceeded the per-file timeout

The four counts must sum to `files * 8` (four optimisation levels times two
ABI settings); the script prints `SUM-CHECK OK` or `SUM-CHECK FAIL`. A run
that fails the sum check has lost rows and must not be reported as a result.

## Exit status

`sweep.sh` exits 0 only when the run is green: the sum check passes, no new
crash appears, no compile times out, at least one file was swept, and the
known-crashes list is present. It exits 1 on any failure: a new crash, a
timeout, a sum-check failure, zero files, or a missing known-crashes list. A
known crash whose entry is reported gone (`KNOWN-GONE`) does not fail the run;
it is a signal to prune the list once the crash is fixed.

## Known crashes

`known-crashes.txt` lists files whose ICE is expected and the card that tracks
it. An entry is judged only when the file was compiled with the option the
entry names, so a healthy compiler that does not take that option does not
report the crash as gone. A missing list is an error, not a silent skip.

## Why

A compiler change that adds or reworks codegen can turn a clean compile into
an ICE, or a slow one into a hang, without any test failing loudly. Sweeping
the whole testsuite with the four classes separated makes both visible as
counts, and the controls (`control.sh`) prove the detection itself works
before a run is trusted.

## Usage

```
tools/ice-sweep/sweep.sh --build-root DIR [--testsuite DIR] [--out DIR] [--timeout SECS]
tools/ice-sweep/sweep.sh --pass2 --build-root DIR --from-first FIRST_OUT [--newlib-include DIR]
tools/ice-sweep/control.sh
```

- `--build-root` is the toolchain build root holding `ppu-gcc16` (defaults to
  `$PS3_BUILD_ROOT`).
- `--testsuite` defaults to the GCC source tree's `gcc/testsuite` under the
  build root; the sweep uses `gcc.target/powerpc`, `gcc.dg/torture`,
  `gcc.c-torture/compile` and `gcc.dg/vect`.
- `--pass2` re-runs the files a first pass never accepted, deriving the file
  list and the per-file options from the first pass's `results.tsv`
  (`--from-first`). It adds the options those files need: the installed
  newlib headers via `-isystem` (default
  `$BUILD_ROOT/../stage/ppu/powerpc64-ps3-elf/include`, override with
  `--newlib-include`), `-std=gnu89` for implicit-int files, and `-fgimple`
  for `__GIMPLE` files.
- `control.sh` drives the real `sweep.sh` against five fake-compiler
  scenarios and checks both the counts and the exit status: healthy = 0,
  new crash = 1, known crash only = 0, known crash gone = reported,
  timeout = 1.

## Results

The first full sweep (8305 files, 66440 compiles) over the release compiler
reported `accepted=40592 compile_error=25848 ice=0 timeout=0`, sum check OK.
The second pass over the 3225 files the first pass never accepted reported
`accepted=13824 compile_error=11968 ice=8 timeout=0`, sum check OK; the eight
ICE rows are one file (`gcc.dg/vect/gimplefe-41.c`, a `__GIMPLE` front-end
test with vector types) reached only once `-fgimple` was added, and it ICEs
identically on a compiler built without the Cell-specific patches, so it is a
pre-existing GCC 16 issue, not a regression from them.
