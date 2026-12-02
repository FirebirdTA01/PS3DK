/* sync-queue: a depth-3 queue of 16-byte elements initialised by the PPU
 * firmware and used from both sides across a wrap of the ring.
 *
 * The firmware control word is two 32-bit halves: { pop lock:8, next:24 }
 * and { push lock:8, count:24 }.  next is the slot the next push writes and
 * wraps at the depth; a pop reads slot (next + depth - count) % depth.
 *
 *   PPU  Initialize(depth 3)                 control 0x00000000_00000000
 *   SPU  push 1, 2, 3                        control 0x00000000_00000003
 *   PPU  pop -> 1, push 4 (slot 0)           control 0x00000001_00000003
 *   SPU  pop -> 2, 3, 4                      control 0x00000001_00000000
 *
 * A guard element after the ring must stay intact throughout.
 * Prints SYNC_QUEUE_OK or SYNC_QUEUE_FAIL <detail>.
 */
#include "harness.h"
#include "queue_bin.h"

#define DEPTH 3
#define GUARD 0x6a7d6a7du

static CellSyncQueue queue __attribute__((aligned(128)));
static uint32_t ring[DEPTH + 1][4] __attribute__((aligned(128)));
static harness_result result;

static uint64_t control(void)
{
    return queue.head.asUint;
}

static int run_phase(sysSpuImage *image, uint64_t phase, uint64_t want)
{
    uint64_t args[1][4] = { { harness_ea(&queue), phase, 0, harness_ea(&result) } };
    int32_t status[1];

    memset(&result, 0, sizeof(result));
    if (harness_run(image, 1, args, status) != 0) {
        printf("SYNC_QUEUE_FAIL spu thread setup (phase %u)\n", (unsigned)phase);
        return -1;
    }
    if (status[0] != 0 || result.values[0] != want) {
        printf("SYNC_QUEUE_FAIL spu phase %u check %d control 0x%016llx (want 0x%016llx)\n",
               (unsigned)phase, (int)status[0], (unsigned long long)result.values[0],
               (unsigned long long)want);
        return -1;
    }
    return 0;
}

static int expect(const char *step, uint64_t want)
{
    if (control() != want || ring[DEPTH][0] != GUARD) {
        printf("SYNC_QUEUE_FAIL %s: control 0x%016llx (want 0x%016llx), guard 0x%08x\n",
               step, (unsigned long long)control(), (unsigned long long)want,
               (unsigned)ring[DEPTH][0]);
        return -1;
    }
    return 0;
}

int main(void)
{
    sysSpuImage image;
    uint32_t element[4] __attribute__((aligned(16))) = { 0 };
    int rc;

    rc = harness_load_sync();
    if (rc != 0) {
        printf("SYNC_QUEUE_FAIL load sync module rc=0x%08x\n", (unsigned)rc);
        return 0;
    }
    memset(ring, 0, sizeof(ring));
    ring[DEPTH][0] = GUARD;
    rc = cellSyncQueueInitialize(&queue, ring, sizeof(ring[0]), DEPTH);
    if (rc != 0) {
        printf("SYNC_QUEUE_FAIL cellSyncQueueInitialize rc=0x%08x\n", (unsigned)rc);
        return 0;
    }
    if (expect("PPU Initialize", 0))
        return 0;
    if (sysSpuImageImport(&image, queue_bin, 0) != 0) {
        printf("SYNC_QUEUE_FAIL image import\n");
        return 0;
    }

    if (run_phase(&image, 1, 0x0000000000000003ull) != 0 || expect("after SPU pushes", 3))
        return 0;
    if (cellSyncQueuePop(&queue, element) != 0 || element[0] != 1) {
        printf("SYNC_QUEUE_FAIL PPU pop of an SPU element: %u (want 1)\n", (unsigned)element[0]);
        return 0;
    }
    element[0] = 4;
    if (cellSyncQueuePush(&queue, element) != 0 || ring[0][0] != 4
            || expect("PPU pop + push", 0x0000000100000003ull))
        return 0;
    if (run_phase(&image, 2, 0x0000000100000000ull) != 0)
        return 0;
    sysSpuImageClose(&image);
    if (result.values[1] != 2 || result.values[2] != 3 || result.values[3] != 4) {
        printf("SYNC_QUEUE_FAIL SPU pops %u %u %u (want 2 3 4)\n", (unsigned)result.values[1],
               (unsigned)result.values[2], (unsigned)result.values[3]);
        return 0;
    }
    if (expect("end", 0x0000000100000000ull))
        return 0;
    printf("SYNC_QUEUE_OK PPU and SPU share one queue across a wrap\n");
    return 0;
}
