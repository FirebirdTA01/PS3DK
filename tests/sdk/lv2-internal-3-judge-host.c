/*
 * Host unit test for samples/lv2/hello-lv2-internal-3/source/lv2_internal_3_judge.h.
 */
#include <stdio.h>

#include "../../samples/lv2/hello-lv2-internal-3/source/lv2_internal_3_judge.h"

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
    Ps3tcLv2Int3Result res;

    /* 1. Retail PS3 (EINVAL) and RPCS3 (ENOMEM) -> VERDICT_OK */
    ps3tc_eval_lv2_int3(PS3TC_LV2_EINVAL, &res);
    expect_eq("EINVAL verdict", res.verdict, PS3TC_INT3_VERDICT_OK);
    expect_eq("EINVAL validated", res.validated, 1);

    ps3tc_eval_lv2_int3(PS3TC_LV2_ENOMEM, &res);
    expect_eq("ENOMEM verdict", res.verdict, PS3TC_INT3_VERDICT_OK);
    expect_eq("ENOMEM validated", res.validated, 1);

    /* 2. ENOSYS / EPERM -> VERDICT_UNAVAILABLE (not OK) */
    ps3tc_eval_lv2_int3(PS3TC_LV2_ENOSYS, &res);
    expect_eq("ENOSYS verdict", res.verdict, PS3TC_INT3_VERDICT_UNAVAILABLE);
    expect_eq("ENOSYS unavailable", res.unavailable, 1);

    ps3tc_eval_lv2_int3(PS3TC_LV2_EPERM, &res);
    expect_eq("EPERM verdict", res.verdict, PS3TC_INT3_VERDICT_UNAVAILABLE);

    /* 3. FAULT CONTROLS: CELL_OK or EFAULT or bogus -> VERDICT_FAIL */
    ps3tc_eval_lv2_int3(PS3TC_LV2_OK, &res);
    expect_eq("OK fails", res.verdict, PS3TC_INT3_VERDICT_FAIL);

    ps3tc_eval_lv2_int3(PS3TC_LV2_EFAULT, &res);
    expect_eq("EFAULT fails", res.verdict, PS3TC_INT3_VERDICT_FAIL);

    ps3tc_eval_lv2_int3((int)0xdeadbeef, &res);
    expect_eq("bogus fails", res.verdict, PS3TC_INT3_VERDICT_FAIL);

    if (g_fails != 0) {
        fprintf(stderr, "lv2-internal-3-judge-host: FAIL (%d)\n", g_fails);
        return 1;
    }
    printf("lv2-internal-3-judge-host: PASS\n");
    return 0;
}
