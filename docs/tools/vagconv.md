# vagconv

`vagconv` converts between WAV files (PCM 16-bit, 1 or 2 channels) and VAG
files (SPU ADPCM).  VAG is the compressed audio format the PS3's sound hardware
plays: 28 samples per 16-byte block, each block carrying its own shift and
filter, encoded with the same adaptive-prediction rules the SDK's `libsn` uses.

The VAG rules implemented here are the published format, checked against the
SDK's own decoder (`sdk/libsnd3/com.c`) with hand-worked blocks and
round-trip tests.

Source: `tools/vagconv` (Rust workspace).

## Install and locate

`scripts/build-sdk.sh` (through `scripts/install-host-tools.sh`) installs it as
`$PS3DEV/bin/vagconv` and `$PS3DK/bin/vagconv` on Linux.  The Windows SDK zip
ships `%PS3DK%\bin\vagconv.exe`.  To build it alone:

```bash
cargo build --release --manifest-path tools/Cargo.toml -p vagconv
# tools/target/release/vagconv
```

## Usage

```
vagconv encode IN.wav OUT.vag [--loop START:END] [--name TEXT] [--rate HZ]
vagconv decode IN.vag OUT.wav
vagconv info IN.vag
```

```cmd
:: convert a WAV to a VAG stream
vagconv.exe encode music.wav music.vag

:: convert a VAG stream back to a WAV
vagconv.exe decode music.vag music.wav

:: show a VAG stream's block and sample count
vagconv.exe info music.vag
```

Exit status: 0 on success, 1 on a usage or I/O error, 4 on a format error
(unsupported or malformed input).

## What the VAG format stores, and what it does not

- Each block is 16 bytes: a header byte (shift in the low nibble, filter in the
  high three bits), a flags byte (bit 0 end, bit 1 loop, bit 2 loop start) and
  14 data bytes holding 28 4-bit samples, low nibble first.
- The shift is the ADPCM step: a nibble `n` decodes to `(n << 12) >> shift`.
- The filter predicts the next sample from the previous two:
  `pred = (h1 * f0 + h2 * f1 + 32) >> 6`, with the five published filter
  tables `{0, 60, 115, 98, 122}` and `{0, 0, -52, -55, -60}`.
- **The sample rate is not in the file.**  The SPU's clock decides it; the
  `--rate` option only writes a value into the WAV header a decode produces.

## Quality

The encoder tries every filter and shift 0 to 12 for each block and keeps the
one with the smallest squared error, carrying the decoder's own history across
block boundaries.  Measured round trip (4410 samples, 44.1 kHz):

| Input    | SNR (dB) |
|----------|----------|
| silence  | infinite |
| sine     | 7.2      |
| noise    | 23.4     |
| square   | 32.4     |

A smooth sine is the worst case: ADPCM predicts linear ramps well, and a sine
changes slope continuously, so a per-block shift and filter cannot track it.
These limits are pinned in the crate's tests (`tools/vagconv/src/lib.rs`).
