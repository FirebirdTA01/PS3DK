/*
 * hello-lv2-internal-1 - safe console verification for Batch 1 internal LV2
 * syscalls (<sys/process.h>, <sys/overlay.h>, <sys/event.h>).
 *
 * Console safety:
 *   ONLY calls classified as `tested-safe` in docs/sdk/lv2-internal-syscalls.md
 *   are invoked here:
 *     1. sys_process_get_sdk_version(self_pid, &ver)            (syscall 25)
 *     2. sys_overlay_get_sdk_version(INVALID, &ovlm_ver)        (syscall 456)
 *     3. sys_event_port_connect_ipc(INVALID, 0)                 (syscall 140)
 *     4. sys_event_port_connect_ipc(INVALID, bogus_ipc_key)     (syscall 140)
 *
 *   The five `not-run` process calls (sys_process_wait_for_child [2],
 *   sys_process_get_status [4], sys_process_detach_child [5],
 *   sys_process_kill [19], sys_process_wait_for_child2 [23]) are NEVER called
 *   at runtime; they are verified by tests/sdk/lv2-internal-1-test.sh.
 *
 * Prints LV2_INT1_OK checks=4 on pass, or LV2_INT1_FAIL <detail>.
 */
#include <stdint.h>
#include <stdio.h>

#include <sys/process.h>
#include <sys/overlay.h>
#include <sys/event.h>

#include "lv2_internal_1_judge.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static int g_fails = 0;

static void check_rc(const char *name, int rc, int ok)
{
    if (ok) {
        printf("  ok   %-38s rc=0x%08x\n", name, (unsigned)rc);
    } else {
        printf("  FAIL %-38s rc=0x%08x (unexpected)\n", name, (unsigned)rc);
        ++g_fails;
    }
}

int main(void)
{
    sys_pid_t self_pid = sys_process_getpid();
    int32_t sdk_ver = 0;
    uint64_t ovlm_ver = 0;
    int rc;

    printf("hello-lv2-internal-1: safe checks for Batch 1 (pid=0x%08x)\n",
           (unsigned)self_pid);
    printf("  not-run (by design): sys_process_wait_for_child(2), "
           "sys_process_get_status(4), sys_process_detach_child(5), "
           "sys_process_kill(19), sys_process_wait_for_child2(23)\n");

    /* 1. Read-only query of own process SDK version (syscall 25). */
    rc = sys_process_get_sdk_version(self_pid, &sdk_ver);
    check_rc("sys_process_get_sdk_version(self)", rc,
             judge_process_get_sdk_version(rc));
    printf("       sdk_ver=0x%08x\n", (unsigned)sdk_ver);

    /* 2. Read-only overlay SDK version query with invalid ID + valid output buffer (syscall 456). */
    rc = sys_overlay_get_sdk_version((uint64_t)SYS_OVERLAY_ID_INVALID,
                                     (uint64_t)(uintptr_t)&ovlm_ver);
    check_rc("sys_overlay_get_sdk_version(invalid)", rc,
             judge_overlay_get_sdk_version_invalid(rc));

    /* 3. IPC event-port connect with invalid port and zero IPC key (syscall 140). */
    rc = sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, 0ULL);
    check_rc("sys_event_port_connect_ipc(inv,0)", rc,
             judge_event_port_connect_ipc_invalid(rc));

    /* 4. IPC event-port connect with invalid port and nonexistent IPC key (syscall 140). */
    rc = sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID,
                                    0x5053335443495043ULL);
    check_rc("sys_event_port_connect_ipc(inv,key)", rc,
             judge_event_port_connect_ipc_invalid(rc));

    if (g_fails != 0) {
        printf("LV2_INT1_FAIL fails=%d\n", g_fails);
        return 1;
    }

    printf("LV2_INT1_OK checks=4\n");
    return 0;
}
