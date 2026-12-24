/* edge/post/edgepost_inplace_transpose.h -- turn each block of a picture in its
   place.  See docs/edge-post.md.  */
#ifndef PS3DK_EDGE_POST_EDGEPOST_INPLACE_TRANSPOSE_H
#define PS3DK_EDGE_POST_EDGEPOST_INPLACE_TRANSPOSE_H

#include <stddef.h>
#include <stdint.h>
#include <spu_mfcio.h>

#define EDGEPOST_TRANSPOSE_MAX_BLOCK_SIZE 128
#define EDGEPOST_TRANSPOSE_MIN_BLOCK_SIZE 64

typedef struct EdgePostInplaceTranposeMemoryLayout {
    uint32_t TileBuffer[3][EDGEPOST_TRANSPOSE_MAX_BLOCK_SIZE * EDGEPOST_TRANSPOSE_MAX_BLOCK_SIZE] __attribute__((aligned(128)));
    mfc_list_element_t DmaList[6][EDGEPOST_TRANSPOSE_MAX_BLOCK_SIZE] __attribute__((aligned(8)));
} EdgePostInplaceTranposeMemoryLayout;

/* Called for each turned block before it is written.  */
typedef void (*EdgePostInplaceTransposePostOpFunction)(void *param, void *data, size_t dataSize);

#ifdef __cplusplus
extern "C" {
#endif
/* 32-bit pixels; imagePitch and imageHeight are whole blocks of blockSize, 64 or 128.
   Two SPUs, spuId 0 and 1, each do every second block; each must be called.  lockAddress
   is not used.  3 DMA tags.  */
void edgePostTransposeInPlace(EdgePostInplaceTranposeMemoryLayout *layout, uint32_t sourceEa, uint32_t destEa, uint32_t imagePitch,
                              uint32_t imageHeight, uint32_t blockSize, uint32_t spuId, uint32_t lockAddress,
                              EdgePostInplaceTransposePostOpFunction postOpFunction, void *postOpParameter, uint32_t baseDmaTag);
#ifdef __cplusplus
}
#endif

#endif
