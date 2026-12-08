/*
 * Host unit test for samples/lv2/hello-lv2-internal-4/source/lv2_internal_4_judge.h.
 */
#include <stdio.h>

#include "../../samples/lv2/hello-lv2-internal-4/source/lv2_internal_4_judge.h"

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
    Ps3tcLv2Int4Run r;
    Ps3tcLv2Int4Result res;

    /* 1. Retail PS3 observed values (EINVAL + ENOMEM, sentinels intact) -> VERDICT_OK */
    r.info_rc                = PS3TC_LV2_EINVAL;
    r.info_sentinel_intact   = 1;
    r.report_rc              = PS3TC_LV2_ENOMEM;
    r.report_sentinel_intact = 1;
    ps3tc_eval_lv2_int4(&r, &res);
    expect_eq("retail verdict", res.verdict, PS3TC_INT4_VERDICT_OK);
    expect_eq("retail validated", res.validated, 2);
    expect_eq("retail fails", res.fails, 0);

    /* 2. RPCS3 observed values (info=0 stub + report=EINVAL) -> UNAVAILABLE (not OK) */
    r.info_rc                = PS3TC_LV2_OK;
    r.info_sentinel_intact   = 0;
    r.report_rc              = PS3TC_LV2_EINVAL;
    r.report_sentinel_intact = 1;
    ps3tc_eval_lv2_int4(&r, &res);
    expect_eq("rpcs3 verdict", res.verdict, PS3TC_INT4_VERDICT_UNAVAILABLE);
    expect_eq("rpcs3 validated", res.validated, 1);
    expect_eq("rpcs3 stub", res.stub, 1);
    expect_eq("rpcs3 fails", res.fails, 0);

    /* 3. ENOSYS / EPERM -> VERDICT_UNAVAILABLE (not OK) */
    r.info_rc                = PS3TC_LV2_ENOSYS;
    r.info_sentinel_intact   = 1;
    r.report_rc              = PS3TC_LV2_EPERM;
    r.report_sentinel_intact = 1;
    ps3tc_eval_lv2_int4(&r, &res);
    expect_eq("unavail verdict", res.verdict, PS3TC_INT4_VERDICT_UNAVAILABLE);
    expect_eq("unavail count", res.unavailable, 2);

    /* 4. FAULT CONTROLS: EFAULT or sentinel clobbered on error -> VERDICT_FAIL */
    r.info_rc                = PS3TC_LV2_EINVAL;
    r.info_sentinel_intact   = 0;
    r.report_rc              = PS3TC_LV2_ENOMEM;
    r.report_sentinel_intact = 1;
    ps3tc_eval_lv2_int4(&r, &res);
    expect_eq("info error clobbers buffer fails", res.verdict, PS3TC_INT4_VERDICT_FAIL);

    r.info_rc                = PS3TC_LV2_EINVAL;
    r.info_sentinel_intact   = 1;
    r.report_rc              = PS3TC_LV2_ENOMEM;
    r.report_sentinel_intact = 0;
    ps3tc_eval_lv2_int4(&r, &res);
    expect_eq("report error clobbers buffer fails", res.verdict, PS3TC_INT4_VERDICT_FAIL);

    r.info_rc                = PS3TC_LV2_EFAULT;
    r.info_sentinel_intact   = 1;
    r.report_rc              = PS3TC_LV2_ENOMEM;
    r.report_sentinel_intact = 1;
    ps3tc_eval_lv2_int4(&r, &res);
    expect_eq("info EFAULT fails", res.verdict, PS3TC_INT4_VERDICT_FAIL);

    r.info_rc                = PS3TC_LV2_EINVAL;
    r.info_sentinel_intact   = 1;
    r.report_rc              = PS3TC_LV2_EFAULT;
    r.report_sentinel_intact = 1;
    ps3tc_eval_lv2_int4(&r, &res);
    expect_eq("report EFAULT fails", res.verdict, PS3TC_INT4_VERDICT_FAIL);

    if (g_fails != 0) {
        fprintf(stderr, "lv2-internal-4-judge-host: FAIL (%d)\n", g_fails);
        return 1;
    }
    printf("lv2-internal-4-judge-host: PASS\n");
    return 0;
}
