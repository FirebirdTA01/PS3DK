# libdbg: PPU stack back traces

`<cell/dbg.h>` and `libdbg.a` (PPU, ILP32 and LP64) report the return
addresses on the calling thread's stack.

```c
#include <cell/dbg.h>

uint32_t n;
if (cellDbgPpuThreadCountStackFrames(&n) == 0) {
    uintptr_t trace[64];
    uint32_t want = n < 64 ? n : 64;   /* entries requested: at most 64 */
    if (cellDbgPpuThreadGetStackBackTrace(0, want, trace, NULL) == 0) {
        /* trace[0] is the caller's own return address; trace[want-1] is the
           outermost frame only when want == n (no truncation) */
    }
}
```

Link with `-ldbg`.

## What the calls return

- Entries are return addresses, innermost first. `trace[0]` is the return
  address of the function that called the library.
- The walk starts at the calling function's frame, follows each frame's back
  chain, and takes the return address saved in the frame it reaches. It stops
  at a zero back chain.
- Called from the same function, the count equals the number of entries the
  trace writes.
- `skip` leaves out the first entries. `number` is the most entries written; a
  shorter remainder is not an error.
- ILP32 entries are the low 32 bits of each saved address; LP64 entries are
  the full 64 bits.

## Errors

| Call | Result |
|---|---|
| `count` or `backtrace` NULL | `CELL_DBG_ENULL`, checked first; nothing written |
| `option` not NULL | `CELL_DBG_EINVAL`; nothing written |
| `skip + number` reaches `0xFFFFFFFF` | `CELL_DBG_EINVAL`; nothing written |
| chain too short to walk (fewer than two frames) | `CELL_DBG_EABORT`; the count is set to 0, the trace writes nothing |
| count: walk reaches 1024 frames with the chain still going | `CELL_DBG_EABORT`; the count is set to `0xFFFFFFFF` |

Two details callers must allow for:

- `skip = 0, number = 0` writes **one** entry, so `backtrace` needs room for one
  entry even then. With `skip >= 1`, `number = 0` writes nothing.
- The trace stops after 1024 frames in total (skipped frames included) and
  returns success with the entries written so far. This bound is this
  library's own guarantee that every call ends, for example on a cyclic chain.

## Preconditions

Not checked by the library:

- Every frame the walk reaches must be readable memory. On a normal thread
  stack this holds. A corrupt chain that points at unmapped memory faults;
  the 1024-frame bound guarantees only that the walk ends.
- `count` points to one writable `uint32_t`; `backtrace` has room for `number`
  entries (and one when `skip` and `number` are both 0).

## Tests

- `tests/sdk/libdbg-walk-test.sh` (host, CI): the library's own walk core on
  synthetic chains - every argument rule, the zero-number entry, short chains,
  the bound at 1023, 1024 and 1025 frames, skip across the bound, cycles,
  backward and misaligned links, and both entry widths - plus eight mutant cores
  (including two that read past the bound and one late write on an error path) that must fail.
- `tests/regression/dbg-backtrace` (target, both ABIs): ordinary calls on the
  real stack - entry 0 equals the caller's return address, the count equals the
  trace length, three nesting levels add three frames - and the argument
  errors.
