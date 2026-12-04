# GCM commands on the SPU: `<cell/gcm_spu.h>` and `libgcm_spu.a`

An SPU program can build RSX command lists in its local store with the same
`cellGcmSet*` calls, and the same C++ `cell::Gcm` forms, that PPU code uses.
The SPU writes the finished words to main memory itself. The PPU, or a jump
or call in a list the GPU is already running, submits them.

```c
#include <cell/gcm_spu.h>
#include <spu_mfcio.h>

static uint32_t list[1024] __attribute__((aligned(16)));

void build(uint64_t list_ea, uint32_t tag)
{
    CellGcmContextData ctx;
    cellGcmSetupContextData(&ctx, list, sizeof(list), NULL);
    cellGcmSetClearColor(&ctx, 0xff2040c0);
    cellGcmSetClearSurface(&ctx, CELL_GCM_CLEAR_R | CELL_GCM_CLEAR_G | CELL_GCM_CLEAR_B);
    cellGcmSetReturnCommand(&ctx);
    /* put (ctx.current - ctx.begin) words to list_ea, rounded up to 16 bytes */
    mfc_put(list, list_ea, ((ctx.current - ctx.begin) * 4 + 15) & ~15u, tag, 0, 0);
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
}
```

Link with `-lgcm_spu`. SPU builds find the headers in `$PS3DK/spu/include`.

## The context

`cellGcmSetupContextData(ctx, addr, size, callback)` on the SPU:

- `addr` is a local-store address, 4-byte aligned. Use 16-byte alignment
  when you compare or DMA the words, because some writers lay out their
  words according to the pointer's alignment.
- `size` is in bytes. It is rounded down to a multiple of 4 and must be at
  least 8 after rounding. `[addr, addr + size)` must lie inside the 256 KiB
  local store.
- A valid buffer gives `begin = current = addr` and `end = addr + size - 4`.
- Any other input gives an empty context (`begin = current = end = NULL`).
  Every checked writer then goes to the callback, and refuses unless the
  callback installs a buffer.
- Setup writes no command words. The PPU form of the call does not write
  any either. The inline-transfer writers emit their own DMA destination
  before their data.
- `callback` is an ordinary SPU function, or NULL.

## When the buffer is full

When a checked writer does not have room for its command, it does one of
two things:

- it calls `callback(ctx, words)`, which may move `current`/`end` to a new
  buffer and returns 0 when it has made room;
- it refuses: it writes nothing and leaves `current` where it was. It
  refuses when the callback is NULL, returns non-zero, or returns 0 without
  making room.

The `...Unsafe` and `UnsafeInline` forms do not check. The caller must
guarantee the room.

The SPU check never computes `current + words`, so an empty context is safe
to use.

## What is not available on the SPU

The PPU-only parts are left out on the SPU, so calling one in SPU code is a
compile error, not a link error. They are:

- initialisation and IO mapping;
- flips and display buffers;
- tiles and zcull;
- label, report and timestamp addresses;
- the control register;
- `cellGcmFlush`, `cellGcmFinish` and the buffer reset;
- the default command buffer and its callback;
- the forms that use the current context (`gCellGcmCurrentContext`).

`tests/sdk/gcm-spu-excluded.txt` lists them, and
`tests/sdk/gcm-spu-supported.txt` lists everything that is available.

## Ordering

Ordering is the caller's job. libgcm_spu does none of these steps:

- **Local-store order:** the writers store words in program order.
- **DMA completion:** wait for the tag of the put before anything reads the
  list.
- **GPU submission:** a separate step, by the PPU or by a list the GPU is
  running.

## `libgcm_spu_cmd.a` is a different library

`<cell/gcm/gcm_spu_cmd.h>` provides its own `cellGcmSpu*` writer. It
supports a measuring context and an overflow count, and it puts segments
with `cellGcmSpuPutSegment`. Use it for that model. Use `<cell/gcm_spu.h>`
when you want the full `cellGcmSet*` set on the SPU.

# The Inline and UnsafeInline spellings (PPU and SPU)

`<cell/gcm.h>` also provides, for every checked context-taking command
`cellGcm<X>` (generated into `<cell/gcm/gcm_command_inline.h>`):

| Spelling | Calls |
|---|---|
| `cellGcm<X>Inline(ctx, ...)` | `cellGcm<X>(ctx, ...)` |
| `cellGcm<X>UnsafeInline(ctx, ...)` | the UnsafeInline target (below) |
| `cell::Gcm::Inline::cellGcm<X>` | the same functions as `cellGcm<X>` (a using-declaration) |
| `cell::Gcm::UnsafeInline::cellGcm<X>` | the UnsafeInline target |
| `cell::Gcm::Inline::CellGcmContext` | a class with one member per command (no prefix), calling the Inline forms |
| `cell::Gcm::UnsafeInline::CellGcmContext` | the same, calling the UnsafeInline forms |

The **UnsafeInline target** is chosen separately for the PPU and the SPU:

- It is the unchecked `cellGcm<X>Unsafe` when one exists on that side with
  the same return and parameter types.
- Otherwise it is `cellGcm<X>` itself, a *checked fallback*.

A checked fallback is the checked function with all of its behaviour: its
reservation, its callback and its return value. It is not an unchecked
writer. Like any UnsafeInline call, use it only with enough room.

On the PPU, the legacy writers' reservation calls the callback without a
NULL check and does not re-check the room afterwards. The SPU checks both
(see above).

`tests/sdk/gcm-inline-fallbacks.txt` lists the target for every
signature: 127 unchecked, 33 checked fallbacks.

The classes have the layout of `CellGcmContextData`, and their base
converts implicitly. Create real objects of them. Do not cast an arbitrary
`CellGcmContextData *` to a class pointer.

`using namespace cell::Gcm::Inline;` is fine. After
`using namespace cell::Gcm::UnsafeInline;`, an unqualified
`cellGcm<X>(ctx, ...)` call is ambiguous with the global checked function.
Qualify the call instead.
