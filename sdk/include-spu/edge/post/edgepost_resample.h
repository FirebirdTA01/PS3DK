/* edge/post/edgepost_resample.h - half and double size.

   Down: STRIDE is that of the input; COUNT pixels of one output row come from two
   input rows, each from the four pixels that it covers.  Up: two output rows of
   COUNT pixels from one input row, bilinear, so the input needs a border of one
   pixel and one row.  COUNT is a multiple of 8, or of 4 for going down.

   8: argb8.  16: four halfwords.  F: one float.  */
#ifndef PS3DK_EDGEPOST_RESAMPLE_H
#define PS3DK_EDGEPOST_RESAMPLE_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

void edgePostDownsample8(void *output, const void *input, uint32_t stride, uint32_t count);
void edgePostDownsample16(void *output, const void *input, uint32_t stride, uint32_t count);
void edgePostDownsampleF(void *output, const void *input, uint32_t stride, uint32_t count);
/* The first pixel of each four; any format of four bytes.  */
void edgePostNearestDownsample(void *output, const void *input, uint32_t count);
/* The least or the greatest of four floats.  */
void edgePostDownsampleFloatMin(void *output, const void *input, uint32_t stride, uint32_t count);
void edgePostDownsampleFloatMax(void *output, const void *input, uint32_t stride, uint32_t count);

void edgePostUpsample8(void *output, const void *input, uint32_t istride, uint32_t ostride, uint32_t count);
void edgePostUpsample16(void *output, const void *input, uint32_t istride, uint32_t ostride, uint32_t count);
void edgePostUpsampleF(void *output, const void *input, uint32_t istride, uint32_t ostride, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif
