# hello-mstream-vag

VAG sounds in `libmstream`: up to 30 at once, some with a loop, some that end by
themselves, and an echo of the sample's own on one bus.  The library decodes and
mixes on an SPU.  **Quit** on the XMB ends it at any time.

RPCS3 has run it to the end with 32-bit and 64-bit pointers, on an SPU thread and on
SPURS, and has ended it early in the checks, in the music and in the fade.  **A PS3 has
not run it yet.**

## What you hear

| Seconds | |
|---|---|
| 0 to 1 | nothing: the checks run with the port turned down |
| then, for 2 | plucked notes, one every half second, each with its repeats: 0.38 s later and quieter, on the same side |
| for 2 more | two bass voices join |
| for 2 more | a held chord joins, slowly |
| for 10 more | a plucked note on every step, left and right in turn |
| the last 2 | everything fades out |

## Where to look

| In `source/main.c` | |
|---|---|
| `load_sound` | reads a VAG file; the sound begins **behind** its 48 bytes of header |
| `voice_start` | the stream: `CELL_MS_ADPCM`, one channel, the pitch, the buffers |
| | a loop: the **second buffer** is the part that repeats |
| | no loop: `CELL_MS_STREAM_AUTOCLOSE`, the stream closes itself |
| `on_stream` | the callback: names the loop again each time a buffer has been played, and counts the notes that have ended |
| `echo_start` | loads an effect and puts it on the bus of the plucked notes |
| `play` | one period of 512 samples after the other |

| Other files | |
|---|---|
| `source/scene.c` | the music: which sound begins when, how high, how loud and where |
| `spu/echo.c` | the effect, a small SPU program; `source/echo.h` is what it shares with the PPU |
| `source/check.c` | the checks; a program of your own does not need them |
| `../common/vag.c` | checks a VAG file, and decodes it for the comparison |

The three sounds are those of [`hello-spu-vag`](../hello-spu-vag/README.md), which
mixes them with its own SPU program.  Use `libmstream` unless you need such a
mixer of your own.

## Good to know

- **All streams of a sound share its memory.**  A voice costs no copy.
- **The two buffers take turns.**  After the first loop the library would go back to
  the first buffer, the whole sound with its beginning.  The callback puts the loop
  there instead.  Without a beginning that differs, no callback is needed.
- **Loop flags in the file do nothing** in `libmstream`; the buffers make the loop.
- **Volumes** may change every period.  The library passes from the old one to the
  new one within it, so nothing clicks.
- **The echo** keeps 72 KiB for each channel in main memory, because an effect's page
  has 12 KiB and its work memory lasts for one call only.  It fetches and stores a
  part of that by DMA, with the tag that `cell/mstream_effect.h` gives to effects.  Large
  buffers belong into the work memory, never on the stack: see `docs/sdk/libmstream.md`, "Effects".
- **Loudness:** all voices together reach 0.67 of full scale (measured in RPCS3; the model on
  the PC says the same).

## Build and run

```
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
cmake --build build
```

- `-DMSTREAM_SPURS=ON` mixes in a task of the program's own SPURS instance instead of an SPU thread.
- `-DCMAKE_C_FLAGS=-mlp64 -DCMAKE_ASM_FLAGS=-mlp64` builds for 64-bit pointers.
- It needs a `libmstream` with VAG streams and a `vagconv` with the command
  `build`.  Both came after SDK v0.39.0.

Run `build/hello-mstream-vag.fake.self` with the three `.vag` files beside it, or
install `build/hello-mstream-vag.pkg`, which holds them.

Before the music it plays the three sounds at once for a second, unheard, and compares
every sample with what `vag.c` decodes, also round the loops.  They are not
equal bit for bit: `libmstream` keeps fractions like the platform, `vag.c` rounds
after each sample.  For these sounds that makes up to 19 of 32768 steps; more is a
failure, and the greatest difference is printed.  Then it plays a note through the echo
alone: nothing may sound for 384 ms.  Four periods of silence follow, as many as the
port holds, before it is turned up.  The log ends with:

| Line | Meaning |
|---|---|
| `MSTREAMVAG_OK compared=N difference=D ended=E` | played to the end; N samples differed by D steps at most; all E plucked notes ended by themselves |
| `MSTREAMVAG_QUIT closed` | ended with **Quit** on the XMB, in the checks, the music or the fade |
| `MSTREAMVAG_FAIL` | a file is missing or damaged, a check or the mixer failed; the lines above say which |

`tests/sdk/hello-mstream-vag-test.sh` runs the echo and the music on the PC.
