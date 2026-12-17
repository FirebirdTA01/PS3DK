/* PPU: the deflate queue and its tasks.  */
#include "ppu_queue.h"
#include "element.h"

extern const uint8_t DEFLATE_ELF[];

void Q(AddDeflateQueueElement)(T(DeflateQHandle) handle,
    const void *pInputUncompressedData, uint32_t uncompressedSize,
    void *pOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t *pOutputCompressedSize, uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag,
    uint16_t eventFlagBits, LEVEL T(DeflateTaskProcessing) processing)
{
    T(DeflateQueueElement) e;

    ez_deflate_element(&e, ez_ea(pInputUncompressedData), uncompressedSize, ez_ea(pOutputCompressedData),
        maxCompressedOutputSize, ez_ea(pOutputCompressedSize), ez_ea(pWorkToDoCounter),
        ez_ea(pEventFlag), eventFlagBits, processing);
    SET_LEVEL(&e);
    ez_push(handle, &e, 1);
}

bool Q(TryAddDeflateQueueElement)(T(DeflateQHandle) handle,
    const void *pInputUncompressedData, uint32_t uncompressedSize,
    void *pOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t *pOutputCompressedSize, uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag,
    uint16_t eventFlagBits, LEVEL T(DeflateTaskProcessing) processing)
{
    T(DeflateQueueElement) e;

    ez_deflate_element(&e, ez_ea(pInputUncompressedData), uncompressedSize, ez_ea(pOutputCompressedData),
        maxCompressedOutputSize, ez_ea(pOutputCompressedSize), ez_ea(pWorkToDoCounter),
        ez_ea(pEventFlag), eventFlagBits, processing);
    SET_LEVEL(&e);
    return ez_push(handle, &e, 0);
}

void Q(RequestDeflateTaskExit)(T(DeflateQHandle) handle)
{
    T(DeflateQueueElement) e;

    memset(&e, 0, sizeof e);
    e.m_requestExit = 1;
    ez_push(handle, &e, 1);
}

uint32_t Q(GetDeflateQueueSize)(uint32_t maxNumQueueEntries)
{
    return QUEUE_SIZE(maxNumQueueEntries);
}

T(DeflateQHandle) Q(CreateDeflateQueue)(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
                                                void *pBuffer, uint32_t bufferSize)
{
    return ez_create_queue(pSpurs, maxNumQueueEntries, pBuffer, bufferSize,
                           sizeof(T(DeflateQueueElement)));
}

void Q(ShutdownDeflateQueue)(T(DeflateQHandle) handle)
{
    ez_shutdown_queue(handle);
}

uint32_t Q(GetDeflateTaskContextSaveSize)(void)
{
    return TASK_CONTEXT_SIZE;
}

CellSpursTaskId Q(CreateDeflateTask)(CellSpursTaskset *pTaskSet, void *pTaskContext,
                                          T(DeflateQHandle) handle)
{
    return ez_create_task(pTaskSet, pTaskContext, handle, DEFLATE_ELF);
}

CellSpursTaskId Q(CreateDeflateTask2)(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
                                           T(DeflateQHandle) handle)
{
    return ez_create_task2(pTaskSet2, pTaskContext, handle, DEFLATE_ELF,
                           FAMILY_NAME "_deflate");
}
