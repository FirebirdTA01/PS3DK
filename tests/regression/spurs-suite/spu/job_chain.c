/* spurs-suite job chain, SPU job (built with -mspurs-job).
 * workArea.userData[0] = result slot EA, userData[1] = magic.
 * The marker it reports comes through a function pointer table and a
 * pointer global: addresses held in job data must be valid where the job
 * manager runs the job.
 * The zero memory is larger than the rest of the image: it has to be zero, and
 * the image has to claim it (bit 8 of word 1 reports other values). */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <cell/spurs/job_chain.h>
#include <cell/spurs/job_context.h>

/* heap 256 B, stack 4 KB: the job binary wrapper requires the LS parameters */
__asm__(
    ".pushsection .data\n"
    ".global _cell_spu_ls_param\n"
    ".align 4\n"
    ".type _cell_spu_ls_param, @object\n"
    ".size _cell_spu_ls_param, 16\n"
    "_cell_spu_ls_param:\n"
    ".long 0x100, 0x1000, 0, 0\n"
    ".popsection\n"
    ".pushsection .cell_spu_ls_param\n"
    ".long 0x100, 0x1000\n"
    ".popsection\n");

/* volatile: read from memory at run time, not folded by the compiler */
static const uint32_t k_marker = 0x10b5u;
static const uint32_t *volatile p_marker = &k_marker;
static uint32_t marker(void) { return *p_marker; }
static uint32_t (*volatile marker_fn[1])(void) = { marker };

static volatile uint32_t s_zero[4096];

void cellSpursJobMain2(CellSpursJobContext2 *ctx, CellSpursJob256 *job)
{
    __attribute__((aligned(16))) uint32_t buf[4];
    uint32_t found = 0;
    unsigned i;
    for (i = 0; i < sizeof s_zero / sizeof s_zero[0]; ++i)
        found |= s_zero[i];
    buf[0] = (uint32_t)job->workArea.userData[1];
    buf[1] = ctx->dmaTag | (found ? 0x100u : 0);
    buf[2] = (uint32_t)job->header.eaBinary;
    buf[3] = marker_fn[0]();
    mfc_put(buf, job->workArea.userData[0], sizeof buf, ctx->dmaTag, 0, 0);
    mfc_write_tag_mask(1u << ctx->dmaTag);
    mfc_read_tag_status_all();
}
