# vagconv

`vagconv` converts between WAV or AIFF/AIFF-C files (PCM 16-bit, 1 or 2
channels) and VAG files (SPU ADPCM).  VAG is the compressed audio format the
PS3's sound hardware plays: 28 samples per 16-byte block, each block carrying
its own shift and filter, encoded with the same adaptive-prediction rules the
SDK's `libsn` uses.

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
vagconv encode IN OUT.vag [--channel left|right] [--loop START:END | --file-loop | --whole-loop] [--name TEXT] [--rate HZ | --exact-loop]
vagconv encode --out-dir DIR [--force | --skip-existing] [--channel left|right] [--loop START:END | --file-loop | --whole-loop] [--rate HZ | --exact-loop] IN...
vagconv build [--out-dir DIR] [--force] PROJECT.vagproj
vagconv decode IN.vag OUT.wav
vagconv decode --out-dir DIR [--force | --skip-existing] IN.vag...
vagconv info IN
```

```cmd
:: convert a WAV or AIFF to a VAG stream
vagconv.exe encode music.wav music.vag
vagconv.exe encode music.aiff music.vag --file-loop
vagconv.exe encode drone.wav drone.vag --whole-loop
vagconv.exe encode stereo.wav stereo_left.vag --channel left

:: convert many files into an output folder
vagconv.exe encode --out-dir build\vag --file-loop --skip-existing sfx\*.wav
vagconv.exe decode --out-dir build\wav --force build\vag\*.vag

:: build from a .vagproj project file
vagconv.exe build music.vagproj
vagconv.exe build --out-dir build/audio --force music.vagproj

:: convert a VAG stream back to a WAV
vagconv.exe decode music.vag music.wav

:: show info for a VAG, WAV, AIFF or AIFF-C file
vagconv.exe info music.vag
vagconv.exe info music.aiff
```

Exit status: 0 on success, 1 on a usage or I/O error, 4 on a format error
(unsupported or malformed input).

| Option | Meaning |
|---|---|
| `-h`, `--help` | Print the version line and usage, exit 0. |
| `-v`, `--version` | Print `vagconv: version <v> (PS3 Custom Toolchain)`, exit 0. |

## Supported input formats

`encode` and `info` detect the input format from its content bytes, not its
filename extension:

- **WAV (`RIFF`/`WAVE`)**: 16-bit little-endian PCM, 1 or 2 channels, with
  optional `smpl` loop chunk.
- **AIFF (`FORM`/`AIFF`)**: 16-bit big-endian PCM, 1 or 2 channels, 80-bit
  IEEE 754 extended integer sample rate, honoring `SSND` `offset` and
  requiring `COMM` frame count and `SSND` payload size to match, with optional
  `INST` sustain loop and `MARK` markers.
- **AIFF-C (`FORM`/`AIFC`)**: accepted only for compression types `NONE`
  (big-endian PCM) and `sowt` (little-endian PCM); every other compression
  type is refused by name.

`info` on a VAG file prints its header and decoded sample count as before; on
a WAV, AIFF or AIFF-C file it prints the format, sample rate, channel count,
samples per channel and stored loop.

## A VAG file holds one channel

A VAG file is a single channel of audio.  A stereo WAV is therefore written as
two files: `OUT_L.vag` and `OUT_R.vag`, the left and right channels.  A mono
WAV is written as the one file you name.  `decode` writes a mono WAV with the
sample rate from the VAG header.

To export only one channel of a stereo input, pass `--channel left` or
`--channel right` to `encode`:

- In single-file mode, `vagconv encode IN OUT.vag --channel left` writes one
  file at `OUT.vag` (no `_L` or `_R` suffix is added).  Because the VAG header
  name comes only from `--name` (empty when omitted, never from the output
  path), the output is byte-for-byte identical to the matching `_L.vag` or
  `_R.vag` of a full stereo run with the same options.
- With `--out-dir DIR`, `vagconv encode --out-dir DIR --channel left IN...`
  writes `DIR/<stem>_L.vag` (or `_R.vag` for `right`), matching the full stereo
  names so a left run and a right run produce the full pair.  `--skip-existing`
  inspects only that one channel (the half-pair error does not apply), and the
  other channel's file is neither checked nor touched.
- A mono input is refused by name with exit status `4` (in `--out-dir` mode,
  only that input fails and the remaining inputs continue).  `--channel` is
  valid only with `encode` and accepts only `left` or `right`.

## Output files

An output that is the input is refused before anything is written, also through
a link or a hard link (and for either channel of a stereo pair).  An output
path that names a folder (such as `new/` or `new/.`) is refused as well.  In
single-file `encode` and `decode`, an existing output file is replaced without
a question, each file only when it is complete, so for a stereo pair the left
file can already be new if the rename of the right one fails.

## Many files at once (`--out-dir`)

Pass `--out-dir DIR` to `encode` or `decode` followed by one or more input
files.  Each output is named from its input file stem inside `DIR`
(`DIR/<stem>.vag`, `DIR/<stem>_L.vag` and `DIR/<stem>_R.vag` for stereo
`encode`, or `DIR/<stem>.wav` for `decode`), producing the exact same bytes as
a single-file run with the same options.

- **Collisions and options:** Before `DIR` is created or anything is written,
  any two inputs that would write to the same output path (including stereo
  `a.wav` colliding with mono `a_L.wav` or hard-linked existing outputs) are
  refused.  When the same input is listed twice for one output, the error names
  the repeated input.  `--channel`, `--loop`, `--file-loop`, `--whole-loop` and
  `--rate` apply to every input; `--name` is refused with `--out-dir`.  Pass
  `--` before input names that begin with `-` (including `--help`, `--version`
  or `--channel`).
- **Existing files:** With neither `--force` nor `--skip-existing`, any
  existing output refuses the whole call before anything is written (listing up
  to 10 existing paths and the count of any remaining ones).  `--force` (`-f`)
  replaces existing regular files while still refusing inputs and non-regular
  files.  `--skip-existing` skips inputs whose outputs already exist; for a
  stereo input where only one of `_L` or `_R` exists, that input fails by name
  while the rest continue.  `--force` and `--skip-existing` cannot be combined,
  and neither is accepted without `--out-dir`.
- **Partial failures:** If an input cannot be inspected to verify its file
  identity (for example a permission error other than missing), the whole call
  stops before writing anything so no input can be overwritten.  If an input is
  missing, not a regular file (for example a folder or FIFO), cannot be read,
  or fails format/loop checks, it is reported by name on stderr and the
  remaining inputs continue (every existing regular input stays protected
  against overwrite, including corrupt ones).  A final summary line reports
  `N written, M skipped, K failed`; exit status is `1` if any I/O, path or
  overwrite error occurred, `4` if only format errors occurred, and `0`
  otherwise.
- **Wildcards on Windows:** On Windows, `*` and `?` in the last path component
  are expanded case-insensitively and sorted by name, skipping directories (a
  directory named directly stays an error); a pattern that matches no files is
  refused before `DIR` is created.  On Linux the shell expands globs, so a
  filename containing `*` or `?` is treated literally.

## Project files (`build`)

Save the settings beside your source audio as a UTF-8 JSON file, for example
`music.vagproj`. Run `vagconv build music.vagproj` to produce the same bytes
as `encode` with those settings. This example uses the loop stored in the WAV.

```json
{
  "project": "vag",
  "version": 1,
  "input": "../in/music.wav",
  "output": "audio/music.vag",
  "name": "music",
  "rate": 44100,
  "loop": "file"
}
```

The first four entries are required. Use `/` in paths on both Windows and
Linux and match the spelling of names on disk. The input is a WAV, AIFF or
AIFF-C file relative to the project folder. The output is relative to that
folder or to `--out-dir DIR` and cannot contain `..`. For example, with
`--out-dir build`, a stereo input above produces `build/audio/music_L.vag`
and `build/audio/music_R.vag`. Missing output folders are created.

The optional `name` fits in 16 UTF-8 bytes and cannot contain control
characters. A longer name is refused. The optional `rate` sets the header
rate in whole Hz and leaves the samples unchanged.

| `loop` entry | Result |
|---|---|
| Omitted | No loop. A note tells you if the input has a stored loop. |
| `"none"` | No loop. Suppresses the unused-loop note. |
| `"file"` | Use the stored forward loop. |
| `"whole"` | Repeat the entire sound. Its length must be a multiple of 28 samples. |
| `{"start": 28, "end": 84}` | Repeat samples 28 through 83. Both endpoints must fall on 28-sample boundaries. |

Unknown, duplicated or malformed entries are refused with their line and
column. The command exits with code 1 for command-line, project-file, path or
I/O errors and 4 for sound format, loop or sample-rate errors.

Without `--force`, an existing output stops the build before either file is
replaced. With `--force`, only regular files can be replaced. The input and
project file are protected even through links. Both channels are written to
temporary files and both destinations are checked again before the left file
is installed. If installing the right file then fails, the new left file
stays in place and the error names it.

### In a CMake build

`include(ps3-self)` gives a rule for a project file:

```cmake
ps3_add_vag(assets/music.vagproj OUTPUT_VARIABLE _vag)
add_custom_target(my_sounds ALL DEPENDS ${_vag})
```

It runs `vagconv build` when the project file, the sound it names or `vagconv`
itself has changed.  The output lands in the build folder, or below `OUT_DIR
<dir>`.  A stereo sound needs `STEREO` and gives two files.  A missing or
unusable sound, and a `vagconv` without the command `build`, stop the
configuration with a message.  The sample `samples/audio/hello-ppu-vag` uses it.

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

Loop options for `encode` are mutually exclusive (`--loop`, `--file-loop` and
`--whole-loop` cannot be combined):

- `--loop START:END`: explicit loop range in samples (half-open `[START, END)`).
  Both ends must be multiples of 28 (one block), `START < END`, and `END` must
  not be past the end of the sound.  Unaligned values are refused with the
  nearest valid multiples of 28 (never beyond the end of the sound).
- `--file-loop`: take the forward loop stored in the input file — the WAV `smpl`
  chunk (where the stored end is inclusive, so exclusive end is `end + 1`) or
  the AIFF `INST` sustain loop with `MARK` markers (which stand between samples,
  so the end marker is already exclusive).  Backward loops, ping-pong loops,
  non-zero `smpl` fractions, multiple `smpl` loops, release loops, sustain+release
  pairs, missing markers and damaged loop chunks are refused by name; nothing is
  chosen silently.  A `smpl` play count other than 0 is accepted with a note on
  stderr that a VAG loop repeats for ever.
- `--whole-loop`: loop the entire sound from 0 to its length.  If the length is
  not a multiple of 28, it is refused and tells you to cut it to the multiple of
  28 below (never naming a value past the end of the sound).

Without any loop option, the encoded output stays unchanged (no loop is written);
if the input file carries a stored loop, a note on stderr mentions it and points
to `--file-loop`.  Damaged `smpl`, `MARK` or `INST` chunks never stop a plain
encode without `--file-loop`.  An invalid loop is always refused before any
output file is written.

### Fit a loop to whole blocks

Add `--exact-loop` to one of the three loop options to keep the selected
sound through the last frame of the loop. The range is in input frames per
channel. Without this option the alignment checks above still apply.

```bat
vagconv encode sound.wav sound.vag --loop 101:48101 --exact-loop
vagconv encode --out-dir loops --file-loop --exact-loop a.wav b.aiff
```

The first example at 48000 Hz writes 47992 Hz into the VAG header. Its
loop has 47992 frames (1714 blocks). The converter puts 11 silent frames
before the intro, so the loop starts at frame 112 and ends just before
48104. The loop still lasts one second. The converter reports the two
rates and ranges, the padding, the number of frames omitted after the
loop and the pitch error in cents. Run `vagconv info` on the VAG file to
see the new rate.

The converter rounds the loop length to the nearest multiple of 28,
rounding ties up. It resamples the intro and the loop by the same ratio
and adds at most 27 frames of silence before the sound. Filtering wraps
inside the loop at both ends. The two channels of a stereo pair use the
same positions, also when exporting just one with `--channel`. A loop
that already fits gives exactly the ordinary encode. See [Quality](#quality)
for how the encoder checks the join.

The input loop needs at least 28 frames. A change of more than 5% or a
pitch error above one cent after rounding to whole Hz is refused. For a
short loop try repeating it several times in the input and looping the
longer section. Check the new rate against the player, especially when it
crosses 48000 Hz. Each batch input has its own rate. This option is for
`encode` only and cannot be combined with `--rate`.

## Quality

The encoder tries every filter and shift 0 to 12 for each block and keeps the
one with the smallest squared error, carrying the decoder's own history across
block boundaries, so a decode of the encoder's output tracks the encoder's
filter state.

At loop entry the decoder can arrive with two different histories, one
from the intro and one from the end of the loop. A block that sounds
clean the first time can click on every repeat. The encoder tries the
entry block with both histories and checks three decoded laps. It keeps
a change only when the error falls over the whole loop, the entry clearly
improves and the two repeats agree. This can trade some accuracy on the
first play for a cleaner repeat. Listen through several laps. A click
can remain, especially on short loops.

This applies to ordinary and exact loops in the command line, project
builds, the editor and `ps3_add_vag`. Rebuilding can change encoded
samples from the loop start on. The intro, loop positions, rate and flags
stay the same. Files without loops keep their bytes.

Measured round trip (4410 samples, 44.1 kHz):

| Input    | SNR (dB) |
|----------|----------|
| silence  | infinite |
| sine     | 56.6     |
| noise    | 23.6     |
| square   | 34.9     |

These limits are pinned in the crate's tests (`tools/vagconv/src/lib.rs`).
