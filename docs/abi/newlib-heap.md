# The PPU newlib heap

The heap that newlib `malloc` and C++ `new` use **grows on demand**. At
start-up the runtime reserves address space for it (a
`sys_mmapper_allocate_address` reservation, before application constructors
run) but takes no memory. As `malloc` needs more, the heap allocates memory in
whole pages and maps it at the top of the region already mapped, so the heap
stays contiguous. It grows until the user memory runs out, or up to a limit
the application sets. This does not configure SPU memory.

- **Page size.** The pages are the process's malloc page size: the
  `malloc_pagesize` field of the application's process parameters
  (`SYS_PROCESS_PARAM`). `SYS_PROCESS_PARAM` asks for 1 MiB pages; a record
  that asks for 64 KiB (`SYS_PROCESS_PARAM_MALLOC_PAGE_SIZE_64K`) gets 64 KiB
  pages; an application without process parameters gets 1 MiB pages.
- **Freed memory stays with the heap.** When `malloc` lowers the break, the
  pages stay mapped and later growth reuses them; memory is not returned to
  the system while the process runs.
- **Memory available to other allocations.** Memory the heap has not grown
  into is available to other Lv-2 allocations (`sys_memory_allocate`, RSX
  mappings, containers). Once the heap has taken memory it keeps it, so a
  program that needs large blocks outside the heap should allocate them early
  or limit the heap.
- **SPU access.** The reservation allows access from PPU threads, SPU threads
  and raw SPUs, so heap buffers can be DMA sources and targets.

## Limiting the heap

Put one definition at global scope in a C or C++ application source file:

```c
#include <sys/process.h>
PS3TC_HEAP_SIZE(UINT64_C(128) * 1024 * 1024);
```

The macro is also available from the lightweight `<sys/heap_config.h>`.
It sets an **upper limit** in bytes; memory is still taken only as the heap
grows. The argument is a constant size represented by `uint64_t` in both PPU
data models. It rounds **up** to a whole number of mebibytes: 1,048,577
allows 2,097,152 bytes. Zero, rounding overflow and sizes beyond the address
range fail at startup. A limit larger than the memory available is accepted;
the heap then stops when the memory runs out.

There must be exactly one application definition. It supplies a strong
`__ps3tc_heap_size` symbol over the runtime's weak default (no limit).
Ordinary object files need no additional linker flag. If the definition is
inside a static library, force that member to be extracted at the final
application link:

```text
-Wl,-u,__ps3tc_heap_config_anchor
```

Without the anchor, a linker need not extract an archive member merely to
replace an existing weak definition. The same interface works with LTO;
do not provide another definition through a separate build-system policy.

## Diagnostics

Startup failure writes one line to TTY channel 2 and terminates the process
with status 1, for example:

```text
PS3TC heap: startup failure requested=0 rounded=0 error=0x00000016 reason=invalid-size
```

It reports the requested and rounded byte counts, an error code in
hexadecimal and a reason: `invalid-size`, `size-out-of-range`,
`address-reservation` (the error is the Lv-2 code) or `address-overflow`.
Application constructors do not run after this failure.

When the heap first refuses to grow, `sbrk` returns `ENOMEM` and writes a
line such as:

```text
PS3TC heap: exhausted increment=16777216 break=201326592 mapped=201326592 capacity=268435456 reason=memory error=0x80010004
```

`break` is the byte offset of the break from the heap base, `mapped` the bytes
mapped so far and `capacity` the limit. `reason=limit` means the
`PS3TC_HEAP_SIZE` limit was reached; `reason=memory` means the system refused
more memory (the error is its code). The line is emitted at most once per
process, even if malloc retries or later frees memory. Both diagnostic paths
use a static buffer and the direct Lv-2 TTY syscall, with no `malloc`, stdio,
or POSIX `write` calls. TTY delivery itself is best effort.

## Querying the limit

`uint64_t __ps3tc_heap_capacity(void)` (declared in `<sys/heap_config.h>`)
returns the heap's limit in bytes: the `PS3TC_HEAP_SIZE` request rounded up to
whole mebibytes, or the size of the address reservation (256 MiB) when the
application sets no limit. It returns 0 until the heap is ready (the heap
constructor, priority 83). Runtimes older than this query do not define it;
declare it weak to detect them, because the address is then null:

```c
extern uint64_t __ps3tc_heap_capacity(void) __attribute__((weak));
if (&__ps3tc_heap_capacity && __ps3tc_heap_capacity() < wanted) { /* ... */ }
```

The free user memory, `sys_memory_get_user_memory_size`, shows how much the
heap has taken so far.

## Tests

`tests/sdk/librt-heap-test.sh` runs the production `sbrk.c` against mocked
Lv-2 calls on the host: no memory at start, growth in whole pages mapped
contiguously, pages kept when the break drops, the limit and out-of-memory
refusals with their one-time diagnostics, 64 KiB pages from the process
parameters, a refused mapping, the startup refusals, extreme increments, C/C++
definitions, LTO and archive extraction, plus the query and its weak control.
`tests/sdk/librt-heap-capacity-link-test.sh` checks both ABIs of a built librt
(and an older runtime, for the null weak address).
