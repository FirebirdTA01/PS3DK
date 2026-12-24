/* edge/zlib/edgezlib_spu.h - compress and decompress segments in an SPU program
   (libedgezlib.a; the queue functions also need -lspurs -lsync).

   The data is raw deflate data (RFC 1951), without a zlib or gzip header, in
   segments of at most 64 KB.  The functions return 0, or another value if the
   data is damaged, has another size than expected, or does not fit.  */
#ifndef PS3DK_EDGEZLIB_SPU_H
#define PS3DK_EDGEZLIB_SPU_H

#include <stdbool.h>
#include <edge/edge_stdint.h>
#include <edge/edge_assert.h>
#include <edge/zlib/edgezlib_inflate_queue_element.h>
#include <edge/zlib/edgezlib_deflate_queue_element.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Damaged data: print a line, and stop the program if this is 1.  */
#ifndef EDGE_ZLIB_ENABLE_DATA_ASSERTS
# define EDGE_ZLIB_ENABLE_DATA_ASSERTS 0
#endif
#define EDGE_ZLIB_DATA_ASSERT_MSG(condition, format) \
    do { \
        if (__builtin_expect(!(condition), 0)) { \
            EDGE_PRINTF format; \
            if (EDGE_ZLIB_ENABLE_DATA_ASSERTS) \
                _edgeAssertionFailure(__FILE__, __LINE__); \
        } \
    } while (0)

/* The effective address of a queue that the PPU created.  */
typedef uint32_t EdgeZlibInflateQHandle;
typedef uint32_t EdgeZlibDeflateQHandle;

/* Both buffers in local store.  */
int edgeZlibInflateRawData(unsigned char *pUncompr, uint32_t expectedUncompSize,
    const unsigned char *pComprData, uint32_t comprDataSize);
int edgeZlibDeflateRawData(const unsigned char *pUncompr, uint32_t uncompSize,
    unsigned char *pComprData, uint32_t maxCompressedDataSize,
    uint32_t *pOutputCompressedSize, uint32_t level);

/* From main memory to main memory, any alignment.  The two local buffers are
   aligned to 16 bytes and hold a whole segment each; with 15 bytes more the
   transfers are faster.  *eaCompressedSize gets the size and, in the high bit,
   whether the data was stored compressed.  */
int edgeZlibFetchAndInflateRawData(uint32_t eaUncompressedOutput, uint32_t expectedUncompSize,
    uint32_t eaCompressed, uint32_t compressedSize, uint32_t dmaTag,
    unsigned char *pLsInputTempBuffer, uint32_t inputTempBufferSize,
    unsigned char *pLsOutputTempBuffer, uint32_t outputTempBufferSize);
int edgeZlibFetchAndDeflateRawData(uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t eaCompressedSize, uint32_t eaInputUncompressedData, uint32_t uncompressedSize,
    uint32_t dmaTag, unsigned char *pLsInputTempBuffer, uint32_t inputTempBuffSize,
    unsigned char *pLsOutputTempBuffer, uint32_t outputTempBuffSize, uint32_t level,
    EdgeZlibDeflateTaskProcessing taskProcessing);

/* Write local store to main memory, both at any address, and wait.  */
void _edgeZlibUnalignedLargeDmaPut(const void *ls, uint32_t ea, uint32_t size, uint32_t tag);

/* The inflate queue.  Add waits while the queue is full; TryAdd returns false.  */
void edgeZlibAddInflateQueueElement(EdgeZlibInflateQHandle handle,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompressedData, uint32_t expectedUncompressedSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing, uint32_t dmaTag);
bool edgeZlibTryAddInflateQueueElement(EdgeZlibInflateQHandle handle,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompressedData, uint32_t expectedUncompressedSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing, uint32_t dmaTag);
void edgeZlibAddInflateQueueElementPartialCopyOut(EdgeZlibInflateQHandle handle,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing, uint32_t dmaTag);
bool edgeZlibTryAddInflateQueueElementPartialCopyOut(EdgeZlibInflateQHandle handle,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeZlibInflateTaskProcessing processing, uint32_t dmaTag);

/* The deflate queue.  */
void edgeZlibAddDeflateQueueElement(EdgeZlibDeflateQHandle handle,
    uint32_t eaInputUncompressedData, uint32_t uncompressedSize,
    uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t eaOutputCompressedSize, uint32_t eaWorkToDoCounter, uint32_t eaEventFlag,
    uint16_t eventFlagBits, uint32_t level, EdgeZlibDeflateTaskProcessing processing,
    uint32_t dmaTag);
bool edgeZlibTryAddDeflateQueueElement(EdgeZlibDeflateQHandle handle,
    uint32_t eaInputUncompressedData, uint32_t uncompressedSize,
    uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t eaOutputCompressedSize, uint32_t eaWorkToDoCounter, uint32_t eaEventFlag,
    uint16_t eventFlagBits, uint32_t level, EdgeZlibDeflateTaskProcessing processing,
    uint32_t dmaTag);

#ifdef __cplusplus
}
#endif

#endif
