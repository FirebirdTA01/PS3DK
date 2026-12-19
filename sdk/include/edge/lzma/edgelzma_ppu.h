/* edge/lzma/edgelzma_ppu.h - decompress segments of up to 64 KB on the SPUs
   (libedgelzma.a; link -lspurs_stub -lsync_stub).

   The data is a raw LZMA stream, with or without its end marker, and
   pProperties points to the 5 property bytes that start an .lzma file.  Only
   the first one is used: (pb * 5 + lp) * 9 + lc, with lc + lp <= 4.  Use:
   create a queue and one task for each SPU that may work, add elements, wait on
   the counter or the event flag, request one exit for each task, join the tasks
   and shut the queue down.

   pWorkToDoCounter: set it to the number of segments; each finished segment
   takes one off, and a failed one also sets the high bit.  pEventFlag: gets
   eventFlagBits when the counter reaches zero, or after this segment if there
   is no counter.  Both may be NULL.

   Nothing that a task reads or writes (data, counter, size) may lie on the
   stack of a PPU thread: SPUs have no access to it.  */
#ifndef PS3DK_EDGELZMA_PPU_H
#define PS3DK_EDGELZMA_PPU_H

#include <stdbool.h>
#include <edge/edge_stdint.h>
#include <edge/lzma/edgelzma_inflate_queue_element.h>
#include <cell/spurs/types.h>
#include <cell/spurs/task_types.h>
#include <cell/spurs/event_flag.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void *EdgeLzmaInflateQHandle;

/* Queues: at most 32767 entries, a buffer aligned to 128 bytes.  NULL if the
   queue cannot be created.  */
enum { kEdgeLzmaInflateQueueAlign = 128 };
#define EDGE_LZMA_INFLATE_QUEUE_ALIGN (128)
#define EDGE_LZMA_GET_INFLATE_QUEUE_SIZE(maxNumQueueEntries) (128 + ((maxNumQueueEntries) * 32))

/* Tasks: each needs its own context buffer, aligned to 16 bytes.  */
#define EDGE_LZMA_GET_INFLATE_TASK_CONTEXT_SAVE_SIZE() (1024 + 2048)
#define EDGE_LZMA_SPURS_TASK_2

/* The inflate queue.  Add waits while the queue is full; TryAdd returns false.  */
void edgeLzmaAddInflateQueueElement(EdgeLzmaInflateQHandle handle,
    const unsigned char *pProperties, uint32_t propertiesSize,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeLzmaInflateTaskProcessing processing);
bool edgeLzmaTryAddInflateQueueElement(EdgeLzmaInflateQHandle handle,
    const unsigned char *pProperties, uint32_t propertiesSize,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompressed, uint32_t expectedUncompressedSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeLzmaInflateTaskProcessing processing);
void edgeLzmaAddInflateQueueElementPartialCopyOut(EdgeLzmaInflateQHandle handle,
    const unsigned char *pProperties, uint32_t propertiesSize,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeLzmaInflateTaskProcessing processing);
bool edgeLzmaTryAddInflateQueueElementPartialCopyOut(EdgeLzmaInflateQHandle handle,
    const unsigned char *pProperties, uint32_t propertiesSize,
    const void *pInputCompressedData, uint32_t compressedSize,
    void *pOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t *pWorkToDoCounter, CellSpursEventFlag *pEventFlag, uint16_t eventFlagBits,
    EdgeLzmaInflateTaskProcessing processing);
void edgeLzmaRequestInflateTaskExit(EdgeLzmaInflateQHandle handle);
uint32_t edgeLzmaGetInflateQueueSize(uint32_t maxNumQueueEntries);
EdgeLzmaInflateQHandle edgeLzmaCreateInflateQueue(CellSpurs *pSpurs, uint32_t maxNumQueueEntries,
    void *pBuffer, uint32_t bufferSize);
void edgeLzmaShutdownInflateQueue(EdgeLzmaInflateQHandle handle);
uint32_t edgeLzmaGetInflateTaskContextSaveSize(void);
CellSpursTaskId edgeLzmaCreateInflateTask(CellSpursTaskset *pTaskSet, void *pTaskContext,
    EdgeLzmaInflateQHandle handle) __attribute__((deprecated));
CellSpursTaskId edgeLzmaCreateInflateTask2(CellSpursTaskset2 *pTaskSet2, void *pTaskContext,
    EdgeLzmaInflateQHandle handle);

#ifdef __cplusplus
}
#endif

#endif
