/* SPU: compress a segment in local store.  */
#include "family.h"

#ifdef EDGE_ZLIB
# include "zlib_core.h"

int Q(DeflateRawData)(const unsigned char *pUncompr, uint32_t uncompSize,
    unsigned char *pComprData, uint32_t maxCompressedDataSize,
    uint32_t *pOutputCompressedSize, uint32_t level)
{
    return ps3dk_deflate_raw(pComprData, maxCompressedDataSize, pUncompr, uncompSize,
                             level, pOutputCompressedSize);
}
#else
# include "lz_core.h"

int Q(DeflateRawData)(const unsigned char *pUncompr, uint32_t uncompSize,
    unsigned char *pComprData, uint32_t maxCompressedDataSize,
    uint32_t *pOutputCompressedSize)
{
    *pOutputCompressedSize = ps3dk_lzo1x_encode(pComprData, maxCompressedDataSize, pUncompr, uncompSize);
    return *pOutputCompressedSize ? 0 : -1;
}
#endif
