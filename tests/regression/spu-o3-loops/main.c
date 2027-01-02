/* Runs the loops of spu/main.c in an SPU thread. */
#include <stdio.h>
#include <sys/process.h>
#include <sys/spu.h>

#include "spu_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

/* The mask of wrong loops, or -1 when the thread could not run. */
static int run_spu(void)
{
    sysSpuImage image;
    u32 thread_id, group_id, cause = 0, status = 0;
    s32 exit_status = -1;
    sysSpuThreadArgument arg = { 0, 0, 0, 0 };
    sysSpuThreadGroupAttribute grpattr = {
        .nsize = sizeof("loopgrp"),
        .name  = "loopgrp",
        .type  = 0,
    };
    sysSpuThreadAttribute attr = {
        .name   = "loopthr",
        .nsize  = sizeof("loopthr"),
        .option = SPU_THREAD_ATTR_NONE,
    };

    if (sysSpuInitialize(6, 0) != 0
            || sysSpuImageImport(&image, spu_bin, 0) != 0
            || sysSpuThreadGroupCreate(&group_id, 1, 100, &grpattr) != 0
            || sysSpuThreadInitialize(&thread_id, group_id, 0, &image, &attr, &arg) != 0
            || sysSpuThreadGroupStart(group_id) != 0
            || sysSpuThreadGroupJoin(group_id, &cause, &status) != 0
            || sysSpuThreadGetExitStatus(thread_id, &exit_status) != 0)
        return -1;
    sysSpuThreadGroupDestroy(group_id);
    sysSpuImageClose(&image);
    return exit_status;
}

int main(void)
{
    static const char *const name[] = { "copy", "add", "loop", "vector" };
    int bad = run_spu();
    if (bad < 0) {
        printf("SPU_O3_LOOPS_FAIL the SPU thread did not run\n");
        return 1;
    }
    for (int i = 0; i < 4; i++)
        printf("SPU_O3_LOOPS %s: %s\n", name[i], bad >> i & 1 ? "WRONG" : "ok");
    printf(bad ? "SPU_O3_LOOPS_FAIL\n" : "SPU_O3_LOOPS_OK checks=4\n");
    return bad != 0;
}
