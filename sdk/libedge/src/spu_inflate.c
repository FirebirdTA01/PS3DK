/* SPU: decompress a segment in local store.  */
#include "family.h"

#ifdef EDGE_ZLIB
# include "zlib_core.h"
#else
# include "lz_core.h"
#endif

int Q(InflateRawData)(unsigned char *pUncompr, uint32_t expectedUncompSize,
    PROPERTIES
    const unsigned char *pComprData, uint32_t comprDataSize)
{
    uint32_t got;
    int rc;

#if defined EDGE_ZLIB
    rc = ps3dk_inflate_raw(pUncompr, expectedUncompSize, pComprData, comprDataSize, &got);
#elif defined EDGE_LZMA
    rc = propertiesSize == 0 ? PS3DK_LZ_DATA
        : ps3dk_lzma_decode(pUncompr, expectedUncompSize, pComprData, comprDataSize, pProperties[0], &got);
#else
    rc = ps3dk_lzo1x_decode(pUncompr, expectedUncompSize, pComprData, comprDataSize, &got);
#endif
    if (rc)
        return rc;
    return got == expectedUncompSize ? 0 : -2;      /* less than expected */
}
