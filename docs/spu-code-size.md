# SPU code size: opt-in flags

An SPU program, with its data and stack, has to fit in the 256 KB local
store. The SPU compiler's defaults are tuned for speed at `-O2` and `-O3`
and for size at `-Os`. When an `-O2` program does not fit, the flags below
trade some speed for less code. None of them is on by default.

The numbers come from two measurements with the SPU GCC 16.1.0 compiler:

- **Size:** the `.text` of four SPU programs of a large game port, compiled
  from the same preprocessed sources (204592 bytes at `-O2`).
- **Speed:** `samples/spu/hello-spu-codegen-bench` on a retail PS3: ten
  kernels, each timed with the SPU decrementer. Each figure is the change
  in ticks against plain `-O2`; positive is slower.

| Flags (added to `-O2`) | Code | Size change | Speed change |
|---|---|---|---|
| none (`-O2`) | 204592 | | |
| `-fno-tree-loop-vectorize` | 203384 | -0.6% | vector-friendly loops much slower (+48% and +323% on two kernels); others unchanged |
| `--param=max-jump-thread-duplication-stmts=10 --param=max-jump-thread-paths=32` | 195960 | -4.2% | +1.4% on one branchy kernel; others unchanged |
| `-fno-inline-functions` | 186776 | -8.7% | not measured (the benchmark's helpers are declared `inline`, which this flag does not affect) |
| the three rows above together | 178944 | -12.5% | not measured together |
| `-mdual-nops=0` | 198288 | -3.1% | between 3.6% faster and 1.4% slower per kernel |
| `-Os` | 134008 | -34.5% | +12% to +300% on seven kernels (+300% on a loop that no longer vectorizes, +136% on a byte-at-a-time state machine); three within 3.3% |

At `-O3`, copy and clear loops stay vectorized loops rather than `memcpy`
and `memset` calls (faster on the console; four programs measured 293504
bytes of code at `-O3` with the calls and 314480 without). If an `-O3`
program does not fit, `-ftree-loop-distribute-patterns` turns the calls
back on.

## When to turn them on

- The program does not fit, or leaves too little room for data, stack or
  overlays, and you have measured that the code it spends most of its time
  in is not slowed by the flag.
- Start with the flag whose cost lands on code you do not care about:
  `-fno-inline-functions` costs call overhead on small helpers, the
  threading parameters cost a little on branch-heavy code, and
  `-fno-tree-loop-vectorize` costs a lot on loops that vectorize.
- Apply a flag to the files that need it (for example the cold or rarely
  run part of a program) rather than to the whole program.

## When to leave them off

- The program fits: the defaults are the fastest code the compiler makes.
- The flag would land on the program's hot loops. Measure with your own
  code: the benchmark's kernels only show the direction of each cost.

## `-Os` and dual issue

At `-Os` the compiler does not insert nops for dual issue (a function
compiled with `optimize("Os")` or `#pragma GCC optimize ("Os")` is treated
the same way). `-mdual-nops=N` sets the padding at any level:
`-Os -mdual-nops=10` gives back the padded `-Os` code (138928 bytes for the
programs above).
