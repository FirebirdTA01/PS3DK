/*
 * spu-codegen-workload — PPU side.
 *
 * Starts one SPU thread running six timed kernels (see spu/source/main.c),
 * waits for it, and prints one SPU_WORKLOAD line per kernel: the best of 5
 * runs in timebase ticks (79.8 MHz on the console) and microseconds, and the
 * kernel's checksum.  Two builds of this sample against different SDKs give a
 * console A/B of SPU code generation: compare the ticks, and require equal
 * sums.  SPU_TEXT gives the SPU program's .text size.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/spu.h>

#include "spu_codegen_workload_bin.h"

#define NKERNEL 6
#define ptr2ea(x) ((u64)((uintptr_t)(x)))

typedef struct {
    uint32_t ticks[NKERNEL];
    uint32_t sum[NKERNEL];
    uint32_t text_bytes;
    uint32_t done;
    uint32_t pad[2];
} results_t;

static volatile results_t g_res __attribute__((aligned(128)));
static uint32_t g_dma[64 * 1024 / 4] __attribute__((aligned(128)));

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    static const char *const names[NKERNEL] = { "madd", "shuffle", "branchy", "xform", "select", "dma" };
    sysSpuImage image;
    u32 thread_id, group_id, cause = 0, status = 0;

    memset((void *)&g_res, 0, sizeof g_res);
    for (unsigned i = 0; i < sizeof g_dma / sizeof g_dma[0]; i++)
        g_dma[i] = i * 2654435761u;

    sysSpuInitialize(6, 0);
    if (sysSpuImageImport(&image, spu_codegen_workload_bin, 0) != 0) {
        printf("SPU_WORKLOAD error: image import failed\n");
        return 1;
    }
    sysSpuThreadGroupAttribute grp = { .nsize = 9, .name = (const char *)ptr2ea("spuw_grp"), .type = 0, .option.ct = 0 };
    sysSpuThreadAttribute attr = { .name = (const char *)ptr2ea("spuw_thr"), .nsize = 9, .option = SPU_THREAD_ATTR_NONE };
    sysSpuThreadArgument arg = { .arg0 = ptr2ea(&g_res), .arg1 = ptr2ea(g_dma), .arg2 = 0, .arg3 = 0 };
    if (sysSpuThreadGroupCreate(&group_id, 1, 100, &grp) != 0 ||
        sysSpuThreadInitialize(&thread_id, group_id, 0, &image, &attr, &arg) != 0 ||
        sysSpuThreadGroupStart(group_id) != 0) {
        printf("SPU_WORKLOAD error: thread start failed\n");
        return 1;
    }
    sysSpuThreadGroupJoin(group_id, &cause, &status);
    sysSpuImageClose(&image);
    if (!g_res.done) {
        printf("SPU_WORKLOAD error: no results (cause %u status %u)\n", cause, status);
        return 1;
    }
    uint32_t all = 0;
    for (int k = 0; k < NKERNEL; k++) {
        printf("SPU_WORKLOAD kernel=%s ticks=%u us=%.1f sum=%08x\n", names[k], (unsigned)g_res.ticks[k],
               g_res.ticks[k] / 79.8, (unsigned)g_res.sum[k]);
        all = all * 16777619u + g_res.sum[k];
    }
    printf("SPU_TEXT bytes=%u\n", (unsigned)g_res.text_bytes);
    printf("SPU_WORKLOAD_SUM %08x\n", (unsigned)all);
    printf("SPU_WORKLOAD_DONE\n");
    return 0;
}
