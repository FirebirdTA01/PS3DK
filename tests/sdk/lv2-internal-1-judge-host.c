/*
 * Host unit test for samples/lv2/hello-lv2-internal-1/source/lv2_internal_1_judge.h.
 *
 * Includes fault controls for:
 *   - sys_process_get_sdk_version(self) returning ESRCH -> FAIL
 *   - sys_process_get_sdk_version(self) returning 0 without writing sdk_ver
 *     (distinct sentinels unchanged or inconsistent) -> FAIL
 *   - unavailable (ENOSYS) and emulator-stub (overlay NULL_FUNC rc=0) outcomes
 *     reported separately as VERDICT_UNAVAILABLE (never VERDICT_OK)
 */
#include <stdio.h>
#include <string.h>

#include "../../samples/lv2/hello-lv2-internal-1/source/lv2_internal_1_judge.h"

static int g_fails = 0;

static void expect_eq(const char *label, int got, int want)
{
    if (got != want) {
        fprintf(stderr, "FAIL %s: got=%d want=%d\n", label, got, want);
        ++g_fails;
    }
}

static Ps3tcLv2Int1Run make_all_validated(void)
{
    Ps3tcLv2Int1Run r;
    memset(&r, 0, sizeof(r));
    r.self_rc_a  = PS3TC_LV2_OK;
    r.self_ver_a = 0x00330000;
    r.self_rc_b  = PS3TC_LV2_OK;
    r.self_ver_b = 0x00330000;
    r.ovlm_rc    = PS3TC_LV2_ESRCH;
    r.ovlm_ver   = PS3TC_LV2_INT1_OVLM_SENTINEL;
    r.ep_zero_rc = PS3TC_LV2_EINVAL;
    r.ep_key_rc  = PS3TC_LV2_ESRCH;
    return r;
}

int main(void)
{
    Ps3tcLv2Int1Run r;
    Ps3tcLv2Int1Result res;

    /* 1. Full functional pass -> VERDICT_OK */
    r = make_all_validated();
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("all-ok verdict", res.verdict, PS3TC_INT1_VERDICT_OK);
    expect_eq("all-ok validated", res.validated, 4);
    expect_eq("all-ok unavailable", res.unavailable, 0);
    expect_eq("all-ok stub", res.stub, 0);
    expect_eq("all-ok fails", res.fails, 0);

    /* 2. Emulator stub (overlay NULL_FUNC returns 0 without writing) -> UNAVAILABLE, NOT OK */
    r = make_all_validated();
    r.ovlm_rc = PS3TC_LV2_OK;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("ovlm stub verdict", res.verdict, PS3TC_INT1_VERDICT_UNAVAILABLE);
    expect_eq("ovlm stub outcome", res.ovlm_inv, PS3TC_INT1_STUB);
    expect_eq("ovlm stub count", res.stub, 1);
    expect_eq("ovlm stub fails", res.fails, 0);

    /* 3. ENOSYS on overlay -> UNAVAILABLE, NOT OK */
    r = make_all_validated();
    r.ovlm_rc = PS3TC_LV2_ENOSYS;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("ovlm ENOSYS verdict", res.verdict, PS3TC_INT1_VERDICT_UNAVAILABLE);
    expect_eq("ovlm ENOSYS unavailable", res.unavailable, 1);

    /* 4. FAULT CONTROL: self returns ESRCH -> MUST FAIL */
    r = make_all_validated();
    r.self_rc_a  = PS3TC_LV2_ESRCH;
    r.self_ver_a = PS3TC_LV2_INT1_VER_SENTINEL_A;
    r.self_rc_b  = PS3TC_LV2_ESRCH;
    r.self_ver_b = PS3TC_LV2_INT1_VER_SENTINEL_B;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("self ESRCH verdict", res.verdict, PS3TC_INT1_VERDICT_FAIL);
    expect_eq("self ESRCH outcome", res.self_sdk, PS3TC_INT1_FAIL);

    /* 5. FAULT CONTROL: self returns 0 WITHOUT writing sdk_ver -> MUST FAIL */
    r = make_all_validated();
    r.self_rc_a  = PS3TC_LV2_OK;
    r.self_ver_a = PS3TC_LV2_INT1_VER_SENTINEL_A;
    r.self_rc_b  = PS3TC_LV2_OK;
    r.self_ver_b = PS3TC_LV2_INT1_VER_SENTINEL_B;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("self rc=0 no-write verdict", res.verdict, PS3TC_INT1_VERDICT_FAIL);
    expect_eq("self rc=0 no-write outcome", res.self_sdk, PS3TC_INT1_FAIL);

    /* 6. FAULT CONTROL: self returns 0 writing only one probe or mismatched values -> FAIL */
    r = make_all_validated();
    r.self_ver_a = 0x00330000;
    r.self_ver_b = PS3TC_LV2_INT1_VER_SENTINEL_B;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("self partial-write verdict", res.verdict, PS3TC_INT1_VERDICT_FAIL);

    r = make_all_validated();
    r.self_ver_a = 0x00330000;
    r.self_ver_b = 0x00360000;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("self inconsistent-write verdict", res.verdict, PS3TC_INT1_VERDICT_FAIL);

    /* 7. FAULT CONTROL: self writes 0 (valid SDK_VERSION_UNKNOWN/0) on both sentinels -> OK */
    r = make_all_validated();
    r.self_ver_a = 0;
    r.self_ver_b = 0;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("self writes 0 on both sentinels -> OK", res.verdict, PS3TC_INT1_VERDICT_OK);

    /* 8. FAULT CONTROL: overlay invalid ID overwrites output buffer -> FAIL */
    r = make_all_validated();
    r.ovlm_rc  = PS3TC_LV2_OK;
    r.ovlm_ver = 0x1234ULL;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("ovlm invalid overwrites buffer -> FAIL", res.verdict, PS3TC_INT1_VERDICT_FAIL);

    /* 9. FAULT CONTROL: event_port_connect_ipc(INVALID) returns CELL_OK or EFAULT -> FAIL */
    r = make_all_validated();
    r.ep_zero_rc = PS3TC_LV2_OK;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("ep_ipc OK -> FAIL", res.verdict, PS3TC_INT1_VERDICT_FAIL);

    r = make_all_validated();
    r.ep_key_rc = PS3TC_LV2_EFAULT;
    ps3tc_eval_lv2_int1(&r, &res);
    expect_eq("ep_ipc EFAULT -> FAIL", res.verdict, PS3TC_INT1_VERDICT_FAIL);

    if (g_fails != 0) {
        fprintf(stderr, "lv2-internal-1-judge-host: FAIL (%d)\n", g_fails);
        return 1;
    }
    printf("lv2-internal-1-judge-host: PASS\n");
    return 0;
}
