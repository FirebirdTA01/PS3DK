/* edge/lzo/edgelzo_spu.h - compress and decompress segments in an SPU program
   (libedgelzo.a; the queue functions also need -lspurs -lsync).

   The data is LZO1X data with its end marker, in
   segments of at most 64 KB (kEdgeLzo1xDeflateOutputBufferMaxSize if it did
   not compress).  The functions return 0, or another value if the
   data is damaged, has another size than expected, or does not fit.  */
#ifndef PS3DK_EDGELZO_SPU_H
#define PS3DK_EDGELZO_SPU_H

#include <stdbool.h>
#include <edge/edge_stdint.h>
#include <edge/edge_assert.h>
#include <edge/lzo/edgelzo1x_inflate_queue_element.h>
#include <edge/lzo/edgelzo1x_deflate_queue_element.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Damaged data: print a line, and stop the program if this is 1.  */
#ifndef EDGE_LZO1X_ENABLE_DATA_ASSERTS
# define EDGE_LZO1X_ENABLE_DATA_ASSERTS 0
#endif
#define EDGE_LZO1X_DATA_ASSERT_MSG(condition, format) \
    do { \
        if (__builtin_expect(!(condition), 0)) { \
            EDGE_PRINTF format; \
            if (EDGE_LZO1X_ENABLE_DATA_ASSERTS) \
                _edgeAssertionFailure(__FILE__, __LINE__); \
        } \
    } while (0)

/* The effective address of a queue that the PPU created.  */
typedef uint32_t EdgeLzo1xInflateQHandle;
typedef uint32_t EdgeLzo1xDeflateQHandle;

/* Both buffers in local store.  */
int edgeLzo1xInflateRawData(unsigned char *pUncompr, uint32_t expectedUncompSize,
    const unsigned char *pComprData, uint32_t comprDataSize);
int edgeLzo1xDeflateRawData(const unsigned char *pUncompr, uint32_t uncompSize,
    unsigned char *pComprData, uint32_t maxCompressedDataSize,
    uint32_t *pOutputCompressedSize);

/* Write local store to main memory, both at any address, and wait.  */
void _edgeLzoUnalignedLargeDmaPut(const void *ls, uint32_t ea, uint32_t size, uint32_t tag);

/* The inflate queue.  Add waits while the queue is full; TryAdd returns false.  */
void edgeLzo1xAddInflateQueueElement(EdgeLzo1xInflateQHandle handle,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompressedData, uint32_t expectedUncompressedSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeLzo1xInflateTaskProcessing processing, uint32_t dmaTag);
bool edgeLzo1xTryAddInflateQueueElement(EdgeLzo1xInflateQHandle handle,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompressedData, uint32_t expectedUncompressedSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeLzo1xInflateTaskProcessing processing, uint32_t dmaTag);
void edgeLzo1xAddInflateQueueElementPartialCopyOut(EdgeLzo1xInflateQHandle handle,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeLzo1xInflateTaskProcessing processing, uint32_t dmaTag);
bool edgeLzo1xTryAddInflateQueueElementPartialCopyOut(EdgeLzo1xInflateQHandle handle,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeLzo1xInflateTaskProcessing processing, uint32_t dmaTag);

/* The deflate queue.  */
void edgeLzo1xAddDeflateQueueElement(EdgeLzo1xDeflateQHandle handle,
    uint32_t eaInputUncompressedData, uint32_t uncompressedSize,
    uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t eaOutputCompressedSize, uint32_t eaWorkToDoCounter, uint32_t eaEventFlag,
    uint16_t eventFlagBits, EdgeLzo1xDeflateTaskProcessing processing,
    uint32_t dmaTag);
bool edgeLzo1xTryAddDeflateQueueElement(EdgeLzo1xDeflateQHandle handle,
    uint32_t eaInputUncompressedData, uint32_t uncompressedSize,
    uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t eaOutputCompressedSize, uint32_t eaWorkToDoCounter, uint32_t eaEventFlag,
    uint16_t eventFlagBits, EdgeLzo1xDeflateTaskProcessing processing,
    uint32_t dmaTag);

#ifdef __cplusplus
}
#endif

#endif
