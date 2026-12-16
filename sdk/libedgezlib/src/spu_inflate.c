/* SPU: decompress a segment in local store.  */
#include <edge/zlib/edgezlib_spu.h>
#include "edgezlib_core.h"

int edgeZlibInflateRawData(unsigned char *pUncompr, uint32_t expectedUncompSize,
                           const unsigned char *pComprData, uint32_t comprDataSize)
{
    uint32_t got;
    int rc = ps3dk_inflate_raw(pUncompr, expectedUncompSize, pComprData, comprDataSize, &got);

    return rc ? rc : got == expectedUncompSize ? 0 : PS3DK_INFLATE_SIZE;
}
