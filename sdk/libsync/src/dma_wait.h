/* dma_wait.h - wait for one DMA tag and leave the caller's tag mask as it was.
 *
 * These functions run inside the caller's program and share its MFC tag
 * mask.  A caller that selected its own tags once and then calls
 * mfc_read_tag_status_all() again must still wait for its own transfers.
 */
#ifndef PS3DK_LIBSYNC_DMA_WAIT_H
#define PS3DK_LIBSYNC_DMA_WAIT_H

#include <spu_mfcio.h>

static inline void sync_dma_wait(unsigned tag)
{
	const unsigned saved = mfc_read_tag_mask();
	mfc_write_tag_mask(1u << tag);
	(void)mfc_read_tag_status_all();
	mfc_write_tag_mask(saved);
}

#endif
