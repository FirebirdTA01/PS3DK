# pamftool

Inspect, extract, create and rebuild PAMF (PlayStation Advanced Media Format)
files. [`pamf-gui`](pamf-gui.md) offers the same operations in a window.

## What PAMF is

PAMF is the PS3's packaged-media container: a header (a sequence block, a
period block, a group block and a table of stream entries), then the media
data as packs of 2048 bytes, one PES per pack.  `cellPamf` reads it on the
console; `pamftool` reads it on the host.

## Commands

```
pamftool info IN.pam
pamftool extract [--force] IN.pam OUTDIR
pamftool create --video IN.h264 [--lpcm IN.pcm] [--fps RATE] [--mux-rate N] [--force] OUT.pam
pamftool build [--out-dir DIR] [--force] PROJECT.pamfproj
pamftool mux --like TEMPLATE.pam [--force] OUT.pam STREAM...
pamftool --version
```

| Option | Meaning |
|---|---|
| `-h`, `--help` | Print the version line and usage, exit 0. |
| `-v`, `--version` | Print `pamftool: version <v> (PS3 Custom Toolchain)`, exit 0. |
| `version` | The bare word `version` also prints the version line, exit 0. |

### `pamftool info IN.pam`

Prints the header (version, sizes, sequence and period times, mux rate bound,
STD delay bound, stream count), then one block per stream: type, stream id,
private id, P-STD buffer, entry-point table offset and count, and the
per-type parameters (video profile/level/resolution, audio channels/rate).
The entry-point tables are printed per stream.  The fields whose meaning is
not established (see below) are printed raw as hex, never guessed.

### `pamftool extract IN.pam OUTDIR`

Writes each elementary stream to its own file under `OUTDIR`, named
`stream-<index>.<ext>` where `<ext>` is the container the stream carries
(`h264`, `m2v`, `at3`, `pcm`, `ac3`, `bin`).  An existing output file is
refused unless `--force` is given.  Every pack is checked before any file is
written, so a refused file leaves no partial output behind.  The data is packs
of 2048 bytes; every pack begins with a 14-byte pack header `00 00 01 BA`, and
the pack is walked by the PES lengths.  Video is routed by the stream id (E0,
E1, ...); the private stream (BD) is routed by the pair (BD, private id)
against the stream table, and its 4 private-id bytes are stripped.  A file
where a length leaves the pack, a pack has no BA header, or a packet belongs to
no stream of the table is refused.

The LPCM stream is written raw as `stream-<index>.pcm`: it has no RIFF header,
so it is not named `.wav`.  Its channels, rate and sample size are in the
`info` output of the file it came from (`info` prints `channels=`,
`rate-code=` and `sample-size-byte=` for an LPCM stream).

### `pamftool create --video IN.h264 OUT.pam`

Makes a new PAMF from separate streams, without a template.  The header, the
times, the packs and the entry points are computed from the streams.  No stream
byte is changed or added: `extract` gives the inputs back.

**Not yet proven on the PS3.**  The files are checked with the tests, `info` and
`extract`.  `cellPamfVerify` of the system library, run in an emulator, accepted
five of them (four with sound, one without).  It checks the header and not the
codec fields or the data.  Playback on a console and the system demultiplexer
(`cellDmux`) have not been tried.

| Option | Meaning |
|---|---|
| `--video IN.h264` | The video, needed. |
| `--lpcm IN.pcm` | The sound, optional. |
| `--fps RATE` | The frame rate: 23.976, 24, 25, 29.97, 30, 50 or 59.94, or the fraction (`30000/1001`).  Needed when the video states no fixed rate; when it states one, both must agree. |
| `--mux-rate N` | The highest data rate, in units of 50 bytes per second, from 1 to 4194303.  The default is 120000: 6,000,000 bytes per second.  The measured files have 30000 or 120000. |
| `--force` | Replaces an existing output file.  The new file is built and checked in memory first, so refused input leaves the old file alone. |

**The video** is one H.264 byte stream (Annex B):

- Main or High profile, 8 bit, 4:2:0, up to level 4.2, progressive, at most
  255 x 255 macroblocks;
- an access unit delimiter before every picture;
- the first picture is an IDR picture with its SPS and PPS, and the SPS never
  changes;
- picture order count type 0 or 2, a constant frame rate, and no missing
  picture;
- at most 492 pictures from one entry point to the next.  An entry point is an
  IDR picture that comes with the SPS, when every PPS used from there on is sent
  there or later; other I pictures are none.  A longer distance is refused with
  the count and the limit.  With `x264` set `--keyint` to 492 or less (`keyint=`
  in the example) and use `--repeat-headers`.

For example, with `ffmpeg` and `x264`:

```
ffmpeg -i in.mp4 -an -c:v libx264 -profile:v high -level 4.1 -pix_fmt yuv420p -r 30000/1001 \
    -x264-params aud=1:keyint=30:scenecut=0:open-gop=0:repeat-headers=1 video.h264
ffmpeg -i in.mp4 -vn -ar 48000 -ac 2 -f s16be sound.pcm
pamftool create --video video.h264 --lpcm sound.pcm --fps 29.97 out.pam
```

**The sound** is raw LPCM as `extract` writes it: 48 kHz, 16 bit, stereo,
big-endian, no header.  Its size must be a multiple of 960 bytes (5 ms).

MPEG-2 video, AC-3, ATRAC3plus, user data and more than one video or sound stream
are not supported yet.

What is computed, and what is not known:

- The first picture and the first sample are shown at 90000 (one second).  Every
  time is computed from the start with whole numbers and rounded down to a tick
  of the 90 kHz clock, as in the measured files, so long files do not drift.
- The end time is the end of the video, or of the sound if that is 5 ms or more
  longer.
- The P-STD buffer of the video is the most that ever waits in it, at least 285
  KiB.  The limit is 2360 KiB, the largest of the measured files.  Data waits at
  most one second.  If a picture cannot arrive before its decoding time, the
  command is refused and names the rate.
- `deblockingFilterFlag`, `nfwIdc` and `maxMeanBitrate` are always 0.  Their
  meaning is not established; the library did not check them in the tried
  headers.
- `minNumSlicePerPictureIdc` is the smallest number of slices of a picture minus
  1, at most 3.  Measured are 0 for one slice and 3 for four; 2 and 3 slices are
  an assumption.
- The frame crop is copied from the SPS in its own units, pairs of pixels.  That
  unit is an assumption: no measured file has a crop, and the library gives the
  four values back unchanged.

### `pamftool build PROJECT.pamfproj`

Makes the PAMF of a project file.  A project file holds the inputs, the settings and the
output of one `create`, so that they can lie beside the sources.  The result has the
same bytes as `create` with the same settings.

```json
{
  "project": "pamf",
  "version": 1,
  "video": "film.h264",
  "sound": "tone.wav",
  "output": "film.pam",
  "frame_rate": "29.97",
  "mux_rate": 120000
}
```

| Entry | Meaning |
|---|---|
| `project` | `"pamf"`, needed. |
| `version` | `1`, needed.  A newer version is refused. |
| `video` | The H.264 file, needed. |
| `sound` | The sound: raw LPCM as for `create`, or a WAV file with 48 kHz, 16 bit PCM, stereo, which is converted. |
| `output` | The PAMF, needed. |
| `frame_rate` | As for `--fps`, always a text in quotes: `"23.976"`, `"24"`, `"25"`, `"29.97"`, `"30"`, `"50"` or `"59.94"`, or the fraction (`"30000/1001"`). |
| `mux_rate` | As for `--mux-rate`, a whole number without quotes. |

An entry that may be missing has the default of `create`.  An entry that is unknown,
there twice or of the wrong type is refused with its name, its line and its column.

- **Paths** count from the folder of the project file, on Windows and Linux, always with
  `/`.  Absolute paths, backslashes and names that Windows does not allow are refused.
  `..` is possible for inputs only.
- **Capitals** must be as they are on the disk.  Windows would open `Tone.wav` for
  `tone.wav`, Linux would not, so `build` refuses it and names the right spelling.  The
  same holds for an output folder or file that is there already.
- **The text** is UTF-8, with or without a byte order mark.

| Option | Meaning |
|---|---|
| `--out-dir DIR` | Puts the output into `DIR` instead of the folder of the project file.  `DIR` counts from the current folder. |
| `--force` | Replaces an existing output file.  A build rule that runs again needs it. |

Missing output folders are made.  The new file takes its place only when it is complete:
a build that fails leaves an old file as it is.  The output can be neither an input nor
the project file, also not through a link.  Without `--force` a file is never replaced,
even when it appears during the build.  `create` writes its file in the same way, but
makes no folders.

### `pamftool mux --like TEMPLATE.pam OUT.pam STREAM...`

Puts finished elementary streams back together into a PAMF.  The inputs are one
raw elementary stream file per template stream, in zero-based stream-table
order, including user data; the count must match exactly.  Each input's total
byte count must equal the template's total for that stream (a short or surplus
input is refused).

The template (`--like TEMPLATE.pam`, mandatory) supplies the header, the pack
interleave, the ES byte count per PES, the timestamp presence and values, the BD
framing metadata and the entry point tables.  The packs are rebuilt from the
template's structure with the supplied ES bytes swapped in; the entry point
tables are checked against the first video PES of the pack each one points at.
The comparison is by meaning, not by bytes: extract of the muxed file gives the
same bytes for each stream as extract of the original; `info` shows the same
streams, parameters and times; every entry point has its time.  Sizes,
positions, SCR and padding may differ.

This first round trip assumes matching packet and frame layouts: the template
and the inputs must carry the same number of PES packets per stream and the same
ES byte count per PES.  Same length alone cannot guarantee compatible media.

## The header layout

The layout below was **measured from seven existing files**; it is not taken
from any public document or any other project's code.  All numbers are
big-endian.  The measured fields are the ones `info` prints with a meaning;
the open ones are printed raw.

### Header

| Offset | Size | Field |
|---|---|---|
| `0x00` | 4 | `'PAMF'` magic |
| `0x04` | 4 | version (`'0041'` in all measured files) |
| `0x08` | u32 | header size in units of 2048 |
| `0x0C` | u32 | data size in units of 2048 (header + data = file size, always) |
| `0x10..0x4F` | 0x40 | zero in all measured files (meaning unknown: reported raw if not zero) |
| `0x50` | u32 | size of the sequence block, counted from `0x54` |
| `0x54` | u16 | 0 |
| `0x56` | u48 | sequence start time, 90 kHz clock (90000 in all measured files) |
| `0x5C` | u48 | sequence end time |
| `0x62` | u32 | mux rate bound, in units of 50 bytes per second (the packs of the measured files come exactly that fast) |
| `0x66` | u32 | STD delay bound, 90 kHz |
| `0x6A` | u32 | number of streams |
| `0x6E` | u8 | 0 |
| `0x6F` | u8 | number of grouping periods |
| `0x70` | u32 | size of the period block, counted from `0x74` |
| `0x74` | u48 | period start time |
| `0x7A` | u48 | period end time |
| `0x80` | u8 | 0 |
| `0x81` | u8 | number of groups |
| `0x82` | u32 | size of the group block, counted from `0x86` (= `2 + 48 * streams`) |
| `0x86` | u8 | 0 |
| `0x87` | u8 | number of streams in the group |
| `0x88` | 48 * n | the stream entries, then the entry-point tables, then zeros to the end of the header |

### Stream entry (48 bytes)

| Offset | Size | Field |
|---|---|---|
| `+0` | u8 | type: `0x1B` AVC, `0x02` MPEG-2 video, `0xDC` ATRAC3plus, `0x80` LPCM, `0x81` AC-3, `0xDD` user data |
| `+1` | 3 | 0 |
| `+4` | u8 | stream id (`0xE0 + n` video, `0xBD` private) |
| `+5` | u8 | private id |
| `+6` | u16 | P-STD buffer: bit 13 scale (1 = 1024 bytes), bits 0..12 size |
| `+8` | u32 | entry-point table offset, from the start of the file |
| `+12` | u32 | number of entry points (0 and 0 for audio) |
| `+16` | 32 | per-type parameters (see below) |

The on-disk type byte is NOT the libpamf logical stream type (`cell/codec/
pamf.h` numbers its streams 0..5).

### Entry point (12 bytes)

| Offset | Size | Field |
|---|---|---|
| `+0` | u16 | bits 14-15 indexN - 1, bit 13 no effect, bits 0-12 nThRefPictureOffset = (value + 1) * 2048 |
| `+2` | u48 | presentation time, 90 kHz clock |
| `+8` | u32 | position in units of 2048 from the start of the data |

### Packs

Every pack has 2048 bytes and one PES packet with stream data.  A padding packet
(BE), or up to seven stuffing bytes in the PES header, fill the rest.  The clock
(SCR) of the first pack is 1/3 second plus the time of one pack.

A pack at an entry point begins with a system header (BB) and a private stream 2
packet (BF), then the video PES that starts with the entry picture.  That PES, and
the next one of each sound stream, also name the P-STD buffer.  The payload of
the BF packet:

| Offset | Size | Field |
|---|---|---|
| `+0` | u8 | 1 |
| `+1` | u8 | the video stream id |
| `+2` | u16 x 4 | the packs from here to the end of the first, second, third and fourth reference picture; `0xFFFF` for none |
| `+10` | u32 | 0 |
| `+14` | u16 | size of the rest: 2 + 4 * pictures |
| `+16` | u16 | number of pictures up to the next entry point |
| `+18` | u32 each | per picture: its size in bytes; bit 23 is set for a reference picture (H.264) |

The entry point record keeps the number of reference pictures found (`indexN`, 1
to 4) and the offset of the last of them.

An LPCM packet has four bytes before its data: the private id, `0x31` (stereo, 48
kHz), and a u16 with `01` (16 bit) in the top two bits and the distance to the
next 960-byte unit below, all ones if none starts in the packet.  Only one
measured file has LPCM.

## Measured with the system library in an emulator, not on a console

The following fields were measured by sweeping the system library `cellPamf`.
They are now printed with their names; the raw bytes are kept as well.

### AVC (H.264)

| Offset | Bits / size | Field |
|---|---|---|
| `+18` | 7 | frameMbsOnlyFlag |
| `+18` | 6 | videoSignalInfoFlag |
| `+18` | 0-3 | frame rate code (the library reports frameRateInfo = code - 1; code 0 gives 0xFF; see below) |
| `+18` | 4-5 | no effect |
| `+19` | 0-7 | aspect code |
| `+20` | u16 | sarWidth (only with aspect code 255) |
| `+22` | u16 | sarHeight (only with aspect code 255) |
| `+28` | u16 | frameCropLeft |
| `+30` | u16 | frameCropRight |
| `+32` | u16 | frameCropTop |
| `+34` | u16 | frameCropBottom |
| `+36` | 5-7 | videoFormat (only with videoSignalInfoFlag) |
| `+36` | 4 | videoFullRangeFlag (only with videoSignalInfoFlag) |
| `+37` | 0-7 | colourPrimaries (only with videoSignalInfoFlag) |
| `+38` | 0-7 | transferCharacteristics (only with videoSignalInfoFlag) |
| `+39` | 0-7 | matrixCoefficients (only with videoSignalInfoFlag) |
| `+40` | 7 | entropyCodingModeFlag |
| `+40` | 6 | deblockingFilterFlag |
| `+40` | 4-5 | minNumSlicePerPictureIdc |
| `+40` | 0-1 | nfwIdc |
| `+41` | 0-7 | maxMeanBitrate |

### MPEG-2

| Offset | Bits / size | Field |
|---|---|---|
| `+16` | 0-7 | profile and level indication (only 0x44 and 0x48 are known to the library; all others report 0xFF) |
| `+18` | 7 | progressiveSequence |
| `+18` | 6 | videoSignalInfoFlag |
| `+18` | 0-3 | frame rate code (reported UNCHANGED, not code - 1 as for AVC) |
| `+19` | 0-7 | aspect code |
| `+20` | u16 | sarWidth (only with aspect code 255) |
| `+22` | u16 | sarHeight (only with aspect code 255) |
| `+28` | u16 | horizontalSizeValue (the exact size) |
| `+30` | u16 | verticalSizeValue (the exact size) |
| `+36` | 5-7 | videoFormat (only with videoSignalInfoFlag) |
| `+36` | 4 | videoFullRangeFlag (only with videoSignalInfoFlag) |
| `+37` | 0-7 | colourPrimaries (only with videoSignalInfoFlag) |
| `+38` | 0-7 | transferCharacteristics (only with videoSignalInfoFlag) |
| `+39` | 0-7 | matrixCoefficients (only with videoSignalInfoFlag) |

### Frame rate codes

| Code | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|
| Frames per second | 24000/1001 | 24 | 25 | 30000/1001 | 30 | 50 | 60000/1001 |

These follow from the constants in `cell/codec/pamf.h` and the rows above.  Codes
4 and 7 also agree with the frame rate that the H.264 streams of the measured
files state; the other codes occur in none of them.

### Entry point `+0` u16

| Bits | Field |
|---|---|
| 14-15 | indexN - 1 |
| 13 | no effect |
| 0-12 | nThRefPictureOffset = (value + 1) * 2048 bytes |

## Still open

Not guessed, printed raw:

- the audio rate codes other than 1;
- the meaning of `deblockingFilterFlag`, `nfwIdc` and `maxMeanBitrate`.

## Refusals

The parser refuses, with a clear message and exit status 1:

- a wrong magic (not `'PAMF'` at offset 0),
- an unsupported version (anything other than the measured `'0041'`),
- a truncated file, a size or offset outside the file,
- a stream count that does not fit the header,
- nested block sizes that do not meet (`0x54+[0x50]`, `0x74+[0x70]` and
  `0x86+[0x82]` must all end at the same place),
- a group block size that is not `2 + 48 * streams`,
- a layout that is not the measured one (one period with one group; a group
  stream count different from the header stream count),
- a reversed presentation time (end before start),
- an entry point table that lies outside the header or overlaps the previous
  one (the tables must not overlap),
- an entry point position past the end of the data,
- a file with no streams.

Input files are read into memory as a whole, and extract also keeps the streams
in memory until all packs are checked; what is reserved because of numbers in
the header is limited by the real file size; reading from a pipe waits until the
pipe is closed.  The input must end (a pipe or device without an end never
finishes) and must fit into memory.  No input panics or loops for ever.

The commands (extract, create, build and mux, not the parser) additionally refuse:

- a mistyped option (any argument starting with `-` that is not a known one),
- `--like` with no value, with a value starting with `-`, or given twice (mux),
- a stream table in which two entries have the same routing key (the stream id
  for video, the pair (BD, private id) for private streams): the first entry
  would take all of the data and the second an empty file, with no message,
- an output path that exists and is not a regular file (directory, symlink,
  device), with or without `--force`; a dangling symlink is refused too,
- an output that is one of the inputs, also as a hard link to it, with or without
  `--force`, and
- an existing output file without `--force`.

`create` and `build` write beside the output, so the old file stays when the writing
fails.  With `extract --force` and `mux --force` the old file is removed before the new
one is written, so if the writing fails (disk full, no permission to create the file)
the old output is gone and the new one may be missing or incomplete; keep a copy if you
need the old file.  A real write error halfway (disk full) may leave a part of the files
behind; that is the one case where partial output can appear.
