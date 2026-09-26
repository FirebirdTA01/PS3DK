/* sync-barrier (SPU side): one phase on a barrier the PPU initialised
 * through the firmware.
 *
 * args: barrier EA, phase, unused, result block EA.
 *   phase 1: Notify                         (the SPU arrives)
 *   phase 2: TryWait must succeed           (last waiter out of round 1)
 *   phase 3: TryWait must be AGAIN, then TryNotify   (round 2 has begun)
 *   every phase: values[0] = the barrier word after the phase
 */
#include "common.h"

int main(uint64_t barrier, uint64_t phase, uint64_t unused, uint64_t ea_result)
{
    (void)unused;
    if (phase == 1) {
        CHECK(1, cellSyncBarrierNotify(barrier) == CELL_OK);
    } else if (phase == 2) {
        CHECK(2, cellSyncBarrierTryWait(barrier) == CELL_OK);
    } else if (phase == 3) {
        CHECK(3, cellSyncBarrierTryWait(barrier) == CELL_SYNC_ERROR_AGAIN);
        CHECK(4, cellSyncBarrierTryNotify(barrier) == CELL_OK);
    }
    row_result[0] = row_get32(barrier);
    row_finish(ea_result);
    return 0;
}
