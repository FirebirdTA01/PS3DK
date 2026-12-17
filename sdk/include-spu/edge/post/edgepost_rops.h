/* edge/post/edgepost_rops.h - two pictures to one.

   COUNT is in pixels, a multiple of 4.  Output can be one of the inputs.  8: argb8,
   FX16: fx16.  Results that are too large become the largest number.  A shuffle
   says for each byte of the output which byte of the 16 of the input it takes.  */
#ifndef PS3DK_EDGEPOST_ROPS_H
#define PS3DK_EDGEPOST_ROPS_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

/* shuffle0(input0) * shuffle1(input1) */
void edgePostModulate8(void *output, const void *input0, qword shuffle0, const void *input1, qword shuffle1, uint32_t count);
void edgePostModulateFX16(void *output, const void *input0, qword shuffle0, const void *input1, qword shuffle1, uint32_t count);
/* CONSTANT: four words for a, r, g, b; 255 is 1.0.  */
void edgePostConstantModulate8(void *output, const void *input0, qword shuffle0, qword constant, uint32_t count);

/* input0 + input1 * multiplier.  1.0 is 255, or 2048 for fx16.  */
void edgePostAddSat8(void *output, const void *input0, const void *input1, vec_uint4 multiplier, uint32_t count);
void edgePostAddSatFX16(void *output, const void *input0, const void *input1, vec_uint4 multiplier, uint32_t count);

/* input0 * (1 - alpha of input1) + input1 */
void edgePostBlend8(void *output, const void *input0, const void *input1, uint32_t count);
void edgePostBlendFX16(void *output, const void *input0, const void *input1, uint32_t count);

/* Color times alpha; alpha stays.  */
void edgePostPremultiplyFX16(void *output, const void *input0, uint32_t count);

/* spu_shuffle of both, 16 bytes at a time; COUNT in pixels of four bytes.  */
void edgePostCombine(void *output, const void *input0, const void *input1, qword shuffleMask, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif
