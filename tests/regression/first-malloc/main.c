/* first-malloc: the first extension of the heap must hold the request.
 *
 * newlib aligned the start of the new heap top and filled the page in one
 * sum, reduced modulo the page size.  A sum of exactly one page became 0 and
 * malloc returned NULL with an empty heap.
 *
 * PPU: one malloc at the start of main, then one after a foreign sbrk call of
 * a page for every size modulo a page.  The foreign call has to leave the heap
 * on a page boundary: only then does the sum reach one page.  Start-up code
 * may have used malloc before main, so the first call alone proves nothing.  SPU: a new thread for every possible start
 * of the heap in a page, because only the first malloc takes that way.
 *
 * Prints FIRST_MALLOC_OK, or FIRST_MALLOC_FAIL with the counts.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/spu.h>

#include "spu_bin.h"

#define PAGE  4096
#define STEP  16

static unsigned ppu_fail, spu_fail, spu_runs, ppu_runs;

static void ppu_check(size_t size)
{
    void *volatile block = malloc(size);
    ppu_runs++;
    if (!block || ((uintptr_t)block & 15))
        ppu_fail++;
    /* Not freed: the next request has to extend the heap again. */
}

static int spu_run(sysSpuImage *image, uint32_t pad, uint32_t size, s32 *exit_status)
{
    u32 thread_id, group_id, cause = 0, status = 0;
    sysSpuThreadArgument arg = { pad, size, 0, 0 };
    sysSpuThreadGroupAttribute grpattr = {
        .nsize = sizeof("mallocgrp"), .name = "mallocgrp", .type = 0,
    };
    sysSpuThreadAttribute attr = {
        .name = "mallocthr", .nsize = sizeof("mallocthr"), .option = SPU_THREAD_ATTR_NONE,
    };
    if (sysSpuThreadGroupCreate(&group_id, 1, 100, &grpattr) != 0)
        return -1;
    int rc = sysSpuThreadInitialize(&thread_id, group_id, 0, image, &attr, &arg);
    if (!rc) rc = sysSpuThreadGroupStart(group_id);
    if (!rc) rc = sysSpuThreadGroupJoin(group_id, &cause, &status);
    if (!rc) rc = sysSpuThreadGetExitStatus(thread_id, exit_status);
    sysSpuThreadGroupDestroy(group_id);
    return rc;
}

int main(void)
{
    static const uint32_t spu_sizes[] = { 1, 40, 200 };
    sysSpuImage image;

    ppu_check(4064);                    /* the first one, unless start-up code used malloc */
    const unsigned first_fail = ppu_fail;
    for (unsigned i = 0; i < PAGE / STEP; i++) {
        if (sbrk(PAGE) == (void *)-1) {
            printf("FIRST_MALLOC_FAIL sbrk\n");
            return 0;
        }
        ppu_check(2 * PAGE + i * STEP);
    }

    if (sysSpuInitialize(6, 0) != 0 || sysSpuImageImport(&image, spu_bin, 0) != 0) {
        printf("FIRST_MALLOC_FAIL spu image\n");
        return 0;
    }
    for (unsigned s = 0; s < sizeof(spu_sizes) / sizeof(spu_sizes[0]); s++)
        for (uint32_t pad = 0; pad < PAGE; pad += STEP) {
            s32 result = -1;
            const int rc = spu_run(&image, pad, spu_sizes[s], &result);
            if (rc) {
                printf("FIRST_MALLOC_FAIL spu thread setup %#x\n", (unsigned)rc);
                return 0;
            }
            spu_runs++;
            if (result) {
                spu_fail++;
                printf("first-malloc: spu pad %u size %u: result %d\n",
                       (unsigned)pad, (unsigned)spu_sizes[s], (int)result);
            }
        }
    sysSpuImageClose(&image);

    if (ppu_fail || spu_fail)
        printf("FIRST_MALLOC_FAIL ppu %u of %u (first %u), spu %u of %u\n",
               ppu_fail, ppu_runs, first_fail, spu_fail, spu_runs);
    else
        printf("FIRST_MALLOC_OK ppu %u spu %u\n", ppu_runs, spu_runs);
    return 0;
}
