# POSIX memory mapping (`sys/mman.h`)

`#include <sys/mman.h>`, in `librt` (linked by default). PPU only.

lv2 gives a process user memory in 64 KiB or 1 MiB pages, but it cannot map
files and has no per-page protection for user memory. `sys/mman.h` provides
the part of POSIX memory mapping that lv2 can honour. Calls it cannot honour
fail with an error instead of appearing to work.

## What works

```c
void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
...
munmap(p, len);
```

- **`mmap`** with `MAP_ANON` (`MAP_ANONYMOUS`) and exactly one of
  `MAP_PRIVATE` or `MAP_SHARED` (one process, so the two behave the same),
  and `fd` -1. The length is rounded up to whole 64 KiB pages and taken from
  lv2 with `sys_memory_allocate`. The mapping starts on a 64 KiB boundary and
  reads as zero. The address argument is only a hint, and lv2 chooses the
  address. The memory is always readable and writable: `PROT_READ`,
  `PROT_WRITE` or both are accepted.
- **`munmap`** frees a whole mapping. Pass the address `mmap` returned and
  the same length, or any length that rounds to the same number of pages.
  The pages go back to lv2 at once.
- **`mprotect`** with `PROT_READ | PROT_WRITE` on mapped memory succeeds and
  changes nothing.
- **`msync`**, **`madvise`** and **`posix_madvise`** succeed on mapped
  memory and do nothing: there is no file behind the memory, and the advice
  is not used.
- **`mlock`**, **`munlock`**, **`mlockall`** and **`munlockall`** succeed: lv2
  never pages user memory out, so all of it is always locked.

## What is refused

| Request | Result |
|---|---|
| a file mapping (no `MAP_ANON`) | `MAP_FAILED`, `ENODEV` |
| `fd` other than -1 with `MAP_ANON` | `MAP_FAILED`, `EINVAL` |
| `MAP_FIXED` | `MAP_FAILED`, `ENOTSUP` |
| `PROT_NONE` or `PROT_EXEC` | `MAP_FAILED`, `ENOTSUP` |
| neither or both of `MAP_SHARED` and `MAP_PRIVATE`, unknown flags or protection bits | `MAP_FAILED`, `EINVAL` |
| a length of 0 | `MAP_FAILED`, `EINVAL` |
| no memory left, a length over 4 GiB, or `MAP_MAX_MAPPINGS` (256) mappings already live | `MAP_FAILED`, `ENOMEM` |
| `munmap` of part of a mapping, an address `mmap` did not return, or a mapping already freed | -1, `EINVAL` |
| `mprotect` to anything but `PROT_READ \| PROT_WRITE` | -1, `ENOTSUP` (it could not be enforced) |
| `mprotect`, `msync`, `madvise` on a range that is not inside one mapping | -1, `ENOMEM` (`posix_madvise` returns `ENOMEM`) |
| `mprotect` or `msync` with an address that is not on a 64 KiB boundary | -1, `EINVAL` |

## Costs

- Each mapping takes at least 64 KiB of lv2 user memory, the same memory the
  heap and `sys_memory_allocate` draw from. Many small mappings waste memory.
  Use `malloc` for small blocks.
- `mmap` zero-fills the pages, so mapping 16 MiB writes 16 MiB.
- Mapping and unmapping are system calls. Reuse mappings in tight loops.

## When to use it

Use it for code being ported that allocates large blocks with `mmap`, such as
allocators, arenas and loaders. That code then builds unchanged. Native code
can call `sys_memory_allocate` directly and choose 1 MiB pages, which are
faster to address.

Leave it off for code that depends on file mappings, guard pages
(`PROT_NONE`), or executable memory. That code needs a different approach on
lv2, and the refusals above tell you where.

## Sample

`samples/lv2/hello-ppu-mman` maps 1 MiB + 1 byte and checks that it is
zero-filled and 64 KiB aligned, that it keeps what is written, and that lv2's
free user memory drops by exactly 17 pages and comes back after `munmap`. It
also checks each refusal above, and eight mappings at once freed out of
order. It prints `MMAN_OK`.
