# rsx-cg-compiler

`rsx-cg-compiler` compiles Cg vertex and fragment shaders to RSX (NV40)
microcode and wraps the result in a binary program container that the GCM
and PSGL runtimes load. It is the recommended shader compiler for this SDK.
PSL1GHT's `cgcomp` is still bundled for older Makefiles (see
[cgcomp compatibility](#cgcomp-compatibility)).

This page covers the command line, the language surface, the output
formats, the inspection switches, the comparison and regression tooling in
the repository, and build integration.

- [Overview](#overview)
- [Install and locate](#install-and-locate)
- [Quick start](#quick-start)
- [CLI reference](#cli-reference)
- [Profiles and language features](#profiles-and-language-features)
- [Outputs](#outputs)
- [PSGL fixed-function shader library](#psgl-fixed-function-shader-library)
- [Inspection and dump tools](#inspection-and-dump-tools)
- [Comparison and regression tooling](#comparison-and-regression-tooling)
- [Build integration](#build-integration)
- [Diagnostics](#diagnostics)
- [Known limits](#known-limits)
- [Troubleshooting](#troubleshooting)
- [For contributors](#for-contributors)

## Overview

The compiler is a self-contained C++17 program under
`tools/rsx-cg-compiler/`:

```
.cg / .vcg / .fcg source
    |
    v
front end      src/cg_frontend/   preprocessor, lexer, parser, semantic
                                  analysis, IR builder, IR passes
    |  IR module (hardware independent)
    v
NV40 back end  src/nv40/          discard guards, if-conversion, general
                                  lowering, register allocation, ucode emit
    |  NV40 instruction words
    v
containers     src/cg_container_{vp,fp}.cpp
    |
    v
.vpo / .fpo (binary program container) or compact CGB container
```

The front end comes from the MIT-licensed open-source Vita Cg compiler
project and lives in this tree, so the build needs no extra checkout. The
NV40 back end and the container writers are specific to this project. There
is one lowering path (the "general lowering"); the older shape-matching back
end has been removed.

The goal is output compatible with the established compiler for the same
source: same accepted language, same container layout and parameter tables.
Differences, including optimisation differences, are tracked; byte identity
is not the release bar. Language beyond that surface is available only
through named, opt-in [extensions](#extensions).

The same CMake project also builds a second executable,
**`rsxcg2elf`** (alias `cgnv2elf`), which packs `.vpo`/`.fpo` containers into one ELF32 shader archive (see
[Shader archive packer](#shader-archive-packer-rsxcg2elf)).

## Install and locate

Every SDK release installs `rsx-cg-compiler` and `rsxcg2elf` (with its `cgnv2elf` alias) into
`$PS3DEV/bin` and `$PS3DK/bin`. On Windows the release zip ships
`rsx-cg-compiler.exe`.

```
rsx-cg-compiler --version      # prints "rsx-cg-compiler <sdk version>"
```

The version is the repository-wide SDK version (`scripts/version.sh`), so the
compiler always reports the same version as the SDK it came with.

To build it from source (Linux, WSL, or any host with CMake 3.16+, a C++17
compiler and Python 3):

```
cmake -S tools/rsx-cg-compiler -B tools/rsx-cg-compiler/build
cmake --build tools/rsx-cg-compiler/build --target rsx-cg-compiler
```

The configure step runs `scripts/version.sh` through `bash` (bash must be on
`PATH`, also on Windows) and embeds the built-in Cg header with Python. The
default build type is `Release`. `scripts/install-host-tools.sh` (run by
`scripts/build-sdk.sh`) builds both executables and installs them into
`$PS3DEV/bin` and `$PS3DK/bin`.

The CMake helper and the libdbgfont Makefile look for the compiler in this
order: `$PS3DEV/bin`, `$PS3DK/bin`, then `tools/rsx-cg-compiler/build`.

## Quick start

A fragment shader, `tint.fcg`:

```c
void main(float4 uv : TEXCOORD0,
          uniform sampler2D tex,
          uniform float4 tint,
          out float4 color : COLOR)
{
    color = tex2D(tex, uv.xy) * tint;
}
```

Compile it to a container:

```
rsx-cg-compiler -p sce_fp_rsx --emit-container tint.fpo tint.fcg
```

and a vertex shader:

```
rsx-cg-compiler -p sce_vp_rsx --emit-container pos.vpo pos.vcg
```

Embed the `.fpo`/`.vpo` in your program (CMake: `ps3_add_cg_shader_rsxcgc`,
Make: `bin2s`) and load it with the `cellGcmCg*` API (`cellGcmCgInitProgram`,
`cellGcmCgGetUCode`, `cellGcmCgGetNamedParameter`, ...) or with PSGL
`cgCreateProgram(..., CG_BINARY, ...)`.

Without `--emit-container` the compiler writes no file; it prints the
microcode words to stdout instead, which is useful for a quick look (see
[Microcode dump](#microcode-dump)).

## CLI reference

```
rsx-cg-compiler [options] <shader.cg>
rsx-cg-compiler --psgl-ffp-library <state.txt> -o <shaders.bin>
```

Exactly one input file is accepted. Options and the input may appear in any
order (except `--psgl-ffp-library`, which must be first). Every option is a
separate argument: `-I dir`, not `-Idir`; `-p sce_fp_rsx`, not
`-psce_fp_rsx`.

### Compilation

| Option | Default | Effect |
|---|---|---|
| `-p`, `--profile <name>` | `sce_vp_rsx` | Target stage. `sce_vp_rsx` compiles a vertex program, `sce_fp_rsx` a fragment program. Any other name is refused (`unknown profile`, exit 1). The default is the **vertex** profile, so always pass `-p` for fragment shaders. |
| `-e`, `--entry <name>` | `main` | Name of the entry function. An entry that does not exist is a semantic error. |
| `-I <dir>` | none | Add a directory to the `#include` search path. Repeatable; searched in the order given. |
| `-DNAME` / `-DNAME=VALUE` | none | Define a macro before the source is preprocessed. `-DNAME` defines the name to `1`; `-DNAME=VALUE` defines it to `VALUE` (the value may be empty, `-DNAME=`). The separated form `-D NAME` / `-D NAME=VALUE` is also accepted. The name must be a valid identifier (a letter or underscore, then letters, digits or underscores); anything else is refused with a message, exit 1. Giving the same name more than once keeps the **last** value and prints a note on stderr. A function-like macro (`-D'F(x)=x'`) is not supported: the `(` is not a valid identifier character, so it is refused as an invalid name. A `#define` of the same name written in the source wins over `-D`, silently, the way a second `#define` in one source does. A value that does not tokenise (for example `-DUNUSED=@`) is reported at definition time and stops with exit 1 even when the macro is never used — unlike a `#define` body that does not tokenise, which is only reported when the macro is expanded. |
| `--no-stdlib` | off | Do not prepend the embedded Cg standard-library header (the built-in declarations of the Cg intrinsics). Only useful for front-end testing; ordinary shaders need it. |
| `--extension=<name>` | none | Enable one named language extension. Repeatable, one name per flag, exact case-sensitive spelling; there is no "all". An unknown name is refused before any file is read. `--extension` without `=<name>` is refused. See [Extensions](#extensions). |
| `--list-extensions` | | Print the supported extension names with a one-line summary each (tab separated) and exit 0. |

### Output

| Option | Default | Effect |
|---|---|---|
| `--depfile <path>` | none | Write a Make-style dependency rule for the output of `--emit-container` or `--emit-cgb-container`. See [Tracking includes](#tracking-includes). |
| `--emit-container <path>` | none | Write the binary program container (`.vpo`/`.fpo`) to `<path>`. |
| `--emit-cgb-container <path>` | none | Write the compact CGB container instead (see [Outputs](#outputs)). Mutually exclusive with `--emit-container`; giving both is an error. |

With neither option, nothing is written to disk and the microcode words are
printed to stdout.

### Optimisation

| Option | Default | Effect |
|---|---|---|
| `-O0` / `--O0` | | Fragment scalars are packed only when a program is estimated to need more than 48 registers, and five optional fragment steps are left out (named under "Current behaviour"). Everything else as at `-O1`. |
| `-O1`, `-O2`, `-O3` (also `--O1` ... `--O3`) | `-O1` | Optimisation level, named to match the established compiler's levels. All three give the same output today. |
| `-O4` / `--O4` | | Reserved for searches that cost compile time, for example a wider search over instruction orders. Gives the default program today. |
| `--simplify-all` | off | Remove every operation of a fragment program that does nothing. Can make a program faster or slower: see [Which setting is faster for my shader](#which-setting-is-faster-for-my-shader). |
| `--fastmath` | on | Fast-math. |
| `--nofastmath` | | Disable fast-math. Accepted for compatibility: no effect today. |

**Current behaviour:** `-O1` to `-O4` and the fast-math switches are accepted
and recorded, but no pass in this compiler is gated on them yet, so they all
produce the same output today. `-O0` is different. It packs fragment scalars
only when a program is estimated to need more than 48 registers, and it leaves
out five optional steps of the fragment back end: assigning registers again over
the finished program, the instruction order that holds fewer values at once, the
build without copies between registers, the removal of loads of 0, and the
merging of equal texture reads. Of the 1018 real fragment programs that every
measured level of this compiler and of the established compiler accepts, 449
had other instruction or register counts at `-O0`: 4.6 percent more
instructions and 27 percent more registers in total, and no program had fewer
registers. `--simplify-all` is the only other option that changes the speed of a
program. The cleanup the
compiler always does (algebraic simplification, common-subexpression
elimination, dead-code elimination, constant folding and constant sharing,
if-conversion, expansion of `for` loops with constant bounds) runs at every level.
Pass the flags your project wants; they will start to matter as passes gate
on them, and the default (`-O1`, fast-math on) matches the established
compiler's no-flag default so default builds stay comparable.

#### Which setting is faster for my shader

Two settings change the speed of a fragment program: `--simplify-all` and the
scalar packing, which is on by default and limited by `-O0`. Vertex programs are
the same with all of them.

**What `--simplify-all` changes.** The compiler removes operations that do
nothing (`x + 0`, `x * 1`), but by default only a limited number per program.
With `--simplify-all` it removes all of them: the program gets shorter, and its
instructions come in another order. Where that could cost registers it also
tries the program with single operations kept, and takes the build with the
lowest estimated time. The default is unchanged. In a set of 1020 fragment
programs the option changed 202; for the others both builds are the same file,
and there is nothing to measure.

Measured on a PS3 on 2026-12-16: 199 of these 202 programs, each drawn over
512x512 pixels, every texture unit with the same kind of texture. Percent of the
default's time, so minus is faster. "Plain" is uncompressed without mipmaps.

| Fragment program | Instructions | Registers | Plain 64x64 | Plain 512x512 | Mipmapped 2048x2048 | DXT1 512x512 |
|---|---|---|---|---|---|---|
| Edge-directed upscaler, first pass | 241 to 194 | 27 to 27 | -21.9 | -21.2 | -21.1 | -21.5 |
| Edge-directed upscaler, fast version | 150 to 124 | 20 to 15 | -16.8 | -17.2 | -17.2 | -17.2 |
| Dilation filter | 15 to 12 | 4 to 4 | -20.0 | -0.2 | -1.0 | -20.0 |
| Curved CRT screen with anti-aliasing | 737 to 695 | 23 to 20 | -14.9 | +2.1 | -16.7 | -10.9 |
| 11-sample blur with gamma | 88 to 87 | 7 to 7 | -6.8 | +0.2 | -6.9 | -8.1 |
| 9-sample blur with gamma | 74 to 73 | 6 to 6 | -4.4 | +1.1 | -4.5 | -4.4 |
| 7-sample blur | 17 to 16 | 4 to 4 | 0.0 | +3.1 | -2.9 | -0.5 |
| Flicker effect | 13 to 12 | 3 to 3 | 0.0 | +2.4 | +2.7 | 0.0 |
| Pattern-matching upscaler, first pass | 298 to 293 | 19 to 19 | +3.9 | +3.9 | +3.9 | +3.9 |
| Horizontal blur of a CRT glow | 56 to 55 | 4 to 4 | +3.8 | +4.1 | +4.6 | +3.8 |
| 3-sample blur, last pass | 23 to 21 | 3 to 3 | +14.3 | -0.2 | +14.2 | +14.3 |
| 5-sample blur | 12 to 10 | 3 to 3 | +28.4 | +0.5 | -2.3 | +21.5 |
| **All 199, mean** | | | **-2.9** | **-2.2** | **-2.8** | **-2.9** |
| Slower by more than 1 percent | | | 7 | 18 | 12 | 7 |
| Faster by more than 1 percent | | | 113 | 93 | 116 | 114 |

The rows are picked to show the range, with the largest losses among them. 27 of
the 199 programs are slower by more than 1 percent with at least one of the four
textures. Why a shorter program with as many registers can be slower is not
settled, and the compiler cannot predict it.

**When to try `--simplify-all`:** when the textures are compressed or mipmapped,
or when the shader spends its time on its own instructions and not on waiting for
textures. Measure it all the same: the two largest losses of the table are small
blurs with a small or compressed texture.

**When to leave it off:** when the shader mostly waits for large textures without
mipmaps and without compression. 42 of the 199 programs took more than twice as
long with the plain 512x512 texture as with the 64x64 one. With the plain 512x512
texture 11 of these 42 were slower with the option and 5 were faster.

**Look at the textures first.** The same 42 programs took 2.1 to 10.5 times as
long with the plain 512x512 texture as with the DXT1 one of the same size. No
setting of the compiler gained as much in any measurement.

**Scalar packing (default; `-O0` limits it to programs that need it).** A fragment program's
register count is what costs time on the console: with the same sources
built several ways, the build with fewer registers was the faster one in
every case measured, also where it was a few instructions longer (145
instructions in 18 registers ran 9% faster than 136 in 23; 118 instructions
took 58% of the time in 12 registers that they took in 26). So the compiler
builds each fragment program up to four times, with and without its scalar
temporaries packed four to a register and each in up to two instruction
orders, and keeps the build with the fewest registers, then the fewest
instructions. Other instruction orders and the retries for merged texture
reads and `--simplify-all` can add more builds. A packed build can be a few
instructions longer than the unpacked one: a copy that is dropped when two values share a register
survives when they sit in different lanes.

The last step gives the values of the finished program new registers. A scalar
can then use the fourth component of a register that holds a `float3`. The step
itself changes no opcode, no constant and no order. But it is tried on each of
the builds above that is no longer than the chosen one, and a build that lost
there can win here: this happened in 8 of the 26 test programs that the step
changes. Such a program can have other instructions or another order than
without the step. Fewer registers are not always faster: on the PS3 the same
instructions in other registers took up to 11 percent longer. So the result is
taken only when the old count, by the part above 17 registers alone, makes the
program at least 15 percent slower than the new count does, and when the program
is not longer. Otherwise the program stays as it was. All 26 test programs that
this changes were measured on the PS3 and are faster. What up to 17 registers
cost in small programs is not settled; this step does not rely on it. `-O0`
leaves this step out too.

A program that still has more than 17 registers is also built in another order
of its instructions, one that keeps few values at once. It can be a little
longer. It is taken when the estimated time (the number of instructions times
the measured cost of the registers) is at least 5 percent better. Reads of one
texture stay in the order of the source, because a filter reads neighbouring
points one after the other: with those mixed up, three of 105 programs took 5 to
7 percent longer on the PS3 with a large uncompressed texture without mipmaps,
although they had fewer registers. Another order of the reads is taken only when
its estimate is at least 15 percent better still; none of the three was. With
these rules none of 106 test programs was slower on the PS3 with any of four
kinds of texture, and their time fell by 23 to 24 percent in the mean. `-O0`
leaves this step out too.

Full-precision arithmetic on fixed numbers is done when a fragment program is
compiled: a sum of filter weights is one number in it.

A texture read that is written twice is made once. Two reads are the same read
when they have the same sampler, the same kind (`tex2D`, `tex2Dproj`,
`tex2Dbias`, ...) and the same coordinate value, with the same swizzle, sign and
`abs`, and the same level, bias or divisor; and when the first is made on every
path that reaches the second. `tex2D(s, uv).r` and `tex2D(s, uv).g` are one
read. A read in a loop that stays a loop in the program is left alone; if the
compiler unrolls a loop, its reads are then ordinary reads.
Two reads in the two arms of an `if` are left alone, and so is every read of a
program with `#pragma alphakill`, where a read is kept even when nothing uses
its result. The program is built with and without the merge, and the merged one is
taken when it is not longer and needs no more registers: the first result must
then be kept until its last use, which can cost a copy or a register. On the PS3
the 17 different test programs that this changes took 15.6 percent less time in
the mean (0 to 52 percent) and none was slower, with four kinds of texture; four
more that kept their length with one read less took 0 to 12 percent less. One
program that would have been one instruction longer for eleven reads less was
2.4 to 3.1 percent slower, so it stays as it was. Two that would have needed one
register more were faster; two are too few for a rule, so they stay as they were
too. `-O0` leaves this step out. `RSX_FP_TEX_MERGE=0` leaves it out as well, and
`RSX_FP_TEX_MERGE_REPORT=1` prints one line to stderr that says whether the
merged program was taken; both are meant for tests that compare the two forms.

**When to turn it off:** you should not need to; the pictures of all changed test
programs are equal on the PS3 and on RPCS3. Set `RSX_FP_TEX_MERGE=0` to rule the
step out while chasing a rendering difference, or to measure what it gains for
your shader: build it both ways and compare the time on the console as described
at the end of this section.

The last step takes needless work out of the finished program. A copy between
registers goes when the value can be written where it is needed, or read where
it was made. Equal operations on different lanes become one instruction. A
fixed value is read where it is used. An instruction limits or scales its own
result when only that is wanted. `a * (1 - b)` becomes one `MAD`, and a product
with a reciprocal becomes one division. The last bit of a quotient can therefore
differ from older versions, and with a noise texture that repeats often this can
be seen in single pixels.

After that, a load of 0 goes when nothing wrote that part of the register
before: `MOV R2.z, 0` is left out, and the instructions that read `R2.z` read a
part that the program did not write. On the PS3 such a part reads as 0. This is
measured for `R1` to `R46` and `H2` to `H47` with 2 to 47 declared registers,
directly after another program had written other values into every register,
with other programs between, and for a part that the same program writes after
the read, in every pixel and in a second draw. RPCS3 gives the same. The load
stays in a program with a branch or a loop, for a part that is written under a
condition, for a part of an output, for everything in `R0`, and for -0; none of
these is measured. The register count of the program does not change.
The step runs only in programs with at most 12 registers: on the PS3 the
larger ones gained 0.3 percent in the mean and some were slower.
A 0 also stays where it goes into a texture read that is given its level
(`tex2Dlod`, `tex2Dbias`, a read with derivatives): two programs with such a read
were 1.4 and 1.7 percent slower without the load when the texture was 2048 wide
with mipmaps.
`RSX_FP_ZERO_LOADS=0` keeps the loads, another number is the register limit;
both are meant for tests that compare the two forms.

The result is never longer, but a shorter program is not always a faster one. So
it is taken only when

- it has more than 8 cycles for each texture read (the estimated time divided by
  the reads): below that, programs took up to 10.4 percent longer on the PS3 with
  a large texture when a copy was gone;
- it is at least 4 percent shorter by the same estimate;
- it is at least 10 percent shorter when more of its instructions than before
  read several registers. One program with a gain of 9 percent was slower, four
  with more were faster.

The reasons are not known: these are limits from measurements, not from a model
of the chip. If the program with every step does not meet them, the one with only
the first three (copies, equal operations, fixed values) is tried. Otherwise the
program stays exactly as it was. `-O0` leaves this
step out.

The PS3 rounds a value when an instruction in full precision writes it to a half
register (two test programs, every pixel). RPCS3 does not. A comparison of
pictures on RPCS3 can therefore show one step of difference where the PS3 shows
none, and the other way round.

**When to use `-O0`:** when you want the unpacked build, for example to
compare a program's shape against the established compiler's output, which
does not pack this way, or to take the optional packing out while chasing a
rendering difference. A program that holds more values at once than there
are registers is still packed at `-O0`, since it cannot be emitted
otherwise. Leave `-O0` off otherwise: the unpacked build never has fewer
registers. Cost of the default: compile time. The first comparison of packed
and unpacked builds tries up to four builds for a fragment program (up to two
at `-O0`); other instruction orders and retries can add more. Vertex programs
are not affected.

**When to use `-O4`:** not yet. It gives the default program today, at the
default compile time, so it has no advantage over `-O1`. An improvement that
keeps every value and is measured faster on the console goes into the default
level. `-O4` is kept for searches whose price is compile time: a wider search
over instruction orders than the default already makes, or calculating a cheap
value again instead of holding it in a register. When the first one is
in, this section will say what it gains and what it costs. Until then a build
script may pass `-O4` without harm, and gains nothing by it.

**How to measure it.** Build the shader both ways and compare the time on the
console, with the textures of your game. With CMake one program can hold both
builds:

```cmake
ps3_add_cg_shader_rsxcgc(my-app shaders/water.fcg)
ps3_add_cg_shader_rsxcgc(my-app shaders/water.fcg NAME water_all FLAGS --simplify-all)
```

They are `water_fpo` and `water_all_fpo` in your code. If the two files are equal,
the option does nothing for this shader. `--stats` prints the instructions and
registers of each; that alone does not tell which one is faster. For the time,
configure with `-DPS3_PROF_AUTO=ON`: the profiler then records the RSX time of
each draw ([profiler guide](../profiler-guide.md), section 4.8). Compare the
draws that use the shader. The frame rate does not show a difference while the
game waits for the vertical blank, and an emulator does not have the timing of
the console.

### Inspection

| Option | Effect |
|---|---|
| `--dump-preprocess` | Print the preprocessed (macro-expanded) source to stdout and stop, like a C compiler's `-E`. Includes the built-in header unless `--no-stdlib` is given. |
| `--dump-ast` | Print the parsed syntax tree to stdout, then continue compiling. |
| `--dump-ir` | Print the IR module, as it is handed to the NV40 back end, to stdout, then continue. |
| `--stats` | Print one line of program statistics to stderr (see [Program statistics](#program-statistics)). Output files are unchanged. |

### Other

| Option | Effect |
|---|---|
| `-h`, `--help` | Print usage to stderr and exit 0. |
| `-V`, `--version` | Print `rsx-cg-compiler <version>` and exit 0. |
| `--psgl-ffp-library <state.txt> -o <shaders.bin>` | Build a PSGL fixed-function shader library (see [below](#psgl-fixed-function-shader-library)). Must be the first argument. |
| `--general-lowering` | Accepted and ignored: the general lowering is the only back end. Kept so old scripts keep working; it will be removed. |
| `--legacy-lowering` | Refused with an explanation (exit 1): the shape-matching back end it selected has been removed. |

Any other argument that starts with `-` is refused as an `unknown option`
(exit 1) and the usage text is printed.

### Environment variables

| Variable | Effect |
|---|---|
| `SOURCE_DATE_EPOCH` | When set, `__DATE__` and `__TIME__` expand from this UTC timestamp instead of the clock, for reproducible builds. Must be a non-negative base-10 integer no greater than 253402300799 (end of year 9999); anything else is an error. |
| `RSXCG_GENERAL` | `RSXCG_GENERAL=0` used to select the removed back end; it is now refused with an explanation. Unset it. Any other value is ignored. |
| `RSX_FP_TEX_MERGE` | `0` leaves out the merge of equal texture reads in fragment programs (see Optimisation). For comparing the two forms. |
| `RSX_FP_TEX_MERGE_REPORT` | When set, one line on stderr says whether a fragment program with merged texture reads was taken. Output files are unchanged. |
| `RSX_DUMP_ORDER` | Debugging aid for compiler developers: when set, the general lowering prints its instruction-ordering decisions to stderr. Output files are unchanged. |

### Exit status

| Status | Meaning |
|---|---|
| 0 | Success (or `--help`, `--version`, `--list-extensions`). |
| 1 | Any compile error, refused option, unreadable input or unwritable output. No output file is written on a compile error. |
| 2 | `--psgl-ffp-library` with a malformed command line. |

## Profiles and language features

### Profiles

| Profile | Stage | Container | Usual source extension |
|---|---|---|---|
| `sce_vp_rsx` | vertex program | `.vpo` | `.vcg` |
| `sce_fp_rsx` | fragment program | `.fpo` | `.fcg` |

The compiler itself does not look at the file extension; the profile comes
from `-p`. The build helpers and `scripts/shader-compile-check.py` pick the
profile from `.vcg`/`.fcg` (and the check script also from a `_v`/`_f`
name suffix on `.cg` files).

### Tracking includes

```sh
rsx-cg-compiler -p sce_fp_rsx -I "common headers" --depfile water.d \
    --emit-container water.fpo water.fcg
```

The rule in `water.d` names `water.fpo` as the target. Its prerequisites are
`water.fcg` and the files the preprocessor read, including nested includes
found through `-I`. Inactive branches and names supplied by `#line` add
nothing. The compiler escapes spaces, `#` and `$` and uses forward slashes
on Windows. The depfile is UTF-8. On Unix, avoid a literal backslash at the
end of a name or immediately before `#`. Make and Ninja interpret those names
differently and the compiler refuses them with `--depfile`.
Run the build tool from the compiler's working directory when using relative
paths. A failed compile, including a missing include, leaves
any previous depfile intact. Use a separate depfile for each output.

`ps3_add_cg_shader_rsxcgc` checks the compiler's help at configure time.
With a compiler that supports `--depfile`, editing an included file rebuilds
the shaders that used it and relinks the program. Reconfigure after upgrading
the compiler. With Makefiles and CMake before 4.0, removing a header and
its include can cause repeated rebuilds of that shader until you run CMake
again.

Older compilers still build with just the shader source tracked. If a shader
contains an include line, CMake warns once per configure. A line inside a
comment or inactive branch may trigger the warning too.
With those compilers or with `ps3_add_cg_shader` (cgcomp), **list every
included file by hand** in the same CMake directory as the shader command.
For example, after adding `water.fcg` with the default output name, use

```cmake
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/water.fpo"
    APPEND DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/common headers/light.cginc")
```

#### NMake build paths

Use the long path to the build folder or choose Ninja. With a short Windows
name such as `LONGNA~1`, NMake can miss changes to SPU headers and shader
includes. `ps3_add_spu_image` and `ps3_add_cg_shader_rsxcgc` with
`--depfile` support share one warning per configure when any part of the
build path looks like a short name.

With a non-ASCII name such as `Müller`, NMake with CMake 4.3.1 picked up
edits to nested shader includes. It can still reassemble and relink unchanged
programs or rebuild a shader repeatedly after an include was removed.

### Preprocessor

The preprocessor follows C: `#define` (object-like and function-like),
`#undef`, `#include "..."` and `#include <...>`, `#if`/`#ifdef`/`#ifndef`/
`#elif`/`#else`/`#endif` with `defined`, `#line`, `#error`, `#pragma`, and
backslash line continuation.

- `#include "file"` searches the directory of the including file first, then
  each `-I` directory in order. `#include <file>` searches only the `-I`
  directories. `#pragma once` is honoured.
- Predefined macros: `__LINE__`, `__FILE__`, `__DATE__`, `__TIME__` (these
  expand but do not count as defined for `#ifdef`/`defined`), and two
  compiler-identification macros with the value `20000`, `__CGC__` and its
  vendor-prefixed twin, matching the established compiler. `__STDC__` and
  `__STDC_VERSION__` are not defined.
- **There is no command-line `-D` option.** Put configuration macros in the
  source or in a header selected with `-I`, or generate a small header from
  your build system.

Pragmas:

| Pragma | Behaviour |
|---|---|
| `#pragma once` | Include guard for the current file. |
| `#pragma alphakill <sampler>` | Fragment programs: the runtime discards fragments where the named sampler returns alpha 0. Recorded in the `.fpo` as a synthetic per-sampler parameter in declaration order, and fetches from alpha-kill samplers are never removed as dead code. |
| anything else | Accepted and ignored (`pack_matrix`, `loop`, `branch`, `argument`, `position_invariant`, `warning` and unknown pragmas pass through without effect). |

### Language

The accepted language is Cg as the established compiler accepts it for the
two RSX profiles:

- Scalar, vector and matrix types (`float`, `half`, `fixed`, `int`, `bool`,
  `floatN`, `floatRxC`, ...), structs (including nested structs and struct
  inputs/outputs on the entry function), arrays, typedefs, `static` and
  `const` globals, `uniform` parameters and globals.
- Functions with `in`, `out` and `inout` parameters, overloading, default
  arguments on entry parameters; helper functions are inlined.
- Control flow: `if`/`else`, `for` (see [Loops](#loops)), `break`,
  `continue`, `return`, `discard` (fragment), ternary and comma operators.
  `while` and `do`/`while` parse but are refused by the back end.
- `&&` and `||` evaluate both operands, as Cg defines them and as the
  established compiler writes them: a helper called in the second operand
  still runs (its `out` writes, texture reads and `discard`) when the first
  operand already decides the result. Where an operand is known at compile
  time (a macro, a `static const`, a comparison of constants), the result is
  taken at compile time: `false && x` is false, `true && x` is `x`, and
  likewise for `||` and `!`; no instruction is written for the condition, a
  branch it rules out is left out, and a `discard` it rules out is removed.
  Calls in the other operand stay.
- The Cg standard library through the embedded header: arithmetic,
  trigonometric and exponential functions, `lerp`, `saturate`, `clamp`,
  `dot`, `cross`, `normalize`, `reflect`, `refract`, `faceforward`, `mul`,
  `transpose`, `determinant`, `ddx`/`ddy`, pack/unpack, and texture
  functions such as `tex1D`, `tex2D`, `tex2Dproj`, `tex2Dlod`, `tex2Dbias`,
  `tex3D`, `texCUBE` and `texRECT`. `tex2D(s, uv, dx, dy)` takes derivatives in
  a fragment shader.
- Samplers: `sampler1D`, `sampler2D`, `sampler3D`, `samplerCUBE`,
  `samplerRECT`, as uniform parameters, globals or arrays (fragment).

Semantics recognised on entry parameters include, for vertex programs,
`POSITION`, `NORMAL`, `COLOR`/`DIFFUSE`/`SPECULAR`, `TEXCOORD0..7`, `TANGENT`,
`BINORMAL`, `BLENDWEIGHT`, `BLENDINDICES`, `ATTRn` and `FOG` inputs, and
`POSITION`/`HPOS`, `COLOR0/1`, `TEXCOORD0..7`, `FOG`/`FOGC`, `PSIZE` and
clip-distance outputs; for fragment programs, `COLOR0/1`, `TEXCOORD0..7`,
`FOG`, `WPOS` and `FACE` inputs, and `COLOR0..3` (multiple render targets) and
`DEPTH`/`DEPR` outputs. Inputs without a semantic get implicit `TEXCOORD`
(fragment) or `ATTR` (vertex) bindings in the order the established compiler
uses, counting only the inputs the program still reads. Explicit uniform
register bindings (`: C<n>`, `: TEXUNIT<n>`) are honoured.

### Loops

Only `for` loops compile, in one of two ways:

- **Static expansion.** A `for` whose trip count can be proven from literal
  bounds (including negative literals) is fully unrolled, up to 64
  iterations. A start or bound may also be a sum, difference or product of
  whole-number constants, as a macro gives it (`i < RECORDS - 3` with
  `#define RECORDS (4 + K)`); a division or a floating-point expression is
  not read this way. Past 64 the compile fails with `static loop expansion exceeds
  64 iterations; hardware-loop lowering required`.
  In a fragment program a large loop of this kind is kept as a hardware
  `LOOP` with the fixed trip count instead: one whose trip count times its
  body size (operations plus one) exceeds 150, the point where the
  established compiler stops expanding a braced body (it expands a body that
  is a single unbraced statement whatever its size; here that loop is kept
  too). The loop must declare its own
  induction variable and may open with one `if (c) break;`; a loop that
  indexes an array by its induction variable, or that the hardware loop
  cannot carry, is expanded as before.
- **Run-time loop.** A `for` whose bound is a run-time value (for example a
  uniform) becomes a real loop: in a fragment program a hardware `LOOP` with
  the condition tested at each iteration and a `BRK` where it fails (at most
  255 iterations, the hardware loop counter's limit); in a vertex program a
  test and branch pair. The admitted shape is narrow: one `if (c) break;`
  may close the body; a `break` anywhere else, a nested loop that is not
  statically expanded, reading a variable in the body before it has a value,
  reading an iteration-local variable after the loop, an `if` arm with
  `discard`/`return`, and writes to `out` parameters or array elements
  inside the loop are refused by name.

A `for` inside a helper function must be statically expandable; otherwise the
inliner refuses it (`unproven for-loop; hardware-loop lowering required`).

`while` and `do`/`while` loops are always refused, whatever their bounds,
with `control flow has a back-edge (loop); refusing`. Rewrite them as `for`
loops.

A vertex program must write `POSITION`/`HPOS` on some path; otherwise it is
refused with `error C6014: Required output 'HPOS' not written`.

### Extensions

Every extension is off by default, so an unflagged compile accepts and emits
what the established compiler does. When a source uses an extension-only
construct without the flag, the diagnostic names the exact flag to add.
`rsx-cg-compiler --list-extensions` prints the current list:

| Name | Enables |
|---|---|
| `bom` | One leading UTF-8 byte order mark (`EF BB BF`) in the main source and in `#include` files. Without it the BOM is refused. |
| `utf16` | A source whose first two bytes are a UTF-16 byte order mark (`FF FE` little endian, `FE FF` big endian). The whole file is transcoded to UTF-8 first. An odd byte count, an unpaired surrogate, or a U+0000 after the mark is still refused with a diagnostic naming the defect. UTF-32 marks are always refused. |
| `declarator-types` | In `float3 a = ..., b = ...;` every declarator keeps the declared type. Without it, a later declarator takes the type last named in an earlier declarator's initializer, as in the established compiler. |
| `static-parameters` | `static`, `static const` and `const static` on helper-function parameters (`static` is ignored, `const` stays read-only). `static` on the selected entry's parameters is still refused. |
| `glsl-functions` | `fract`, `mix` and floor-remainder `mod` on numeric scalars and vectors. Functions declared in the source take priority; `mix` with a boolean selector selects. |
| `glsl-types` | GLSL type spellings as aliases of Cg types (table below). |

`glsl-types` spellings:

| Spelling | Cg type |
|---|---|
| `vec2`, `vec3`, `vec4` | `float2`, `float3`, `float4` |
| `ivec2` ... `ivec4` | `int2` ... `int4` |
| `bvec2` ... `bvec4` | `bool2` ... `bool4` |
| `dvec2` ... `dvec4` | `double2` ... `double4` (represented as float) |
| `mat2`, `mat3`, `mat4` | `float2x2`, `float3x3`, `float4x4` |
| `matRxC`, R and C from 2 to 4 | `floatRxC` |

These are aliases inside a Cg program: matrix indexing stays Cg row
indexing (`mat2x3` has two rows of three components), a scalar matrix
constructor fills every component, and GLSL column-major construction,
diagonal scalar construction and 64-bit arithmetic are not implemented.
Source declarations with the same names win, and the names are not reserved
keywords.

### Differences from the established compiler

The same source can give a different number here in these cases. They are
deliberate: values are not cut off or reordered behind the source's back.

**`fixed` is calculated in full precision.** In a fragment program the
established compiler marks an assignment to a `fixed` variable, and arithmetic
whose operands are all `fixed`, with the 12-bit precision of the instruction.
That format holds -2 to 1.999 in steps of 1/1024 (the meaning of the format;
the rounding itself was not measured on the console). Arithmetic with a
`float` operand stays in full precision. Here all of it is calculated like
`float`.

This matters most for literals. Beside a `fixed` value the established
compiler makes a literal without a suffix `fixed` as well, and cuts it to
1.999 when it writes the constant:

| Source (`fixed4 a`) | Established compiler | Here |
|---|---|---|
| `a * 5.0` | `a * 1.999` | `a * 5.0` |
| `a / 3.0` | `a / 1.999` | `a / 3.0` |
| `a / 3.0f` | `a / 3.0` | `a / 3.0` |

Write the `f` suffix on literals beside `fixed` values if a shader has to give
the same picture with both compilers. A shader that relies on the cut-off
needs an explicit `clamp`.

**`tex2Dbias` and `tex2Dlod` with a reordered coordinate.** The bias or level
is the fourth component of the coordinate argument. For an argument such as
`b.yzwx` that is `b.x`, and it is `b.x` here. The established compiler reads
`b.w`, whatever the order.

### Special values on the hardware

What the PS3 gives for roots, divisions and comparisons of special values.
Measured on a retail console with one small program per row, drawn twice, each
read back as the kind of number it is, as a colour, and after a comparison and
an interpolation. The values reach the instruction at run time, so no compiler
calculates them in advance.

Fragment programs (rows marked *half* were also measured in half precision,
with the same result):

| Operation | Result | |
|---|---|---|
| `sqrt(0)`, as x divided by the root of x | 0 | half |
| Reciprocal root of 0, `1 / 0` | very large | half |
| `0 / 0` | not a number | half |
| 0 times infinity, infinity minus infinity | not a number | |
| `log2(0)` | very large negative | half |
| `log2` of a negative number | not a number | |
| Reciprocal root of -4, division by the root of -4 | calculated with 4 | half |
| `normalize` of a zero three-component vector, normalize instruction | not a number | half |
| `normalize` of a zero three-component vector, dot product and division by the root | 0 | |
| Minimum or maximum with not a number on either side | not a number | |
| Saturate of not a number | 0 | |
| `<`, `>`, `<=`, `>=`, `==` with not a number | false | |
| `!=` of not a number with itself | true | |
| Not a number written to an 8-bit colour target | 0 in all four channels | |

*Very large* means above 1000 in a comparison on the console, *very large
negative* below -1000. The readback does not tell infinity from a large finite
number. Only for the reciprocal instruction on 0 in a fragment program is
infinity shown indirectly: its result times 0, and minus itself, is not a
number.

Vertex programs, as this compiler writes the functions:

| Operation | Result |
|---|---|
| `sqrt(0)` | 0 |
| `rsqrt(0)`, `1 / 0` | very large |
| `0 / 0`, `normalize` of a zero three-component vector | not a number |
| `log2(0)` | very large negative |

Two rules follow for shader source:

- `normalize` of a vector that can be zero is not safe, in either kind of
  program. In a fragment program the normalize instruction is used for a
  `half3` argument and the dot product form for a `float3` argument, so only
  the second gives 0.
  `min`, `max` and `lerp` after it do not remove the bad value; `saturate`
  does.
- A black pixel in an 8-bit target can be a hidden not-a-number. To find out,
  write `r != r ? 1.0f : 0.0f` for the suspect value `r` instead of the colour;
  that comparison is what the measurement used.

An emulator does not have to agree: for `0 / 0`, `normalize` of a zero vector,
and minimum, maximum and comparisons with not a number, RPCS3 gave other
results than the console. Check such cases on the hardware.

## Outputs

### Program container (`--emit-container`)

The default container is the binary Cg program layout the GCM runtime
expects: a big-endian header starting with the profile word (`0x00001b5b`
vertex, `0x00001b5c` fragment), followed by the parameter table (names,
semantics, resources, default values, referenced flags), the
program-specific attribute block (input/output masks, register count,
texture-coordinate controls, ...) and the microcode.

- Fragment microcode has no constant registers: every literal and every use
  of a uniform is an inline 16-byte constant block after the instruction that
  reads it, and the parameter table lists the microcode offsets the runtime
  patches when a fragment uniform is set.
- Vertex uniforms live in constant registers; the container records each
  parameter's register and default values.
- Unused parameters are stripped from the table, as by the established
  compiler.

`cellGcmCgInitProgram`, `cellGcmCgGetUCode`, `cellGcmCgGetNamedParameter`
and the rest of the `cellGcmCg*` helpers in `libgcm_cmd`, and PSGL's
`cgCreateProgram` with `CG_BINARY`/`CG_OBJECT`, consume this layout. The
PSL1GHT `rsxLoadVertexProgram`/`rsxLoadFragmentProgramLocation` path does not:
it needs `cgcomp`'s layout (see [cgcomp compatibility](#cgcomp-compatibility)).

### Compact CGB container (`--emit-cgb-container`)

A smaller runtime-facing container, starting with the magic `CGB\0`, that
carries the same microcode with a compact parameter list (register indices
and their float4 values, sampler units). PSGL's `cgCreateProgram` accepts it.
Only parameters the program reads are listed. Arrays and structs are trees:
`a[1].y` is the entry `a`, its child `1` and that one's child `y`. In a vertex
program an array that is read completely and has ascending registers or units
is one entry with the first of them. `cellCgbMapLookup` takes the full name
(`a[1].y`); an element of an array that is one entry is not found by itself.
Known defect: a program created from a compact CGB **fragment** container
currently draws nothing; use the regular container for production.

### Microcode dump

With no output option the compiler prints, to stdout:

```
Entry point: main
Stage: fragment
IR functions: 1
NV40 ucode words: 8
    0: 9e001700 a8011c9c c8000001 c8003fe1
    1: 9e010200 c8001c9d c8010001 c8003fe1
```

one row per 16-byte instruction slot (fragment inline constant blocks are
printed as rows too). The `Entry point` / `Stage` / `IR functions` lines are
also printed when a container is written; build systems can ignore stdout.

### Shader archive packer (rsxcg2elf)

`rsxcg2elf` is the second executable built from
`tools/rsx-cg-compiler/CMakeLists.txt`. It is also installed under its
former name, `cgnv2elf`, as a compatibility alias for existing Makefiles;
both names take the same options and write the same archive. It is
installed next to `rsx-cg-compiler` in `$PS3DEV/bin` and `$PS3DK/bin`
(`.exe` on Windows). It packs one
`.vpo`/`.fpo` container, or a folder of them, into one big-endian ELF32
relocatable shader archive.

```
rsxcg2elf [-q|--quiet] [-s|--no-sem] [-e] input [output]
```

| Option | Effect |
|---|---|
| `-q`, `--quiet` | Print nothing on success (also silences unknown-option warnings). |
| `-s`, `--no-sem` | Omit parameter semantics. |
| `-e` | Keep the file extension in symbol names. |
| `-u`, `--no-unref` | Refused (`-u/--no-unref is not supported`, exit 1): dropping unreferenced parameters is not supported. |
| `-v`, `-V`, `--version` | Print the tool name and version (the same SDK version as the compiler) and exit. |
| `-h`, `--help` | Print help and exit. |
| `--` | End of options. |

Short options can be combined (`-qs`). Unknown options are ignored with a
`warning: ignoring unknown option ...` message.

`input` is one container or a folder; a folder converts every regular file
in case-insensitive name order and skips files that are not shader
containers. Without `output` the archive is written to
`<dir of input>/out<extension of input>`, for example
`rsxcg2elf shaders/` writes `out` beside the folder and
`rsxcg2elf vp.vpo` writes `out.vpo`. The archive is written to a
temporary file and renamed into place, so a failure never leaves a partial archive.

```
rsxcg2elf build/shaders build/shaders.elf
wrote build/shaders.elf: 2 program(s), 1234 bytes
```

On success it prints `wrote <output>: N program(s), N bytes` (unless
`-q`) and exits 0. If no input is a shader container it still writes an
empty archive but reports `no shader programs in ...` and exits 1. An
unreadable input or a malformed container (`couldn't open ...`, fields out
of range, offsets past the end of the file) exits 1.

Archive layout (all values big-endian):

| Part | Contents |
|---|---|
| ELF header | `ELFCLASS32`, `ELFDATA2MSB`, `EI_OSABI` `0x13`, `EI_ABIVERSION` 1, `ET_REL`, `e_machine` `0x528e`; section headers at offset `0x34` |
| `.shstrtab` | section names |
| `.note` | one note: a fixed 12-byte name, type 0, and a 4-byte descriptor holding the tool revision (6365); unchanged by the rename |
| `.strtab` | parameter names, semantics and symbol names |
| `.const` | 16-byte default-value vectors, appended per program |
| `.symtab` | one symbol per program, named after its input file (without the extension unless `-e`) |
| `.shadertab` | one 0x1c-byte entry per program (profile and header) |
| `.text%04d`, `.paramtab%04d` | per program i: its microcode verbatim, and its parameter table |

The parameter table rebuilds the parameter tree from the container's
flattened names (`light.color`, `k[1][2]`, `m[0]` for a matrix row) and holds
one record per tree node plus type, resource-index, default and semantic
tables. Section data follows the section header table in order, each
section aligned to its `sh_addralign`.

## PSGL fixed-function shader library

PSGL's fixed-function pipeline draws with precompiled vertex/fragment
program pairs, one pair per fixed-function state mask. An application
loads them with `psglLoadShaderLibrary`. This function and
`cgCreateProgramFromFile` read files through LV2 on both PPU ABIs.
Link with `-lfs_stub` only if the program or another library needs
`cellFs` functions.

To build a fixed-function library, run

```
rsx-cg-compiler --psgl-ffp-library state.txt -o shaders.bin
```

`--psgl-ffp-library` must be the first argument. After it come exactly one
state file and `-o <output>`, in either order; anything else is a usage
error (exit 2).

**State file.** One state mask per line, written as any C integer literal
(`0x00000001`, `1`, `010`); `#` starts a comment, and blank lines and
surrounding whitespace are ignored. Masks are the PSGL fixed-function keys
from `sdk/libPSGL/src/ffp_emit.h`:

| Mask | Program pair |
|---|---|
| `0x00000001` | textured, texture unit 0 (the minimal mask) |
| `0x000N0000`, N = 1..15 | textured, one bit per enabled texture unit 0..3 (bit 16 + unit) |
| `0x00000002` set | lighting; the fog (`0x4`) and texture-unit bits must be clear |
| `0x00000008` | position only (must be the whole mask) |

Example (`samples/toolchain/hello-psgl-ffp-shaderlib/state.txt`):

```
# Minimal textured fixed-function mask.
0x00000001
```

**What it generates.** For each mask, the vertex and fragment Cg come from
libPSGL's own generator (`sdk/libPSGL/src/ffp_emit.c`, compiled into the
compiler, so the library and the masks libPSGL looks up cannot disagree).
Both programs are compiled in process; each is byte-for-byte the container
`-p sce_vp_rsx --emit-container` / `-p sce_fp_rsx --emit-container` would
write for that source. The output file, all integers big-endian:

```
"PSGLSHDR"                  8 bytes
u32 version                 PSGL_SHADER_LIBRARY_VERSION (currently 1)
u32 count
count times:
    u32 mask
    u32 vertex container size
    u32 fragment container size
    vertex container bytes
    fragment container bytes
```

A malformed line (`invalid state line`), a mask the generator does not
support (`unsupported mask 0x...`) or a failed compile (`mask 0x... failed
to compile`) exits 1 and writes nothing.

CMake example (from the sample):

```cmake
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders.bin"
    COMMAND "${PSGL_RSX_CG_COMPILER}" --psgl-ffp-library
            "${CMAKE_CURRENT_SOURCE_DIR}/state.txt"
            -o "${CMAKE_CURRENT_BINARY_DIR}/shaders.bin"
    DEPENDS "${PSGL_RSX_CG_COMPILER}" "${CMAKE_CURRENT_SOURCE_DIR}/state.txt"
    VERBATIM)
ps3_bin2s(my-app "${CMAKE_CURRENT_BINARY_DIR}/shaders.bin")
```

The sample also checks that the compiler's `--help` lists
`--psgl-ffp-library` and stops with a clear message when it does not.

### Migrating from psgl-shader-builder

`psgl-shader-builder` used to build the same library by running the
compiler twice per mask through temporary files. It is now a deprecated
wrapper that runs `--psgl-ffp-library`, prints a deprecation notice, and
will be removed. The work directory argument is no longer used.

| Old | New |
|---|---|
| `psgl-shader-builder <rsx-cg-compiler> state.txt shaders.bin [work-dir]` | `rsx-cg-compiler --psgl-ffp-library state.txt -o shaders.bin` |

The state file format and the output file are unchanged.

## Inspection and dump tools

### Preprocessed source

```
rsx-cg-compiler -p sce_fp_rsx --dump-preprocess --no-stdlib shader.fcg
```

prints the macro-expanded text with `#line` markers and stops. Use it to
check include resolution, conditional compilation and macro expansion.

### Syntax tree and IR

`--dump-ast` prints the parsed tree; `--dump-ir` prints the IR as it reaches
the back end (after inlining, simplification, dead-code removal, discard
guards, if-conversion and implicit binding):

```
-- IR -----------------------------------------------------------
; Module: t.fcg
; Stage: fragment
; Entry: main

define void @main(vec4 %c : TEXCOORD, sampler2D %s, vec4 %o : COLOR) entry {
entry:
  %4 = shuffle vec2 %1 [xy]
  %5 = sample vec4 %2, %4
  %6 = mul vec4 %5, %1
  stout %6 COLOR
  ret
```

Both continue compiling, so they can be combined with `--emit-container`.

### Program statistics

`--stats` prints one line on stderr after a successful compile, without
changing any output:

```
rsx-cg-compiler stats: fp instructions=N inline_const_blocks=N uniform_patch_slots=N uniforms_embedded=N registers=N kil=N ucode_bytes=N
rsx-cg-compiler stats: vp instructions=N ucode_bytes=N
```

For a fragment program: instruction slots, inline constant blocks, the
microcode slots the runtime patches each time a uniform is set, embedded
uniforms, the register count, `KIL` instructions, and microcode size (16
bytes per instruction slot and per constant block). For a vertex program:
instructions and microcode size. Collect it in a normal build to see what
each shader feature costs.

### Microcode decoders (test helpers)

The shader-compiler tests ship small Python decoders that are also handy by
hand. They are independent and use only the NV40 field definitions in
`src/nv40/nvfx_shader.h`:

| Script | Input | Output |
|---|---|---|
| `tests/shader-compiler/ucode_decode.py <dump.txt>...` | the stdout of a compile without an output option | one line per fragment instruction: opcode, precision, condition-code write/test, destination, write mask, input and constant operand counts, end bit |
| `tests/shader-compiler/vp_words.py <container>` | a `.vpo` | the vertex instructions, one line each, restricted to measured fields |
| `tests/shader-compiler/uniform_container_check.py <container>` | a `.vpo`/`.fpo` | JSON report cross-checking the uniform metadata against the operands the microcode actually encodes; exit 1 on issues, 2 on a malformed container |
| `tests/shader-compiler/uniform_container_census.py <compiler> --output <csv>` | a compiler | runs the uniform check over a corpus and writes a census |

There is no full disassembler yet; microcode-level round-trip checking is
planned.

## Comparison and regression tooling

The compiler has no built-in comparison mode. Comparison is done by scripts
in the repository that compile the same sources with two compilers, or with
one compiler under two settings, and compare the results. A second compiler,
when a tool takes one, is always an executable you supply on your machine;
its outputs are runtime inputs and never enter the tree.

### Compile gate: `scripts/shader-compile-check.py`

Compiles every shader in a corpus and reports what fails.

```
scripts/shader-compile-check.py --out build/shader-check
scripts/shader-compile-check.py --out build/shader-check \
    --external-corpus build/shader-corpus --min-shaders 100
```

| Option | Effect |
|---|---|
| `--out <dir>` | Required. Output directory; `results.csv` gets one row per shader (what was tried, whether it compiled, container size, first diagnostic). |
| `--ours <path>` | Compiler to test. Default: `rsx-cg-compiler.exe` or `rsx-cg-compiler`, as a path or on `PATH`. |
| `--corpus <dir>` | Repo-relative root of checked-in shaders (repeatable). Default: `tools/rsx-cg-compiler/tests/shaders` and `samples`. |
| `--external-corpus <dir>` | Root of a fetched corpus, walked instead of git-listed (repeatable). |
| `--min-shaders <n>` | Fail if fewer shaders were found (default 1), so an empty corpus never passes. |
| `--general-lowering` | Accepted and ignored. |

The profile is taken from `.vcg`/`.fcg` or a `_v`/`_f` stem suffix; a shader
whose stage cannot be decided is reported, not guessed.

### Community corpus: `scripts/fetch-shader-corpus.sh`

Fetches public Cg shader collections at pinned commits into a gitignored
directory (default `build/shader-corpus`) as test inputs only.

```
scripts/fetch-shader-corpus.sh --list           # source / license / count table (CSV)
scripts/fetch-shader-corpus.sh --dry-run        # validate metadata, no network
scripts/fetch-shader-corpus.sh --check-root DIR # is DIR a safe destination?
scripts/fetch-shader-corpus.sh [--all | --source <id>] [--root DIR]
```

GPL and ambiguous-license shaders are fetched for running only and are never
committed. The license policy is in `docs/design/shader-compiler-testing.md`.

### Shader test suite: `tests/shader-compiler/`

About 400 focused tests (`*-test.sh` plus Python and C++ checkers), each
taking the compiler path as its argument, for example:

```
bash tests/shader-compiler/vp-lerp-test.sh tools/rsx-cg-compiler/build/rsx-cg-compiler
```

CI runs the list in `.github/workflows/ci.yml`.
`tests/shader-compiler/suite-runner.py` runs that same list locally with
progress output and idle/wall timeouts:

| Option | Effect |
|---|---|
| `--compiler <path>` | Compiler under test. |
| `--suite all\|shader-compiler` | Which tests (default `all`). |
| `--workflow <ci.yml>` | Workflow file to read the list from. |
| `--filter <regex>` | Select tests by path. |
| `--fail-fast` | Stop at the first failure or timeout. |
| `--idle-timeout <s>`, `--wall-ceiling <s>`, `--timeout <s>` | Kill a test that stops making progress (default idle 300 s, wall 600 s). |
| `--scratch-root <dir>`, `-v` | Scratch location, verbose output. |
| `--self-check` | Test the runner itself. |

Results are PASS, FAIL, TIMEOUT, UNRUNNABLE or SKIPPED; the run fails on any
failure, timeout, unrunnable test or empty selection.

### Differential rig: `tests/regression/shader-differential/`

A runtime A/B rig that judges **pixels**, not bytes. It renders two fragment
containers side by side into off-screen render targets on RPCS3 (or a
console) and compares the readback raw. Pairs can be:

- the same shader compiled by this compiler with fast-math on and off
  (`stage-corpus.sh`, run where the compiler lives; only byte-differing pairs
  are staged, verdict changes between the two settings are reported as
  findings);
- this compiler's container against a container from a second compiler you
  supply (by parameter or environment variable; see the script headers);
- built-in control pairs that prove the rig can tell identical from
  different output (MRT, depth, sampler kinds), always run first.

Main pieces:

| Script | Role |
|---|---|
| `stage-differential.ps1` | Compiles the controls and pairs, writes the manifest and stages everything into RPCS3's `dev_hdd0`. |
| `stage-corpus.sh <compiler> <corpus-root> <out-dir>` | Corpus half of the stager (fast/nofast pairs). Refuses a zero-compile run. |
| `must-reject.ps1` | Holds every case in `must-reject.txt` to its listed verdict: `accept`, `frontend-reject` (diagnostic names `file:line:col`) or `backend-refuse`. Prints `MUST_REJECT_OK` / `MUST_REJECT_FAIL`. |
| `n-live.py` | Generates a family of fragment shaders with N live terms and reports the first N each compiler refuses and the instructions per term (register-pressure measure; compile only). |
| `container-metrics.ps1` with `container-metrics-baseline.csv` | Reads instruction and register counts from the containers of each pair and fails staging when a row gets worse than its baseline; `-MetricsReportOnly` reports without failing. Policy: `container-metrics-policy.txt`. |
| `current-census.ps1`, `current-gap-summary.ps1` | Bucket accepted/refused shaders across two compilers into a census CSV and summarise the remaining gaps. |
| `f32_compare.py A.raw B.raw` | Bit-exact comparison of two float render-target readbacks (JSON verdict; NaN and signed-zero aware). |

### PSL1GHT cgcomp

Where NVIDIA's Cg runtime is available, PSL1GHT's `cgcomp` can also be run
on the same sources as a community baseline; it is not required for
anything.

## Build integration

### CMake

`include(ps3-self)` (in `cmake/ps3-self.cmake`) provides:

```cmake
ps3_add_cg_shader_rsxcgc(<target> <file> [NAME <stem>] [FLAGS <option>...])
```

- `<file>` is relative to the current source directory (or absolute) and must
  end in `.vcg` (compiled with `-p sce_vp_rsx`) or `.fcg` (`-p sce_fp_rsx`);
  any other extension is a configure error.
- The container is written to `${CMAKE_CURRENT_BINARY_DIR}/shaders/<stem>.vpo`
  or `.fpo` with `--emit-container`, and embedded in `<target>` with
  `ps3_bin2s`. Your code sees the bin2s symbols `<stem>_vpo` / `<stem>_fpo`
  (plus `_end` and `_size`) and a header `<stem>_vpo.h` / `<stem>_fpo.h`.
- Extra flags: set the CMake list `PS3_RSXCGC_FLAGS` (empty by default), for
  example `-DPS3_RSXCGC_FLAGS="--extension=bom;-O2"`. It applies to every
  shader in the project. `FLAGS` gives options to one shader only, after those.
- `NAME` replaces the stem of the file in the output and the symbols, so that one
  source can be embedded more than once with different options.
- The compiler is searched for as `PS3_TOOL_rsxcgc` in `$PS3DEV/bin`,
  `$PS3DK/bin` and `tools/rsx-cg-compiler/build`; a missing compiler is a
  configure error when the function is called.

```cmake
include(ps3-self)
add_executable(my-app source/main.c)
ps3_add_cg_shader_rsxcgc(my-app shaders/vpshader.vcg)
ps3_add_cg_shader_rsxcgc(my-app shaders/fpshader.fcg)
ps3_add_self(my-app)
```

```c
#include "vpshader_vpo.h"
#include "fpshader_fpo.h"
CGprogram vp = (CGprogram)vpshader_vpo;
CGprogram fp = (CGprogram)fpshader_fpo;
cellGcmCgInitProgram(vp);
cellGcmCgInitProgram(fp);
```

For anything the helper does not cover (per-shader flags, `-I`, a different
entry, the compact container), call the compiler with `add_custom_command`
yourself, as the PSGL samples under `samples/toolchain/` do.

### Makefiles

The pattern used by `sdk/libdbgfont/Makefile`:

```make
RSX_CG ?= rsx-cg-compiler
BIN2S  ?= bin2s

build/%.vpo: shaders/%.vcg
	$(RSX_CG) -p sce_vp_rsx --emit-container $@ $<

build/%.fpo: shaders/%.fcg
	$(RSX_CG) -p sce_fp_rsx --emit-container $@ $<

build/%.vpo.s: build/%.vpo
	$(BIN2S) $< > $@

build/%.fpo.s: build/%.fpo
	$(BIN2S) $< > $@
```

then assemble the `.s` files and link the objects. Name the container after
the symbol you want: bin2s turns `vpshader.vpo` into `vpshader_vpo`.

### cgcomp compatibility

PSL1GHT's `cgcomp` is still installed for projects written against it, and
`ps3_add_cg_shader(<target> <file>)` still drives it. The two compilers
write **different container layouts**, so pick the compiler by the runtime
API that loads the shader:

| Runtime API | Compiler | CMake helper |
|---|---|---|
| `cellGcmCg*` (`cellGcmCgInitProgram`, `cellGcmSetVertexProgram`, ...), PSGL `cgCreateProgram` | `rsx-cg-compiler` | `ps3_add_cg_shader_rsxcgc` |
| PSL1GHT `rsxLoadVertexProgram`, `rsxLoadFragmentProgramLocation` | `cgcomp` | `ps3_add_cg_shader` |

Passing a `cgcomp` blob to the `cellGcmCg*` helpers faults (they read the
microcode offset from a header field `cgcomp` does not have), and
`rsx-cg-compiler` itself writes only its own layout. Moving a PSL1GHT
project to `rsx-cg-compiler` therefore means moving its shader loading to
`cellGcmCg*` at the same time.

`ps3_add_cg_shader` tracks only the shader source on every generator.
[List included files by hand](#tracking-includes) when using `cgcomp`.

**`cgcomp` without NVIDIA's Cg runtime.** The bundled `cgcomp` uses NVIDIA's
Cg runtime when it can load it. When it cannot (the SDK does not ship it,
so this is the usual case on Windows), `cgcomp` compiles the shader with
`rsx-cg-compiler` and converts the result into its own `.vpo`/`.fpo` layout,
so PSL1GHT Makefiles and `ps3_add_cg_shader` work unchanged. The program
comes from `rsx-cg-compiler`, so its code differs from what NVIDIA's
compiler would produce; the attribute, constant and patch tables have the
same layout. Set `CGCOMP_RSXCG=1` to use this path even where the Cg runtime
is installed, and `RSX_CG_COMPILER` to name the compiler (default: the one
installed beside `cgcomp`, then `PATH`). `-Wcg,-I<dir>` options are passed
on; other Cg front-end options are reported and ignored.

Command-line mapping:

| cgcomp | rsx-cg-compiler |
|---|---|
| `cgcomp -v in.vcg out.vpo` | `rsx-cg-compiler -p sce_vp_rsx --emit-container out.vpo in.vcg` |
| `cgcomp -f in.fcg out.fpo` | `rsx-cg-compiler -p sce_fp_rsx --emit-container out.fpo in.fcg` |

The bin2s symbol names are the same for both (`<stem>_vpo`, `<stem>_fpo`).
A future release will need an explicit build flag to install `cgcomp` at
all.

## Diagnostics

Messages go to stderr. Source diagnostics use the usual form

```
shader.fcg:12:5: error: <message>
shader.fcg:3:1: warning: <message>
```

and many carry the established compiler's error code (for example `C1047`
redefinition of a struct, `C5122` declarations, `C6014` missing vertex
position output) so messages can be matched across compilers. Each stage
ends a failed compile with a summary line:

| Summary | Stage |
|---|---|
| `rsx-cg-compiler: N parse error(s).` | parser |
| `rsx-cg-compiler: semantic analysis failed (N error(s)).` | type checking, overloads, entry point lookup |
| `rsx-cg-compiler: IR generation failed.` | IR builder |
| `NV40 discard guards failed: bailing out.` | discard lowering |
| `NV40 emit failed: bailing out.` | back end; the lines before it start with `nv40-general:`, `nv40-general-fp:` or `nv40-general-vp:` and name what could not be lowered |
| `rsx-cg-compiler: container emit failed for <file>` | container writer (`cg-container-vp:` / `cg-container-fp:` lines precede it) |

Other messages: `cannot open <file>`, `Cannot find include file: <name>`,
`unknown option`, `unknown profile`, `unknown extension '<name>'; supported:
...`, `only one input file allowed`, `--emit-container and
--emit-cgb-container are mutually exclusive`, `cannot open <path> for
writing`, `write failed`.

The back end **refuses** rather than guessing: a shape it cannot lower
correctly is an error with a reason (for example `vertex sampler array
requires an in-range constant index; refusing`, `unsupported output semantic`, `vp-varying-matrix-input`),
never silently wrong microcode. A refusal that names the source position comes
from the front end; one that does not comes from the back end.

## Known limits

- **`-O1` to `-O4` all give the same program, and the fast-math switches have no effect yet** (see [Optimisation](#optimisation)). Only `-O0` differs.
  The fast/nofast pairs in the differential rig exist to catch the day they
  do.
- **Loops:** `while` and `do`/`while` are refused; `for` is expanded (up to 64
  iterations) or lowered to a restricted run-time loop (see [Loops](#loops)).
- **No `-D`**, and `-I` takes its directory as a separate argument.
- **`#pragma texformat` is not implemented**; it is accepted, has no effect,
  and the compiler prints a warning naming it.
- **Register budgets.** A fragment program must fit in 48 temporary
  registers and a vertex program in 32; a program past the budget is refused
  with a `fragment-output-liveness` or `vp-register-budget` diagnostic.
  Shaders that keep many values live at once (for example long unrolled sums
  of independently computed terms) can reach it sooner than the established
  compiler does; splitting the work or reducing live values helps.
- **Vertex texture fetch:** four texture units; a fifth used sampler (C6012)
  or a used sampler bound to `TEXUNIT4` or above (C5102) is refused.
- **Sampler arrays** need `sampler2D` elements and a constant index.
- **Vertex programs:** varying matrix inputs are refused;
  integer/bool-to-float conversion of runtime values is refused.
- **Compact CGB fragment containers** load in PSGL but currently draw nothing.
- **No PSL1GHT `cgcomp` layout output.**
- **An `out` or `inout` argument of another type** compiles with a warning; a
  later version refuses it (C1113, see `docs/known-issues.md`).
- **No full microcode disassembler**; see the decoders above.
- **Code-generation switches not on the command line:** back-face colour
  output bits, keeping unused parameters, NRMH use, early kill scheduling,
  the point-size clamp workaround, perspective-correction control, signed
  texture remapping, and inlining/unrolling/if-conversion policies have no
  flags. The compiler uses fixed behaviour that matches the established
  compiler's defaults (front-face colour only, unused parameters stripped).

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| `error C6014: Required output 'HPOS' not written` on a fragment shader | No `-p` was given, so it compiled as a vertex program. Add `-p sce_fp_rsx`. |
| `unknown option '-Ifoo'` | Write `-I foo`. |
| `unknown option '-DNAME=1'` | There is no `-D`; define the macro in a header. |
| A file with a byte order mark is refused | The diagnostic names the flag: add `--extension=bom` or `--extension=utf16`, or save the file as plain UTF-8. |
| `cellGcmCgGetUCode` faults | The blob came from `cgcomp`; use `ps3_add_cg_shader_rsxcgc`. |
| `rsxLoadFragmentProgramLocation` renders garbage | The blob came from `rsx-cg-compiler`; that API needs `cgcomp`, or switch to `cellGcmCg*`. |
| `RSXCG_GENERAL=0 selected the legacy NV40 shape matcher, which has been removed` | Unset `RSXCG_GENERAL`. |
| `--legacy-lowering selected the NV40 shape matcher` | Drop the flag. |
| `control flow has a back-edge (loop); refusing` | A `while`/`do` loop, or a `for` outside the admitted shapes; see [Loops](#loops). |
| `... temp registers ... refusing (fragment-output-liveness)` | Too many values live at once; see [Known limits](#known-limits). |
| `ps3_add_cg_shader_rsxcgc: rsx-cg-compiler not found` | Install the SDK host tools (`scripts/install-host-tools.sh`) or build `tools/rsx-cg-compiler/build`. |
| `__DATE__` differs between builds | Set `SOURCE_DATE_EPOCH`. |
| `--stats` is an unknown option | The installed compiler predates it; update the SDK. |
| The PSGL sample says the compiler does not support `--psgl-ffp-library` | It found an older compiler; set `PSGL_RSX_CG_COMPILER` to the one from the same SDK. |

## For contributors

- Option parsing is in `tools/rsx-cg-compiler/src/main.cpp`; the option
  record is `rsx_cg::CompileOptions` in `src/compile_options.h`, passed to
  every NV40 emit entry point (`emitVertexProgram[Ex]`,
  `emitFragmentProgram[Ex]` in `src/nv40/nv40_emit.h`).
- A pass that only makes code faster gates on the level and fast-math
  (`rsx_cg::atLeast(opts.opt, rsx_cg::OptLevel::O2) && opts.fastmath`). A
  pass that changes behaviour gets its own `CompileOptions` field. An
  improvement that is measured faster on the console and keeps every value
  goes into the default level; `-O4` is for searches that keep every value
  too but cost compile time.
- Extensions are registered in `src/extensions.{h,cpp}`. Each is off by
  default, has exactly one table row, and must reduce to a construct the
  unflagged compiler already accepts; its disabled-mode diagnostic names the
  enabling flag.
- Every change needs a test under `tests/shader-compiler/` and a row in
  `.github/workflows/ci.yml` (`tests/ci-test-list-test.py` checks the list).
  Test shaders live in `tools/rsx-cg-compiler/tests/shaders/`.
- The corpus policy, pass criteria and harness design are in
  `docs/design/shader-compiler-testing.md`.
