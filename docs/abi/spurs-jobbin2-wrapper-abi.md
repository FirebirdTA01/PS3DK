# SPURS jobbin2 wrapper and jobheader ABI

This document specifies the jobbin2 artifact emitted for SPURS job-queue SPU
workloads.  The artifact is stored in a PPU relocatable object as two sections:

This document covers `--format=jobbin2`.  For `--format=elf` (hard-stripped
ELF embed), see [spu-elf-embed.md](spu-elf-embed.md).  For `--format=binary`
(flat LS image embed), see
[spu-elf-binary-embed.md](spu-elf-binary-embed.md).

- `.spu_image`: a jobbin2 wrapper blob.  The first `0x100` bytes are an
  ELF32/SPU wrapper prefix.  The SPU local-store image starts at blob offset
  `0x100`.
- `.spu_image.jobheader`: a `0x30`-byte `CellSpursJobHeader` template.  The
  template initializes the fields the PPU queues with each job descriptor;
  descriptor alignment padding is not serialized.

A jobbin2 encoder derives the SPU local-store image from the linked SPU ELF's
`PT_LOAD` segments, applies the JQ runtime metadata patches specified below,
and embeds the patched image at `blob + 0x100`.

This document covers the job-queue with-CRT form (`e_flags = 2`), whose runtime
stub carries the `JOBCRT Ver13` marker.  The flat `JOBBIN` job-chain form
(`e_flags = 1`) uses a different image path and may carry the `bin2` convention
specified in [spurs-job-entry-point.md](spurs-job-entry-point.md).  One
important asymmetry: the `e_flags = 1` runtime stub emits the `bin2` validator
slot at link time, while the `e_flags = 2` jobbin2 path supplies that slot
during wrapper encoding.

## SPU Input Requirements

The linked SPU ELF must satisfy:

- ELF32, big-endian, `EM_SPU`, `ET_EXEC`.
- `e_entry` is nonzero and equals `_start`.
- `e_flags` is a supported SPURS job value.  For job-queue workloads this is
  `2`, the with-CRT job form.
- `PT_LOAD` segments use `p_vaddr == p_paddr` and describe the local-store
  addresses to materialize.
- The materialized image contains `.SpuGUID` at LS `0`.
- The materialized image contains the `JOBCRT Ver13` marker defined by
  `libspurs_jq`'s `job_start_w_crt` entry stub: bytes
  `4a 4f 42 43 52 54 20 56 65 72 31 33` at LS offset `0x30`.  Encoders must
  not synthesize this marker; it comes from the linked SPU runtime.
- `__bss_start` and `_end` define the LS extent; the extent must be
  16-byte aligned.

## Local-Store Image

The encoder first creates a zero-filled byte array with length:

```text
ls_size = align16(max(p_paddr + p_memsz) across PT_LOAD segments)
```

For each `PT_LOAD`, it copies `p_filesz` bytes from the SPU ELF to
`image[p_paddr..p_paddr+p_filesz]` and leaves `p_memsz - p_filesz` as zero
fill.

The embedded image ends with the file part of the writable segment:

```text
base      = lowest p_vaddr of the PT_LOAD segments
file_size = align16(data.p_vaddr + data.p_filesz) - base
zero_size = ls_size - base - file_size
```

The zero memory (`.bss`) is not stored.  Its size is stored instead, in the
image and in the job header, and the job manager keeps that much local store
free behind the image.  A job has one writable segment at most, and it is the
last one; the encoder refuses other shapes.

## Runtime Metadata

The encoder writes these bytes into the image before it embeds it at blob
offset `0x100`.  Offsets count from the start of the image.

| Offset | Bytes | Value | Jobs | Purpose |
|---:|---:|---|---|---|
| `0x20..0x23` | 4 | `62 69 6e 32` (`bin2`) | `e_flags = 2`; `e_flags = 1` only if the slot is zero | The JM2 dispatcher rejects the descriptor unless this slot is `BIN2` or `bin2`. |
| `0x2e..0x2f` | 2 | `zero_size / 16` | both | The zero memory behind the image. |
| `0x50..0x5b` | 12 | `data.p_vaddr`, `data.p_filesz`, `0xffffffff` | `e_flags = 2` | List of the writable segments (address, size), closed by -1. |

## jobbin2 Blob Layout

| Offset | Size | Source | Significance |
|---:|---:|---|---|
| `0x000..0x033` | `0x34` | ELF32 header | Diagnostic/helper-visible.  Identifies the wrapper as ELF32/SPU and points at the program headers. |
| `0x034..0x093` | `0x60` | Three ELF32 program headers | Diagnostic/helper-visible.  Describes the payload and optional note data inside the blob. |
| `0x094..0x0ff` | `0x6c` | Zero padding | Must be zero. |
| `0x100..0x100+file_size` | `file_size` | Patched SPU LS image without its zero memory | Runtime-significant.  `CellSpursJobHeader.eaBinary` points here, not at blob offset `0`. |
| after `0x100+file_size` | variable | Optional diagnostic data | Data such as `.note.spu_name` may be present in `.spu_image` but is excluded from `sizeBinary`. |
| section tail | variable | Alignment padding | Not part of any symbol size and not runtime-significant. |

## ELF32 Wrapper Header Fields

All integer fields are big-endian.

| Field | Value |
|---|---|
| `e_ident[0..3]` | `0x7f 'E' 'L' 'F'` |
| `EI_CLASS` | `ELFCLASS32` |
| `EI_DATA` | `ELFDATA2MSB` |
| `EI_VERSION` | `EV_CURRENT` |
| ABI/padding bytes | Zero |
| `e_type` | `ET_EXEC` |
| `e_machine` | `EM_SPU` |
| `e_version` | `EV_CURRENT` |
| `e_entry` | Input SPU ELF `e_entry`; must equal `_start` |
| `e_phoff` | `0x34` |
| `e_shoff` | `0` in the embedded `.spu_image` wrapper.  A standalone diagnostic sidecar may carry section headers; they are not part of the runtime contract. |
| `e_flags` | Input SPU ELF `e_flags` |
| `e_ehsize` | `0x34` |
| `e_phentsize` | `0x20` |
| `e_phnum` | `3` |
| `e_shentsize` | `0x28` |
| `e_shnum` | `0` in the embedded `.spu_image` wrapper |
| `e_shstrndx` | `0` in the embedded `.spu_image` wrapper |

## Program Headers

The wrapper emits three ELF32 program headers.

### Runtime Image LOAD

- `p_type = PT_LOAD`
- `p_offset = 0x100`
- `p_vaddr = p_paddr = base`
- `p_filesz = p_memsz = data.p_vaddr - base`
- `p_flags = PF_R | PF_X`
- `p_align = 0x80`

This is everything in front of the writable segment.  `jobheader.eaBinary` and
`sizeBinary` cover this range and the file part of the data segment.

### Data LOAD Descriptor

- `p_type = PT_LOAD`
- `p_offset = 0x100 + data_paddr - base`
- `p_vaddr = data_paddr`
- `p_paddr = data_paddr`
- `p_filesz` and `p_memsz` mirror the input data `PT_LOAD` when present; zero
  is valid for JQ workloads with no materialized data segment.
- `p_flags = PF_R | PF_W`
- `p_align = 0x80`

This header preserves the SPU ELF's data-segment metadata for helper tooling.
`cellSpursJobHeaderSetJobbin2Param` takes the zero memory from this header
(`p_memsz - p_filesz`).

### NOTE Descriptor

- `p_type = PT_NOTE`
- `p_offset = note blob offset when a note is emitted`, normally
  `0x100 + file_size`
- `p_vaddr` and `p_paddr` are the note LS address from the input note placement
  when present.
- `p_filesz = note byte length`
- `p_memsz = 0`
- `p_flags = PF_R`
- `p_align = 0x10`

Note data is diagnostic and not included in `sizeBinary`.

## `.scespuversion` and `.debug_scespuversion`

These sections are not required by the jobbin2 runtime contract.  They are not
referenced by the jobheader relocation, are not included in the runtime LS image
range, and are not needed for CMake's section extraction path.  A independent
encoder should omit them unless a later consumer proves a concrete need.  The
tracked ABI is `.spu_image` plus `.spu_image.jobheader` plus the
symbols/relocation described below.

## PPU Object Contract

The PPU object must be ELF64/PowerPC relocatable and expose:

- `.spu_image`, alloc/read-only data, `0x80` alignment.
- `.spu_image.jobheader`, alloc/read-only data, `0x10` alignment, with
  relocation support.
- Global symbols:
  - `_binary_<name>_jobbin2_start`: object symbol at `.spu_image + 0`, size
    equal to the meaningful blob byte count, excluding trailing section
    padding.
  - `_binary_<name>_jobbin2_end`: `.spu_image + meaningful_blob_byte_count`.
  - `_binary_<name>_jobbin2_size`: ABS value equal to the meaningful blob byte
    count.
  - `_binary_<name>_jobbin2_jobheader`: object symbol at
    `.spu_image.jobheader + 0`, size `0x30`.

The meaningful blob byte count is `0x100 + ls_size` plus any diagnostic note
bytes included before the blob end.  It excludes alignment padding added only to
satisfy `.spu_image` section alignment.

## Jobheader Template

The jobheader template is exactly `0x30` bytes.  It serializes the named fields
of `CellSpursJobHeader` through `jobType/reserved3`.  The public C type has
`sizeof(CellSpursJobHeader) == 0x40` because the structure has 16-byte
alignment; bytes `0x30..0x3f` are tail padding, not header fields, and are not
serialized in `.spu_image.jobheader`.

Consumers should copy the `0x30`-byte template into a zero-initialized
`CellSpursJobHeader` or `CellSpursJob*` descriptor.  The tail padding in the
public C object must not carry semantic data.

Template fields, all big-endian:

| Offset | Field | Value |
|---:|---|---|
| `0x00` | `eaBinary` high word | `zero_size / 16`: for a `BINARY2` job this word is not part of the address.  Add the address of the blob to `eaBinary`; assigning the whole field loses the zero memory. |
| `0x04` | `eaBinary` low word | Template addend for the runtime payload address.  In a direct-linked `.ppu.o`, this word carries an `R_PPC64_ADDR32` relocation against `_binary_<name>_jobbin2_start + 0x100`.  In an extracted raw sidecar, the word value is `0x100`; PPU code adds the actual blob EA at runtime. |
| `0x08` | `sizeBinary` | `file_size` in 16-byte units.  Covers the LS image starting at `blob + 0x100` and excludes the prefix, note data, and section padding. |
| `0x0a` | `sizeDmaList` | Initial DMA-list size; zero for the current JQ wrapper output. |
| `0x0c` | `eaHighInput` | Zero unless the job descriptor uses high EA input-list state. |
| `0x10` | `useInOutBuffer` | Zero for input-buffer mode. |
| `0x14` | `sizeInOrInOut` | Zero in the template; per-job code may fill it. |
| `0x18` | `sizeOut` | Zero in the template; per-job code may fill it. |
| `0x1c` | `sizeStack` | Zero in the template; JQ runtime derives stack handling from the wrapped job metadata. |
| `0x1e` | `sizeScratch/sizeHeap` | Zero in the template. |
| `0x20` | `eaHighCache` | Zero in the template. |
| `0x24` | `sizeCacheDmaList` | Zero in the template. |
| `0x28` | `idJob/reserved2` | Zero in the template. |
| `0x2c` | `jobType` | `CELL_SPURS_JOB_TYPE_BINARY2` (`4`). |
| `0x2d..0x2f` | `reserved3` | Zero. |

## Relocation

The PPU object carries one relocation for direct object consumers:

- Section: `.spu_image.jobheader`
- Offset: `0x04`
- Type: `R_PPC64_ADDR32`
- Symbol: `_binary_<name>_jobbin2_start`
- Addend: `0x100`

This relocation fills the low word of the big-endian `u64 eaBinary`.  The high
word holds the zero memory.  Raw sidecar extraction
strips the relocation, leaving the `0x100` addend as data.

## Example

A job with text up to `0x4c0`, data at `0x500` (`0x30` bytes in the file) and
zero memory up to `0xaf0` has `file_size = 0x530` and `zero_size = 0x5c0`.  Its
job header starts with `0000005c 00000100 0053`, its image has `005c` at `0x2e`
and `00000500 00000030 ffffffff` at `0x50`.

## Coverage

This specification covers jobs with startup code (`e_flags = 2`) and without
(`e_flags = 1`) that have one writable segment at most.
