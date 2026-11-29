/* spu-mem-patterns (PPU side): run the SPU loop-pattern cases and report.
 *
 * The SPU program (spu/main.c) checks copy, move and clear loops compiled
 * with -ftree-loop-distribute-patterns forced off and on, times both arms,
 * and puts its result block into `res` (one DMA; the address goes in the
 * first thread argument).  Its exit status is the failure mask.
 *
 * The block is validated first (check.h: magic, version, exact per-kind/arm
 * case counts, the timing schedule and repetitions, a legal and consistent
 * failure mask).  An invalid block prints only SPU_MEM_PATTERNS_INVALID.  A
 * valid one prints SPU_MEM_PATTERNS_INFO and one SPU_MEM_PATTERNS_TIME line
 * per timed configuration (RAW decrementer ticks; informational: the CI row
 * judges correctness only, speed thresholds live in the hardware bundles),
 * and LAST the verdict, SPU_MEM_PATTERNS_OK or SPU_MEM_PATTERNS_FAIL.
 */
#include <stdio.h>
#include <stdint.h>
#include <sys/spu.h>

#include "results.h"
#include "check.h"
#include "spu_bin.h"

static const char *const kind_names[MP_KINDS] = {
    "copy_u8", "move_u8", "clear_u8", "fill_u8", "copy_u32", "clear_u32", "copy_qw", "clear_qw",
};

static mp_results_t res;   /* aligned(128) by its type */

int main(void)
{
    sysSpuImage image;
    u32 thread_id, group_id, cause = 0, status = 0;
    s32 exit_status = -1;
    char why[160];
    sysSpuThreadArgument arg = { (u64)(uintptr_t)&res, 0, 0, 0 };
    sysSpuThreadGroupAttribute grpattr = { .nsize = sizeof("mempatgrp"), .name = "mempatgrp", .type = 0 };
    sysSpuThreadAttribute attr = { .name = "mempatthr", .nsize = sizeof("mempatthr"), .option = SPU_THREAD_ATTR_NONE };

    if (sysSpuInitialize(6, 0) != 0
            || sysSpuImageImport(&image, spu_bin, 0) != 0
            || sysSpuThreadGroupCreate(&group_id, 1, 100, &grpattr) != 0
            || sysSpuThreadInitialize(&thread_id, group_id, 0, &image, &attr, &arg) != 0
            || sysSpuThreadGroupStart(group_id) != 0
            || sysSpuThreadGroupJoin(group_id, &cause, &status) != 0
            || sysSpuThreadGetExitStatus(thread_id, &exit_status) != 0) {
        printf("SPU_MEM_PATTERNS_FAIL spu thread setup\n");
        return 0;
    }
    if (mp_validate(&res, exit_status, why, sizeof why)) {
        printf("SPU_MEM_PATTERNS_INVALID %s\n", why);
        return 0;
    }
    printf("SPU_MEM_PATTERNS_INFO overhead %u reps %u checksum 0x%x memcpy 0x%x memmove 0x%x memset 0x%x\n",
           res.overhead, res.reps, res.checksum, res.memcpy_addr, res.memmove_addr, res.memset_addr);
    for (uint32_t i = 0; i < res.ntimes; i++) {
        const mp_time_t *t = &res.times[i];
        printf("SPU_MEM_PATTERNS_TIME %s len %u sa %u da %u raw off first %u min %u med %u sat %u on first %u min %u med %u sat %u\n",
               kind_names[t->kind], t->len, t->sa, t->da,
               t->first_off, t->min_off, t->med_off, t->sat_off, t->first_on, t->min_on, t->med_on, t->sat_on);
    }
    if (exit_status == 0) {
        printf("SPU_MEM_PATTERNS_OK cases %u\n", res.ncases);
    } else {
        printf("SPU_MEM_PATTERNS_FAIL mask 0x%x failed %u of %u:", res.failmask, res.nfailed, res.ncases);
        for (int k = 0; k < MP_KINDS; k++)
            for (int a = 0; a < 2; a++)
                if (res.failmask & (1u << (k * 2 + a)))
                    printf(" %s/%s", kind_names[k], a ? "on" : "off");
        printf("; first %s/%s len %u sa %u da %u overlap %d index %u got 0x%x want 0x%x\n",
               kind_names[res.ff_kind], res.ff_arm ? "on" : "off",
               res.ff_len, res.ff_sa, res.ff_da, (int)res.ff_overlap, res.ff_index, res.ff_got, res.ff_want);
    }
    sysSpuThreadGroupDestroy(group_id);
    sysSpuImageClose(&image);
    return 0;
}
