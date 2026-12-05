/*
 * sdk/libdbg/src/dbg_core.h - the validation and stack-walk core of
 * libdbg.a, shared by the target library (dbg_stack.c) and the host test
 * (tests/sdk/libdbg-walk-test.sh), which compiles this same code and walks
 * synthetic chains in memory.
 *
 * A chain starts at frame F0 (the frame of the function that called the
 * library).  Frame k+1 is the one F_k's back chain (doubleword at +0) points
 * to; each reached frame contributes the return address in its link-register
 * save slot (doubleword at +16).  The walk stops at a zero back chain or after
 * DBG_FRAME_BOUND reached frames (skipped ones included); frame
 * DBG_FRAME_BOUND+1 is never read.  Every load is a byte copy, so a
 * misaligned (but readable) link is followed without undefined behaviour.
 *
 * DBG_ENTRY_T is the entry type: uintptr_t on the target (ILP32 keeps the
 * low 32 bits of the saved value, LP64 all 64); the host test builds this
 * file once with uint32_t and once with uint64_t entries.
 */
#ifndef PS3TC_LIBDBG_CORE_H
#define PS3TC_LIBDBG_CORE_H

#include <stdint.h>
#include <string.h>

#ifndef DBG_ENTRY_T
#define DBG_ENTRY_T uintptr_t
#endif

#define DBG_EINVAL ((int)0x80510002)
#define DBG_EABORT ((int)0x8051000c)
#define DBG_ENULL  ((int)0x8051000e)
#define DBG_FRAME_BOUND 1024u

static inline uint64_t dbg_load64(uintptr_t address)
{
    uint64_t v;
    memcpy(&v, (const void *)address, sizeof v);
    return v;
}

/* Every load of the walk goes through DBG_LOAD64 (the host test substitutes a
 * recording loader to prove which addresses the walk reads). */
#ifndef DBG_LOAD64
#define DBG_LOAD64(address) dbg_load64(address)
#endif

/* Count the frames reachable from f0. */
static inline int dbg_count_from(uintptr_t f0, uint32_t *count)
{
    if (!count)
        return DBG_ENULL;
    uintptr_t frame = f0;
    uint32_t reached = 0;
    for (;;) {
        uint64_t next = DBG_LOAD64(frame);
        if (next == 0)
            break;
        if (reached == DBG_FRAME_BOUND) {    /* the chain goes on past the bound */
            *count = 0xffffffffu;
            return DBG_EABORT;
        }
        frame = (uintptr_t)next;
        ++reached;
    }
    if (reached < 2) {                       /* too short to walk */
        *count = 0;
        return DBG_EABORT;
    }
    *count = reached;
    return 0;
}

/* Write the return addresses reachable from f0. */
static inline int dbg_trace_from(uintptr_t f0, uint32_t skip, uint32_t number,
                                 DBG_ENTRY_T *backtrace, const uint64_t *option)
{
    if (!backtrace)
        return DBG_ENULL;
    if (option)
        return DBG_EINVAL;
    if ((uint64_t)skip + number >= 0xffffffffull)
        return DBG_EINVAL;
    /* a chain that does not reach two frames is too short: nothing written */
    uint64_t first = DBG_LOAD64(f0);
    if (first == 0 || DBG_LOAD64((uintptr_t)first) == 0)
        return DBG_EABORT;
    /* skip = 0 with number = 0 writes one entry */
    uint32_t limit = (number == 0 && skip == 0) ? 1u : number;
    uintptr_t frame = f0;
    uint32_t reached = 0, written = 0;
    while (written < limit) {
        uint64_t next = DBG_LOAD64(frame);
        if (next == 0 || reached == DBG_FRAME_BOUND)
            break;                           /* end of chain, or the bound: rc 0 */
        frame = (uintptr_t)next;
        if (reached >= skip)
            backtrace[written++] = (DBG_ENTRY_T)DBG_LOAD64(frame + 16);
        ++reached;
    }
    return 0;
}

#endif /* PS3TC_LIBDBG_CORE_H */
