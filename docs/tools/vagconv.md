# vagconv

`vagconv` converts between WAV files (PCM 16-bit, 1 or 2 channels) and VAG
files (SPU ADPCM).  VAG is the compressed audio format the PS3's sound hardware
plays: 28 samples per 16-byte block, each block carrying its own shift and
filter, encoded with the same adaptive-prediction rules the SDK's `libsn` uses.

The VAG rules implemented here are the published format, checked against the
SDK's own decoder (`sdk/libsnd3/com.c`) with hand-worked blocks and
round-trip tests.

[`vag-gui`](vag-gui.md) does the same in a window and plays the result.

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

## A VAG file holds one channel

A VAG file is a single channel of audio.  A stereo WAV is therefore written as
two files: `OUT_L.vag` and `OUT_R.vag`, the left and right channels.  A mono
WAV is written as the one file you name.  `decode` writes a mono WAV with the
sample rate from the VAG header.

## Output files

An output that is the input is refused before anything is written, also through
a link or a hard link (and for either channel of a stereo pair).  An output
path that names a folder (such as `new/` or `new/.`) is refused as well.  An
existing output file is replaced without a question, each file only when it is
complete, so for a stereo pair the left file can already be new if the rename
of the right one fails.

## What the VAG format stores

- The file header is 48 bytes, all numbers big-endian: `0x00` "VAGp", `0x04`
  version (real files have `0x03`, `0x04` and `0x20`; this tool writes `0x20`
  and the decoder accepts all three), `0x0C` size of the sound data in bytes
  (this is the file length minus 48, and it includes the first block of 16
  zeros), `0x10` sample rate in Hz, `0x20` name (16 bytes, zero filled).  The
  rest is zero.  After the header comes one block of 16 zero bytes, then the
  sound.
- Each sound block is 16 bytes: a header byte (shift in the low nibble, filter
  in the high three bits), a flags byte (bit 0 end, bit 1 loop, bit 2 loop
  start) and 14 data bytes holding 28 4-bit samples, low nibble first.
- The shift is the ADPCM step: a nibble `n` decodes to `(n << 12) >> shift`.
- The filter predicts the next sample from the previous two:
  `pred = (h1 * f0 + h2 * f1 + 32) >> 6`, with the five published filter
  tables `{0, 60, 115, 98, 122}` and `{0, 0, -52, -55, -60}`.
- The sample rate and the name are in the file header.  `--rate` writes the
  rate; `--name` writes the name (up to 16 bytes).

## Block flags

Block numbers count from the first block after the header (the block of 16
zeros) as block 0.

**With a loop** (`--loop START:END`): the blocks before the loop start have
flags 2, the block where the loop starts has flags 6, the blocks inside the
loop have flags 2, and the last block of the file has flags 3 (end + loop).
When the loop start is also the last block, its flags are 7.  Sound after the
loop END is not written, as the player never gets to it.

**Without a loop**: all blocks have flags 0, the last sound block has flags 1
(end), then one more block follows: byte 0 = `00`, byte 1 = `07`, then
fourteen bytes `77`.  The decoder stops after the block with bit 0 set, so
this last block gives no samples.

## Loop range

The loop range is given in samples, not blocks: `--loop START:END`.  Both ends
must be multiples of 28 (one block), START must be before END, and END must not
be behind the end of the sound.  An invalid range is refused before any output
file is written.

## Quality

The encoder tries every filter and shift 0 to 12 for each block and keeps the
one with the smallest squared error, carrying the decoder's own history across
block boundaries, so a decode of the encoder's output tracks the encoder's
filter state.  Measured round trip (4410 samples, 44.1 kHz):

| Input    | SNR (dB) |
|----------|----------|
| silence  | infinite |
| sine     | 56.6     |
| noise    | 23.6     |
| square   | 34.9     |

These limits are pinned in the crate's tests (`tools/vagconv/src/lib.rs`).
