/*
 * hello-deci3-fsw - exercise the seven development-hardware LV2 system calls
 * in <sys/deci3.h> (syscalls 880-884) and <sys/fsw.h> (syscalls 633-634).
 *
 * State-aware verdict:
 *   - SYSDEV_OK          : all 7 calls functionally validated (devkit hardware)
 *   - SYSDEV_UNAVAILABLE : zero unexpected errors; >=1 call reported ENOSYS or
 *                          devkit/hardware unavailability (retail / emulator)
 *   - SYSDEV_FAIL        : unexpected error on valid inputs (e.g. EFAULT or
 *                          EINVAL), missing output write, or state mismatch
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <sys/process.h>
#include <sys/event.h>
#include <sys/deci3.h>
#include <sys/fsw.h>

#include "deci3_fsw_judge.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static void log_step(const char *name, int rc, Ps3tcSysdevOutcome oc)
{
    printf("  %-7s %-30s rc=0x%08x\n",
           ps3tc_sysdev_outcome_str(oc), name, (unsigned)rc);
}

int main(void)
{
    sys_event_queue_t eq = 0;
    sys_event_queue_attribute_t attr;
    Ps3tcSysdevRun run;
    Ps3tcSysdevResult res;
    sys_deci3_session_t sid = PS3TC_DECI3_SID_SENTINEL;
    uint8_t tx_buf[16];
    uint8_t rx_buf[64];
    int rc;

    memset(&run, 0, sizeof(run));
    printf("hello-deci3-fsw: DECI3 (880-884) + FSW (633-634) syscall check\n");

    sys_event_queue_attribute_initialize(attr);
    rc = sys_event_queue_create(&eq, &attr, SYS_EVENT_QUEUE_LOCAL, 16);
    if (rc != CELL_OK) {
        printf("SYSDEV_FAIL sys_event_queue_create rc=0x%08x\n", (unsigned)rc);
        return 1;
    }

    /* 1-2. Foot-switch GPIO events (<sys/fsw.h>, syscalls 633-634) */
    run.fsw_connect_rc    = sys_fsw_connect_event(eq);
    run.fsw_disconnect_rc = sys_fsw_disconnect_event();

    /* 3-7. DECI3 session system calls (<sys/deci3.h>, syscalls 880-884).
     * Protocol 0xe0000001 is in the licensee-local vendor range (0xe0..0xef). */
    run.deci3_open_rc  = sys_deci3_open((sys_deci3_protocol_t)0xe0000001u,
                                        (sys_deci3_port_t)0u,
                                        NULL,
                                        &sid);
    run.sid_after_open = (uint32_t)sid;

    run.deci3_cep_rc   = sys_deci3_create_event_path(sid, 4096u, eq);

    memset(tx_buf, 0, sizeof(tx_buf));
    run.deci3_send_rc  = sys_deci3_send(sid, tx_buf, sizeof(tx_buf));

    memset(rx_buf, 0, sizeof(rx_buf));
    run.deci3_recv_rc  = sys_deci3_receive(sid, rx_buf, sizeof(rx_buf));

    run.deci3_close_rc = sys_deci3_close(sid);
    run.eq_destroy_rc  = sys_event_queue_destroy(eq, 0);

    ps3tc_eval_sysdev(&run, &res);

    log_step("sys_fsw_connect_event",       run.fsw_connect_rc,    res.fsw_connect);
    log_step("sys_fsw_disconnect_event",    run.fsw_disconnect_rc, res.fsw_disconnect);
    log_step("sys_deci3_open",              run.deci3_open_rc,     res.deci3_open);
    log_step("sys_deci3_create_event_path", run.deci3_cep_rc,      res.deci3_cep);
    log_step("sys_deci3_send",              run.deci3_send_rc,     res.deci3_send);
    log_step("sys_deci3_receive",           run.deci3_recv_rc,     res.deci3_recv);
    log_step("sys_deci3_close",             run.deci3_close_rc,    res.deci3_close);
    if (run.eq_destroy_rc != CELL_OK) {
        printf("  FAIL    sys_event_queue_destroy        rc=0x%08x\n",
               (unsigned)run.eq_destroy_rc);
    }

    if (res.verdict == PS3TC_SYSDEV_VERDICT_FAIL) {
        printf("SYSDEV_FAIL fails=%d validated=%d unavailable=%d enosys=%d stub=%d\n",
               res.fails, res.validated, res.unavailable, res.enosys, res.stub);
        return 1;
    }
    if (res.verdict == PS3TC_SYSDEV_VERDICT_UNAVAILABLE) {
        printf("SYSDEV_UNAVAILABLE validated=%d unavailable=%d enosys=%d stub=%d\n",
               res.validated, res.unavailable, res.enosys, res.stub);
        return 0;
    }

    printf("SYSDEV_OK validated=%d unavailable=0 stub=0\n", res.validated);
    return 0;
}
