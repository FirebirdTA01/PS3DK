/* what sdk/libmstream/spu/ms_worker.c takes from it, for the host (worker.c) */
#ifndef HOST_SPU_MFCIO_H
#define HOST_SPU_MFCIO_H
#include <stdint.h>
void mfc_get(volatile void *ls, uint64_t ea, uint32_t bytes, uint32_t tag, uint32_t tid, uint32_t rid);
void mfc_put(volatile void *ls, uint64_t ea, uint32_t bytes, uint32_t tag, uint32_t tid, uint32_t rid);
void mfc_putf(volatile void *ls, uint64_t ea, uint32_t bytes, uint32_t tag, uint32_t tid, uint32_t rid);
void mfc_write_tag_mask(uint32_t mask);
uint32_t mfc_read_tag_status_all(void);
uint32_t spu_read_in_mbox(void);
#endif
