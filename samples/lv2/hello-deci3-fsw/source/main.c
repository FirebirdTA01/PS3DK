/*
 * hello-deci3-fsw - exercise the seven documented development-hardware LV2
 * system calls in <sys/deci3.h> (syscalls 880-884) and <sys/fsw.h> (syscalls
 * 633-634).
 *
 * On a retail console or emulator without DECI3 / Reference Tool foot-switch
 * hardware, each call is expected to return either CELL_OK or a documented
 * not-available / ENOSYS-style error and never crash.
 *
 * Prints SYSDEV_OK checks=7 on pass, or SYSDEV_FAIL <detail>.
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

static int g_fails = 0;

static void check_rc(const char *name, int rc, int ok)
{
    if (ok) {
        printf("  ok   %-30s rc=0x%08x\n", name, (unsigned)rc);
    } else {
        printf("  FAIL %-30s rc=0x%08x (unexpected)\n", name, (unsigned)rc);
        ++g_fails;
    }
}

int main(void)
{
    sys_event_queue_t eq = 0;
    sys_event_queue_attribute_t attr;
    int rc;
    int fsw_connected = 0;
    int deci3_opened = 0;
    sys_deci3_session_t sid = 0xffffffffu;
    uint8_t tx_buf[16];
    uint8_t rx_buf[64];

    printf("hello-deci3-fsw: DECI3 (880-884) + FSW (633-634) syscall check\n");

    sys_event_queue_attribute_initialize(attr);
    rc = sys_event_queue_create(&eq, &attr, SYS_EVENT_QUEUE_LOCAL,
                                SYS_DECI3_DEFAULT_QUEUE_SIZE);
    if (rc != CELL_OK) {
        printf("SYSDEV_FAIL sys_event_queue_create rc=0x%08x\n", (unsigned)rc);
        return 1;
    }

    /* 1-2. Foot-switch GPIO events (<sys/fsw.h>, syscalls 633-634) */
    rc = sys_fsw_connect_event(eq);
    if (rc == CELL_OK)
        fsw_connected = 1;
    check_rc("sys_fsw_connect_event", rc, judge_fsw_connect(rc));

    rc = sys_fsw_disconnect_event();
    check_rc("sys_fsw_disconnect_event", rc, judge_fsw_disconnect(rc, fsw_connected));

    /* 3-7. DECI3 session system calls (<sys/deci3.h>, syscalls 880-884).
     * Protocol 0xe0000001 is in the licensee-local vendor range (0xe0..0xef). */
    rc = sys_deci3_open((sys_deci3_protocol_t)0xe0000001u,
                        (sys_deci3_port_t)0u,
                        NULL,
                        &sid);
    if (rc == SYS_DECI3_OK)
        deci3_opened = 1;
    check_rc("sys_deci3_open", rc, judge_deci3_open(rc));

    rc = sys_deci3_create_event_path(sid, 4096u, eq);
    check_rc("sys_deci3_create_event_path", rc, judge_deci3_create_event_path(rc));

    memset(tx_buf, 0, sizeof(tx_buf));
    rc = sys_deci3_send(sid, tx_buf, sizeof(tx_buf));
    check_rc("sys_deci3_send", rc, judge_deci3_send(rc));

    memset(rx_buf, 0, sizeof(rx_buf));
    rc = sys_deci3_receive(sid, rx_buf, sizeof(rx_buf));
    check_rc("sys_deci3_receive", rc, judge_deci3_receive(rc));

    rc = sys_deci3_close(sid);
    check_rc("sys_deci3_close", rc, judge_deci3_close(rc, deci3_opened));

    rc = sys_event_queue_destroy(eq, 0);
    if (rc != CELL_OK) {
        printf("  FAIL sys_event_queue_destroy       rc=0x%08x\n", (unsigned)rc);
        ++g_fails;
    }

    if (g_fails != 0) {
        printf("SYSDEV_FAIL fails=%d\n", g_fails);
        return 1;
    }

    printf("SYSDEV_OK checks=7\n");
    return 0;
}
