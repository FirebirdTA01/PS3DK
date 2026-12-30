/* The caller's MFC tag mask across a library call.
 *
 * A SPURS library function runs inside the caller's job or task and shares
 * its tag mask.  One that waits for its own DMA must put the mask back:
 * otherwise the caller's next mfc_read_tag_status_all() waits for the wrong
 * tag and reads local store before its data is there.  RPCS3 finishes DMA at
 * once and never shows the late data, but it does show the changed mask.
 *
 * A call that blocks can switch tasks, and the task manager resumes a task
 * with a mask of its own: every tag, or only tag 31 (measured).  A row puts
 * such a call in MAY_SWITCH(); only there these two masks are accepted.
 */
#ifndef SUITE_SPU_TAG_MASK_H
#define SUITE_SPU_TAG_MASK_H

#include <spu_mfcio.h>

#define MASK_MARK (1u << 19)            /* a tag no library and no row uses */
#define MASK_ALL 0xffffffffu            /* after a task switch: one of these two */
#define MASK_TAG31 (1u << 31)
#define MASK_STEP 1000u                 /* added to the step of a call that changed the mask */

static unsigned mask_seen = MASK_MARK;  /* the first wrong mask, or the mark */
static unsigned mask_may_switch;        /* set for one check by MAY_SWITCH() */

static inline void mask_check(void)
{
    const unsigned now = mfc_read_tag_mask();
    if (mask_seen == MASK_MARK && !(mask_may_switch && (now == MASK_ALL || now == MASK_TAG31)))
        mask_seen = now;
    mask_may_switch = 0;
    mfc_write_tag_mask(MASK_MARK);
}

/* the value of a call that can block */
#define MAY_SWITCH(call) (mask_may_switch = 1, (call))

/* the value of `expr`, evaluated under the mark; the row's own mask is kept */
#define KEEPS_MASK(expr) __extension__ ({ \
        const unsigned row_ = mfc_read_tag_mask(); \
        mfc_write_tag_mask(MASK_MARK); \
        __typeof__(expr) v_ = (expr); \
        mask_check(); \
        mfc_write_tag_mask(row_); \
        v_; })

#endif
