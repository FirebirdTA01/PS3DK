/* hello-spu-codegen-bench - SPU side.
 *
 * Runs each kernel BENCH_RUNS times: setup (not timed), then run, timed
 * with the SPU decrementer.  Keeps the lowest tick count, records the
 * checksum and whether every run agreed, and writes the result block back
 * to the PPU with one DMA.
 *
 * arg1 = EA of the bench_result block (128-byte aligned).
 */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "kernels.h"

#define DMA_TAG 1

static bench_result result;

static uint32_t dec_read(void)
{
    return spu_readch(SPU_RdDec);
}

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
    (void)arg2; (void)arg3; (void)arg4;

    result.magic = BENCH_MAGIC;
    result.kernels = BENCH_KERNELS;
    result.runs = BENCH_RUNS;

    spu_writech(SPU_WrDec, 0xffffffffu);

    for (int k = 0; k < BENCH_KERNELS; k++) {
        bench_row *row = &result.row[k];
        row->ticks = 0xffffffffu;
        row->check_stable = 1;
        for (int r = 0; r < BENCH_RUNS; r++) {
            bench_setup(k);
            uint32_t t0 = dec_read();
            uint32_t check = bench_run(k);
            uint32_t t1 = dec_read();
            uint32_t ticks = t0 - t1; /* the decrementer counts down */
            if (ticks < row->ticks)
                row->ticks = ticks;
            if (r == 0)
                row->check = check;
            else if (check != row->check)
                row->check_stable = 0;
        }
    }

    mfc_put(&result, arg1, sizeof(result), DMA_TAG, 0, 0);
    mfc_write_tag_mask(1u << DMA_TAG);
    mfc_read_tag_status_all();
    /* An LV2 SPU thread ends with sys_spu_thread_exit (stop 0x102); a plain
       return from main ends in newlib's exit stop, which LV2 rejects. */
    sys_spu_thread_exit(0);
    return 0;
}
