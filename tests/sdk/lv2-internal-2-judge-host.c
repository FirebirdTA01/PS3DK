/*
 * Host unit test for samples/lv2/hello-lv2-internal-2/source/lv2_internal_2_judge.h.
 */
#include <stdio.h>
#include <string.h>

#include "../../samples/lv2/hello-lv2-internal-2/source/lv2_internal_2_judge.h"

static int g_fails = 0;

static void expect_eq(const char *label, int got, int want)
{
    if (got != want) {
        fprintf(stderr, "FAIL %s: got=%d want=%d\n", label, got, want);
        ++g_fails;
    }
}

int main(void)
{
    Ps3tcLv2Int2Run r;
    Ps3tcLv2Int2Result res;

    /* 1. Both return ESRCH with sentinel preserved -> VERDICT_OK */
    r.alloc_rc    = PS3TC_LV2_ESRCH;
    r.block_after = PS3TC_LV2_INT2_BLOCK_SENTINEL;
    r.free_rc     = PS3TC_LV2_ESRCH;
    ps3tc_eval_lv2_int2(&r, &res);
    expect_eq("both ESRCH verdict", res.verdict, PS3TC_INT2_VERDICT_OK);
    expect_eq("both ESRCH validated", res.validated, 2);
    expect_eq("both ESRCH fails", res.fails, 0);

    /* 2. ENOSYS / EPERM -> VERDICT_UNAVAILABLE (not OK) */
    r.alloc_rc    = PS3TC_LV2_ENOSYS;
    r.block_after = PS3TC_LV2_INT2_BLOCK_SENTINEL;
    r.free_rc     = PS3TC_LV2_ENOSYS;
    ps3tc_eval_lv2_int2(&r, &res);
    expect_eq("ENOSYS verdict", res.verdict, PS3TC_INT2_VERDICT_UNAVAILABLE);
    expect_eq("ENOSYS unavailable", res.unavailable, 2);

    /* 3. FAULT CONTROL: CELL_OK on invalid handle -> FAIL */
    r.alloc_rc    = PS3TC_LV2_OK;
    r.block_after = PS3TC_LV2_INT2_BLOCK_SENTINEL;
    r.free_rc     = PS3TC_LV2_ESRCH;
    ps3tc_eval_lv2_int2(&r, &res);
    expect_eq("alloc OK fails", res.verdict, PS3TC_INT2_VERDICT_FAIL);

    r.alloc_rc    = PS3TC_LV2_ESRCH;
    r.free_rc     = PS3TC_LV2_OK;
    ps3tc_eval_lv2_int2(&r, &res);
    expect_eq("free OK fails", res.verdict, PS3TC_INT2_VERDICT_FAIL);

    /* 4. FAULT CONTROL: alloc returns ESRCH but clobbers sentinel -> FAIL */
    r.alloc_rc    = PS3TC_LV2_ESRCH;
    r.block_after = 0x10000000U;
    r.free_rc     = PS3TC_LV2_ESRCH;
    ps3tc_eval_lv2_int2(&r, &res);
    expect_eq("alloc sentinel clobbered fails", res.verdict, PS3TC_INT2_VERDICT_FAIL);

    /* 5. FAULT CONTROL: unexpected EFAULT -> FAIL */
    r.alloc_rc    = PS3TC_LV2_EFAULT;
    r.block_after = PS3TC_LV2_INT2_BLOCK_SENTINEL;
    r.free_rc     = PS3TC_LV2_ESRCH;
    ps3tc_eval_lv2_int2(&r, &res);
    expect_eq("alloc EFAULT fails", res.verdict, PS3TC_INT2_VERDICT_FAIL);

    if (g_fails != 0) {
        fprintf(stderr, "lv2-internal-2-judge-host: FAIL (%d)\n", g_fails);
        return 1;
    }
    printf("lv2-internal-2-judge-host: PASS\n");
    return 0;
}
