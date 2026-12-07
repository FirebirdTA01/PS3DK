/*
 * hello-lv2-internal-2 - observed probes for Batch 2 provisional internal LV2
 * register interfaces (<sys/io_buffer.h>, <sys/trace.h>).
 *
 * Probed calls:
 *   1. sys_io_buffer_allocate(0xffffffffU, &block)  (syscall 626; sentinel block)
 *   2. sys_io_buffer_free(0xffffffffU, 0)           (syscall 627)
 *
 * Prints:
 *   LV2_INT2_OK validated=2 unavailable=0
 *   LV2_INT2_UNAVAILABLE validated=<v> unavailable=<u>
 *   LV2_INT2_FAIL fails=<f> ... (exit 1)
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <sys/process.h>
#include <sys/io_buffer.h>
#include <sys/trace.h>

#include "lv2_internal_2_judge.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static void log_probe(const char *name, int rc, Ps3tcLv2Int2Outcome oc)
{
    printf("  %-7s %-38s rc=0x%08x\n",
           ps3tc_int2_outcome_str(oc), name, (unsigned)rc);
}

int main(void)
{
    const sys_io_buffer_t invalid_handle = 0xffffffffU;
    sys_addr_t block = PS3TC_LV2_INT2_BLOCK_SENTINEL;
    Ps3tcLv2Int2Run run;
    Ps3tcLv2Int2Result res;

    memset(&run, 0, sizeof(run));
    printf("hello-lv2-internal-2: probes for Batch 2 (io_buffer + trace)\n");
    printf("  not-run (by design): sys_io_buffer_create(624), "
           "sys_io_buffer_destroy(625), sys_trace_allocate_buffer(67), "
           "sys_trace_free_buffer(68), sys_trace_create2(69), "
           "sys_trace_create2_in_cbepm(77)\n");

    run.alloc_rc    = sys_io_buffer_allocate(invalid_handle, &block);
    run.block_after = (uint32_t)block;
    run.free_rc     = sys_io_buffer_free(invalid_handle, 0);

    ps3tc_eval_lv2_int2(&run, &res);

    log_probe("sys_io_buffer_allocate(invalid)", run.alloc_rc, res.alloc_inv);
    log_probe("sys_io_buffer_free(invalid,0)", run.free_rc, res.free_inv);

    if (res.verdict == PS3TC_INT2_VERDICT_FAIL) {
        printf("LV2_INT2_FAIL fails=%d validated=%d unavailable=%d\n",
               res.fails, res.validated, res.unavailable);
        return 1;
    }
    if (res.verdict == PS3TC_INT2_VERDICT_UNAVAILABLE) {
        printf("LV2_INT2_UNAVAILABLE validated=%d unavailable=%d\n",
               res.validated, res.unavailable);
        return 0;
    }

    printf("LV2_INT2_OK validated=%d unavailable=0\n", res.validated);
    return 0;
}
