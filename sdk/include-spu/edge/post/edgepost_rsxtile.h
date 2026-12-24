/* edge/post/edgepost_rsxtile.h - the order of pixels in tiled memory of the RSX.  */
#ifndef PS3DK_EDGEPOST_RSXTILE_H
#define PS3DK_EDGEPOST_RSXTILE_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 128 x 64 pixels of four bytes, 32 KB, from the order of the RSX to rows and back.
   Output is not the input.  */
void edgePostDetileFBTile(void *output, const void *input);
void edgePostTileFBTile(void *output, const void *input);

/* For programs that do their own transfers.  The framework does this by itself.  */
typedef struct EdgePostRsxTileParams {
    uint32_t prime, factor;         /* pitch is prime * factor * 256 */
    uint32_t base_adr;              /* / 65536 */
    uint32_t bank_sense;
} EdgePostRsxTileParams;

/* The values of cellGcmSetTileInfo for the region, with its address as the SPU sees it.  */
void edgePostSetTileConfiguration(uint32_t baseAddress, uint32_t pitch, uint32_t bankSense,
                                  EdgePostRsxTileParams *configuration);
/* Where four bytes are that the RSX has at these addresses.  They are not below the base.
   256 bytes x 64 rows, from multiples of these, are 16 KB in one piece.  */
vec_uint4 edgePostLinearToTileAddress(vec_uint4 adrIn, const EdgePostRsxTileParams *configuration);

#ifdef __cplusplus
}
#endif

#endif
