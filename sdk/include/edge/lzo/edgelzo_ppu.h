/* edge/lzo/edgelzo_ppu.h - compress and decompress segments of up to 64 KB
   on the SPUs (libedgelzo.a; link -lspurs_stub -lsync_stub).

   The data is LZO1X data with its end marker.  Use:
   create a queue and one task for each SPU that may work, add elements, wait on
   the counter or the event flag, request one exit for each task, join the tasks
   and shut the queue down.

   pWorkToDoCounter: set it to the number of segments; each finished segment
   takes one off, and a failed one also sets the high bit.  pEventFlag: gets
   eventFlagBits when the counter reaches zero, or after this segment if there
   is no counter.  Both may be NULL.

   Nothing that a task reads or writes (data, counter, size) may lie on the
   stack of a PPU thread: SPUs have no access to it.  */
#ifndef PS3DK_EDGELZO_PPU_H
#define PS3DK_EDGELZO_PPU_H

#include <stdbool.h>
#include <edge/edge_stdint.h>
#include <edge/lzo/edgelzo1x_inflate_queue_element.h>
#include <edge/lzo/edgelzo1x_deflate_queue_element.h>
#include <cell/spurs/types.h>
#include <cell/spurs/task_types.h>
#include <cell/spurs/event_flag.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void *EdgeLzo1xInflateQHandle;
typedef void *EdgeLzo1xDeflateQHandle;

/* Queues: at most 32767 entries, a buffer aligned to 128 bytes.  NULL if the
   queue cannot be created.  */
enum { kEdgeLzo1xInflateQueueAlign = 128 };
enum { kEdgeLzo1xDeflateQueueAlign = 128 };
#define EDGE_LZO1X_INFLATE_QUEUE_ALIGN (128)
#define EDGE_LZO1X_DEFLATE_QUEUE_ALIGN (128)
#define EDGE_LZO1X_GET_INFLATE_QUEUE_SIZE(maxNumQueueEntries) (128 + ((maxNumQueueEntries) * 32))
#define EDGE_LZO1X_GET_DEFLATE_QUEUE_SIZE(maxNumQueueEntries) (128 + ((maxNumQueueEntries) * 32))

/* Tasks: each needs its own context buffer, aligned to 16 bytes.  */
#define EDGE_LZO1X_GET_INFLATE_TASK_CONTEXT_SAVE_SIZE() (1024 + 2048)
#define EDGE_LZO1X_GET_DEFLATE_TASK_CONTEXT_SAVE_SIZE() (1024 + 2048)
#define EDGE_LZO1X_SPURS_TASK_2

/* The inflate queue.  Add waits while the queue is full; TryAdd returns false.  */
void edgeLzo1xAddInflateQueueElement(EdgeLzo1xInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeLzo1xInflateTaskProcessing processing);
bool edgeLzo1xTryAddInflateQueueElement(EdgeLzo1xInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeLzo1xInflateTaskProcessing processing);
void edgeLzo1xAddInflateQueueElementPartialCopyOut(EdgeLzo1xInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeLzo1xInflateTaskProcessing processing);
bool edgeLzo1xTryAddInflateQueueElementPartialCopyOut(EdgeLzo1xInflateQHandle handle,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeLzo1xInflateTaskProcessing processing);
void edgeLzo1xRequestInflateTaskExit(EdgeLzo1xInflateQHandle handle);
uint32_t edgeLzo1xGetInflateQueueSize(uint32_t maxNumQueueEntries);
EdgeLzo1xInflateQHandle edgeLzo1xCreateInflateQueue(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
    void *pBuffer, uint32_t bufferSize);
void edgeLzo1xShutdownInflateQueue(EdgeLzo1xInflateQHandle handle);
uint32_t edgeLzo1xGetInflateTaskContextSaveSize(void);
CellSpursTaskId edgeLzo1xCreateInflateTask(CellSpursTaskset *pTaskSet, void *pTaskContext,
    EdgeLzo1xInflateQHandle handle) __attribute__((deprecated));
CellSpursTaskId edgeLzo1xCreateInflateTask2(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
    EdgeLzo1xInflateQHandle handle);

/* The deflate queue.  */
void edgeLzo1xAddDeflateQueueElement(EdgeLzo1xDeflateQHandle handle,
    const void *pInputUncompressedData, uint32_t uncompressedSize,
    void *pOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t *pOutputCompressedSize, uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag,
    uint16_t eventFlagBits, EdgeLzo1xDeflateTaskProcessing processing);
bool edgeLzo1xTryAddDeflateQueueElement(EdgeLzo1xDeflateQHandle handle,
    const void *pInputUncompressedData, uint32_t uncompressedSize,
    void *pOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t *pOutputCompressedSize, uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag,
    uint16_t eventFlagBits, EdgeLzo1xDeflateTaskProcessing processing);
void edgeLzo1xRequestDeflateTaskExit(EdgeLzo1xDeflateQHandle handle);
uint32_t edgeLzo1xGetDeflateQueueSize(uint32_t maxNumQueueEntries);
EdgeLzo1xDeflateQHandle edgeLzo1xCreateDeflateQueue(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
    void *pBuffer, uint32_t bufferSize);
void edgeLzo1xShutdownDeflateQueue(EdgeLzo1xDeflateQHandle handle);
uint32_t edgeLzo1xGetDeflateTaskContextSaveSize(void);
CellSpursTaskId edgeLzo1xCreateDeflateTask(CellSpursTaskset *pTaskSet, void *pTaskContext,
    EdgeLzo1xDeflateQHandle handle) __attribute__((deprecated));
CellSpursTaskId edgeLzo1xCreateDeflateTask2(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
    EdgeLzo1xDeflateQHandle handle);

#ifdef __cplusplus
}
#endif

#endif
