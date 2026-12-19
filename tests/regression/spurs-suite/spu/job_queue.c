/* spurs-suite job queue, SPU job (built with -mspurs-job-initialize; the
 * runtime's cellSpursJobMain2 calls this entry).
 * workArea.userData[0] = result slot EA, userData[1] = magic.
 *
 * The job changes its initialised data and its zero memory.  The job queue
 * keeps the image in local store for the next job, so each job reports what it
 * found: the first value again and zeros. */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <cell/spurs/job_descriptor.h>
#include <cell/spurs/job_context.h>

static volatile uint32_t s_count = 5;
static volatile uint32_t s_zero[1000];

void cellSpursJobQueueMain(CellSpursJobContext2 *ctx, CellSpursJob256 *job)
{
    __attribute__((aligned(16))) uint32_t buf[4];
    uint32_t found = 0;
    unsigned i;
    if (!job)
        return;
    for (i = 0; i < sizeof s_zero / sizeof s_zero[0]; ++i) {
        found |= s_zero[i];
        s_zero[i] = 0xffffffffu;
    }
    buf[0] = (uint32_t)job->workArea.userData[1];
    buf[1] = s_count;
    s_count = s_count + 100;
    buf[2] = ctx ? found : 0xdeadbeefu;
    buf[3] = 0x10b6u;
    mfc_put(buf, job->workArea.userData[0], sizeof buf, 0, 0, 0);
    mfc_write_tag_mask(1u << 0);
    mfc_read_tag_status_all();
}
