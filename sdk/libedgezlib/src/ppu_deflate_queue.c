/* PPU: the deflate queue and its tasks.  */
#include "ppu_queue.h"
#include "element.h"

extern const uint8_t ps3dk_edgezlib_deflate_task_elf[];

void edgeZlibAddDeflateQueueElement(EdgeZlibDeflateQHandle handle,
    const void *pInputUncompressedData, uint32_t uncompressedSize,
    void *pOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t *pOutputCompressedSize, uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag,
    uint16_t eventFlagBits, uint32_t level, EdgeZlibDeflateTaskProcessing processing)
{
    EdgeZlibDeflateQueueElement e;

    ez_deflate_element(&e, ez_ea(pInputUncompressedData), uncompressedSize, ez_ea(pOutputCompressedData),
        maxCompressedOutputSize, ez_ea(pOutputCompressedSize), ez_ea(pWorkToDoCounter),
        ez_ea(pEventFlag), eventFlagBits, level, processing);
    ez_push(handle, &e, 1);
}

bool edgeZlibTryAddDeflateQueueElement(EdgeZlibDeflateQHandle handle,
    const void *pInputUncompressedData, uint32_t uncompressedSize,
    void *pOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t *pOutputCompressedSize, uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag,
    uint16_t eventFlagBits, uint32_t level, EdgeZlibDeflateTaskProcessing processing)
{
    EdgeZlibDeflateQueueElement e;

    ez_deflate_element(&e, ez_ea(pInputUncompressedData), uncompressedSize, ez_ea(pOutputCompressedData),
        maxCompressedOutputSize, ez_ea(pOutputCompressedSize), ez_ea(pWorkToDoCounter),
        ez_ea(pEventFlag), eventFlagBits, level, processing);
    return ez_push(handle, &e, 0);
}

void edgeZlibRequestDeflateTaskExit(EdgeZlibDeflateQHandle handle)
{
    EdgeZlibDeflateQueueElement e;

    memset(&e, 0, sizeof e);
    e.m_requestExit = 1;
    ez_push(handle, &e, 1);
}

uint32_t edgeZlibGetDeflateQueueSize(uint32_t maxNumQueueEntries)
{
    return EDGE_ZLIB_GET_DEFLATE_QUEUE_SIZE(maxNumQueueEntries);
}

EdgeZlibDeflateQHandle edgeZlibCreateDeflateQueue(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
                                                void *pBuffer, uint32_t bufferSize)
{
    return ez_create_queue(pSpurs, maxNumQueueEntries, pBuffer, bufferSize,
                           sizeof(EdgeZlibDeflateQueueElement));
}

void edgeZlibShutdownDeflateQueue(EdgeZlibDeflateQHandle handle)
{
    ez_shutdown_queue(handle);
}

uint32_t edgeZlibGetDeflateTaskContextSaveSize(void)
{
    return EDGE_ZLIB_GET_DEFLATE_TASK_CONTEXT_SAVE_SIZE();
}

CellSpursTaskId edgeZlibCreateDeflateTask(CellSpursTaskset *pTaskSet, void *pTaskContext,
                                          EdgeZlibDeflateQHandle handle)
{
    return ez_create_task(pTaskSet, pTaskContext, handle, ps3dk_edgezlib_deflate_task_elf);
}

CellSpursTaskId edgeZlibCreateDeflateTask2(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
                                           EdgeZlibDeflateQHandle handle)
{
    return ez_create_task2(pTaskSet2, pTaskContext, handle, ps3dk_edgezlib_deflate_task_elf,
                           "edgezlib_deflate");
}
