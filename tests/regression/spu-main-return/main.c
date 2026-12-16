/* spu-main-return (PPU side): start one SPU thread whose program returns from
 * main, and check the exit status it leaves.  The program returns the number
 * of static constructors that ran in order.
 *
 * Prints SPU_MAIN_RETURN_OK, or SPU_MAIN_RETURN_FAIL and the reason.  When the
 * thread does not end, the join never returns and neither line appears.
 */
#include <stdio.h>
#include <stdint.h>
#include <sys/spu.h>

#include "spu_bin.h"

int main(void)
{
    sysSpuImage image;
    u32 thread_id, group_id, cause = 0, status = 0;
    s32 exit_status = -1;
    sysSpuThreadArgument arg = { 0, 0, 0, 0 };
    sysSpuThreadGroupAttribute grpattr = {
        .nsize = sizeof("retgrp"),
        .name  = "retgrp",
        .type  = 0,
    };
    sysSpuThreadAttribute attr = {
        .name   = "retthr",
        .nsize  = sizeof("retthr"),
        .option = SPU_THREAD_ATTR_NONE,
    };

    if (sysSpuInitialize(6, 0) != 0
            || sysSpuImageImport(&image, spu_bin, 0) != 0
            || sysSpuThreadGroupCreate(&group_id, 1, 100, &grpattr) != 0
            || sysSpuThreadInitialize(&thread_id, group_id, 0, &image, &attr, &arg) != 0
            || sysSpuThreadGroupStart(group_id) != 0
            || sysSpuThreadGroupJoin(group_id, &cause, &status) != 0
            || sysSpuThreadGetExitStatus(thread_id, &exit_status) != 0) {
        printf("SPU_MAIN_RETURN_FAIL spu thread setup\n");
        return 0;
    }
    if (exit_status == 3)
        printf("SPU_MAIN_RETURN_OK\n");
    else
        printf("SPU_MAIN_RETURN_FAIL exit status %d: expected 3 constructors in order\n",
               (int)exit_status);
    sysSpuThreadGroupDestroy(group_id);
    sysSpuImageClose(&image);
    return 0;
}
