/* barrier.c -- SPU-side cellSyncBarrier* runtime.
 *
 * The barrier is the 32-bit word the PPU firmware uses (CellSyncBarrier):
 * value in the high half, the party count in the low half, so one barrier
 * can be shared by PPU and SPU threads.
 *
 *   Notify  (arrive):  refused while bit 15 of value is set (the previous
 *                      round is still being waited out); otherwise value
 *                      is incremented, and the arrival that makes it equal
 *                      to count sets bit 15.
 *   Wait    (leave):   refused until bit 15 is set; otherwise value is
 *                      decremented, and the waiter that brings it to
 *                      0x8000 clears it to 0, which re-arms the barrier.
 *
 * Notify and Wait retry until they are allowed; the Try forms make one
 * attempt and return CELL_SYNC_ERROR_BUSY when refused, as the platform's
 * SPU library does.  A lost reservation is not a refusal: every form
 * re-reads and tries again.
 *
 * The word is handled as an integer (high half = value) rather than
 * through the union's fields, so the same code is right on a host build.
 */

#include <stdint.h>
#include <cell/atomic.h>
#include <cell/sync.h>
#include <cellstatus.h>
#include <cell/sync/barrier_types.h>

/* 128-byte aligned LS buffer for MFC reservation operations. */
static uint32_t __attribute__((aligned(128))) lockline[32];

#define BARRIER_VALUE(w)    ((uint16_t)((w) >> 16))
#define BARRIER_COUNT(w)    ((uint16_t)(w))
#define BARRIER_WORD(v, c)  ((uint32_t)(uint16_t)(v) << 16 | (uint16_t)(c))
#define BARRIER_RELEASED    0x8000u

/* One arrival; 0 when refused (the previous round is still waited out). */
static int try_notify(uint32_t *w)
{
    uint32_t value = BARRIER_VALUE(*w), count = BARRIER_COUNT(*w);

    if (value & BARRIER_RELEASED)
        return 0;
    value = (value + 1) & 0xffffu;
    if (value == count)
        value |= BARRIER_RELEASED;
    *w = BARRIER_WORD(value, count);
    return 1;
}

/* One departure; 0 when refused (not every party has arrived yet). */
static int try_wait(uint32_t *w)
{
    uint32_t value = BARRIER_VALUE(*w), count = BARRIER_COUNT(*w);

    if (!(value & BARRIER_RELEASED))
        return 0;
    value = (value - 1) & 0xffffu;
    if (value == BARRIER_RELEASED)
        value = 0;
    *w = BARRIER_WORD(value, count);
    return 1;
}

/* Apply OP until it is allowed and stored (blocking) or once (try). */
static int barrier_op(uint64_t ea, int (*op)(uint32_t *), int blocking)
{
    uint32_t w;

    for (;;) {
        w = cellAtomicLockLine32(lockline, ea);
        if (!op(&w)) {
            if (blocking)
                continue;
            return CELL_SYNC_ERROR_BUSY;
        }
        if (cellAtomicStoreConditional32(lockline, ea, w))
            return CELL_OK;
    }
}

int cellSyncBarrierInitialize(uint64_t ea, uint16_t count, unsigned int tag)
{
    (void)tag;

    /* A barrier needs between 1 and 32767 participants. */
    if (count == 0 || count > 0x7fff)
        return CELL_SYNC_ERROR_INVAL;
    if (ea & 3)
        return CELL_SYNC_ERROR_ALIGN;

    cellAtomicStore32(lockline, ea, BARRIER_WORD(0, count));
    return CELL_OK;
}

int cellSyncBarrierNotify(uint64_t ea)
{
    return barrier_op(ea, try_notify, 1);
}

int cellSyncBarrierTryNotify(uint64_t ea)
{
    return barrier_op(ea, try_notify, 0);
}

int cellSyncBarrierWait(uint64_t ea)
{
    return barrier_op(ea, try_wait, 1);
}

int cellSyncBarrierTryWait(uint64_t ea)
{
    return barrier_op(ea, try_wait, 0);
}
