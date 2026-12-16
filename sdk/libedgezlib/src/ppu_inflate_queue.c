/* PPU: the inflate queue and its tasks.  */
#include "ppu_queue.h"
#include "element.h"

extern const uint8_t ps3dk_edgezlib_inflate_task_elf[];

void edgeZlibAddInflateQueueElement(EdgeZlibInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing)
{
    EdgeZlibInflateQueueElement e;

    ez_inflate_element(&e, ez_ea(pInputCompressedData), compressedSize, ez_ea(pOutputUncompressed), 0,
        expectedUncompressedSize, 0, ez_ea(pWorkToDoCounter), ez_ea(pEventFlag), eventFlagBits, processing);
    ez_push(handle, &e, 1);
}

bool edgeZlibTryAddInflateQueueElement(EdgeZlibInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing)
{
    EdgeZlibInflateQueueElement e;

    ez_inflate_element(&e, ez_ea(pInputCompressedData), compressedSize, ez_ea(pOutputUncompressed), 0,
        expectedUncompressedSize, 0, ez_ea(pWorkToDoCounter), ez_ea(pEventFlag), eventFlagBits, processing);
    return ez_push(handle, &e, 0);
}

void edgeZlibAddInflateQueueElementPartialCopyOut(EdgeZlibInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing)
{
    EdgeZlibInflateQueueElement e;

    ez_inflate_element(&e, ez_ea(pInputCompressedData), compressedSize, ez_ea(pOutputUncompPartialBuff),
        outputUncompSkipBeginSize, outputUncompPartialBuffSize, outputUncompSkipEndSize,
        ez_ea(pWorkToDoCounter), ez_ea(pEventFlag), eventFlagBits, processing);
    ez_push(handle, &e, 1);
}

bool edgeZlibTryAddInflateQueueElementPartialCopyOut(EdgeZlibInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing)
{
    EdgeZlibInflateQueueElement e;

    ez_inflate_element(&e, ez_ea(pInputCompressedData), compressedSize, ez_ea(pOutputUncompPartialBuff),
        outputUncompSkipBeginSize, outputUncompPartialBuffSize, outputUncompSkipEndSize,
        ez_ea(pWorkToDoCounter), ez_ea(pEventFlag), eventFlagBits, processing);
    return ez_push(handle, &e, 0);
}

void edgeZlibRequestInflateTaskExit(EdgeZlibInflateQHandle handle)
{
    EdgeZlibInflateQueueElement e;

    memset(&e, 0, sizeof e);
    e.m_requestExit = 1;
    ez_push(handle, &e, 1);
}

uint32_t edgeZlibGetInflateQueueSize(uint32_t maxNumQueueEntries)
{
    return EDGE_ZLIB_GET_INFLATE_QUEUE_SIZE(maxNumQueueEntries);
}

EdgeZlibInflateQHandle edgeZlibCreateInflateQueue(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
                                                void *pBuffer, uint32_t bufferSize)
{
    return ez_create_queue(pSpurs, maxNumQueueEntries, pBuffer, bufferSize,
                           sizeof(EdgeZlibInflateQueueElement));
}

void edgeZlibShutdownInflateQueue(EdgeZlibInflateQHandle handle)
{
    ez_shutdown_queue(handle);
}

uint32_t edgeZlibGetInflateTaskContextSaveSize(void)
{
    return EDGE_ZLIB_GET_INFLATE_TASK_CONTEXT_SAVE_SIZE();
}

CellSpursTaskId edgeZlibCreateInflateTask(CellSpursTaskset *pTaskSet, void *pTaskContext,
                                          EdgeZlibInflateQHandle handle)
{
    return ez_create_task(pTaskSet, pTaskContext, handle, ps3dk_edgezlib_inflate_task_elf);
}

CellSpursTaskId edgeZlibCreateInflateTask2(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
                                           EdgeZlibInflateQHandle handle)
{
    return ez_create_task2(pTaskSet2, pTaskContext, handle, ps3dk_edgezlib_inflate_task_elf,
                           "edgezlib_inflate");
}

/* The older name of the same question.  */
uint32_t edgeZlibGetTaskContextSaveSize(void)
{
    return edgeZlibGetInflateTaskContextSaveSize();
}
