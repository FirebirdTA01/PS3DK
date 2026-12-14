# SPU GCC 16: charging the rotate add of misaligned base + index addresses

Patch `patches/spu/gcc-16.x/0043`. This note keeps every variant that was
tried, with its console numbers, so the work can be picked up again.

## What the SPU does

A load narrower than a quadword reads the aligned 16-byte quadword and
rotates the value into place by the low four bits of its address. For a
base + index address (`lqx`):

- if the base or the index is quadword aligned, the other register is the
  rotate amount;
- if neither is, an extra `a` forms the rotate amount
  (`spu_split_load`: "unaligned reg + unaligned reg => lqx, a, rotqby").

Induction variable optimization (ivopts) did not know about that add. In
the 10-word copy of `copy_words` it chose base + index addresses with two
misaligned registers and paid one add per element; the pointer (d-form)
version needs none.

## The change

- New target hook `TARGET_ADDRESS_MISALIGN_COST (mode, base_align,
  index_align, speed)`, default 0: extra instructions an access needs at
  base + index for the known alignments of the two parts.
- `get_address_cost` (`tree-ssa-loop-ivopts.cc`) adds them, as additions,
  for a two-part address. The base alignment comes from the invariant part
  (objects through `get_object_alignment`, pointers through
  `get_pointer_alignment`, times the power of two of each coefficient); the
  index alignment from the candidate's base and step, times the scale.
- SPU: 1 for a mode narrower than 16 bytes when both alignments are below
  16; otherwise 0.
- No charge in a loop likely to run at most 8 times
  (`likely_max_loop_iterations_int`, which counts back branches, below 8): the extra induction variable the
  pointer form needs is set up on every entry and costs more than the adds
  it saves.
- Stores are charged like loads, although `cbx`/`chx`/`cwx` take the
  base + index form directly. Charging loads alone kept the slower form of
  the word copy (variant S below).

## Results

Console, `hello-spu-codegen-bench`, two runs of each build alternated,
ticks identical between runs (1-tick jitter at most), all checksums ok.
Baseline: a compiler rebuilt from the v0.37.8 series whose `-O2`, `-O3` and
`-Os` output is byte-identical to the installed v0.37.8 `spu-elf-gcc`.

| Kernel | -O2 v0.37.8 | -O2 0043 | change | -O3 v0.37.8 | -O3 0043 | change |
|---|---|---|---|---|---|---|
| copy_words | 46045 | 41845 | -9.12% | 28114 | 28114 | 0 |
| lz_decode | 30549 | 30549 | 0 | 31235 | 31262 | +0.09% |
| the other 9 kernels | | | 0 | | | 0 |

`gcc.target/spu` (the 9.5.0 suite): identical to v0.37.8, 0 differing
lines.

**The `-O3` lz_decode row.** One literal-run loop (a byte store with an
unknown trip count) switches from base + index to a pointer whose end
value takes two dependent adds before the loop, one stall each time a
literal run starts. Variants S and W below remove that change but lose
the copy gain or slow lz_decode more.

## Variants tried

All on the same bench and console. "C+H" and earlier numbers are against
a GCC 16 compiler without patch 0042; from "rq" on, against exact v0.37.8.
The prototype diffs of the dropped variants are in
[spu-address-misalign-cost-dropped.diff](spu-address-misalign-cost-dropped.diff).

| Variant | What | Result | Kept? |
|---|---|---|---|
| C | ivopts also offers the "base object removed" candidate when the base is an integer `PLUS_EXPR` of an address (ILP32 SPU addresses reach ivopts as integer sums, so the existing `POINTER_PLUS_EXPR` case never fired) | particles -2.83% (back to 9.5's 252166), ray_box +0.92% | no |
| H | the hook (this patch, ungated) | with C: copy_words -9.12%, record_gather -0.47%, lz_decode -O3 +0.09% | yes, gated |
| L | loop back branches get a hint with up to 4 nops (default 2) | ray_box only 65165 to 65144; copy_words -O3 +2.56% | no |
| S | H, stores charged 0 | copy_words back to the release code; lz_decode -O3 still changed | no |
| t | C gated off for loops of at most 8 trips | particles -3.79% but ray_box +2.33% (from H; gated C alone gives the release code) | no |
| u | H gated off for loops of at most 8 trips | copy_words -9.12%, lz_decode -O3 +0.09%, rest identical | **this patch** |
| w | u, stores 0, loads 2 | lz_decode -O2 +0.17%, -O3 +0.26% | no |

**ray_box (why C was dropped).** C's offset induction variable lives in
the 1-3 trip inner loop and must be copied in from the outer loop's offset
on every entry: one more even-pipe instruction per outer pass (574 ticks
over 24576 passes). A pipe model of the two loops gives equal inner-loop
cycles and +1 cycle in the block that enters the inner loop.

**Closed by patch 0045:** the particles gap to 9.5 (2.8% at `-O2`).  The
3-trip inner loop of particles has a constant trip count, ray_box's 1-3
trip loop does not.  0045 keeps the charge in a short loop when its trip
count is a compile-time constant and the loop is optimized for speed: the
cost model divides the setup of the extra induction variable by the exact
count, so it can weigh the two forms itself.  C is not needed.

Console, against 0044 (`-O2`, 4 runs per side, checksums equal):
particles 259515 to 249685 (-3.79%, below 9.5's 252166); the other ten
kernels identical to the tick.  `-O3` and `-Os` benchmark code does not
change.  Over the four size corpora only `k_particles_run` changes (8 bytes
smaller at `-O2`); `gcc.target/spu` matches 0044 line for line.  A version
without the speed condition also changed `-Os` code (the samples corpus
grew 128 bytes) and the SPURS job corpus at `-O2` and `-O3` (8 bytes
smaller, not measured for speed); with the condition neither changes.
