/* edge/zlib/edgezlib_ppu.h - compress and decompress segments of up to 64 KB
   on the SPUs (libedgezlib.a; link -lspurs_stub -lsync_stub).

   The data is raw deflate data (RFC 1951), without a zlib or gzip header.  Use:
   create a queue and one task for each SPU that may work, add elements, wait on
   the counter or the event flag, request one exit for each task, join the tasks
   and shut the queue down.

   pWorkToDoCounter: set it to the number of segments; each finished segment
   takes one off, and a failed one also sets the high bit.  pEventFlag: gets
   eventFlagBits when the counter reaches zero, or after this segment if there
   is no counter.  Both may be NULL.

   Nothing that a task reads or writes (data, counter, size) may lie on the
   stack of a PPU thread: SPUs have no access to it.  */
#ifndef PS3DK_EDGEZLIB_PPU_H
#define PS3DK_EDGEZLIB_PPU_H

#include <stdbool.h>
#include <edge/edge_stdint.h>
#include <edge/zlib/edgezlib_inflate_queue_element.h>
#include <edge/zlib/edgezlib_deflate_queue_element.h>
#include <cell/spurs/types.h>
#include <cell/spurs/task_types.h>
#include <cell/spurs/event_flag.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void *EdgeZlibInflateQHandle;
typedef void *EdgeZlibDeflateQHandle;

/* Queues: at most 32767 entries, a buffer aligned to 128 bytes.  NULL if the
   queue cannot be created.  */
enum { kEdgeZlibInflateQueueAlign = 128 };
enum { kEdgeZlibDeflateQueueAlign = 128 };
#define EDGE_ZLIB_INFLATE_QUEUE_ALIGN (128)
#define EDGE_ZLIB_DEFLATE_QUEUE_ALIGN (128)
#define EDGE_ZLIB_GET_INFLATE_QUEUE_SIZE(maxNumQueueEntries) (128 + ((maxNumQueueEntries) * 32))
#define EDGE_ZLIB_GET_DEFLATE_QUEUE_SIZE(maxNumQueueEntries) (128 + ((maxNumQueueEntries) * 32))

/* Tasks: each needs its own context buffer, aligned to 16 bytes.  */
#define EDGE_ZLIB_GET_INFLATE_TASK_CONTEXT_SAVE_SIZE() (1024 + 2048)
#define EDGE_ZLIB_GET_DEFLATE_TASK_CONTEXT_SAVE_SIZE() (1024 + 2048)
#define EDGE_ZLIB_SPURS_TASK_2

/* The inflate queue.  Add waits while the queue is full; TryAdd returns false.  */
void edgeZlibAddInflateQueueElement(EdgeZlibInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing);
bool edgeZlibTryAddInflateQueueElement(EdgeZlibInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing);
void edgeZlibAddInflateQueueElementPartialCopyOut(EdgeZlibInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing);
bool edgeZlibTryAddInflateQueueElementPartialCopyOut(EdgeZlibInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing);
void edgeZlibRequestInflateTaskExit(EdgeZlibInflateQHandle handle);
uint32_t edgeZlibGetInflateQueueSize(uint32_t maxNumQueueEntries);
EdgeZlibInflateQHandle edgeZlibCreateInflateQueue(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
    void *pBuffer, uint32_t bufferSize);
void edgeZlibShutdownInflateQueue(EdgeZlibInflateQHandle handle);
uint32_t edgeZlibGetInflateTaskContextSaveSize(void);
CellSpursTaskId edgeZlibCreateInflateTask(CellSpursTaskset *pTaskSet, void *pTaskContext,
    EdgeZlibInflateQHandle handle) __attribute__((deprecated));
CellSpursTaskId edgeZlibCreateInflateTask2(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
    EdgeZlibInflateQHandle handle);
uint32_t edgeZlibGetTaskContextSaveSize(void);

/* The deflate queue.  */
void edgeZlibAddDeflateQueueElement(EdgeZlibDeflateQHandle handle,
    const void *pInputUncompressedData, uint32_t uncompressedSize,
    void *pOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t *pOutputCompressedSize, uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag,
    uint16_t eventFlagBits, uint32_t level, EdgeZlibDeflateTaskProcessing processing);
bool edgeZlibTryAddDeflateQueueElement(EdgeZlibDeflateQHandle handle,
    const void *pInputUncompressedData, uint32_t uncompressedSize,
    void *pOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t *pOutputCompressedSize, uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag,
    uint16_t eventFlagBits, uint32_t level, EdgeZlibDeflateTaskProcessing processing);
void edgeZlibRequestDeflateTaskExit(EdgeZlibDeflateQHandle handle);
uint32_t edgeZlibGetDeflateQueueSize(uint32_t maxNumQueueEntries);
EdgeZlibDeflateQHandle edgeZlibCreateDeflateQueue(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
    void *pBuffer, uint32_t bufferSize);
void edgeZlibShutdownDeflateQueue(EdgeZlibDeflateQHandle handle);
uint32_t edgeZlibGetDeflateTaskContextSaveSize(void);
CellSpursTaskId edgeZlibCreateDeflateTask(CellSpursTaskset *pTaskSet, void *pTaskContext,
    EdgeZlibDeflateQHandle handle) __attribute__((deprecated));
CellSpursTaskId edgeZlibCreateDeflateTask2(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
    EdgeZlibDeflateQHandle handle);

#ifdef __cplusplus
}
#endif

#endif
