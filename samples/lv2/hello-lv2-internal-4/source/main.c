/*
 * hello-lv2-internal-4 - observed probes for Batch 4 provisional internal LV2
 * register interfaces (<sys/storage.h>, <sys/gamepad_ycon.h>, <sys/bdemu.h>).
 *
 * Probed calls:
 *   1. sys_storage_get_device_info(0ULL, info_buf)   (syscall 609; sentinel 0xA5)
 *   2. sys_storage_report_devices(0, 0, 0, dev_ids)  (syscall 611; sentinel 0x5a..)
 *
 * Prints:
 *   LV2_INT4_OK validated=2 unavailable=0 stub=0
 *   LV2_INT4_UNAVAILABLE validated=<v> unavailable=<u> stub=<s>
 *   LV2_INT4_FAIL fails=<f> ... (exit 1)
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <sys/process.h>
#include <sys/storage.h>
#include <sys/gamepad_ycon.h>
#include <sys/bdemu.h>

#include "lv2_internal_4_judge.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static void log_probe(const char *name, int rc, Ps3tcLv2Int4Outcome oc)
{
    printf("  %-7s %-38s rc=0x%08x\n",
           ps3tc_int4_outcome_str(oc), name, (unsigned)rc);
}

int main(void)
{
    uint8_t info_buf[128];
    uint64_t dev_ids[4];
    Ps3tcLv2Int4Run run;
    Ps3tcLv2Int4Result res;
    size_t i;

    memset(info_buf, PS3TC_LV2_INT4_INFO_SENTINEL, sizeof(info_buf));
    for (i = 0; i < 4; ++i)
        dev_ids[i] = PS3TC_LV2_INT4_DEV_SENTINEL;
    memset(&run, 0, sizeof(run));

    printf("hello-lv2-internal-4: probes for Batch 4 (storage + ycon + bdemu)\n");
    printf("  not-run (by design): 20 sys_storage_* (no open/close/read/write/config/cmds/regions), "
           "sys_gamepad_ycon_if + 10 _sys_gamepad_ycon_*(621), sys_bdemu_send_command(699)\n");

    run.info_rc = sys_storage_get_device_info(0ULL, info_buf);
    run.info_sentinel_intact = 1;
    for (i = 0; i < sizeof(info_buf); ++i) {
        if (info_buf[i] != PS3TC_LV2_INT4_INFO_SENTINEL) {
            run.info_sentinel_intact = 0;
            break;
        }
    }

    run.report_rc = sys_storage_report_devices(0U, 0U, 0U, dev_ids);
    run.report_sentinel_intact = 1;
    for (i = 0; i < 4; ++i) {
        if (dev_ids[i] != PS3TC_LV2_INT4_DEV_SENTINEL) {
            run.report_sentinel_intact = 0;
            break;
        }
    }

    ps3tc_eval_lv2_int4(&run, &res);

    log_probe("sys_storage_get_device_info(0)", run.info_rc, res.info_probe);
    log_probe("sys_storage_report_devices(0,0,0)", run.report_rc, res.report_probe);

    if (res.verdict == PS3TC_INT4_VERDICT_FAIL) {
        printf("LV2_INT4_FAIL fails=%d validated=%d unavailable=%d stub=%d\n",
               res.fails, res.validated, res.unavailable, res.stub);
        return 1;
    }
    if (res.verdict == PS3TC_INT4_VERDICT_UNAVAILABLE) {
        printf("LV2_INT4_UNAVAILABLE validated=%d unavailable=%d stub=%d\n",
               res.validated, res.unavailable, res.stub);
        return 0;
    }

    printf("LV2_INT4_OK validated=%d unavailable=0 stub=0\n", res.validated);
    return 0;
}
