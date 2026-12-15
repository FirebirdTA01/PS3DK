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

## Why

A compiler change that adds or reworks codegen can turn a clean compile into
an ICE, or a slow one into a hang, without any test failing loudly. Sweeping
the whole testsuite with the four classes separated makes both visible as
counts, and the controls (`control.sh`) prove the detection itself works
before a run is trusted.

## Usage

```
tools/ice-sweep/sweep.sh --build-root DIR [--testsuite DIR] [--out DIR]
tools/ice-sweep/sweep.sh --pass2 --build-root DIR --files LIST --opts MAP --out DIR
tools/ice-sweep/control.sh
```

- `--build-root` is the toolchain build root holding `ppu-gcc16` (defaults to
  `$PS3_BUILD_ROOT`).
- `--testsuite` defaults to the GCC source tree's `gcc/testsuite` under the
  build root; the sweep uses `gcc.target/powerpc`, `gcc.dg/torture`,
  `gcc.c-torture/compile` and `gcc.dg/vect`.
- `--pass2` re-runs the files a first pass never accepted, adding the options
  those files need: the newlib headers via `-isystem`, `-std=gnu89` for
  implicit-int files, and `-fgimple` for `__GIMPLE` files. The per-file option
  map (`--opts`) is a TSV of `file<TAB>option` produced from the first
  pass's error classes.
- `control.sh` runs the same detection loop against four fake compilers and
  checks that each is classified correctly.

## Results

The first full sweep (8305 files, 66440 compiles) over the release compiler
reported `accepted=40592 compile_error=25848 ice=0 timeout=0`, sum check OK.
The second pass over the 3225 files the first pass never accepted reported
`accepted=13824 compile_error=11968 ice=8 timeout=0`, sum check OK; the eight
ICE rows are one file (`gcc.dg/vect/gimplefe-41.c`, a `__GIMPLE` front-end
test with vector types) reached only once `-fgimple` was added, and it ICEs
identically on a compiler built without the Cell-specific patches, so it is a
pre-existing GCC 16 issue, not a regression from them.
