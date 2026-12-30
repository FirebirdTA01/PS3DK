# hello-ppu-vag

Loads VAG files, decodes them on the PPU and plays them through `cellAudio`:
first a tune without a loop, to its end, then the same tune with its loop,
three times round and a fade.  **Quit** on the XMB ends it at any time.

**RPCS3 has played it to the end, with 32-bit and 64-bit pointers.  A PS3 has not played it yet.**

## From the sound to the program

| Step | File |
|---|---|
| `assets/make-tune.py` writes the sound: 48000 Hz, 16 bit, mono, with its loop in a `smpl` chunk | `assets/tune.wav` |
| The project files say what `vagconv` makes of it | `assets/tune-once.vagproj`, `assets/tune-loop.vagproj` |
| `ps3_add_vag` in `CMakeLists.txt` runs `vagconv build` | `build/tune-once.vag`, `build/tune-loop.vag` |
| `vagconv decode` writes what the files must sound like | `build/tune-once.wav`, `build/tune-loop.wav` |

The WAV is in the repository, so a build needs no Python.  It is written by the
script and is free to use like the rest of the samples.  Change the sound or a
project file, build again, and only what depends on it is made again.

## The source

- `../common/vag.c` checks a file once and decodes it in blocks of 28 samples.
  The format is in `docs/tools/vagconv.md`.
  It is stricter than `vagconv decode`: it refuses a filter above 4, a shift
  above 12, a sound without an end flag, and a loop end without a loop start.
- `source/main.c` loads the files, plays them and listens to the XMB.
- `source/check.c` compares every decoded sample with the reference.  A program
  of your own does not need it.
- `../common/snd3_audio_out.h` runs the audio port.

The port runs at 48000 Hz and so does the tune; nothing is resampled.

## Why the loop does not click

A block is predicted from the two samples before it.  At the jump back these
are the last two of the loop, not those that stood before the loop start when
the file was encoded.  The last two notes before the loop are therefore the
same as the last two notes in it.

## Build and run

```
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
cmake --build build
```

It needs a `vagconv` with the command `build`, which came after SDK v0.39.0.

Run `build/hello-ppu-vag.fake.self` with the four sound files beside it, or
install `build/hello-ppu-vag.pkg`, which holds them.  The log ends with:

| Line | Meaning |
|---|---|
| `VAG_OK compared=N` | played to the end; N samples were equal to `vagconv decode` |
| `VAG_DONE not compared` | played to the end, but a reference WAV was missing |
| `VAG_QUIT port closed` | ended with **Quit** on the XMB |
| `VAG_FAIL` | a file is missing, damaged or decodes to other samples, or the port failed; the line above says which |
