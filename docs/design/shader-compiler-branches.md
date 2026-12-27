# Real IF blocks in fragment programs — design note

Status: proposal, no code yet. Board task: t_77383ed5. Loops that stop early
(LOOP with a BRK in the middle of the body) are the second step and not part of
this note.

## 1. Why

`docs/design/shader-compiler-control-flow.md` runs both arms of every `if` and
picks the result at the join. That is right by value and good for short arms.
For a long arm it costs its full time in every pixel, also where the condition
is false.

Measured on the PS3 (27 corpus programs in which the established compiler
writes a branch, four textures each): ours is slower in 95 of 108 cases, the
mean of the medians is +107 %, the worst +711 %. Ours is faster in 12 cases; in
three programs on all four textures (-21 %, -24 %, -35 %). Those three are
guards: this feature must not make them slower.

The pictures agree. Seven programs differed in the emulator by more than one
step of eight bits in a few pixels. All seven are explained and none is a fault
of ours: exact ties in a comparison of the source, the last place of a sine, or
the edge effect of section 4.

## 2. What the established compiler does

Measured with small programs, `if (a.x > 0) { N steps }`:

| Body | No branch up to | Branch from |
|---|---|---|
| `r = r * b.yzwx + a` | N = 19 | N = 20 |
| `r += tex2D(s, r.xy)` | 19 | 20 |
| `r += tex2Dlod(...)` | 11 | 12 |
| `r = r * b.yzwx + sin(r.yzwx)` | 4 | 5 |
| the first body, with an `else` of 4 steps | 15 | 16 |
| the first body, with an `else` as long | 9 | 10 |

- The work of both arms is added. With one unit for each multiplication,
  addition and `tex2D`, the first, second, fifth and sixth row all start at 40.
  A `tex2Dlod` with its coordinate and a `sin` of a vector weigh more; their
  exact weights are not determined.
- `-O0`, `-fastmath`, code before or after the `if` and a second condition do
  not change it.
- With a uniform condition, float or bool, it never writes a branch, up to a
  body of 314 instructions.
- An `if` that ends the program becomes a conditional RET instead of an IF.
- Texture reads with an implicit level stay inside the block.

Encoding (dwords, after the halfword swap):

    IF      42400000 | condition | 80000000 + dword of ELSE | dword of END
            condition 00100000 = GT on lane x of the condition register
            without an else both targets are END
    fence   7e001e7e 1c9dc800 0001c800 0001c800
            directly after the IF, and where ELSE and END point: both land on it

There is no ENDIF instruction. Nested blocks use the same form.

## 3. Design: form the block late, from the readers

The passes stay as they are. A branch is formed only where it pays, after the
optimisations and before the ordering and the register allocation.

The branches of the source are not there any more at that point.
`convertSimpleIfElse` moves a whole pure arm in front of the `brc` and deletes
both, and lowering puts the remaining blocks in one line. So the block is not
rebuilt from the control flow but found from the readers: a calculation may
move into an arm when every reader is in that arm, wherever the source had it.
Only texture reads and derivatives need their origin (section 4).

1. **Stamp.** Directly after the frontend, before the first pass over the IR
   (the removal of equal calculations, which may join derivatives of two arms),
   each texture read and derivative in the IR gets
   the list of the conditions that guard it: pairs of the condition value and
   the side. The stamp is part of the instruction, so it survives every move,
   and lowering copies it to the VInstr. A pass that merges two reads keeps the
   common first part of the two lists.
2. **Joins.** A join is a set of predicated selects with the same condition
   value of the IR. Lowering keeps that value in the VInstr. It does not matter
   whether the select came from an `if`, from a pass or from a `?:`; reads in a
   `?:` carry no stamp and stay outside.
3. **Collect.** An instruction belongs to an arm when it has no side effect,
   every reader is in the same arm or is a join select on that side, and, for a
   read or a derivative, its stamp contains the condition with that side, for
   this block and for every block around it. Repeat
   until nothing changes. Everything else stays in front of the IF.
4. **Decide** (section 5). If the block does not pay, nothing changes.
5. **Write.** The condition goes to the condition register, then IF, the first
   arm, the second arm, END. A join select `d = c ? t : e` becomes `MOV d, t` in
   the one arm and `MOV d, e` in the other. With one empty arm, `d = e` stands
   before the IF. The place of the selects is after the last instruction that
   the arms need and before the first reader of a join variable; where no such
   place exists, there is no block.

**Order.** A virtual register can be written more than once: a component write
reuses the register of the vector. The readers alone are therefore not enough.
Before step 3 the same dependences are built that `applyOrderingPass` uses:
read after write, write after read and write after write, each with mask,
swizzle and predicate. An instruction moves into an arm only when it crosses
none of them on its way. If the interval for the block is empty, there is no
block.

**Join variables.** Conditions for every join of a block:

- The destination is a fresh register, with the same mask, precision and bank on
  both sides, and every lane that is read later is written on every path.
- The selects of a join are one parallel copy. A cycle, or a select that reads
  the result of another select of the same join, means no block.
- With one arm, every default stands before the IF, also for a select whose
  other side has no calculation of its own.

**Outputs.** No arm writes an output. A join that is an output goes to a register
of its own, and a copy behind END fills the output. `dropSelfMoves` and
`mergeFragmentLaneMoves` look backwards for the writer of a register; in a
program with blocks the first keeps every copy into an output and the second
stops at a boundary, because the last writer in the text can be the writer of one
arm only.

**Precision.** The copies in the arms do what the select did, no more: a select
does not round a half value that lies in a full register, so neither do they.

**The end.** END must point to an instruction. When the last copy after a block
is removed, one is kept or added.

**Discard.** The borders that a `discard` makes for reads are edges of the
ordering too, not only of step 3.

**Off is byte-equal.** The stamp and the condition value are not read by any
other pass and are not part of a comparison of instructions. With the feature
off, or where no block is formed, the program is the same in every byte.

**Two variants.** Lowering already builds several versions of a program and
takes the best one. The version with blocks is one more, and it is priced after
the last pass. That matters because the passes on the finished words do not all
know an IF. `reassignFragmentRegisters` follows it: both edges of the IF, and the
edge from the end of the first arm to END. `removeFragmentCopies` and the removal
of loads of 0 leave a program with an IF alone, and the price of the version with
blocks includes what it loses by that. They need, in addition, both targets moved
together with the fences and the inline constants.

IF, ELSE and END are barriers for the ordering, like LoopBegin, Brk and LoopEnd
today. All passes that ask for these three get one shared function
`isRegionBoundary`, so that no list can miss the new ones.

**Registers.** Live ranges stay linear. A value that crosses the block is live
through both arms. A join variable is live from its first write (before the IF
or in the first arm) to its last read; without a write before the IF it is still
occupied through the second arm. That is safe and may cost a register. Sharing
registers between the two arms is a later step.

**Condition.** The value of the IR only groups the candidates. The selects of
a join must also read the same register, lane and modifiers, written by the same
instruction. Selects with a condition per lane, and the selects that lowering
makes for itself (`atan`, `atan2`), are never joins of a block.

The IF tests `NE.x`, as the selects do, and not `GT.x`: a run-time bool can
be -1. Another test is used only where the condition is known to allow it.

**Condition register.** Loading it and the IF are one instruction until
assembly, as with BRK, and the condition is an ordinary source of it, so that
scalar packing and the live ranges see it. The content of the register is not
used across a boundary, and no boundary is put between an instruction that sets
it and one that tests it. `SelPred`, `Ftoi` and `Kil` stay in one piece.
`fuseFragmentSelectConditions` (both of its checks) and
`shareFragmentSelectConditions` stop at a boundary.

**Copies and constants.** A copy that is made in an arm is not forwarded past
the end of that arm.

## 4. What must not go into a block

- **A texture read that the source has outside the `if`.** The level of a
  `tex2D` comes from the neighbours in a 2x2 group of pixels. In a group that
  the condition cuts, a skipped neighbour has no coordinate, and the level can
  be wrong. Where the source has the read inside the `if`, that is the meaning
  of the source and the established compiler does the same. The stamp of step 1
  keeps this rule.
- `ddx` and `ddy`: the same rule. The rule covers `tex2D`, `tex2Dproj` and
  `tex2Dbias`.
- **Any read in a program that keeps unread fetches** (`keepUnreadFetches`): with
  alpha kill on the sampler a fetch can end the pixel without a reader. In these
  programs all reads stay outside with everything they need, also those with an
  explicit level.
- `discard`: stays outside in the first version, with the instructions it needs.
  It is also a border: no read, derivative or other instruction with an effect
  moves across it.
- A hardware loop: no block contains or crosses a loop boundary in the first
  version.
- Output writes: they stay at the end of the program.

Reads with an explicit level or gradient do not depend on neighbours. They
follow the stamp in the first version all the same.

## 5. When a block pays

Known: a block costs at least the IF, the two fences and the condition. Groups
of pixels that the condition cuts run both arms and pay on top.

Not known: the cost of an IF in cycles, the size of the group that the hardware
skips together, and whether a uniform condition costs the same. These are
measured on the PS3 before a limit is fixed: bodies of 2, 4, 8, 16 and 32
instructions, also with 1 and 4 texture reads; the condition true everywhere,
false everywhere, and mixed in squares of several sizes; the same with a uniform
condition; one level and two levels of nesting.

Also: a true arm and a false arm of different length, one join variable against
many, and a program near the register limit.

What counts is the work that can really be skipped, so the price is taken from
the instructions that were collected, not from the `if` in the source. A fused
multiply-add counts as its two operations, otherwise the measured 20 steps
above would count as 20.

Until the measurement the feature is off by default behind a switch with three
settings: off, on (blocks of at least 40 units) and force (every block that is
allowed, for the timing programs only). After the measurement the limit is ours.
A uniform condition is the best case for a branch because no group is ever cut;
if the measurement confirms that, we write blocks there although the established
compiler does not.

The switch is the environment variable `RSX_FP_IF`: 0 or not set is off, 1 is on,
2 is force.  Turn it on to measure, or for a program that spends most of its time
in a branch that whole areas of the picture do not take; compare the frame time on
the console, since a program with blocks is longer.  `RSX_FP_IF_REPORT=1` prints
how many blocks were formed, both sizes and whether the blocks were taken.
Force is for the tests.

**Fewer values over a block.** A block puts everything that is computed in front
of it into registers for its whole length. So equal calculations are computed
once, a calculation or texture read that only later code needs goes behind the
block, one that both arms need may go into both, and the fixed texture fences in
front of `lerp`, `clamp` and distances are left out, because they keep the other
steps from working. Which of these helps differs from program to program, so
several versions are built. Compiling takes 0.15 to 1.1 seconds longer for the
large filters that were measured.

**When a block is taken (setting 1).** The estimated time is the number of
instructions a pixel runs times the measured cost of the registers. The program
without blocks must take at least 15 percent longer than the mean of the shortest
and the longest path, and the longest path at most 15 percent longer than the
program without blocks. Both limits are
provisional until programs with blocks are timed on the PS3.

**Choosing the version.** The complete best program without blocks is always
kept and is the answer when no block pays. Two trials in `main.cpp` (the
simplification and the merging of texture reads) compare finished programs by
their number of instructions. A program with a block has more instructions and
less work, so these trials must not see it: they choose among programs without
blocks, and the version with blocks is compared after that. The compiler can
print which version won and how many IFs it has, and every measurement checks
that number.

## 6. Tests

- **Values.** The evaluator of the shader tests learns IF. Each test program is
  evaluated with the feature on and off and against the source, on inputs that
  take each arm, with infinite and undefined values in the arm that is skipped.
- **Shape.** Targets of IF, fences, nesting, an empty arm, an `else`, a value
  that is read after the block, a join variable that is also read inside, two
  joins that swap their values, a component write between a calculation and the
  join that uses it, a bool of -1 as the condition, a condition per lane, two
  joins with the same condition and a write between them, `atan` in each arm and
  between the arms, a join that is read only by COLOR0 in a full and in a half
  register, several colour outputs, depth.
- **Refusals of section 4**, one program each, with a check that the read or the
  `discard` really stands outside.
- **Hidden branches**: a one-arm `if` that `convertSimpleIfElse` removes, with a
  `tex2D` inside and the same with the `tex2D` in front; a matrix select that is
  split into rows; equal reads in both arms; the same `ddx` inside an `if` and
  after it in a `?:` with the same condition; a read in an `if` inside another
  `if`; an unread fetch with alpha kill; a `discard` before and after a read.
- **Mutants**: a swapped ELSE and END target, a missing first write of a join
  variable, a condition reused across a boundary, a read moved in from outside.
- **Corpus.** Off: byte-equal. On: a program without a block is byte-equal, a
  program with a block is equal by value.
- **Pictures** in the emulator and on the PS3: at most one step of eight bits,
  except in 2x2 groups that a branch cuts, and there only for values that come
  from a read with an implicit level or a derivative inside the block. A pixel
  that is killed in one variant only is always a fault.
- **Time on the PS3**: the 27 programs and the three guards; no program slower
  than with the feature off, by the usual rule.

## 7. Steps

1. `isRegionBoundary`, the stamps and the condition value of the selects. No
   change of any program.
2. The evaluator learns IF, tested with programs of the established compiler.
3. Blocks with one arm, behind the switch, as a variant of their own.
4. Two arms, nesting.
5. The passes on the finished words learn IF.
6. The PS3 measurement, the limit, uniform conditions, on by default.
7. RET at the end of a program, if it saves time against an IF.
8. Loops that stop early, with a note of their own.
