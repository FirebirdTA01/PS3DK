/* PPU: the inflate queue and its tasks.  */
#include "ppu_queue.h"
#include "element.h"

extern const uint8_t INFLATE_ELF[];

void Q(AddInflateQueueElement)(T(InflateQHandle) handle,
    PROPERTIES
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    T(InflateTaskProcessing) processing)
{
    T(InflateQueueElement) e;

    ez_inflate_element(&e, ez_ea(pInputCompressedData), compressedSize, ez_ea(pOutputUncompressed), 0,
        expectedUncompressedSize, 0, ez_ea(pWorkToDoCounter), ez_ea(pEventFlag), eventFlagBits, processing);
    SET_PROPERTIES(&e);
    ez_push(handle, &e, 1);
}

bool Q(TryAddInflateQueueElement)(T(InflateQHandle) handle,
    PROPERTIES
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    T(InflateTaskProcessing) processing)
{
    T(InflateQueueElement) e;

    ez_inflate_element(&e, ez_ea(pInputCompressedData), compressedSize, ez_ea(pOutputUncompressed), 0,
        expectedUncompressedSize, 0, ez_ea(pWorkToDoCounter), ez_ea(pEventFlag), eventFlagBits, processing);
    SET_PROPERTIES(&e);
    return ez_push(handle, &e, 0);
}

void Q(AddInflateQueueElementPartialCopyOut)(T(InflateQHandle) handle,
    PROPERTIES
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    T(InflateTaskProcessing) processing)
{
    T(InflateQueueElement) e;

    ez_inflate_element(&e, ez_ea(pInputCompressedData), compressedSize, ez_ea(pOutputUncompPartialBuff),
        outputUncompSkipBeginSize, outputUncompPartialBuffSize, outputUncompSkipEndSize,
        ez_ea(pWorkToDoCounter), ez_ea(pEventFlag), eventFlagBits, processing);
    SET_PROPERTIES(&e);
    ez_push(handle, &e, 1);
}

bool Q(TryAddInflateQueueElementPartialCopyOut)(T(InflateQHandle) handle,
    PROPERTIES
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    T(InflateTaskProcessing) processing)
{
    T(InflateQueueElement) e;

    ez_inflate_element(&e, ez_ea(pInputCompressedData), compressedSize, ez_ea(pOutputUncompPartialBuff),
        outputUncompSkipBeginSize, outputUncompPartialBuffSize, outputUncompSkipEndSize,
        ez_ea(pWorkToDoCounter), ez_ea(pEventFlag), eventFlagBits, processing);
    SET_PROPERTIES(&e);
    return ez_push(handle, &e, 0);
}

void Q(RequestInflateTaskExit)(T(InflateQHandle) handle)
{
    T(InflateQueueElement) e;

    memset(&e, 0, sizeof e);
    e.m_requestExit = 1;
    ez_push(handle, &e, 1);
}

uint32_t Q(GetInflateQueueSize)(uint32_t maxNumQueueEntries)
{
    return QUEUE_SIZE(maxNumQueueEntries);
}

T(InflateQHandle) Q(CreateInflateQueue)(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
                                                void *pBuffer, uint32_t bufferSize)
{
    return ez_create_queue(pSpurs, maxNumQueueEntries, pBuffer, bufferSize,
                           sizeof(T(InflateQueueElement)));
}

void Q(ShutdownInflateQueue)(T(InflateQHandle) handle)
{
    ez_shutdown_queue(handle);
}

uint32_t Q(GetInflateTaskContextSaveSize)(void)
{
    return TASK_CONTEXT_SIZE;
}

CellSpursTaskId Q(CreateInflateTask)(CellSpursTaskset *pTaskSet, void *pTaskContext,
                                          T(InflateQHandle) handle)
{
    return ez_create_task(pTaskSet, pTaskContext, handle, INFLATE_ELF);
}

CellSpursTaskId Q(CreateInflateTask2)(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
                                           T(InflateQHandle) handle)
{
    return ez_create_task2(pTaskSet2, pTaskContext, handle, INFLATE_ELF,
                           FAMILY_NAME "_inflate");
}

#ifdef EDGE_ZLIB
/* The older name of the same question.  */
uint32_t Q(GetTaskContextSaveSize)(void)
{
    return Q(GetInflateTaskContextSaveSize)();
}
#endif
