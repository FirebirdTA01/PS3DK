# perf-ab: compiler and runtime changes timed on the console

`scripts/perf-ab/` builds the PPU benchmark samples against two installed
SDKs, runs them on a PS3 interleaved, and prints the A/B table. Every
change to a GCC patch, the runtime libraries or the link layout gets this
run before it merges: a change that makes any row slower does not merge
until a longer run shows the row is noise.

RPCS3 does not model PPU timing (load-hit-store stalls, microcoded
instructions, branch hints, cache behaviour), so these numbers come only
from hardware.

## What it measures

- `ppu-speed-probe` (`samples/toolchain/ppu-speed-probe`): small kernels
  (pixel conversion, PNG decode, strings, sorting, vector lanes and more),
  each timed several times per run; the report uses each run's fastest
  time in timebase ticks.
- `ppu-codegen-workload` (`samples/toolchain/ppu-codegen-workload`): phases
  that each stress one kind of code (parsing, sort predicates, short loops,
  vector lanes, PRX imports, C++ objects) while the GPU draws; the report
  uses the mean PPU work time per frame, without the wait for the flip.

Both print checksums of their results. A checksum that differs between A
and B means the two builds computed different answers: that is a
correctness failure, whatever the times say.

## Running it

Needs: the console on the network with the ps3dk-run loader running, and
`ps3dk-run.exe` allowed through the PC's firewall (inbound callback).

```powershell
# 1. One build per SDK. Labels are never reused.
scripts\perf-ab\build.ps1 -Sdk $env:PS3DK -Label base-v0.32.0
scripts\perf-ab\build.ps1 -Sdk C:\work\cand\PS3DK -Label cand-lhs1

# 2. Interleaved rounds on the console (odd rounds A first, even rounds B first).
scripts\perf-ab\run.ps1 -A base-v0.32.0 -B cand-lhs1 -RunName lhs1-r5 -Rounds 5 -CallbackHost 192.168.1.155

# 3. The table.
python scripts\perf-ab\report.py .local\perf-ab\runs\lhs1-r5 --markdown .local\perf-ab\runs\lhs1-r5\REPORT.md
```

Builds and runs go under `.local\perf-ab\` by default (`-OutRoot` to
change it). `build.tsv` records each SDK's version and commit and each
SELF's SHA-256; `ledger.tsv` records every console run.

## Reading the report

Each row gives the A and B medians over rounds, B against A in percent, each
side's range over rounds, and a verdict:

- **faster** / **slower**: the B range lies entirely below / above the A
  range.
- **within spread**: the ranges overlap; at this round count the
  difference cannot be told from noise.
- **too few runs**: a side has fewer than three good runs for that metric
  (counted after failed or incomplete runs are left out), so its range says
  too little about noise; no verdict is given. A verdict needs at least
  three good runs per side, so plan at least three rounds (more if runs may
  fail); a one-round run (`-Rounds 1`) is a smoke test of the harness only.

Runs whose ps3dk-run status was not 0, or whose output is cut short, are
listed and left out of the table.

## When to run, and what it costs

- **Run it** for every GCC patch change, every change to how the runtime
  libraries are built (optimisation level, flags), and every link-layout
  change (linker script, segment placement). Placement alone moves times:
  a 64 KB shift of the data segment once cost 30% per PRX import call, so
  compare builds whose layout differs only by the change under test.
- **Skip it** for header-only changes, documentation, tests and host tools:
  they do not change PPU code.
- **Cost:** one round of both samples is about 4 to 6 minutes of console
  time per side, so 5 rounds is roughly 45 minutes to an hour. Start with 5
  rounds. For a slower row, rerun with more rounds (10 or more) and an A/A
  run (`-A x -B x`, the same build on both sides) to measure the noise
  floor before deciding.
- **Disk:** each build is a few tens of MB; each run's logs are small.
