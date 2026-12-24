/* Runs the loops of loops.h on the PPU and in an SPU thread. */
#include <stdio.h>
#include <sys/process.h>
#include <sys/spu.h>

#include "loops.h"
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
        .nsize = sizeof("vectgrp"),
        .name  = "vectgrp",
        .type  = 0,
    };
    sysSpuThreadAttribute attr = {
        .name   = "vectthr",
        .nsize  = sizeof("vectthr"),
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

static int report(const char *unit, int bad)
{
    static const char *const name[] = { "gap", "splat", "store", "order", "rows", "halves", "turn", "second" };
    if (bad < 0) {
        printf("VECT_KEPT %s did not run\n", unit);
        return 1;
    }
    for (int i = 0; i < 8; i++)
        printf("VECT_KEPT %s %s: %s\n", unit, name[i], bad >> i & 1 ? "WRONG" : "ok");
    return bad != 0;
}

int main(void)
{
    int bad = report("ppu", (int)vect_kept_run());
    bad |= report("spu", run_spu());
    printf(bad ? "VECT_KEPT_FAIL\n" : "VECT_KEPT_OK checks=16\n");
    return bad;
}
