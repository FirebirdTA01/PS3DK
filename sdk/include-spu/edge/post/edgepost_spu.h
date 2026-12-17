/* edge/post/edgepost_spu.h - all pixel functions of libedgepost.  They work on
   local store only and need nothing of the framework.  Addresses are multiples
   of 16.  */
#ifndef PS3DK_EDGEPOST_SPU_H
#define PS3DK_EDGEPOST_SPU_H

#include <edge/post/edgepost_bloom.h>
#include <edge/post/edgepost_convert.h>
#include <edge/post/edgepost_dof.h>
#include <edge/post/edgepost_ilr.h>
#include <edge/post/edgepost_mask.h>
#include <edge/post/edgepost_motionblur.h>
#include <edge/post/edgepost_resample.h>
#include <edge/post/edgepost_rops.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One row of COUNT pixels, a multiple of 4.  WEIGHTS: of the pixel itself, then of
   those one, two and three away, on both sides.  Needs a border of three pixels
   (7x1, across) or rows (1x7, down).  8: argb8, F: one float.  */
void edgePostGauss7x1_8(void *output, const void *input, uint32_t count, vec_float4 weights);
void edgePostGauss1x7_8(void *output, const void *input, uint32_t stride, uint32_t count, vec_float4 weights);
void edgePostGauss7x1F(void *output, const void *input, uint32_t count, vec_float4 weights);
void edgePostGauss1x7F(void *output, const void *input, uint32_t stride, uint32_t count, vec_float4 weights);

/* COUNT bytes, a multiple of 16.  */
void edgePostMemCopy(void *output, const void *input, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif
