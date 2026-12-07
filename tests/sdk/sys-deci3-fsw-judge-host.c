/*
 * Host unit test for samples/lv2/hello-deci3-fsw/source/deci3_fsw_judge.h.
 * Verifies every accepted and rejected return code, including strict teardown
 * checks when a session or foot-switch queue actually opened/connected.
 */
#include <stdio.h>

#include "../../samples/lv2/hello-deci3-fsw/source/deci3_fsw_judge.h"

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
    /* FSW connect */
    expect_eq("fsw_connect OK", judge_fsw_connect(PS3TC_LV2_OK), 1);
    expect_eq("fsw_connect ENOSYS", judge_fsw_connect(PS3TC_LV2_ENOSYS), 1);
    expect_eq("fsw_connect ESRCH", judge_fsw_connect(PS3TC_LV2_ESRCH), 1);
    expect_eq("fsw_connect EBUSY", judge_fsw_connect(PS3TC_LV2_EBUSY), 1);
    expect_eq("fsw_connect EPERM", judge_fsw_connect(PS3TC_LV2_EPERM), 1);
    expect_eq("fsw_connect bogus", judge_fsw_connect((int)0xdeadbeef), 0);
    expect_eq("fsw_connect -1", judge_fsw_connect(-1), 0);
    expect_eq("fsw_connect EINVAL", judge_fsw_connect(PS3TC_LV2_EINVAL), 0);

    /* FSW disconnect */
    expect_eq("fsw_disconnect(!conn) OK", judge_fsw_disconnect(PS3TC_LV2_OK, 0), 1);
    expect_eq("fsw_disconnect(!conn) ENOSYS", judge_fsw_disconnect(PS3TC_LV2_ENOSYS, 0), 1);
    expect_eq("fsw_disconnect(!conn) ESRCH", judge_fsw_disconnect(PS3TC_LV2_ESRCH, 0), 1);
    expect_eq("fsw_disconnect(!conn) EPERM", judge_fsw_disconnect(PS3TC_LV2_EPERM, 0), 1);
    expect_eq("fsw_disconnect(!conn) EBUSY", judge_fsw_disconnect(PS3TC_LV2_EBUSY, 0), 0);
    expect_eq("fsw_disconnect(conn) OK", judge_fsw_disconnect(PS3TC_LV2_OK, 1), 1);
    expect_eq("fsw_disconnect(conn) ENOSYS", judge_fsw_disconnect(PS3TC_LV2_ENOSYS, 1), 0);
    expect_eq("fsw_disconnect(conn) ESRCH", judge_fsw_disconnect(PS3TC_LV2_ESRCH, 1), 0);

    /* DECI3 open */
    expect_eq("deci3_open OK", judge_deci3_open(PS3TC_DECI3_OK), 1);
    expect_eq("deci3_open ENXIO", judge_deci3_open(PS3TC_DECI3_ENXIO), 1);
    expect_eq("deci3_open EPERM", judge_deci3_open(PS3TC_DECI3_EPERM), 1);
    expect_eq("deci3_open EALREADYUSE", judge_deci3_open(PS3TC_DECI3_EALREADYUSE), 1);
    expect_eq("deci3_open EMFILE", judge_deci3_open(PS3TC_DECI3_EMFILE), 1);
    expect_eq("deci3_open EFAULT", judge_deci3_open(PS3TC_DECI3_EFAULT), 1);
    expect_eq("deci3_open LV2_ENOSYS", judge_deci3_open(PS3TC_LV2_ENOSYS), 1);
    expect_eq("deci3_open LV2_EPERM", judge_deci3_open(PS3TC_LV2_EPERM), 1);
    expect_eq("deci3_open EBADF", judge_deci3_open(PS3TC_DECI3_EBADF), 0);
    expect_eq("deci3_open bogus", judge_deci3_open((int)0x80010001), 0);

    /* DECI3 create_event_path */
    expect_eq("deci3_cep OK", judge_deci3_create_event_path(PS3TC_DECI3_OK), 1);
    expect_eq("deci3_cep EINVAL", judge_deci3_create_event_path(PS3TC_DECI3_EINVAL), 1);
    expect_eq("deci3_cep EBADF", judge_deci3_create_event_path(PS3TC_DECI3_EBADF), 1);
    expect_eq("deci3_cep EPERM", judge_deci3_create_event_path(PS3TC_DECI3_EPERM), 1);
    expect_eq("deci3_cep ENOMEM", judge_deci3_create_event_path(PS3TC_DECI3_ENOMEM), 1);
    expect_eq("deci3_cep ENXIO", judge_deci3_create_event_path(PS3TC_DECI3_ENXIO), 1);
    expect_eq("deci3_cep EFAULT", judge_deci3_create_event_path(PS3TC_DECI3_EFAULT), 1);
    expect_eq("deci3_cep LV2_ENOSYS", judge_deci3_create_event_path(PS3TC_LV2_ENOSYS), 1);
    expect_eq("deci3_cep EPKTSIZE", judge_deci3_create_event_path(PS3TC_DECI3_EPKTSIZE), 0);

    /* DECI3 send */
    expect_eq("deci3_send OK", judge_deci3_send(PS3TC_DECI3_OK), 1);
    expect_eq("deci3_send EINVAL", judge_deci3_send(PS3TC_DECI3_EINVAL), 1);
    expect_eq("deci3_send EBADF", judge_deci3_send(PS3TC_DECI3_EBADF), 1);
    expect_eq("deci3_send EPKTSIZE", judge_deci3_send(PS3TC_DECI3_EPKTSIZE), 1);
    expect_eq("deci3_send ENOHOSTIF", judge_deci3_send(PS3TC_DECI3_ENOHOSTIF), 1);
    expect_eq("deci3_send ENOSPACE", judge_deci3_send(PS3TC_DECI3_ENOSPACE), 1);
    expect_eq("deci3_send ENXIO", judge_deci3_send(PS3TC_DECI3_ENXIO), 1);
    expect_eq("deci3_send LV2_ENOSYS", judge_deci3_send(PS3TC_LV2_ENOSYS), 1);
    expect_eq("deci3_send ENOMEM", judge_deci3_send(PS3TC_DECI3_ENOMEM), 0);

    /* DECI3 receive */
    expect_eq("deci3_recv OK", judge_deci3_receive(PS3TC_DECI3_OK), 1);
    expect_eq("deci3_recv EINVAL", judge_deci3_receive(PS3TC_DECI3_EINVAL), 1);
    expect_eq("deci3_recv EBADF", judge_deci3_receive(PS3TC_DECI3_EBADF), 1);
    expect_eq("deci3_recv ENOHOSTIF", judge_deci3_receive(PS3TC_DECI3_ENOHOSTIF), 1);
    expect_eq("deci3_recv ENXIO", judge_deci3_receive(PS3TC_DECI3_ENXIO), 1);
    expect_eq("deci3_recv LV2_ENOSYS", judge_deci3_receive(PS3TC_LV2_ENOSYS), 1);
    expect_eq("deci3_recv ENOSPACE", judge_deci3_receive(PS3TC_DECI3_ENOSPACE), 0);

    /* DECI3 close */
    expect_eq("deci3_close(!open) OK", judge_deci3_close(PS3TC_DECI3_OK, 0), 1);
    expect_eq("deci3_close(!open) EBADF", judge_deci3_close(PS3TC_DECI3_EBADF, 0), 1);
    expect_eq("deci3_close(!open) ENXIO", judge_deci3_close(PS3TC_DECI3_ENXIO, 0), 1);
    expect_eq("deci3_close(!open) LV2_ENOSYS", judge_deci3_close(PS3TC_LV2_ENOSYS, 0), 1);
    expect_eq("deci3_close(!open) ENOMEM", judge_deci3_close(PS3TC_DECI3_ENOMEM, 0), 0);
    expect_eq("deci3_close(open) OK", judge_deci3_close(PS3TC_DECI3_OK, 1), 1);
    expect_eq("deci3_close(open) EBADF", judge_deci3_close(PS3TC_DECI3_EBADF, 1), 0);
    expect_eq("deci3_close(open) LV2_ENOSYS", judge_deci3_close(PS3TC_LV2_ENOSYS, 1), 0);

    if (g_fails != 0) {
        fprintf(stderr, "sys-deci3-fsw-judge-host: FAIL (%d)\n", g_fails);
        return 1;
    }
    printf("sys-deci3-fsw-judge-host: PASS\n");
    return 0;
}
