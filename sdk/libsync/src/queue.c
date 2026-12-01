/*
 * queue.c -- SPU-side cellSyncQueue* runtime.
 *
 * Bounded FIFO ring shared with the PPU firmware.  The descriptor
 * (CellSyncQueue, 32 bytes, 128-byte aligned at ea_queue) starts with the
 * 64-bit control word the firmware uses:
 *
 *   bits 63..56  pop flag   (a pop, peek or clear is in progress)
 *   bits 55..32  next       (slot the next push writes; wraps at depth)
 *   bits 31..24  push flag  (a push or clear is in progress)
 *   bits 23..0   count      (elements, including one being pushed)
 *
 * followed by the element size (+8), depth (+12) and buffer EA (+16).
 *
 * Every operation takes its flag and moves the counters in one
 * reservation (getllar/putllc on the 128-byte line), copies the element on
 * the caller's DMA tag, then clears its flag:
 *
 *   push:  refused while the push flag is set or count + pop flag reaches
 *          depth (a slot being popped is not free yet); writes slot next,
 *          next = next + 1 (0 at depth), count + 1.
 *   pop:   refused while the pop flag is set or count <= push flag (the
 *          element being pushed is not there yet); reads slot
 *          (next + depth - count) % depth, count - 1.
 *   peek:  as pop, count unchanged.
 *   clear: takes the push flag, then the pop flag, then zeroes the word.
 *
 * The blocking forms retry until allowed; the Try forms return
 * CELL_SYNC_ERROR_BUSY when refused, leaving the queue unchanged.  A lost
 * reservation is not a refusal: every form re-reads and tries again, and
 * flag releases always retry.  (Return code, retry and Clear's order as
 * in the platform's SPU library.)
 *
 * Algorithm: Cell BE Handbook, Chapter 19 (MFC Atomic Update Commands).
 */

#include <stdint.h>
#include <string.h>
#include <spu_mfcio.h>
#include <spu_intrinsics.h>
#include <cell/atomic.h>
#include <cell/sync.h>
#include <cellstatus.h>
#include <cell/sync/queue_types.h>

/* 128-byte aligned LS buffers for descriptor reservation + element DMA. */
static uint64_t __attribute__((aligned(128))) lockline[16];
static uint64_t __attribute__((aligned(128))) data_lockline[16];

/* --- helpers: read/write the control word through the lockline --- */

static uint64_t read_head(uint64_t ea_queue)
{
    (void)cellAtomicLockLine64(lockline, ea_queue);
    return lockline[0];
}

static int write_head(uint64_t ea_queue, uint64_t head)
{
    lockline[0] = head;
    return cellAtomicStoreConditional64(lockline, ea_queue, head);
}

/* read immutable descriptor fields from the lockline (after getllar). */
static uint32_t read_depth(void)   { return (uint32_t)lockline[1]; }
static uint32_t read_bsize(void)   { return (uint32_t)(lockline[1] >> 32); }
static uint64_t read_buffer_ea(void) { return lockline[2]; }

/* --- MFC size validation --- */
/* Valid element sizes: 1, 2, 4, 8, 16, or multiples of 16 up to 128. */
static int mfc_legal_size(uint32_t sz)
{
    if (sz == 1 || sz == 2 || sz == 4 || sz == 8 || sz == 16) return 1;
    if (sz <= 128 && (sz & 15) == 0) return 1;
    return 0;
}

/* ================================================================
 * Public API
 * ================================================================ */

int cellSyncQueueInitialize(uint64_t ea, uint64_t ptr_buffer,
                            uint32_t buffer_size, unsigned int depth,
                            unsigned int tag)
{
    if ((ea & 0x7F) != 0 || (ptr_buffer & 0x7F) != 0)
        return CELL_SYNC_ERROR_ALIGN;
    if (tag > 31)
        return CELL_SYNC_ERROR_INVAL;
    if (depth == 0 || depth > 0xFFFFFFu)
        return CELL_SYNC_ERROR_INVAL;
    if (buffer_size > CELL_SYNC_QUEUE_MAX_ELEMENT_SIZE)
        return CELL_SYNC_ERROR_INVAL;
    if (!mfc_legal_size(buffer_size))
        return CELL_SYNC_ERROR_INVAL;

    /* Write the whole descriptor in one reservation round trip: read the
     * line, fill the 32 descriptor bytes, store the line conditionally.
     * The line is read first, so the fields must be written after the
     * read, never staged in the LS buffer before it. */
    do {
        (void)cellAtomicLockLine64(lockline, ea);
        lockline[0] = 0;                 /* head: no locks, empty */
        lockline[1] = (uint64_t)buffer_size << 32 | depth;
        lockline[2] = ptr_buffer;
        lockline[3] = tag;
    } while (!cellAtomicStoreConditional64(lockline, ea, 0));

    return CELL_OK;
}

/* ---- the shared begin / end steps ---------------------------------- */

enum { OP_PUSH, OP_POP, OP_PEEK };

/* Take the operation's flag and move the counters.  On success *slot_ea
 * is the element's EA and *bsize its size.  Returns CELL_OK, or BUSY for
 * a Try form that was refused; a lost store is retried. */
static int queue_begin(uint64_t ea, int op, int blocking,
                       uint64_t *slot_ea, uint32_t *bsize)
{
    for (;;) {
        uint64_t head  = read_head(ea);
        uint8_t  popf  = _cellSyncQueueGetRlock(head);
        uint32_t next  = _cellSyncQueueGetIndex(head);
        uint8_t  pushf = _cellSyncQueueGetWlock(head);
        uint32_t count = _cellSyncQueueGetSize(head);
        uint32_t depth = read_depth();
        uint32_t slot;
        int allowed;

        if (op == OP_PUSH) {
            allowed = !pushf && count + (popf != 0) < depth;
            slot = next;
            if (allowed)
                head = _cellSyncQueueMakeHead(popf, next + 1 != depth ? next + 1 : 0,
                                              1, count + 1);
        } else {
            allowed = !popf && count > (pushf != 0);
            slot = depth ? (next + depth - count) % depth : 0;
            if (allowed)
                head = _cellSyncQueueMakeHead(1, next, pushf,
                                              op == OP_POP ? count - 1 : count);
        }
        if (!allowed) {
            if (blocking)
                continue;
            return CELL_SYNC_ERROR_BUSY;
        }
        *bsize = read_bsize();
        *slot_ea = read_buffer_ea() + (uint64_t)slot * *bsize;
        if (write_head(ea, head))
            return CELL_OK;
    }
}

/* Clear the push flag (push) or the pop flag (pop, peek); always retries. */
static void queue_end(uint64_t ea, int op)
{
    for (;;) {
        uint64_t head = read_head(ea);

        head = _cellSyncQueueMakeHead(op == OP_PUSH ? _cellSyncQueueGetRlock(head) : 0,
                                      _cellSyncQueueGetIndex(head),
                                      op == OP_PUSH ? 0 : _cellSyncQueueGetWlock(head),
                                      _cellSyncQueueGetSize(head));
        if (write_head(ea, head))
            return;
    }
}

static void element_dma(int put, uint64_t slot_ea, uint32_t bsize, unsigned int tag)
{
    if (put)
        mfc_put(data_lockline, slot_ea, bsize, tag, 0, 0);
    else
        mfc_get(data_lockline, slot_ea, bsize, tag, 0, 0);
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
}

static int queue_push(uint64_t ea, const void *buf, unsigned int tag, int blocking)
{
    uint64_t slot_ea;
    uint32_t bsize;
    int rc;

    if (tag > 31)
        return CELL_SYNC_ERROR_INVAL;
    rc = queue_begin(ea, OP_PUSH, blocking, &slot_ea, &bsize);
    if (rc != CELL_OK)
        return rc;
    memcpy(data_lockline, buf, bsize);
    element_dma(1, slot_ea, bsize, tag);
    queue_end(ea, OP_PUSH);
    return CELL_OK;
}

static int queue_pop(uint64_t ea, void *buf, unsigned int tag, int op, int blocking)
{
    uint64_t slot_ea;
    uint32_t bsize;
    int rc;

    if (tag > 31)
        return CELL_SYNC_ERROR_INVAL;
    rc = queue_begin(ea, op, blocking, &slot_ea, &bsize);
    if (rc != CELL_OK)
        return rc;
    element_dma(0, slot_ea, bsize, tag);
    memcpy(buf, data_lockline, bsize);
    queue_end(ea, op);
    return CELL_OK;
}

int cellSyncQueuePush(uint64_t ea, const void *buf, unsigned int tag)
{
    return queue_push(ea, buf, tag, 1);
}

int cellSyncQueueTryPush(uint64_t ea, const void *buf, unsigned int tag)
{
    return queue_push(ea, buf, tag, 0);
}

int cellSyncQueuePop(uint64_t ea, void *buf, unsigned int tag)
{
    return queue_pop(ea, buf, tag, OP_POP, 1);
}

int cellSyncQueueTryPop(uint64_t ea, void *buf, unsigned int tag)
{
    return queue_pop(ea, buf, tag, OP_POP, 0);
}

int cellSyncQueuePeek(uint64_t ea, void *buf, unsigned int tag)
{
    return queue_pop(ea, buf, tag, OP_PEEK, 1);
}

int cellSyncQueueTryPeek(uint64_t ea, void *buf, unsigned int tag)
{
    return queue_pop(ea, buf, tag, OP_PEEK, 0);
}

unsigned int cellSyncQueueSize(uint64_t ea)
{
    return _cellSyncQueueGetSize(read_head(ea));
}

/* Wait out any push (take the push flag), then any pop (take the pop
 * flag), then zero the control word: next, count and both flags. */
int cellSyncQueueClear(uint64_t ea)
{
    uint64_t head;

    for (;;) {
        head = read_head(ea);
        if (_cellSyncQueueGetWlock(head) != 0)
            continue;
        head = _cellSyncQueueMakeHead(_cellSyncQueueGetRlock(head), _cellSyncQueueGetIndex(head),
                                      1, _cellSyncQueueGetSize(head));
        if (write_head(ea, head))
            break;
    }
    for (;;) {
        head = read_head(ea);
        if (_cellSyncQueueGetRlock(head) != 0)
            continue;
        head = _cellSyncQueueMakeHead(1, _cellSyncQueueGetIndex(head),
                                      _cellSyncQueueGetWlock(head), _cellSyncQueueGetSize(head));
        if (write_head(ea, head))
            break;
    }
    for (;;) {
        (void)read_head(ea);
        if (write_head(ea, 0))
            return CELL_OK;
    }
}
