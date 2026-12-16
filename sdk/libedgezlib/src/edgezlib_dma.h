/* SPU: transfers between local store and any main memory address.  */
#ifndef PS3DK_EDGEZLIB_DMA_H
#define PS3DK_EDGEZLIB_DMA_H

#include <stdint.h>
#include <string.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>

#define EZ_DMA_MAX 16384u

static inline void ez_wait(uint32_t tag)
{
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
}

/* Whole quadwords; LS and EA are 16-byte aligned.  */
static inline void ez_get_quads(void *ls, uint32_t ea, uint32_t size, uint32_t tag)
{
    uint8_t *p = (uint8_t *)ls;
    while (size) {
        uint32_t now = size < EZ_DMA_MAX ? size : EZ_DMA_MAX;
        mfc_get(p, ea, now, tag, 0, 0);
        p += now;
        ea += now;
        size -= now;
    }
}

/* Fetch SIZE bytes from any address into BUF (16-byte aligned, CAP bytes, CAP
   a multiple of 16).  Returns where they lie, or NULL if they do not fit.  It
   reads the whole quadwords that hold the data, which never cross into
   another page, and waits for the transfer.  */
static inline const uint8_t *ez_fetch(uint8_t *buf, uint32_t cap, uint32_t ea,
                                      uint32_t size, uint32_t tag)
{
    uint32_t skew = ea & 15, head = 16 - skew;

    if (size > cap)
        return 0;
    if (size == 0)
        return buf;
    if (((skew + size + 15) & ~15u) <= cap) {
        ez_get_quads(buf, ea - skew, (skew + size + 15) & ~15u, tag);
        ez_wait(tag);
        return buf + skew;
    }
    /* The skew does not fit, so SIZE is more than CAP - 16 and at least 1:
       first quadword apart, then move the rest up.  */
    {
        vec_uchar16 first = spu_splats((unsigned char)0);
        ez_get_quads(&first, ea - skew, 16, tag);
        ez_get_quads(buf, ea + head, (size - head + 15) & ~15u, tag);
        ez_wait(tag);
        memmove(buf + head, buf, size - head);
        memcpy(buf, (const uint8_t *)&first + skew, head);
    }
    return buf;
}

/* Write exactly SIZE bytes; the low four bits of LS and EA are equal.  Does
   not wait.  */
static inline void ez_put_same(const uint8_t *ls, uint32_t ea, uint32_t size, uint32_t tag)
{
    while (size) {
        uint32_t now;
        if ((ea & 15) == 0 && size >= 16) {
            now = size & ~15u;
            if (now > EZ_DMA_MAX)
                now = EZ_DMA_MAX;
        } else {
            now = 8;
            while ((ea & (now - 1)) || now > size)
                now >>= 1;
        }
        mfc_put((volatile void *)ls, ea, now, tag, 0, 0);
        ls += now;
        ea += now;
        size -= now;
    }
}

#endif
