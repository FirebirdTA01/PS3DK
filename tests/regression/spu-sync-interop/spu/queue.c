/* sync-queue (SPU side): one phase on a queue the PPU initialised through
 * the firmware.  Elements are 16 bytes; word 0 carries the value.
 *
 * args: queue EA, phase, unused, result block EA.
 *   phase 1: push 1, 2, 3                    (fills the depth-3 queue)
 *   phase 2: pop three -> values[1..3]
 *   every phase: values[0] = the queue's first 64-bit control word
 */
#include "common.h"

static uint32_t element[4] __attribute__((aligned(128)));

int main(uint64_t queue, uint64_t phase, uint64_t unused, uint64_t ea_result)
{
    static uint64_t control[2] __attribute__((aligned(16)));
    uint32_t i;

    (void)unused;
    if (phase == 1) {
        for (i = 1; i <= 3; ++i) {
            element[0] = i;
            CHECK((int)i, cellSyncQueuePush(queue, element, ROW_TAG) == CELL_OK);
        }
    } else if (phase == 2) {
        for (i = 1; i <= 3; ++i) {
            element[0] = 0;
            CHECK(10 + (int)i, cellSyncQueuePop(queue, element, ROW_TAG) == CELL_OK);
            row_result[i] = element[0];
        }
    }
    row_get(control, queue, sizeof(control));
    row_result[0] = control[0];
    row_finish(ea_result);
    return 0;
}
