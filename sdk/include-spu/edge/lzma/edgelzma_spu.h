/* edge/lzma/edgelzma_spu.h - decompress segments in an SPU program
   (libedgelzma.a; the queue functions also need -lspurs -lsync).

   The data is a raw LZMA stream, with or without its end marker, in segments
   of at most 64 KB.  pProperties points to the 5 property bytes that start an
   .lzma file; only the first one is used: (pb * 5 + lp) * 9 + lc, with
   lc + lp <= 4.  The functions return 0, or another value if the
   data is damaged, has another size than expected, or does not fit.  */
#ifndef PS3DK_EDGELZMA_SPU_H
#define PS3DK_EDGELZMA_SPU_H

#include <stdbool.h>
#include <edge/edge_stdint.h>
#include <edge/edge_assert.h>
#include <edge/lzma/edgelzma_inflate_queue_element.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Damaged data: print a line, and stop the program if this is 1.  */
#ifndef EDGE_LZMA_ENABLE_DATA_ASSERTS
# define EDGE_LZMA_ENABLE_DATA_ASSERTS 0
#endif
#define EDGE_LZMA_DATA_ASSERT_MSG(condition, format) \
    do { \
        if (__builtin_expect(!(condition), 0)) { \
            EDGE_PRINTF format; \
            if (EDGE_LZMA_ENABLE_DATA_ASSERTS) \
                _edgeAssertionFailure(__FILE__, __LINE__); \
        } \
    } while (0)

/* The effective address of a queue that the PPU created.  */
typedef uint32_t EdgeLzmaInflateQHandle;

/* Both buffers in local store.  */
int edgeLzmaInflateRawData(unsigned char *pUncompr, uint32_t expectedUncompSize,
    const unsigned char *pProperties, uint32_t propertiesSize,
    const unsigned char *pComprData, uint32_t comprDataSize);

/* Write local store to main memory, both at any address, and wait.  */
void _edgeLzmaUnalignedLargeDmaPut(const void *ls, uint32_t ea, uint32_t size, uint32_t tag);

/* The inflate queue.  Add waits while the queue is full; TryAdd returns false.  */
void edgeLzmaAddInflateQueueElement(EdgeLzmaInflateQHandle handle,
    const unsigned char *pProperties, uint32_t propertiesSize,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompressedData, uint32_t expectedUncompressedSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeLzmaInflateTaskProcessing processing, uint32_t dmaTag);
bool edgeLzmaTryAddInflateQueueElement(EdgeLzmaInflateQHandle handle,
    const unsigned char *pProperties, uint32_t propertiesSize,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompressedData, uint32_t expectedUncompressedSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeLzmaInflateTaskProcessing processing, uint32_t dmaTag);
void edgeLzmaAddInflateQueueElementPartialCopyOut(EdgeLzmaInflateQHandle handle,
    const unsigned char *pProperties, uint32_t propertiesSize,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeLzmaInflateTaskProcessing processing, uint32_t dmaTag);
bool edgeLzmaTryAddInflateQueueElementPartialCopyOut(EdgeLzmaInflateQHandle handle,
    const unsigned char *pProperties, uint32_t propertiesSize,
    uint32_t eaInputCompressedData, uint32_t compressedSize,
    uint32_t eaOutputUncompPartialBuff, uint16_t outputUncompSkipBeginSize,
    uint32_t outputUncompPartialBuffSize, uint16_t outputUncompSkipEndSize,
    uint32_t eaWorkToDoCounter, uint32_t eaEventFlag, uint16_t eventFlagBits,
    EdgeLzmaInflateTaskProcessing processing, uint32_t dmaTag);

#ifdef __cplusplus
}
#endif

#endif
