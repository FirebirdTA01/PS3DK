# hello-spu-vag

Up to 64 VAG sounds at once, each with its own pitch, loudness, place between
left and right, and loop, decoded and mixed by **one SPU thread** and played
through `cellAudio`.  A plucked voice begins alone; bass, chords and more
plucked notes join; after 16 seconds everything fades out.  **Quit** on the XMB
ends it at any time.

For one or two sounds, decoding on the PPU is simpler: see
[`hello-ppu-vag`](../hello-ppu-vag/README.md).

**RPCS3 has run it to the end, with 32-bit and 64-bit pointers.  A PS3 has not run it yet.**

## Who does what

| File | |
|---|---|
| `source/scene.c` | the music: which voice plays which sound, how fast and how loud |
| `source/mix.h` | the order the PPU writes for 256 samples, and the answer |
| `source/mix.c` | mixes the voices of one order; the same file runs on the SPU and the PPU |
| `../common/vag.c` | checks a VAG file and decodes its blocks; also the same on both |
| `spu/worker.c` | the SPU program: fetches VAG blocks, mixes, answers |
| `source/mixer.c` | starts the SPU program, sends orders, takes the sound back, ends it |
| `source/main.c` | loads the files, runs the audio port, listens to the XMB |
| `source/check.c`, `source/memory_source.c` | compare and measure before the music begins; a program of your own does not need them |
| `assets/make-sounds.py` | writes the three sounds; free to use like the rest of the samples |

## One block of sound

1. The PPU fills an order: 64 voices of 32 bytes each, and the master gain.  It
   writes the number of the order into the mailbox of the SPU.
2. The SPU fetches the order, decodes what each voice needs, brings it to
   48000 Hz by a straight line between two samples, and adds all voices.
3. It puts the sound into main memory and waits for the transfer, then the
   answer in the same way, and then sends an event.
4. The PPU takes the sound when the *answer* is there.  The event only wakes it:
   when one is lost because the queue is full, the PPU looks again after 5 ms.

Two orders are always under way, so the SPU has a whole block of time, 5.3 ms,
in reserve.  An SPU that has not answered after half a second is taken for dead
and ended; the program then reports a failure.  That holds for the last orders
too: they are taken back before the SPU is told to end.

**A sound starts** when `serial` of its voice changes; its first sample is the
first one of that block.  **It ends** by itself: the last sample goes over into
silence, and the voice costs nothing from then on.  Gains may change with every
order.  A voice may be up to twice as fast as the port: its rate times its pitch
must not exceed 96000 Hz.  The program looks through all notes of the scene
first and refuses a file whose rate is too high for them.

**All voices together may be louder than 16 bits.**  The sum is kept in 32 bits
and cut off at 16 before the master gain, so the master gain cannot bring back
what was cut: keep the voices themselves low enough.

## Memory and transfers

| Local store | |
|---|---|
| 2 buffers of 32 VAG blocks for each voice | 64 KB |
| state of the voices | 8 KB |
| one order, one block of sound, the sums | 6 KB |
| 14 DMA lists of 32 entries | 3.5 KB |

One buffer is played while the other is filled.  A DMA list follows the loop,
so a buffer is always full, even with a loop of one block.  The lists are a
pool: refill `n` uses list `n` and tag `n`, and when all 14 are taken the next
refill waits until one is done.  With one tag for orders and answers and one
for the sound, no more than the 16 commands that the DMA queue holds are under
way.  The first buffer of voices that follow each other is filled to different
levels, so that voices started together do not refill together.

## From Quit to silence

While the music plays, about 80 ms: up to one block until the program looks, 8
blocks that lie in the audio port, 2 orders under way, and a fade of 4 blocks.
This is a count of blocks, not a guaranteed limit: a late or failing SPU takes
longer. To make it shorter, keep less in the port. During the checks before the
music, **Quit** is seen after the block that is being mixed. Then the SPU gets
the order to end, waits for its last transfer, and is joined before the sounds
are released.

## Build and run

```
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
cmake --build build
```

It needs a `vagconv` with the command `build`, which came after SDK v0.39.0.

Run `build/hello-spu-vag.fake.self` with the six sound files beside it, or
install `build/hello-spu-vag.pkg`, which holds them.  Before the music it

- plays each sound on the SPU, unheard, and compares every sample with what
  `vagconv decode` wrote,
- measures one block with 1, 16 and 64 voices,
- mixes 2 seconds of the scene on the SPU and on the PPU, and compares every bit.

`late` counts blocks that were not ready when the port wanted them; the 8
blocks in the port cover that.  `resync` counts gaps that could be heard.  The
log ends with:

| Line | Meaning |
|---|---|
| `SPUVAG_OK compared=N scene=M` | played to the end without a gap; N samples were equal to `vagconv decode`, M blocks to the PPU |
| `SPUVAG_DONE not compared` | played to the end, but a reference WAV was missing |
| `SPUVAG_QUIT port closed` | ended with **Quit** on the XMB |
| `SPUVAG_FAIL` | a file is missing or damaged, a comparison or the SPU failed, or there was a gap; the lines above say which |
