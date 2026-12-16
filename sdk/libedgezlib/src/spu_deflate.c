/* SPU: compress a segment in local store.  */
#include <edge/zlib/edgezlib_spu.h>
#include "edgezlib_core.h"

int edgeZlibDeflateRawData(const unsigned char *pUncompr, uint32_t uncompSize,
                           unsigned char *pComprData, uint32_t maxCompressedDataSize,
                           uint32_t *pOutputCompressedSize, uint32_t level)
{
    return ps3dk_deflate_raw(pComprData, maxCompressedDataSize, pUncompr, uncompSize,
                             level, pOutputCompressedSize);
}
