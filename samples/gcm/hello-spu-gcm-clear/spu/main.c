/* hello-spu-gcm-clear (SPU side): build the six clear lists in local store
 * with the GCM writers of <cell/gcm_spu.h>, put them (and their word counts)
 * to the PPU's RSX-visible buffer, wait for the DMA, and exit.
 *
 * argument 1: the effective address of the PPU's spu_lists block.
 * Exit status: 0, or 1 when a list did not fit (the writers refused). */
#include <stdint.h>
#include <cell/gcm_spu.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "../source/lists.h"

static spu_lists out __attribute__((aligned(128)));

int main(uint64_t lists_ea)
{
    int status = 0;
    for (int k = 0; k < LIST_COUNT; ++k) {
        CellGcmContextData c;
        for (int i = 0; i < LIST_SLOT_WORDS; ++i)
            out.words[k][i] = 0;
        /* LIST_SLOT_WORDS words of storage: room for LIST_MAX_WORDS */
        cellGcmSetupContextData(&c, out.words[k], sizeof(out.words[k]), 0);
        BUILD_LIST(&c, list_colors[k]);
        out.count[k] = (uint32_t)(c.current - c.begin);
        if (out.count[k] == 0 || out.count[k] > LIST_MAX_WORDS)
            status = 1;
    }
    out.done = LISTS_DONE_MAGIC;

    const uint32_t tag = 1;
    mfc_put(&out, lists_ea, sizeof(out), tag, 0, 0);
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
    sys_spu_thread_exit(status);
    return 0;
}
