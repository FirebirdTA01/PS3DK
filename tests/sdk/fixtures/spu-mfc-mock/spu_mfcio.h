/* Host stand-in for spu_mfcio.h: SPU library sources compile unchanged on
 * the host and their DMA becomes copies into a simulated main memory
 * (see mfc_mock.h).  Only the commands the SDK's SPU libraries use exist.
 */
#ifndef MFC_MOCK_SPU_MFCIO_H
#define MFC_MOCK_SPU_MFCIO_H

#include <stdint.h>
#include <spu_intrinsics.h>   /* as the real header does */

#define MFC_PUTLLC_STATUS  0x00000001u
#define MFC_PUT_CMD        0x20u
#define MFC_GET_CMD        0x40u
#define MFC_PUTLLUC_CMD    0xb0u
#define MFC_PUTLLC_CMD     0xb4u
#define MFC_GETLLAR_CMD    0xd0u

void mfc_mock_command(volatile void *ls, uint64_t ea, uint32_t size,
                      uint32_t tag, uint32_t cmd);
uint32_t mfc_mock_atomic_status(void);
extern uint32_t mfc_mock_tag_mask;
uint32_t mfc_mock_tag_wait(void);
uint32_t mfc_mock_tag_wait_any(void);

typedef struct mfc_list_element {
    uint64_t notify   :  1;
    uint64_t reserved : 16;
    uint64_t size     : 15;
    uint64_t eal      : 32;
} mfc_list_element_t;
void mfc_mock_list_get(volatile void *ls, uint64_t ea, const mfc_list_element_t *list,
                       uint32_t bytes, uint32_t tag);

#define mfc_put(ls, ea, size, tag, tid, rid) \
    mfc_mock_command((ls), (ea), (size), (tag), MFC_PUT_CMD)
#define mfc_get(ls, ea, size, tag, tid, rid) \
    mfc_mock_command((ls), (ea), (size), (tag), MFC_GET_CMD)
#define mfc_getl(ls, ea, list, bytes, tag, tid, rid) \
    mfc_mock_list_get((ls), (ea), (list), (bytes), (tag))
#define mfc_getllar(ls, ea, tid, rid) \
    mfc_mock_command((ls), (ea), 128, 0, MFC_GETLLAR_CMD)
#define mfc_putllc(ls, ea, tid, rid) \
    mfc_mock_command((ls), (ea), 128, 0, MFC_PUTLLC_CMD)
#define mfc_putlluc(ls, ea, tid, rid) \
    mfc_mock_command((ls), (ea), 128, 0, MFC_PUTLLUC_CMD)
#define mfc_read_atomic_status() mfc_mock_atomic_status()
#define mfc_write_tag_mask(mask) ((void)(mfc_mock_tag_mask = (mask)))
#define mfc_read_tag_mask() (mfc_mock_tag_mask)
#define mfc_read_tag_status_all() mfc_mock_tag_wait()
#define mfc_read_tag_status_any() mfc_mock_tag_wait_any()

/* The inbound mailbox belongs to the test.  The decrementer counts its reads. */
uint32_t mfc_mock_in_mbox(void);
#define spu_read_in_mbox() mfc_mock_in_mbox()
extern uint32_t mfc_mock_decrementer;
#define spu_write_decrementer(value) ((void)(mfc_mock_decrementer = (value)))
#define spu_read_decrementer() (mfc_mock_decrementer--)

/* The simulation has no PPU event port: a write to a mailbox stops the test. */
#define SPU_WrOutMbox      28
#define SPU_WrOutIntrMbox  30
void mfc_mock_mailbox(int channel, uint32_t value);
#define spu_writech(channel, value) mfc_mock_mailbox((channel), (value))

#endif /* MFC_MOCK_SPU_MFCIO_H */
