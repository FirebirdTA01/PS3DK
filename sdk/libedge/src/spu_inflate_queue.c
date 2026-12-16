/* SPU: put work into the inflate queue.  */
#include <cell/spurs/lfqueue.h>
#include "family.h"
#include "dma.h"
#include "element.h"

static int push(uint32_t queue, const T(InflateQueueElement) *e, uint32_t tag, int block)
{
    CellSpursLFQueuePushContainer c;
    int rc;

    cellSpursLFQueuePushContainerInitialize(&c, e, tag);
    rc = block ? cellSpursLFQueuePushBegin(queue, &c) : cellSpursLFQueueTryPushBegin(queue, &c);
    if (rc)
        return rc;
    return cellSpursLFQueuePushEnd(queue, &c);
}

void Q(AddInflateQueueElement)(T(InflateQHandle) handle,
    PROPERTIES
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompressedData, uint32_t expectedUncompressedSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    T(InflateTaskProcessing) processing, uint32_t dmaTag)
{
    T(InflateQueueElement) e;
    int rc;

    ez_inflate_element(&e, eaInputCompressedData, compressedSize, eaOutputUncompressedData, 0,
        expectedUncompressedSize, 0, eaWorkToDoCounter, eaEventFlag, eventFlagBits, processing);
    SET_PROPERTIES(&e);
    rc = push(handle, &e, dmaTag, 1);
    EDGE_ASSERT_MSG(rc == 0,
        (FAMILY_NAME ": push to the inflate queue failed: %08x\n", rc));
    (void)rc;
}

bool Q(TryAddInflateQueueElement)(T(InflateQHandle) handle,
    PROPERTIES
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompressedData, uint32_t expectedUncompressedSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    T(InflateTaskProcessing) processing, uint32_t dmaTag)
{
    T(InflateQueueElement) e;
    int rc;

    ez_inflate_element(&e, eaInputCompressedData, compressedSize, eaOutputUncompressedData, 0,
        expectedUncompressedSize, 0, eaWorkToDoCounter, eaEventFlag, eventFlagBits, processing);
    SET_PROPERTIES(&e);
    rc = push(handle, &e, dmaTag, 0);
    EDGE_ASSERT_MSG(rc == 0 || rc == CELL_SPURS_TASK_ERROR_AGAIN || rc == CELL_SPURS_TASK_ERROR_BUSY,
        (FAMILY_NAME ": push to the inflate queue failed: %08x\n", rc));
    return rc == 0;
}

void Q(AddInflateQueueElementPartialCopyOut)(T(InflateQHandle) handle,
    PROPERTIES
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    T(InflateTaskProcessing) processing, uint32_t dmaTag)
{
    T(InflateQueueElement) e;
    int rc;

    ez_inflate_element(&e, eaInputCompressedData, compressedSize, eaOutputUncompPartialBuff,
        outputUncompSkipBeginSize, outputUncompPartialBuffSize, outputUncompSkipEndSize,
        eaWorkToDoCounter, eaEventFlag, eventFlagBits, processing);
    SET_PROPERTIES(&e);
    rc = push(handle, &e, dmaTag, 1);
    EDGE_ASSERT_MSG(rc == 0,
        (FAMILY_NAME ": push to the inflate queue failed: %08x\n", rc));
    (void)rc;
}

bool Q(TryAddInflateQueueElementPartialCopyOut)(T(InflateQHandle) handle,
    PROPERTIES
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    T(InflateTaskProcessing) processing, uint32_t dmaTag)
{
    T(InflateQueueElement) e;
    int rc;

    ez_inflate_element(&e, eaInputCompressedData, compressedSize, eaOutputUncompPartialBuff,
        outputUncompSkipBeginSize, outputUncompPartialBuffSize, outputUncompSkipEndSize,
        eaWorkToDoCounter, eaEventFlag, eventFlagBits, processing);
    SET_PROPERTIES(&e);
    rc = push(handle, &e, dmaTag, 0);
    EDGE_ASSERT_MSG(rc == 0 || rc == CELL_SPURS_TASK_ERROR_AGAIN || rc == CELL_SPURS_TASK_ERROR_BUSY,
        (FAMILY_NAME ": push to the inflate queue failed: %08x\n", rc));
    return rc == 0;
}
