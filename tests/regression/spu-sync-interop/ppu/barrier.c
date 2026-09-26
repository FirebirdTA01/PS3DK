/* sync-barrier: a two-party barrier (PPU + one SPU) initialised by the PPU
 * firmware and used from both sides for two rounds.
 *
 * The firmware word is { value, count }: value counts arrivals and takes
 * bit 15 when the last party arrives; waiters then count it back down,
 * and the last one out returns it to 0, which re-arms the barrier.
 *
 *   PPU  Initialize(2)                       word 0x00000002
 *   SPU  Notify                              word 0x00010002
 *   PPU  Notify (last arrival), TryWait      word 0x80010002
 *   SPU  TryWait (last waiter out)           word 0x00000002
 *   SPU  TryWait -> AGAIN, TryNotify         word 0x00010002  (round 2)
 *   PPU  Notify, Wait; SPU phase 2 again     word 0x00000002
 *
 * Prints SYNC_BARRIER_OK or SYNC_BARRIER_FAIL <detail>.
 */
#include "harness.h"
#include "barrier_bin.h"

static CellSyncBarrier barrier __attribute__((aligned(128)));
static harness_result result;

static int run_phase(sysSpuImage *image, uint64_t phase, uint32_t want)
{
    uint64_t args[1][4] = { { harness_ea(&barrier), phase, 0, harness_ea(&result) } };
    int32_t status[1];

    memset(&result, 0, sizeof(result));
    if (harness_run(image, 1, args, status) != 0) {
        printf("SYNC_BARRIER_FAIL spu thread setup (phase %u)\n", (unsigned)phase);
        return -1;
    }
    if (status[0] != 0 || (uint32_t)result.values[0] != want) {
        printf("SYNC_BARRIER_FAIL spu phase %u check %d word 0x%08x (want 0x%08x)\n",
               (unsigned)phase, (int)status[0], (unsigned)result.values[0], (unsigned)want);
        return -1;
    }
    return 0;
}

static int expect_word(const char *step, uint32_t want)
{
    if (barrier.uint_val != want) {
        printf("SYNC_BARRIER_FAIL %s: word 0x%08x (want 0x%08x)\n",
               step, (unsigned)barrier.uint_val, (unsigned)want);
        return -1;
    }
    return 0;
}

int main(void)
{
    sysSpuImage image;
    int rc;

    rc = harness_load_sync();
    if (rc != 0) {
        printf("SYNC_BARRIER_FAIL load sync module rc=0x%08x\n", (unsigned)rc);
        return 0;
    }
    memset(&barrier, 0xee, sizeof(barrier));
    if (cellSyncBarrierInitialize(&barrier, 2) != 0 || expect_word("PPU Initialize", 0x00000002))
        return 0;
    if (sysSpuImageImport(&image, barrier_bin, 0) != 0) {
        printf("SYNC_BARRIER_FAIL image import\n");
        return 0;
    }

    if (run_phase(&image, 1, 0x00010002) != 0)
        return 0;
    if (cellSyncBarrierNotify(&barrier) != 0 || cellSyncBarrierTryWait(&barrier) != 0
            || expect_word("PPU Notify + TryWait", 0x80010002))
        return 0;
    if (run_phase(&image, 2, 0x00000002) != 0)
        return 0;
    if (run_phase(&image, 3, 0x00010002) != 0)
        return 0;
    if (cellSyncBarrierNotify(&barrier) != 0 || cellSyncBarrierWait(&barrier) != 0
            || expect_word("PPU round 2 Notify + Wait", 0x80010002))
        return 0;
    if (run_phase(&image, 2, 0x00000002) != 0)
        return 0;
    sysSpuImageClose(&image);
    printf("SYNC_BARRIER_OK PPU and SPU share one barrier for two rounds\n");
    return 0;
}
