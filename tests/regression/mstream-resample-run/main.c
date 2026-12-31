/* mstream-resample-run (PPU side): runs the SPU comparison (spu/main.c) and reports.
 * MSRUN_OK needs every run equal AND the counts that show the comparison met its cases: runs
 * through the fast form, runs that the end of the data cut short, frames with t = 0 and frames
 * that are -0.  A result block without them is MSRUN_INVALID.
 * The pass with float input of any bits (MSRUN_WIDE) does not decide: those numbers lie at the end
 * of the SPU's range, where an emulator may differ from the SPU.  On a PS3 it must say 0. */
#include <stdio.h>
#include <stdint.h>
#include <sys/spu.h>

#include "results.h"
#include "spu_bin.h"

static msrun_results res;

int main(void)
{
    sysSpuImage image;
    u32 thread_id, group_id, cause = 0, status = 0;
    s32 exit_status = -1;
    sysSpuThreadArgument arg = { (u64)(uintptr_t)&res, 0, 0, 0 };
    sysSpuThreadGroupAttribute grpattr = { .nsize = sizeof("msrungrp"), .name = "msrungrp", .type = 0 };
    sysSpuThreadAttribute attr = { .name = "msrunthr", .nsize = sizeof("msrunthr"), .option = SPU_THREAD_ATTR_NONE };

    if (sysSpuInitialize(6, 0) != 0
            || sysSpuImageImport(&image, spu_bin, 0) != 0
            || sysSpuThreadGroupCreate(&group_id, 1, 100, &grpattr) != 0
            || sysSpuThreadInitialize(&thread_id, group_id, 0, &image, &attr, &arg) != 0
            || sysSpuThreadGroupStart(group_id) != 0
            || sysSpuThreadGroupJoin(group_id, &cause, &status) != 0
            || sysSpuThreadGetExitStatus(thread_id, &exit_status) != 0) {
        printf("MSRUN_FAIL spu thread setup\n");
        return 0;
    }
    printf("MSRUN_INFO runs %u frames %u fast %u short %u exact %u minus_zero %u checksum 0x%08x\n",
           res.cases, res.frames, res.vector_runs, res.short_runs, res.exact, res.minus_zero, res.checksum);
    printf("MSRUN_TIME ticks for 512 frames, one at a time / four at a time: cubic %u / %u, linear %u / %u, no fraction %u / %u\n",
           res.t_each[0], res.t_run[0], res.t_each[1], res.t_run[1], res.t_each[2], res.t_run[2]);
    printf("MSRUN_WIDE float input of any bits: %u runs, %u differ%s\n", res.wide_cases, res.wide_failed,
           res.wide_failed ? " (must be 0 on a PS3)" : "");
    if (res.magic != MSRUN_MAGIC || res.wide_cases != 5u * 12u * 4u * 9u * 11u || res.cases != 3u * 5u * 12u * 4u * 9u * 11u || res.vector_runs != res.cases / 12u * 11u
            || !res.short_runs || !res.exact || !res.minus_zero || (exit_status != 0) != (res.failed != 0)) {
        printf("MSRUN_INVALID magic 0x%x exit %d\n", res.magic, (int)exit_status);
    } else if (res.failed) {
        printf("MSRUN_FAIL %u of %u runs; first: type %u channels %u ch %u step 0x%x phase 0x%x n %u in_frames %u shift %u: "
               "count %u want %u; frame %u got 0x%08x want 0x%08x\n", res.failed, res.cases, res.f_type, res.f_channels, res.f_ch,
               res.f_step, res.f_phase, res.f_n, res.f_in_frames, res.f_shift, res.f_got_count, res.f_want_count, res.f_frame,
               res.f_got, res.f_want);
    } else {
        printf("MSRUN_OK runs %u\n", res.cases);
    }
    sysSpuThreadGroupDestroy(group_id);
    sysSpuImageClose(&image);
    return 0;
}
