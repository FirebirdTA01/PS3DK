/* edge/post/edgepost_mask.h - a byte for each pixel.  COUNT is a multiple of 16.  */
#ifndef PS3DK_EDGEPOST_MASK_H
#define PS3DK_EDGEPOST_MASK_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

/* From a float: 0 to 1 is 0 to 255.  */
void edgePostMakeMaskFromFloats(void *output, void *input, uint32_t count);
void edgePostApplyMaskFX16(void *output, const void *input, const void *mask, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif
