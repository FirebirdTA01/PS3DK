# How long a fragment program takes on the RSX

> The rules come from measurements on one retail PS3. They are good enough to
> understand a measured time, not to predict one or to choose a form: see
> [How well the rules hold](#how-well-the-rules-hold).

Every number here was measured with small fragment programs drawn to a full
512 x 512 surface and timed with the GPU's own time stamps. None of the programs
in the pattern sets reads a texture; only the section
[Programs that read textures](#programs-that-read-textures) is about those.
One *cycle* is 2 ns: with 24 pixel
pipelines at 500 MHz, a program of one cycle costs 83.3 ps per pixel.

## In short

1. Count **cycles**, not instructions. Two to four instructions can share one
   cycle, and a single `MAD` can cost two.
2. Without texture reads, up to **17 registers** the register count does not
   change the time much. From 18 on, every step of `floor(384 / registers)`
   does. A program that **reads textures** usually gets slower earlier, from
   about 7 to 10 registers on: with mipmapped or compressed textures fewer
   registers are better below 18 too.
3. A cycle reads **two** registers. An instruction that reads three is the
   usual reason for a slow program.

## The register count

The pipeline keeps `floor(384 / registers)` groups of pixels under way. Each
group waits 21.64 cycles for each cycle of the program. So

    time = max(cycles, 21.64 * cycles / floor(384 / registers))

| Registers declared | Groups | Time, if the program takes 100 cycles |
|---|---|---|
| 1 to 17 | 22 or more | 100 |
| 18 | 21 | 103 |
| 24 | 16 | 135 |
| 32 | 12 | 180 |
| 33, 34 | 11 | 197 |
| 35 to 38 | 10 | 216 |
| 43 to 48 | 8 | 270 |

Measured with a program of 6 and one of 154 instructions, each declared with 3
to 48 registers. The shape `a + b / floor(K / registers)` fits both only for
K = 384; the worst error is 0.13 of 345 cycles. In the long program the time
also rises by about 3 percent between 3 and 15 registers; the formula leaves
that out.

Two things follow:

- Saving a register helps only if it changes `floor(384 / registers)`.
  Going from 34 to 33 does nothing, going from 33 to 32 saves 8 percent.
- A short program is not exempt. Both sides of the formula grow with the
  cycles, so without texture reads the limit of 17 registers is the same for
  every length.

### Programs that read textures

The formula does not cover these. 28 small programs with 1 to 21 texture reads
were drawn at the count they need and at larger ones. Only the declared count
was changed, one byte of the program; the instructions and the registers they
use stayed the same.

Time at 17 declared registers, against the count the program needs (2 to 13):

| Texture | Median | Smallest | Largest | Programs more than 1 percent faster at 17 |
|---|---|---|---|---|
| 2048, mipmaps, minified | +18.5 % | +0.2 % | +43 % | 0 |
| 512, DXT1 | +15.9 % | +2.6 % | +57 % | 0 |
| 64, enlarged | +5.8 % | -0.8 % | +14 % | 0 |
| 512, swizzled | +10.6 % | -21 % | +35 % | 2 |
| 512, linear layout | +10.3 % | -49 % | +34 % | 7 |

The 16 of these programs that need at most 5 registers, median against that
count:

| Texture | 7 | 10 | 14 | 17 |
|---|---|---|---|---|
| 2048, mipmaps, minified | +3.9 % | +8.1 % | +17.8 % | +29.3 % |
| 512, DXT1 | +0.6 % | +5.1 % | +11.9 % | +20.0 % |
| 64, enlarged | -0.4 % | -0.2 % | +1.6 % | +5.8 % |
| 512, swizzled | +1.3 % | +2.9 % | +6.9 % | +9.9 % |
| 512, linear layout | +0.0 % | +2.3 % | +5.5 % | +8.2 % |

Four programs without a texture read, drawn the same way, changed by less than
1 percent.

A few programs go the other way with an uncompressed texture without mipmaps,
most of all in linear layout. The largest case took 68 cycles at 6 registers and
35 at 17; with mipmaps the same program took 18 and 22. This fits the guess
that fewer pixels in work at once keep their texture reads closer together, but
that was not measured by itself. Better than declaring more registers is a
swizzled texture with mipmaps or compression.

All of this is full-screen quads with one texture format at a time, not a real
scene.

## What fits into one cycle

A cycle has **two slots**. A slot takes one instruction, or two instructions
whose written lanes split as `xy` and `zw`, or as `xyz` and `w`.

| Pair | Share a slot |
|---|---|
| `.xyz` and `.w`, in either order | yes |
| `.xy` and `.zw`, `.xy` and `.z` | yes |
| `.x` and `.w`, `.y` and `.z`, `.z` and `.w` | yes |
| `.x` and `.y` | **no** |
| the same lane twice | no |

Two instructions that cannot share a slot can still share the cycle, one in each
slot, and the second may read what the first computed.

Limits for the whole cycle:

| Limit | Measured with |
|---|---|
| at most two different registers are read | `MUL R1 R2` with `MUL R1 R3`: 2 cycles; with `MUL R1 R2`: 1 |
| one slot with `RCP`, `RSQ`, `DIV` or `NRM` | two `RCP`: 2 cycles; `RCP` and `MUL`: 1 |
| one slot with `FRC`, `FLR`, `EX2`, `LG2`, `SIN` or `COS` | two `FRC.xyz`: 2 cycles; `FRC` and `MUL`: 1 |
| one instruction that reads an interpolated input | two `MOV` from an input: 2 cycles |

What counts as a register read:

- The same register with different swizzles is one read.
- `H0` and `H1` are one read, they are the two halves of `R0`. Two halves of
  different registers are two reads.
- Inputs and literals are no register reads. Two instructions with a literal do
  not share a slot.
- A value computed in the first slot is free for the second slot.

Instructions that need more lanes than they write:

- `DP3` uses `xyz`. Writing its result to `w` makes it use all four lanes.
- `DP4` uses all four lanes; `DP2` with `.xy` and `DP2` with `.zw` share a slot.
- `SIN` shares its slot with nothing, not even with a free lane. `EX2`, `LG2`
  and `COS` are assumed to be the same; that was not measured.

## Instructions that read three registers

A `MAD` that reads three different registers takes a whole cycle, and no other
instruction fits beside it, whatever the lanes. The cycle reads two registers.
The third has to come from the cycle before:

- that cycle read the register from the register file, or
- that cycle had a free slot and read at most one register.

If neither is true, the program loses **one more cycle**. A register that was
taken over in this way is not passed on a second time. A value that the cycle
before *computed* does not count, it is read like any other.

| Repeated pair | Cycles |
|---|---|
| `MAD R1 R2 R3`, `MAD R1 R2 R6` | 2 |
| `MAD R1 R2 R3`, `MAD R1 R6 R7` | 3 |
| `MAD R1 R2 R3`, `MAD R6 R7 R0` | 4 |
| `MAD R1 R2 R3`, `MOV R6` | 2 |
| `MAD R1 R2 R3`, `MUL R6 R7` | 3 |

**Open:** two ordinary instructions directly before such a `MAD` sometimes cost
half a cycle or one cycle more than these rules say. The fit also prefers `FRC`
and its group in the first slot of a cycle and `RCP` and its group in the
second; that was not measured by itself.

## Smaller costs

- A literal takes 16 bytes of the program. Beyond the first 64 blocks of 16
  bytes, each block costs about 0.036 cycles.
- Half registers are not faster by themselves. They help because two of them are
  one read. `NRM` on a half register costs the same as on a full one.
- A chain in which every instruction needs the result before it costs the same
  as independent instructions.

## Not covered yet

What a texture read costs, branches, `KIL`, several render targets and the
effect of overdraw with blending.

## How well the rules hold

The single statements above were each measured with patterns made for the
question. Put together as a model, the rules were tested on 110 random loops
of 3 to 8 instructions, drawn once with a fixed seed.

- The first version of the rules, written before the run, was off by 10.8
  percent on average. 63 of the 110 loops were within 8 percent, the worst was
  off by 47 percent.
- The rules were then fitted to the older patterns and the first 55 loops
  (mean error 3.0 percent over all 383 patterns, but 10.3 percent over the 55
  loops alone), and tested once on the other 55. Result there: mean error
  **10.6 percent**, median 2.9, worst 50; 30 of 55 loops within 3 percent, 34
  within 8 percent.
- For two loops of that second half whose times differ by more than 2 percent,
  the model named the faster one in 1104 pairs, the slower one in 42, and gave
  both the same time in 144.

The author of the fit had seen which of the 110 loops the first version missed,
so the second half is not a fully blind test.

The target for use inside the compiler was 3 percent, so the compiler does
**not** use these rules. About half of the loops are predicted almost exactly
and the rest are off by half a cycle or more; a rule about how a three-register
instruction takes over registers from the cycles before it is still missing.
Use them to understand a measured time, never to choose between two versions of
a shader: measure both on the console.
