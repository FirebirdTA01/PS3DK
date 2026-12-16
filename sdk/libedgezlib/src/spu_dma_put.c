/* Write local store to main memory, both at any address.  */
#include "edgezlib_dma.h"
#include <edge/zlib/edgezlib_spu.h>

void _edgeZlibUnalignedLargeDmaPut(const void *ls, uint32_t ea, uint32_t size, uint32_t tag)
{
    const uint8_t *p = (const uint8_t *)ls;
    uint8_t part[512 + 16] __attribute__((aligned(16)));

    if ((((uint32_t)p ^ ea) & 15) == 0) {
        ez_put_same(p, ea, size, tag);
        ez_wait(tag);
        return;
    }
    while (size) {
        uint32_t now = size < 512 ? size : 512;
        memcpy(part + (ea & 15), p, now);
        ez_put_same(part + (ea & 15), ea, now, tag);
        ez_wait(tag);
        p += now;
        ea += now;
        size -= now;
    }
}
