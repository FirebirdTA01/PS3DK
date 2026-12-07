/* hello-spu-sheap-internals -- PPU side.
 *
 * Allocates 128-byte-aligned main-memory buffers, launches a single SPU thread
 * that exercises all 13 low-level libsheap.a internal entry points, enforces
 * strict stop/terminate/join/release teardown with per-thread exit-status
 * verification, verifies the SPU report plus main-memory fill/canary patterns,
 * and prints SHEAP_INT_OK / SHEAP_INT_FAIL.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/spu.h>

#include "shared.h"
#include "sheap_teardown.h"
#include "hello_spu_sheap_internals_bin.h"

_Static_assert(SHEAP_TD_JOIN_ALL_THREADS_EXIT == SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT,
               "SHEAP_TD_JOIN_ALL_THREADS_EXIT must match <sys/spu.h>");

#define ptr2ea(x) ((uint64_t)((uintptr_t)(x)))

static uint8_t plain_heap_mem[SHEAP_INT_HEAP_SIZE] __attribute__((aligned(128)));
static uint8_t keyed_heap_mem[SHEAP_INT_HEAP_SIZE] __attribute__((aligned(128)));
static uint8_t fill_buf[SHEAP_INT_FILL_SIZE] __attribute__((aligned(128)));
static SheapInternalsParams params;
static volatile SheapInternalsReport report;
static sysSpuImage g_image;

typedef struct SheapSpuCtx {
    u32         group_id;
    u32         thread_ids[1];
    sysSpuImage *image;
} SheapSpuCtx;

static int spu_op_join(void *vctx, uint32_t *cause, uint32_t *status)
{
    SheapSpuCtx *c = (SheapSpuCtx *)vctx;
    u32 lc = 0, ls = 0;
    s32 rc = sysSpuThreadGroupJoin(c->group_id, &lc, &ls);
    *cause  = (uint32_t)lc;
    *status = (uint32_t)ls;
    return (int)rc;
}

static int spu_op_terminate(void *vctx, uint32_t value)
{
    SheapSpuCtx *c = (SheapSpuCtx *)vctx;
    return (int)sysSpuThreadGroupTerminate(c->group_id, (u32)value);
}

static int spu_op_exit_status(void *vctx, unsigned int idx, int32_t *exit_status)
{
    SheapSpuCtx *c = (SheapSpuCtx *)vctx;
    s32 es = 0;
    s32 rc = sysSpuThreadGetExitStatus(c->thread_ids[idx], &es);
    if (rc == 0)
        *exit_status = (int32_t)es;
    return (int)rc;
}

static int spu_op_destroy(void *vctx)
{
    SheapSpuCtx *c = (SheapSpuCtx *)vctx;
    return (int)sysSpuThreadGroupDestroy(c->group_id);
}

static int spu_op_close(void *vctx)
{
    SheapSpuCtx *c = (SheapSpuCtx *)vctx;
    return (int)sysSpuImageClose(c->image);
}

static const SheapSpuTeardownOps kSpuOps = {
    spu_op_join,
    spu_op_terminate,
    spu_op_exit_status,
    spu_op_destroy,
    spu_op_close,
};

static int verify_region(const uint8_t *buf, uint32_t start, uint32_t len,
                         uint8_t expect, const char *label)
{
    for (uint32_t i = 0; i < len; ++i) {
        if (buf[start + i] != expect) {
            printf("hello-spu-sheap-internals: FAIL %s byte[%u]=0x%02x want 0x%02x\n",
                   label, start + i, buf[start + i], expect);
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    SheapSpuCtx spu_ctx;
    SheapSpuTeardownResult td;
    int32_t thread_exits[1] = { SHEAP_TD_EXIT_STATUS_SENTINEL };
    s32 rc;

    memset(plain_heap_mem, 0, sizeof(plain_heap_mem));
    memset(keyed_heap_mem, 0, sizeof(keyed_heap_mem));
    memset(fill_buf, SHEAP_INT_CANARY, sizeof(fill_buf));
    memset(&params, 0, sizeof(params));
    memset((void *)&report, 0, sizeof(report));
    memset(&g_image, 0, sizeof(g_image));
    memset(&spu_ctx, 0, sizeof(spu_ctx));
    spu_ctx.image = &g_image;

    params.ea_plain_heap = ptr2ea(plain_heap_mem);
    params.ea_keyed_heap = ptr2ea(keyed_heap_mem);
    params.ea_fill_buf   = ptr2ea(fill_buf);
    params.ea_report     = ptr2ea(&report);
    params.plain_size    = sizeof(plain_heap_mem);
    params.keyed_size    = sizeof(keyed_heap_mem);
    params.fill_size     = sizeof(fill_buf);

    rc = sysSpuInitialize(6, 0);
    if (rc != 0) {
        printf("SHEAP_INT_FAIL sysSpuInitialize rc=0x%08x\n", (unsigned)rc);
        return 1;
    }
    rc = sysSpuImageImport(&g_image, hello_spu_sheap_internals_bin, 0);
    if (rc != 0) {
        printf("SHEAP_INT_FAIL sysSpuImageImport rc=0x%08x\n", (unsigned)rc);
        return 1;
    }

    sysSpuThreadGroupAttribute grpattr = {
        .nsize     = 12,
        .name      = (const char *)ptr2ea("sheap_int_g"),
        .type      = 0,
        .option.ct = 0,
    };
    rc = sysSpuThreadGroupCreate(&spu_ctx.group_id, 1, 100, &grpattr);
    if (rc != 0) {
        printf("SHEAP_INT_FAIL sysSpuThreadGroupCreate rc=0x%08x\n", (unsigned)rc);
        (void)sysSpuImageClose(&g_image);
        return 1;
    }

    sysSpuThreadAttribute attr = {
        .name   = (const char *)ptr2ea("sheap_int_t"),
        .nsize  = 12,
        .option = SPU_THREAD_ATTR_NONE,
    };
    sysSpuThreadArgument arg = {
        .arg0 = ptr2ea(&params),
        .arg1 = 0,
        .arg2 = 0,
        .arg3 = 0,
    };

    rc = sysSpuThreadInitialize(&spu_ctx.thread_ids[0], spu_ctx.group_id, 0,
                                &g_image, &attr, &arg);
    if (rc != 0) {
        printf("SHEAP_INT_FAIL sysSpuThreadInitialize rc=0x%08x\n", (unsigned)rc);
        if (sysSpuThreadGroupDestroy(spu_ctx.group_id) == 0)
            (void)sysSpuImageClose(&g_image);
        return 1;
    }

    rc = sysSpuThreadGroupStart(spu_ctx.group_id);
    if (rc != 0) {
        printf("SHEAP_INT_FAIL sysSpuThreadGroupStart rc=0x%08x\n", (unsigned)rc);
        if (sysSpuThreadGroupDestroy(spu_ctx.group_id) == 0)
            (void)sysSpuImageClose(&g_image);
        return 1;
    }

    sheap_spu_stop_and_release(&kSpuOps, &spu_ctx, 1u, thread_exits, &td);

    if (!td.quiescent) {
        printf("SHEAP_INT_FAIL teardown non-quiescent join=0x%08x term=0x%08x rejoin=0x%08x\n",
               (unsigned)td.join_rc, (unsigned)td.terminate_rc, (unsigned)td.rejoin_rc);
        return 1;
    }
    __sync_synchronize();

    uint32_t ppu_checks = 0;
    uint32_t ppu_failures = 0;

    if (td.join_rc == 0 && td.cause == SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT &&
        td.status == 0) {
        ++ppu_checks;
    } else {
        ++ppu_failures;
        printf("hello-spu-sheap-internals: FAIL spu group exit join=0x%08x cause=%u status=%u\n",
               (unsigned)td.join_rc, td.cause, td.status);
    }

    if (td.exit_status_queries == 1u && td.exit_status_rc == 0 &&
        thread_exits[0] == 0) {
        ++ppu_checks;
    } else {
        ++ppu_failures;
        printf("hello-spu-sheap-internals: FAIL thread[0] exit_status_rc=0x%08x status=%d\n",
               (unsigned)td.exit_status_rc, (int)thread_exits[0]);
    }

    if (sheap_spu_teardown_ok(&td, 1u)) {
        ++ppu_checks;
    } else {
        ++ppu_failures;
        printf("hello-spu-sheap-internals: FAIL teardown destroy=0x%08x close=0x%08x cleanup_fails=%d\n",
               (unsigned)td.destroy_rc, (unsigned)td.close_rc, td.cleanup_failures);
    }

    if (report.magic == SHEAP_INT_MAGIC && report.failures == 0 && report.checks > 0) {
        ++ppu_checks;
    } else {
        ++ppu_failures;
        printf("hello-spu-sheap-internals: FAIL spu report magic=0x%08x checks=%u failures=%u mask=0x%016" PRIx64 "\n",
               report.magic, report.checks, report.failures, report.fail_mask);
    }

    /* Verify mfc_memset and _cellSheapMemset bytes plus surrounding canaries. */
    if (verify_region(fill_buf, 0, SHEAP_INT_MFC_OFF, SHEAP_INT_CANARY, "canary-pre"))
        ++ppu_checks;
    else
        ++ppu_failures;

    if (verify_region(fill_buf, SHEAP_INT_MFC_OFF, SHEAP_INT_MFC_LEN,
                      SHEAP_INT_MFC_VAL, "mfc_memset"))
        ++ppu_checks;
    else
        ++ppu_failures;

    uint32_t mid_start = SHEAP_INT_MFC_OFF + SHEAP_INT_MFC_LEN;
    uint32_t mid_len   = SHEAP_INT_SHEAP_OFF - mid_start;
    if (verify_region(fill_buf, mid_start, mid_len, SHEAP_INT_CANARY, "canary-mid"))
        ++ppu_checks;
    else
        ++ppu_failures;

    if (verify_region(fill_buf, SHEAP_INT_SHEAP_OFF, SHEAP_INT_SHEAP_LEN,
                      SHEAP_INT_SHEAP_VAL, "_cellSheapMemset"))
        ++ppu_checks;
    else
        ++ppu_failures;

    uint32_t post_start = SHEAP_INT_SHEAP_OFF + SHEAP_INT_SHEAP_LEN;
    uint32_t post_len   = SHEAP_INT_FILL_SIZE - post_start;
    if (verify_region(fill_buf, post_start, post_len, SHEAP_INT_CANARY, "canary-post"))
        ++ppu_checks;
    else
        ++ppu_failures;

    uint32_t total_checks = report.checks + ppu_checks;
    uint32_t total_failures = report.failures + ppu_failures + (uint32_t)td.cleanup_failures;

    printf("hello-spu-sheap-internals: spu=%u/%u ppu=%u/%u tree_sz=%" PRIu64
           " plain_blk=0x%" PRIx64 " keyed_blk=0x%" PRIx64 "\n",
           report.checks - report.failures, report.checks,
           ppu_checks, ppu_checks + ppu_failures,
           report.tree_size, report.plain_block_ea, report.keyed_block_ea);

    if (total_failures == 0) {
        printf("SHEAP_INT_OK checks=%u\n", total_checks);
        return 0;
    }
    printf("SHEAP_INT_FAIL checks=%u failures=%u mask=0x%016" PRIx64 "\n",
           total_checks, total_failures, report.fail_mask);
    return 1;
}
