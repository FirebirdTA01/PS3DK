# libmstream SPU effects: an echo on a stream, a low-pass on a bus

Plays one synthesised melody through `libmstream` and runs two SPU effects
over it: a feedback echo on the stream and a low-pass on a bus. The two
effects ship as SPU programs in the sample's `source/` directory
(`echo.c`, `lowpass.c`); `ps3_add_spu_image` links each one position
independent with its entry point at `DSPPlugInSetup`, and the PPU program
loads them with `cellMSDSPLoadDSPFromMemory`.

## What it shows

- `cellMSCoreRoutingInit` names the bus domains: SUB-BUS 1 works on samples,
  SUB-BUS 2 on frequencies. A stream's effects run in the domain of the bus it
  feeds, and a stream can only feed buses of that one domain, so the melody
  stream feeds the samples-domain SUB-BUS 1 and the echo (a stream effect) runs
  on samples. SUB-BUS 1 is routed into SUB-BUS 2, so the low-pass (a bus effect
  on the frequency-domain SUB-BUS 2) hears the melody.
- The echo (`echo.c`) is a feedback delay of 30 ms. Its delay line is
  static data of the effect image; static data stays in the effect's page and is
  shared by every slot that loads the image, so the sample uses the echo in one
  slot only. The effect returns 1 while the echo still sounds, so an auto-close
  stream stays open until the tail has faded.
- The low-pass (`lowpass.c`) scales each of the 512 (real, imaginary) pairs of
  a frequency-domain block by a smooth curve from a cutoff in the slot's
  parameters, and returns 0.
- A bus's effects work on its wet path, so SUB-BUS 2 has a wet volume and no dry
  one, and the stream plays through its wet path alone for the same reason.
- The program adds up the energy of the mixed sound in each phase and fails
  unless the echo raises it and the low-pass lowers it.
- Phases of about 3 s, each with a line on the TTY: plain, echo, low-pass,
  both, then the melody's data ends on a `CELL_MS_STREAM_AUTOCLOSE` stream while
  the echo still sounds. The stream raises `CELL_MS_CALLBACK_FINISHEDDRY` at the
  end of the data and `CELL_MS_CALLBACK_CLOSESTREAM` when the echo has faded; the
  program checks both arrived and then exits by itself.

The last line is `MSTREAMFX_OK` or `MSTREAMFX_FAIL <n>`; the exit status is 0
or 1.

## Build

```sh
cmake -S . -B build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PS3DK/cmake/ps3-ppu-toolchain.cmake" \
  -DPS3_SELF_OUTPUT_DIRECTORY="$PWD/build"
cmake --build build
```

The sample needs the `libmstream` archive (`mstreamThreadAT3`) and the SPU
toolchain; `ps3_add_spu_image` compiles the two effects with `spu-elf-gcc`.
