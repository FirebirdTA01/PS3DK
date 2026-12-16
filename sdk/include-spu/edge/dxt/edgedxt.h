/* edge/dxt/edgedxt.h - DXT (S3TC) texture blocks in SPU programs
   (libedgedxt.a).

   Pixels are four bytes A, R, G, B, as in a CELL_GCM_SURFACE_A8R8G8B8 surface
   that is not tiled.  A call works on one row of BLOCKCOUNT blocks of 4x4
   pixels that lie side by side; ROWSTRIDE is the distance in bytes from one row
   of pixels to the next.  Everything is in local store.  Pixels and ROWSTRIDE
   are aligned to 16 bytes, blocks to their size: 8 bytes for DXT1, 16 for DXT3
   and DXT5.  Lower bits are ignored.

   The blocks are for CELL_GCM_TEXTURE_COMPRESSED_DXT1, _DXT23 and _DXT45.  */
#ifndef PS3DK_EDGEDXT_H
#define PS3DK_EDGEDXT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* DXT1 without alpha: alpha is ignored, and 255 after decompression.  */
void edgeDxtCompress1(void *outputBlocks, const void *inputPixels,
    uint32_t rowStride, uint32_t blockCount);
/* DXT1 with transparent pixels: those with alpha <= alphaTestValue.  */
void edgeDxtCompress1a(void *outputBlocks, const void *inputPixels,
    uint32_t rowStride, uint32_t blockCount, uint32_t alphaTestValue);
/* DXT3: 4 bits of alpha for each pixel.  */
void edgeDxtCompress3(void *outputBlocks, const void *inputPixels,
    uint32_t rowStride, uint32_t blockCount);
/* DXT5: alpha from a ramp of 8 values.  */
void edgeDxtCompress5(void *outputBlocks, const void *inputPixels,
    uint32_t rowStride, uint32_t blockCount);

/* Transparent pixels of DXT1 become 0.  */
void edgeDxtDecompress1(const void *inputBlocks, void *outputPixels,
    uint32_t rowStride, uint32_t blockCount);
void edgeDxtDecompress3(const void *inputBlocks, void *outputPixels,
    uint32_t rowStride, uint32_t blockCount);
void edgeDxtDecompress5(const void *inputBlocks, void *outputPixels,
    uint32_t rowStride, uint32_t blockCount);

#ifdef __cplusplus
}
#endif

#endif
