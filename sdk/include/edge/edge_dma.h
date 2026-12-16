/* SPU: the transfer functions of <cell/dma.h> under their EDGE_ names.  Empty on
   the PPU. */
#ifndef PS3DK_EDGE_DMA_H
#define PS3DK_EDGE_DMA_H

#ifdef __SPU__
#include <cell/dma.h>

#define EDGE_DMA_GET                 cellDmaGet
#define EDGE_DMA_GETB                cellDmaGetb
#define EDGE_DMA_GETF                cellDmaGetf
#define EDGE_DMA_LARGE_GET           cellDmaLargeGet
#define EDGE_DMA_SMALL_GET           cellDmaSmallGet
#define EDGE_DMA_SMALL_GETF          cellDmaSmallGetf
#define EDGE_DMA_LIST_GET            cellDmaListGet
#define EDGE_DMA_LIST_GETB           cellDmaListGetb
#define EDGE_DMA_LIST_GETF           cellDmaListGetf
#define EDGE_DMA_GETLLAR             cellDmaGetllar
#define EDGE_DMA_PUT                 cellDmaPut
#define EDGE_DMA_PUTB                cellDmaPutb
#define EDGE_DMA_PUTF                cellDmaPutf
#define EDGE_DMA_LARGE_PUT           cellDmaLargePut
#define EDGE_DMA_SMALL_PUT           cellDmaSmallPut
#define EDGE_DMA_SMALL_PUTF          cellDmaSmallPutf
#define EDGE_DMA_LIST_PUT            cellDmaListPut
#define EDGE_DMA_LIST_PUTB           cellDmaListPutb
#define EDGE_DMA_LIST_PUTF           cellDmaListPutf
#define EDGE_DMA_PUTLLC              cellDmaPutllc
#define EDGE_DMA_PUTLLUC             cellDmaPutlluc
#define EDGE_DMA_PUT_UINT32          cellDmaPutUint32
#define EDGE_DMA_WAIT_ATOMIC_STATUS  cellDmaWaitAtomicStatus
#define EDGE_DMA_WAIT_TAG_STATUS_ALL cellDmaWaitTagStatusAll
#endif

#endif
