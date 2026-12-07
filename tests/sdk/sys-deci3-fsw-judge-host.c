/*
 * Host unit test for samples/lv2/hello-deci3-fsw/source/deci3_fsw_judge.h.
 *
 * Verifies:
 *   - Full functional validation (devkit) -> VERDICT_OK (validated=7, unavail=0)
 *   - Retail/emulator ENOSYS across all 7 calls -> VERDICT_UNAVAILABLE
 *     (separated from functional validation; enosys=7, fails=0)
 *   - Fault control: mocked sys_deci3_open returning EFAULT followed by EBADF
 *     on dependent calls -> VERDICT_FAIL (never passes as OK or UNAVAILABLE)
 *   - Unexpected EFAULT or EINVAL on valid inputs -> VERDICT_FAIL
 *   - Open returning OK without writing sid (sentinel unchanged) -> VERDICT_FAIL
 *   - Strict state-aware teardown when connect/open succeeded
 *   - Event queue destroy failure -> VERDICT_FAIL
 */
#include <stdio.h>
#include <string.h>

#include "../../samples/lv2/hello-deci3-fsw/source/deci3_fsw_judge.h"

static int g_fails = 0;

static void expect_eq(const char *label, int got, int want)
{
    if (got != want) {
        fprintf(stderr, "FAIL %s: got=%d want=%d\n", label, got, want);
        ++g_fails;
    }
}

static Ps3tcSysdevRun make_all_ok(void)
{
    Ps3tcSysdevRun r;
    memset(&r, 0, sizeof(r));
    r.fsw_connect_rc    = PS3TC_LV2_OK;
    r.fsw_disconnect_rc = PS3TC_LV2_OK;
    r.deci3_open_rc     = PS3TC_DECI3_OK;
    r.sid_after_open    = 7u;
    r.deci3_cep_rc      = PS3TC_DECI3_OK;
    r.deci3_send_rc     = PS3TC_DECI3_OK;
    r.deci3_recv_rc     = PS3TC_DECI3_OK;
    r.deci3_close_rc    = PS3TC_DECI3_OK;
    r.eq_destroy_rc     = PS3TC_LV2_OK;
    return r;
}

static Ps3tcSysdevRun make_all_enosys(void)
{
    Ps3tcSysdevRun r;
    memset(&r, 0, sizeof(r));
    r.fsw_connect_rc    = PS3TC_LV2_ENOSYS;
    r.fsw_disconnect_rc = PS3TC_LV2_ENOSYS;
    r.deci3_open_rc     = PS3TC_LV2_ENOSYS;
    r.sid_after_open    = PS3TC_DECI3_SID_SENTINEL;
    r.deci3_cep_rc      = PS3TC_LV2_ENOSYS;
    r.deci3_send_rc     = PS3TC_LV2_ENOSYS;
    r.deci3_recv_rc     = PS3TC_LV2_ENOSYS;
    r.deci3_close_rc    = PS3TC_LV2_ENOSYS;
    r.eq_destroy_rc     = PS3TC_LV2_OK;
    return r;
}

int main(void)
{
    Ps3tcSysdevRun r;
    Ps3tcSysdevResult res;

    /* 1. All 7 calls functionally succeed (devkit) -> VERDICT_OK */
    r = make_all_ok();
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("all-ok verdict", res.verdict, PS3TC_SYSDEV_VERDICT_OK);
    expect_eq("all-ok validated", res.validated, 7);
    expect_eq("all-ok unavailable", res.unavailable, 0);
    expect_eq("all-ok enosys", res.enosys, 0);
    expect_eq("all-ok fails", res.fails, 0);

    /* 2. All 7 calls return ENOSYS (retail / emulator) -> VERDICT_UNAVAILABLE (not OK) */
    r = make_all_enosys();
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("all-enosys verdict", res.verdict, PS3TC_SYSDEV_VERDICT_UNAVAILABLE);
    expect_eq("all-enosys validated", res.validated, 0);
    expect_eq("all-enosys unavailable", res.unavailable, 7);
    expect_eq("all-enosys enosys", res.enosys, 7);
    expect_eq("all-enosys fails", res.fails, 0);

    /* 3. Devkit without host interface attached: open/cep/close OK, send/recv ENOHOSTIF */
    r = make_all_ok();
    r.deci3_send_rc = PS3TC_DECI3_ENOHOSTIF;
    r.deci3_recv_rc = PS3TC_DECI3_ENOHOSTIF;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("nohostif verdict", res.verdict, PS3TC_SYSDEV_VERDICT_UNAVAILABLE);
    expect_eq("nohostif validated", res.validated, 5);
    expect_eq("nohostif unavailable", res.unavailable, 2);
    expect_eq("nohostif fails", res.fails, 0);

    /* 4. Devkit DECI3 disabled (open ENXIO, dependent EBADF) -> VERDICT_UNAVAILABLE */
    r = make_all_enosys();
    r.deci3_open_rc  = PS3TC_DECI3_ENXIO;
    r.deci3_cep_rc   = PS3TC_DECI3_EBADF;
    r.deci3_send_rc  = PS3TC_DECI3_EBADF;
    r.deci3_recv_rc  = PS3TC_DECI3_EBADF;
    r.deci3_close_rc = PS3TC_DECI3_EBADF;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("enxio+ebadf verdict", res.verdict, PS3TC_SYSDEV_VERDICT_UNAVAILABLE);
    expect_eq("enxio+ebadf fails", res.fails, 0);

    /* 5. FAULT CONTROL: mocked open EFAULT followed by EBADF on dependent calls MUST FAIL */
    r = make_all_enosys();
    r.deci3_open_rc  = PS3TC_DECI3_EFAULT;
    r.deci3_cep_rc   = PS3TC_DECI3_EBADF;
    r.deci3_send_rc  = PS3TC_DECI3_EBADF;
    r.deci3_recv_rc  = PS3TC_DECI3_EBADF;
    r.deci3_close_rc = PS3TC_DECI3_EBADF;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("open-EFAULT+EBADF verdict", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);
    expect_eq("open-EFAULT outcome", res.deci3_open, PS3TC_SYSDEV_FAIL);
    expect_eq("open-EFAULT cep outcome", res.deci3_cep, PS3TC_SYSDEV_FAIL);
    expect_eq("open-EFAULT send outcome", res.deci3_send, PS3TC_SYSDEV_FAIL);
    expect_eq("open-EFAULT recv outcome", res.deci3_recv, PS3TC_SYSDEV_FAIL);
    expect_eq("open-EFAULT close outcome", res.deci3_close, PS3TC_SYSDEV_FAIL);
    expect_eq("open-EFAULT fails", res.fails, 5);

    /* 6. Unexpected EFAULT / EINVAL on valid inputs MUST FAIL */
    r = make_all_ok();
    r.fsw_connect_rc = PS3TC_LV2_EINVAL;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("fsw EINVAL fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    r = make_all_ok();
    r.deci3_cep_rc = PS3TC_DECI3_EINVAL;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("cep EINVAL on open session fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    r = make_all_ok();
    r.deci3_send_rc = PS3TC_DECI3_EFAULT;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("send EFAULT on open session fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    r = make_all_ok();
    r.deci3_recv_rc = PS3TC_DECI3_EFAULT;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("recv EFAULT on open session fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    r = make_all_ok();
    r.deci3_send_rc = PS3TC_DECI3_EBADF;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("send EBADF on open session fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    /* 7. Emulator stub (open rc=0 without writing sid, dependent rc=0) ->
     * VERDICT_UNAVAILABLE with stub=5 (never claims SYSDEV_OK functional pass);
     * if dependent calls fail (e.g. EBADF) under stub open -> VERDICT_FAIL. */
    r = make_all_ok();
    r.sid_after_open = PS3TC_DECI3_SID_SENTINEL;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("open stub without sid write verdict", res.verdict, PS3TC_SYSDEV_VERDICT_UNAVAILABLE);
    expect_eq("open stub outcome", res.deci3_open, PS3TC_SYSDEV_STUB);
    expect_eq("open stub count", res.stub, 5);
    expect_eq("open stub fails", res.fails, 0);

    r.deci3_send_rc = PS3TC_DECI3_EBADF;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("open stub + dep EBADF fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    /* 8. Open returns ENOSYS but dependent call returns EBADF/OK -> FAIL (inconsistent) */
    r = make_all_enosys();
    r.deci3_send_rc = PS3TC_DECI3_EBADF;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("open ENOSYS + send EBADF fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    r = make_all_enosys();
    r.deci3_close_rc = PS3TC_DECI3_OK;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("open ENOSYS + close OK fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    /* 9. Strict teardown when connected/opened: close/disconnect failure -> FAIL */
    r = make_all_ok();
    r.fsw_disconnect_rc = PS3TC_LV2_ESRCH;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("connected fsw disconnect ESRCH fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    r = make_all_ok();
    r.deci3_close_rc = PS3TC_DECI3_EBADF;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("opened deci3 close EBADF fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);

    /* 10. Event queue destroy failure -> FAIL */
    r = make_all_enosys();
    r.eq_destroy_rc = PS3TC_LV2_EBUSY;
    ps3tc_eval_sysdev(&r, &res);
    expect_eq("eq destroy failure fails", res.verdict, PS3TC_SYSDEV_VERDICT_FAIL);
    expect_eq("eq destroy fails count", res.fails, 1);

    if (g_fails != 0) {
        fprintf(stderr, "sys-deci3-fsw-judge-host: FAIL (%d)\n", g_fails);
        return 1;
    }
    printf("sys-deci3-fsw-judge-host: PASS\n");
    return 0;
}
