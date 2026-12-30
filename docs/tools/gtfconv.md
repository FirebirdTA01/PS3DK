# gtfconv

`gtfconv` converts between GTF texture files and DDS files.  GTF is the
container the PS3's texture tools write: a 12-byte file header, a table of
36-byte texture entries, and the texture data, each texture starting at a
multiple of 128 bytes.  DDS is Microsoft's public container, the one every PC
texture tool reads and writes.

The GTF layout was measured from existing files; the DDS layout is Microsoft's
public documentation.

Source: `tools/gtfconv` (Rust workspace).

## Install and locate

`scripts/build-sdk.sh` (through `scripts/install-host-tools.sh`) installs it as
`$PS3DEV/bin/gtfconv` and `$PS3DK/bin/gtfconv` on Linux.  The Windows SDK zip
ships `%PS3DK%\bin\gtfconv.exe`.  To build it alone:

```bash
cargo build --release --manifest-path tools/Cargo.toml -p gtfconv
# tools/target/release/gtfconv
```

## Usage

```
gtfconv dds2gtf [--linear] [--texture N] IN.dds... OUT.gtf
gtfconv gtf2dds [--texture N] IN.gtf OUT.dds
gtfconv info [--texture N] IN.gtf
gtfconv --version
```

| Option | Meaning |
|---|---|
| `-h`, `--help` | Print the version line and usage to stderr, exit 1. |
| `-v`, `--version` | Print `gtfconv: version <v> (PS3 Custom Toolchain)`, exit 0. |
| `version` | The bare word `version` also prints the version line, exit 0. |

```cmd
:: convert a DDS to a GTF file
gtfconv.exe dds2gtf texture.dds texture.gtf

:: convert several DDS files into one multi-texture GTF
gtfconv.exe dds2gtf a.dds b.dds c.dds atlas.gtf

:: convert a GTF file back to a DDS
gtfconv.exe gtf2dds texture.gtf texture.dds

:: show what a GTF file holds
gtfconv.exe info texture.gtf
```

Exit status: 0 on success, 1 on a usage or I/O error, 4 on a format error
(unsupported or malformed input).  No output file is written after an error.

`--texture N` names the texture of a multi-texture GTF file.  A file holding
more than one texture is refused unless one is named.

## The GTF file layout

All numbers are big-endian.

- `0x00` version.  Real files carry `0x02020000`; this tool writes that and
  does not check the field on the way in.
- `0x04` size of all the texture data, **including** the padding between and
  after the textures.
- `0x08` texture count.
- `0x0C + 36 * i` one entry per texture: `+0` id (equal to `i`), `+4` offset
  of the data (a multiple of 128), `+8` size of the texture data **without** the
  end padding, `+12` format, `+13` mipmaps, `+14` dimension, `+15` cube,
  `+16` remap word, `+20` width, `+22` height, `+24` depth, `+26` location,
  `+28` pitch, `+32` zero.

The table is padded to 128 bytes, each texture's data starts at a multiple of
128, and the end of the file is padded to 128.  The size at `0x04` counts that
padding; the size in the table entry does not.

27 of the existing files carry a size field at `0x04` that is one block (16
bytes) or more **larger** than the tight sum of the entries.  Read the layout
from the table, never refuse on that field: `gtf2dds` accepts a file with slack
and gives the tight DDS.

## The format byte

The format byte is the `gcm_enum.h` constant: `0x81` L8, `0x82` A1R5G5B5,
`0x83` A4R4G4B4, `0x84` R5G6B5, `0x85` A8R8G8B8, `0x86` DXT1, `0x87` DXT3,
`0x88` DXT5, `0x8B` A8L8, `0x9A` A16B16G16R16F, `0x9B` A32B32G32R32F,
`0x9C` R32F, `0x9E` X8R8G8B8, `0x9F` G16R16F.  Two bits sit on top of the
constant:

- `0x20` linear.  The texture's rows run out to the level 0 pitch, so the entry's
  pitch field holds that pitch.  A swizzled texture has pitch 0.
- `0x40` not normalised.

A DDS pixel format is matched to a GCM constant by **bits and masks**, never by
bits alone: A8R8G8B8 and X8R8G8B8 differ only in the alpha mask, and the three
16-bit RGB patterns differ in the masks.  An unknown mask tuple is refused, not
guessed.

## Swizzled or linear

A GTF texture is either swizzled (Morton order, pitch 0) or linear (rows out to
the level 0 pitch, padded).  Which of the two a file uses is a fact about the
file, said by bit `0x20` of the format byte — but which of the two the PS3
*should* use is not a fact read from a DDS header: the DDS flags only say which
of `pitchOrLinearSize` is filled in.  So `dds2gtf` takes the layout as an
argument:

- `DdsToGtfLayout::Default` follows the sides: power-of-two sides get the
  swizzled tight layout, anything else gets the linear padded one.  That is what
  the existing files do — measured on the 120 DXT textures they hold, 75 of 75
  power-of-two DXT textures are tight and 45 of 45 non-power-of-two ones are
  linear and padded.
- `--linear` forces the linear layout whatever the sides.

DXT is exempt from swizzling: its 4x4 blocks stay in DDS order, so a DXT texture
is never Morton-ordered in either layout.  The difference between the two DXT
layouts is only the padding: a DXT1 row is `width.div_ceil(4) * 8` bytes, a DXT3
or DXT5 row is `width.div_ceil(4) * 16`, and a linear texture pads every level
out to the level 0 pitch.

For a non-power-of-two side, the level 0 pitch of a DXT1 texture is
`width.div_ceil(4) * 8`.  A 400x220 texture with 9 levels has block rows
55 + 28 + 14 + 7 + 4 + 2 + 1 + 1 + 1 = 113 per level, a pitch of 800, and so
90400 bytes of data, where the tight total would be 59032.

## Cubes and volumes

A cube holds six faces, each with all the levels.  In a GTF file the first five
faces are padded to 128 bytes and the sixth is not, so a cube's data is
`5 * pad128(face_tight) + face_tight`.  A DDS cube's faces are all tight.  A
cube must be square and carry all six face flags.

A volume's depth halves with every level, as its sides do.  Sides are limited to
1..=4096, a volume's depth to 1..=512, and a texture may hold at most
`32 - side.leading_zeros()` levels.

## The byte transform

A GTF texture's bytes are not the DDS's bytes: each format has its own word
order.  The transforms are self-inverse, so the same code runs both ways.

| Format | Transform |
|---|---|
| DXT1, DXT3, DXT5, L8 | same bytes |
| R5G6B5, A1R5G5B5, A4R4G4B4 | swap the 2 bytes of a pixel |
| A8R8G8B8, X8R8G8B8 | reverse the 4 bytes of a pixel |
| A8L8 | swap the 2 bytes of a pixel |
| G16R16F, A16B16G16R16F | swap the 2 bytes of each component |
| R32F, A32B32G32R32F | reverse the bytes of each component |

The remap word is written from the format: A8R8G8B8 `0x0000AAE4`, X8R8G8B8
`0x0000A9E4`, L8 `0x0000A9FF`, A8L8 `0x0000AAFE`, and `0x0000AAE4` for every
other format we accept.  A remap of 0 would show a wrong picture, so it is never
written.

## The 3D swizzle

The 3D texture swizzle (`swizzle_addr_3d`) interleaves the bits of x, y and z in
turn, x lowest, and when a coordinate runs out of bits the others continue in the
same order.  measured on two 64x64x8 A8R8G8B8 volumes of the established tools
(neighbour smoothness of all six bit orders; z third); x before y as measured for
2D.