/* SPU: put work into the deflate queue.  */
#include <cell/spurs/lfqueue.h>
#include "family.h"
#include "dma.h"
#include "element.h"

static int push(uint32_t queue, const T(DeflateQueueElement) *e, uint32_t tag, int block)
{
    CellSpursLFQueuePushContainer c;
    int rc;

    cellSpursLFQueuePushContainerInitialize(&c, e, tag);
    rc = block ? cellSpursLFQueuePushBegin(queue, &c) : cellSpursLFQueueTryPushBegin(queue, &c);
    if (rc)
        return rc;
    return cellSpursLFQueuePushEnd(queue, &c);
}

void Q(AddDeflateQueueElement)(T(DeflateQHandle) handle,
    uint32_t eaInputUncompressedData, uint32_t uncompressedSize,
    uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t eaOutputCompressedSize, uint32_t eaWorkToDoCounter, uint32_t eaEventFlag,
    uint16_t eventFlagBits, LEVEL T(DeflateTaskProcessing) processing,
    uint32_t dmaTag)
{
    T(DeflateQueueElement) e;
    int rc;

    ez_deflate_element(&e, eaInputUncompressedData, uncompressedSize, eaOutputCompressedData,
        maxCompressedOutputSize, eaOutputCompressedSize, eaWorkToDoCounter, eaEventFlag,
        eventFlagBits, processing);
    SET_LEVEL(&e);
    rc = push(handle, &e, dmaTag, 1);
    EDGE_ASSERT_MSG(rc == 0,
        (FAMILY_NAME ": push to the deflate queue failed: %08x\n", rc));
    (void)rc;
}

bool Q(TryAddDeflateQueueElement)(T(DeflateQHandle) handle,
    uint32_t eaInputUncompressedData, uint32_t uncompressedSize,
    uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t eaOutputCompressedSize, uint32_t eaWorkToDoCounter, uint32_t eaEventFlag,
    uint16_t eventFlagBits, LEVEL T(DeflateTaskProcessing) processing,
    uint32_t dmaTag)
{
    T(DeflateQueueElement) e;
    int rc;

    ez_deflate_element(&e, eaInputUncompressedData, uncompressedSize, eaOutputCompressedData,
        maxCompressedOutputSize, eaOutputCompressedSize, eaWorkToDoCounter, eaEventFlag,
        eventFlagBits, processing);
    SET_LEVEL(&e);
    rc = push(handle, &e, dmaTag, 0);
    EDGE_ASSERT_MSG(rc == 0 || rc == CELL_SPURS_TASK_ERROR_AGAIN || rc == CELL_SPURS_TASK_ERROR_BUSY,
        (FAMILY_NAME ": push to the deflate queue failed: %08x\n", rc));
    return rc == 0;
}
