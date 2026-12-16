/* SPU: compress a segment from main memory to main memory.  */
#include "edgezlib_dma.h"
#include <edge/zlib/edgezlib_spu.h>

static uint32_t adler32(const uint8_t *p, uint32_t size)
{
    uint32_t a = 1, b = 0;

    while (size) {
        uint32_t now = size < 5552 ? size : 5552;   /* b stays below 2^32 */
        size -= now;
        while (now--) {
            a += *p++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return b << 16 | a;
}

static void put_word(uint32_t ea, uint32_t value, uint32_t tag)
{
    uint32_t q[4] __attribute__((aligned(16)));

    q[(ea >> 2) & 3] = value;
    mfc_put(&q[(ea >> 2) & 3], ea, 4, tag, 0, 0);
    ez_wait(tag);
}

int edgeZlibFetchAndDeflateRawData(uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
                                   uint32_t eaCompressedSize, uint32_t eaInputUncompressedData,
                                   uint32_t uncompressedSize, uint32_t dmaTag,
                                   unsigned char *pLsInputTempBuffer, uint32_t inputTempBuffSize,
                                   unsigned char *pLsOutputTempBuffer, uint32_t outputTempBuffSize,
                                   uint32_t level, EdgeZlibDeflateTaskProcessing taskProcessing)
{
    const uint32_t wrap = taskProcessing & kEdgeZlibDeflateTask_DeflateStoreWithHeaderMask ? 6 : 0;
    const uint32_t skew = eaOutputCompressedData & 15;
    uint32_t room, size = 0;
    const uint8_t *in = ez_fetch(pLsInputTempBuffer, inputTempBuffSize & ~15u,
                                 eaInputUncompressedData, uncompressedSize, dmaTag);
    uint8_t *out = pLsOutputTempBuffer + skew;
    int rc;

    if (!in || outputTempBuffSize < skew) {
        put_word(eaCompressedSize, 0, dmaTag);
        return -1;
    }
    room = outputTempBuffSize - skew;
    if (room > maxCompressedOutputSize)
        room = maxCompressedOutputSize;
    rc = room < wrap ? -1
        : edgeZlibDeflateRawData(in, uncompressedSize, out + (wrap ? 2 : 0), room - wrap, &size, level);

    if ((taskProcessing & kEdgeZlibDeflateTask_ProcessingMask) == kEdgeZlibDeflateTask_DeflateStoreSmallest
        && (rc || size >= uncompressedSize) && uncompressedSize <= maxCompressedOutputSize) {
        _edgeZlibUnalignedLargeDmaPut(in, eaOutputCompressedData, uncompressedSize, dmaTag);
        put_word(eaCompressedSize, uncompressedSize | kEdgeZlibDeflateTask_UncompressedWasStored, dmaTag);
        return 0;
    }
    if (rc) {
        put_word(eaCompressedSize, 0, dmaTag);
        return rc;
    }
    if (wrap) {
        /* 32 KB window, deflate; the second byte carries the level and makes
           the two a multiple of 31.  */
        static const uint8_t second[4] = { 0x01, 0x5e, 0x9c, 0xda };
        uint32_t sum = adler32(in, uncompressedSize);
        out[0] = 0x78;
        out[1] = second[level < 2 ? 0 : level < 6 ? 1 : level == 6 ? 2 : 3];
        out[size + 2] = (uint8_t)(sum >> 24);
        out[size + 3] = (uint8_t)(sum >> 16);
        out[size + 4] = (uint8_t)(sum >> 8);
        out[size + 5] = (uint8_t)sum;
        size += 6;
    }
    _edgeZlibUnalignedLargeDmaPut(out, eaOutputCompressedData, size, dmaTag);
    put_word(eaCompressedSize, size | kEdgeZlibDeflateTask_CompressedWasStored, dmaTag);
    return 0;
}
