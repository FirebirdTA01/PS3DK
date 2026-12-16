/* The task: is .bss zero, and does .data have its values?  Then it fills both,
 * so that the next run on this SPU finds them if nobody clears them. */
#include <stdint.h>
#include <string.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <spu_printf.h>

#include <cell/spurs/spu_task.h>
#include <cell/spurs/task_types.h>

#include "../../common/result.h"

static unsigned char big[96 * 1024];
static uint32_t small_one;              /* its own variable in .bss */
static uint32_t value = DATA_VALUE;     /* .data */

void cellSpursMain(qword arg_task, uint64_t arg_taskset)
{
    static task_result out __attribute__((aligned(16)));
    const uint32_t first_small = small_one;
    const uint32_t first_value = value;
    uint32_t dirty = 0;
    (void)arg_taskset;

    /* Hide the array from the compiler, which knows that .bss is zero. */
    unsigned char *p = big;
    __asm__("" : "+r"(p) : : "memory");
    for (uint32_t i = 0; i < sizeof(big); i++)
        dirty += p[i] != 0;
    memset(p, 0xa5, sizeof(big));
    __asm__("" : : "r"(p) : "memory");
    small_one = 0xa5a5a5a5u;
    value++;

    const uint32_t run = spu_extract((vec_uint4)arg_task, 1);
    spu_printf("TASKSTART run %d: %d bytes of .bss are not zero\n", (int)run, (int)dirty);

    out.dirty = dirty;
    out.small_one = first_small;
    out.value = first_value;
    out.done = DONE_VALUE;
    mfc_put(&out, spu_extract((vec_uint4)arg_task, 0), sizeof(out), 0, 0, 0);
    mfc_write_tag_mask(1u << 0);
    mfc_read_tag_status_all();
    cellSpursTaskExit(0);
}
