/* Every EDGE_ name of <edge/edge_dma.h> and <edge/edge_atomic.h> in a call.  */
#include <edge/edge_dma.h>
#include <edge/edge_atomic.h>
#include <edge/edge_version.h>

typedef char v[EDGE_SDK_VERSION == 0x130000 ? 1 : -1];

char ls[256] __attribute__((aligned(128)));

unsigned every_name(unsigned long long ea);
unsigned every_name(unsigned long long ea)
{
    unsigned r = 0;

    EDGE_DMA_GET(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_GETB(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_GETF(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_LARGE_GET(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_SMALL_GET(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_SMALL_GETF(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_LIST_GET(ls, ea, ls, 8, 1, 0, 0);
    EDGE_DMA_LIST_GETB(ls, ea, ls, 8, 1, 0, 0);
    EDGE_DMA_LIST_GETF(ls, ea, ls, 8, 1, 0, 0);
    EDGE_DMA_GETLLAR(ls, ea, 0, 0);
    EDGE_DMA_PUT(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_PUTB(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_PUTF(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_LARGE_PUT(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_SMALL_PUT(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_SMALL_PUTF(ls, ea, 8, 1, 0, 0);
    EDGE_DMA_LIST_PUT(ls, ea, ls, 8, 1, 0, 0);
    EDGE_DMA_LIST_PUTB(ls, ea, ls, 8, 1, 0, 0);
    EDGE_DMA_LIST_PUTF(ls, ea, ls, 8, 1, 0, 0);
    EDGE_DMA_PUTLLC(ls, ea, 0, 0);
    EDGE_DMA_PUTLLUC(ls, ea, 0, 0);
    EDGE_DMA_PUT_UINT32(7, ea, 1, 0, 0);
    r += EDGE_DMA_WAIT_ATOMIC_STATUS();
    r += EDGE_DMA_WAIT_TAG_STATUS_ALL(2);
    r += EDGE_ATOMIC_LOCK_LINE_32((uint32_t *)ls, ea);
    r += EDGE_ATOMIC_STORE_CONDITIONAL_32((uint32_t *)ls, ea, 1);
    r += EDGE_ATOMIC_LOCK_LINE_64((uint64_t *)ls, ea);
    r += EDGE_ATOMIC_STORE_CONDITIONAL_64((uint64_t *)ls, ea, 1);
    r += EDGE_ATOMIC_OR_32((uint32_t *)ls, ea, 1);
    r += EDGE_ATOMIC_INCR_32((uint32_t *)ls, ea);
    r += EDGE_ATOMIC_DECR_32((uint32_t *)ls, ea);
    r += EDGE_ATOMIC_ADD_32((uint32_t *)ls, ea, 1);
    r += EDGE_ATOMIC_SUB_32((uint32_t *)ls, ea, 1);
    return r;
}
