# psarc

`psarc` creates, lists and extracts PSARC archives, the container the PS3
filesystem uses for game data. It writes zlib-compressed archives and reads
zlib and plain (stored) blocks; an archive whose compression method is lzma is
refused with a clear message.

The format is a public format description, checked against archives made from
own test files. All integers are big-endian.

Source: `tools/psarc` (Rust workspace).

## Install and locate

`scripts/build-sdk.sh` (through `scripts/install-host-tools.sh`) installs it as
`$PS3DEV/bin/psarc` and `$PS3DK/bin/psarc` on Linux. The Windows SDK zip ships
`%PS3DK%\bin\psarc.exe`. To build it alone:

```bash
cargo build --release --manifest-path tools/Cargo.toml -p psarc
# tools/target/release/psarc
```

## Usage

```
psarc create [-o out.psarc] [--no-compress] [--block-size N] [--strip PREFIX]
             [--absolute] [--ignore-case] <files or folders>
psarc list <archive.psarc>
psarc extract <archive.psarc> [-C folder] [--force]
```

```cmd
:: pack a folder into an archive
psarc.exe create -o data.psarc myfolder

:: list an archive
psarc.exe list data.psarc

:: extract an archive into a folder
psarc.exe extract data.psarc -C out
```

## Options

| Option | Meaning |
|---|---|
| `-h`, `--help` | Print the version line and usage, exit 0. |
| `-v`, `--version` | Print `psarc: version <v> (PS3 Custom Toolchain)`, exit 0. |

### create

| Option | Meaning |
|---|---|
| `-o`, `--output <file>` | Write the archive to `<file>`. Default `out.psarc`. |
| `--no-compress` | Store every block plain (no zlib). |
| `--block-size <N>` | The decompressed block size. Default 65536. Above 2 MiB is refused. |
| `--strip <PREFIX>` | Drop this leading folder (`top` or `top/sub`) from every stored name. Plain text, not a pattern, and only whole folders: `art` does not change `artist/a`. |
| `--absolute` | Store absolute paths (a leading `/` in every name) and set flag bit 1. |
| `--ignore-case` | Compare names without case: store the MD5 of the upper-case name and set flag bit 0. The name list keeps the original spelling. |

Entry order is the order the inputs are given on the command line; a folder's
files are sorted by name and walked recursively. The output is repeatable: two
runs on the same input give the same bytes (sorted order, no time stamps).

### list

Prints the header fields, then one line per file: its size and its stored name.
Entry 0 (the name list) is not listed.

### extract

| Option | Meaning |
|---|---|
| `-C`, `--directory <folder>` | Extract into `<folder>`. Default: the archive's base name. |
| `--force` | Overwrite existing files. Without it, an existing file is refused. |

## Safety when extracting

Extraction refuses a stored name that climbs out of the target folder: any name
containing `..`, an absolute name, or a drive letter (`C:`) is refused before
anything is written. Every entry's size and offset are checked against the file
before its bytes are read, and a block whose stored length does not match its
expected length stops the run. Nothing is overwritten without `--force`.

## File layout

All integers are big-endian.

| Offset | Contents |
|---|---|
| `0x000` | 32-byte header: magic `PSAR` (0x50534152) at 0x00, version (u16 1, u16 4) at 0x04, compression method at 0x08, table size at 0x0c, entry size (30) at 0x10, number of entries at 0x14, block size at 0x18, flags at 0x1c |
| `0x020` | Entries, 30 bytes each, in archive order: MD5 of the whole stored name (16 bytes), the index of the entry's first block in the block list (u32), the original size (40-bit), the start offset (40-bit) |
| ... | The block list: one number per block, 2 bytes each for a block size up to 65536, 3 bytes each for 131072. A number of 0 means a full block stored plain when the size does not fit in the field; an empty file owns one number, 0, meaning nothing |
| ... | Entry 0: the name list, names joined by one line feed, none after the last; name number i belongs to entry i+1. Compressed only if that is shorter |
| ... | The entries' data, each a sequence of blocks; a compressed block is an ordinary zlib stream at level 9 |

Flags: bit 0 (value 1) is ignore case, bit 1 (value 2) is absolute paths. The MD5
of an entry is of the whole stored name without an end mark; with ignore case it
is the MD5 of the upper-case name, and with absolute paths the leading `/` is part
of the MD5. Entry 0 has an MD5 of 16 zero bytes.

A block that does not get shorter under zlib is stored plain; the reader knows it
because the stored length equals the expected length of that block.

## Exit status and errors

| Status | When |
|---|---|
| 0 | Success. |
| 1 | Usage error, or an input/output file that cannot be read or written, or a file that already exists without `--force`. |
| 4 | The archive is not a PSARC file this tool can read, or a name is not safe to extract. |

Messages are `psarc: <reason>`. The reasons for status 4:

- `not a PSARC archive`
- `unsupported compression method <n>; this tool writes and reads zlib only, lzma is refused`
- `entry size <n> is not 30`
- `block size <n> is not supported: the block-list field width is only settled up to 2 MiB`
- `the archive is truncated or its table is inconsistent`
- `entry <n> lies beyond the end of the archive`
- `name <name> is not safe to extract: it climbs out of the target folder`
- `the stored length of block <n> does not match its expected length`