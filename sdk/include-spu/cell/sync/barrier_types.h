/* cell/sync/barrier_types.h -- CellSyncBarrier type layout.
 *
 * The 32-bit word shared with the PPU firmware, with the PPU header's
 * field names: count at +0 (arrivals so far; bit 15 set once every party
 * has arrived, while the waiters count it back down) and total_count at +2
 * (the number of parties).  Instances live at an EA and are manipulated by
 * the cellSyncBarrier* functions via MFC atomics.
 */
#ifndef __CELL_SYNC_BARRIER_TYPES_H_SPU__
#define __CELL_SYNC_BARRIER_TYPES_H_SPU__

#include <stdint.h>

typedef union {
    struct {
        uint16_t count;
        uint16_t total_count;
    };
    uint32_t uint_val;
} CellSyncBarrier;

#endif /* __CELL_SYNC_BARRIER_TYPES_H_SPU__ */
