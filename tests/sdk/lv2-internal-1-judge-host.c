/*
 * Host unit test for samples/lv2/hello-lv2-internal-1/source/lv2_internal_1_judge.h.
 */
#include <stdio.h>

#include "../../samples/lv2/hello-lv2-internal-1/source/lv2_internal_1_judge.h"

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
    /* sys_process_get_sdk_version(self_pid, &ver) */
    expect_eq("proc_sdk OK", judge_process_get_sdk_version(PS3TC_LV2_OK), 1);
    expect_eq("proc_sdk ENOSYS", judge_process_get_sdk_version(PS3TC_LV2_ENOSYS), 1);
    expect_eq("proc_sdk EPERM", judge_process_get_sdk_version(PS3TC_LV2_EPERM), 1);
    expect_eq("proc_sdk ESRCH", judge_process_get_sdk_version(PS3TC_LV2_ESRCH), 1);
    expect_eq("proc_sdk EINVAL", judge_process_get_sdk_version(PS3TC_LV2_EINVAL), 0);
    expect_eq("proc_sdk bogus", judge_process_get_sdk_version((int)0xdeadbeef), 0);

    /* sys_overlay_get_sdk_version(INVALID, &ver) */
    expect_eq("ovlm_sdk OK", judge_overlay_get_sdk_version_invalid(PS3TC_LV2_OK), 1);
    expect_eq("ovlm_sdk ESRCH", judge_overlay_get_sdk_version_invalid(PS3TC_LV2_ESRCH), 1);
    expect_eq("ovlm_sdk EINVAL", judge_overlay_get_sdk_version_invalid(PS3TC_LV2_EINVAL), 1);
    expect_eq("ovlm_sdk ENOSYS", judge_overlay_get_sdk_version_invalid(PS3TC_LV2_ENOSYS), 1);
    expect_eq("ovlm_sdk EPERM", judge_overlay_get_sdk_version_invalid(PS3TC_LV2_EPERM), 1);
    expect_eq("ovlm_sdk bogus", judge_overlay_get_sdk_version_invalid(-1), 0);

    /* sys_event_port_connect_ipc(INVALID, key): MUST reject CELL_OK */
    expect_eq("ep_ipc OK rejected", judge_event_port_connect_ipc_invalid(PS3TC_LV2_OK), 0);
    expect_eq("ep_ipc EINVAL", judge_event_port_connect_ipc_invalid(PS3TC_LV2_EINVAL), 1);
    expect_eq("ep_ipc ESRCH", judge_event_port_connect_ipc_invalid(PS3TC_LV2_ESRCH), 1);
    expect_eq("ep_ipc ENOSYS", judge_event_port_connect_ipc_invalid(PS3TC_LV2_ENOSYS), 1);
    expect_eq("ep_ipc EPERM", judge_event_port_connect_ipc_invalid(PS3TC_LV2_EPERM), 1);
    expect_eq("ep_ipc bogus", judge_event_port_connect_ipc_invalid((int)0x80010001), 0);

    if (g_fails != 0) {
        fprintf(stderr, "lv2-internal-1-judge-host: FAIL (%d)\n", g_fails);
        return 1;
    }
    printf("lv2-internal-1-judge-host: PASS\n");
    return 0;
}
