/* SPU: decompress a segment from main memory to main memory.  */
#include "edgezlib_dma.h"
#include <edge/zlib/edgezlib_spu.h>

int edgeZlibFetchAndInflateRawData(uint32_t eaUncompressedOutput, uint32_t expectedUncompSize,
                                   uint32_t eaCompressed, uint32_t compressedSize,
                                   uint32_t dmaTag,
                                   unsigned char *pLsInputTempBuffer, uint32_t inputTempBufferSize,
                                   unsigned char *pLsOutputTempBuffer, uint32_t outputTempBufferSize)
{
    const uint8_t *in = ez_fetch(pLsInputTempBuffer, inputTempBufferSize & ~15u,
                                 eaCompressed, compressedSize, dmaTag);
    uint8_t *out = pLsOutputTempBuffer;
    int rc;

    if (!in || expectedUncompSize > outputTempBufferSize)
        return -1;
    /* Give the output the alignment of its address, if there is room.  */
    if ((eaUncompressedOutput & 15) + expectedUncompSize <= outputTempBufferSize)
        out += eaUncompressedOutput & 15;
    rc = edgeZlibInflateRawData(out, expectedUncompSize, in, compressedSize);
    if (rc == 0)
        _edgeZlibUnalignedLargeDmaPut(out, eaUncompressedOutput, expectedUncompSize, dmaTag);
    return rc;
}
