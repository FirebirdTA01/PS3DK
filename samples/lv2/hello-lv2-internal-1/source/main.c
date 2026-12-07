/*
 * hello-lv2-internal-1 - observed probes for Batch 1 provisional internal LV2
 * register interfaces (<sys/process.h>, <sys/overlay.h>, <sys/event.h>).
 *
 * Invokes only the three probed calls:
 *   1. sys_process_get_sdk_version(self_pid, &ver) twice with distinct initial
 *      sentinels (syscall 25)
 *   2. sys_overlay_get_sdk_version(SYS_OVERLAY_ID_INVALID, &ovlm_ver) (456)
 *   3. sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, 0 / key) (140)
 *
 * Prints:
 *   LV2_INT1_OK validated=4 unavailable=0 stub=0        (all functionally validated)
 *   LV2_INT1_UNAVAILABLE validated=<v> unavailable=<u> stub=<s>  (0 fails, >=1 unavail/stub)
 *   LV2_INT1_FAIL fails=<f> ...                         (exit 1)
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <sys/process.h>
#include <sys/overlay.h>
#include <sys/event.h>

#include "lv2_internal_1_judge.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static void log_probe(const char *name, int rc, Ps3tcLv2Int1Outcome oc)
{
    printf("  %-7s %-38s rc=0x%08x\n",
           ps3tc_int1_outcome_str(oc), name, (unsigned)rc);
}

int main(void)
{
    sys_pid_t self_pid = sys_process_getpid();
    int32_t ver_a = PS3TC_LV2_INT1_VER_SENTINEL_A;
    int32_t ver_b = PS3TC_LV2_INT1_VER_SENTINEL_B;
    uint64_t ovlm_ver = PS3TC_LV2_INT1_OVLM_SENTINEL;
    Ps3tcLv2Int1Run run;
    Ps3tcLv2Int1Result res;

    memset(&run, 0, sizeof(run));
    printf("hello-lv2-internal-1: probes for Batch 1 (pid=0x%08x)\n",
           (unsigned)self_pid);
    printf("  not-run (by design): sys_process_wait_for_child(2), "
           "sys_process_get_status(4), sys_process_detach_child(5), "
           "sys_process_kill(19), sys_process_wait_for_child2(23)\n");

    /* 1. Own process SDK version probed with two distinct initial sentinels. */
    run.self_rc_a  = sys_process_get_sdk_version(self_pid, &ver_a);
    run.self_ver_a = ver_a;
    run.self_rc_b  = sys_process_get_sdk_version(self_pid, &ver_b);
    run.self_ver_b = ver_b;

    /* 2. Overlay SDK version probe with invalid ID and sentinel output buffer. */
    run.ovlm_rc  = sys_overlay_get_sdk_version((uint64_t)SYS_OVERLAY_ID_INVALID,
                                               (uint64_t)(uintptr_t)&ovlm_ver);
    run.ovlm_ver = ovlm_ver;

    /* 3-4. IPC event-port connect with invalid port and zero / nonexistent key. */
    run.ep_zero_rc = sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, 0ULL);
    run.ep_key_rc  = sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID,
                                                0x5053335443495043ULL);

    ps3tc_eval_lv2_int1(&run, &res);

    log_probe("sys_process_get_sdk_version(self)", run.self_rc_a, res.self_sdk);
    printf("          sdk_ver_a=0x%08x sdk_ver_b=0x%08x\n",
           (unsigned)run.self_ver_a, (unsigned)run.self_ver_b);
    log_probe("sys_overlay_get_sdk_version(invalid)", run.ovlm_rc, res.ovlm_inv);
    log_probe("sys_event_port_connect_ipc(inv,0)", run.ep_zero_rc, res.ep_zero);
    log_probe("sys_event_port_connect_ipc(inv,key)", run.ep_key_rc, res.ep_key);

    if (res.verdict == PS3TC_INT1_VERDICT_FAIL) {
        printf("LV2_INT1_FAIL fails=%d validated=%d unavailable=%d stub=%d\n",
               res.fails, res.validated, res.unavailable, res.stub);
        return 1;
    }
    if (res.verdict == PS3TC_INT1_VERDICT_UNAVAILABLE) {
        printf("LV2_INT1_UNAVAILABLE validated=%d unavailable=%d stub=%d\n",
               res.validated, res.unavailable, res.stub);
        return 0;
    }

    printf("LV2_INT1_OK validated=%d unavailable=0 stub=0\n", res.validated);
    return 0;
}
