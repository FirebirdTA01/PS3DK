/*
 * hello-lv2-internal-3 - observed probe for Batch 3 provisional internal LV2
 * register interfaces (<sys/prx.h>, <sys/rsx.h>).
 *
 * Probed call:
 *   1. sys_rsx_memory_free(0xffffffffU)  (syscall 669)
 *
 * Prints:
 *   LV2_INT3_OK validated=1 unavailable=0
 *   LV2_INT3_UNAVAILABLE validated=0 unavailable=1
 *   LV2_INT3_FAIL fails=1 ... (exit 1)
 */
#include <stdint.h>
#include <stdio.h>

#include <sys/process.h>
#include <sys/prx.h>
#include <sys/rsx.h>

#include "lv2_internal_3_judge.h"

SYS_PROCESS_PARAM(1001, 0x10000);

int main(void)
{
    const uint32_t invalid_id = 0xffffffffU;
    Ps3tcLv2Int3Result res;
    int rc;

    printf("hello-lv2-internal-3: probe for Batch 3 (PRX + RSX)\n");
    printf("  not-run (by design): _sys_prx_*(485,488-490,498-499), "
           "sys_rsx_device_open/close(666-667), memory_allocate(668), "
           "context_*(670-674), device_map/unmap(675-676), attribute(677)\n");

    rc = sys_rsx_memory_free(invalid_id);
    ps3tc_eval_lv2_int3(rc, &res);
    printf("  %-7s %-38s rc=0x%08x\n",
           ps3tc_int3_outcome_str(res.rsx_mem_free),
           "sys_rsx_memory_free(invalid)", (unsigned)rc);

    if (res.verdict == PS3TC_INT3_VERDICT_FAIL) {
        printf("LV2_INT3_FAIL fails=%d validated=%d unavailable=%d\n",
               res.fails, res.validated, res.unavailable);
        return 1;
    }
    if (res.verdict == PS3TC_INT3_VERDICT_UNAVAILABLE) {
        printf("LV2_INT3_UNAVAILABLE validated=%d unavailable=%d\n",
               res.validated, res.unavailable);
        return 0;
    }

    printf("LV2_INT3_OK validated=%d unavailable=0\n", res.validated);
    return 0;
}
