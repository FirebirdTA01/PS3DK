/* edge/post/edgepost_bloom.h - the bright parts of a picture, and its brightness.  */
#ifndef PS3DK_EDGEPOST_BLOOM_H
#define PS3DK_EDGEPOST_BLOOM_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Keeps what is brighter than minLuminance: the color times exposureLevel and
   times 0 to 1, as (its luminance - minLuminance) * luminanceRangeRcp.  Alpha
   becomes 0.  COUNT is a multiple of 4.  */
void edgePostBloomCapture8(void *output, const void *input, uint32_t count, vec_float4 exposureLevel,
                           vec_float4 minLuminance, vec_float4 luminanceRangeRcp);
void edgePostBloomCaptureFX16(void *output, const void *input, uint32_t count, vec_float4 exposureLevel,
                              vec_float4 minLuminance, vec_float4 luminanceRangeRcp);

/* To argb8, with gamma 2.2.  MIDDLEGRAY is what avgLuminance becomes, WHITE the
   luminance that becomes 1.0.  Alpha becomes 0.  */
void edgePostTonemapFX16(void *output, void *input, uint32_t count, float avgLuminance, float middleGray, float white);

/* In all four elements.  */
void edgePostAvgLuminanceFX16(const void *input, uint32_t count, vec_float4 *avgLuminancePtr, vec_float4 *maxLuminancePtr);

#ifdef __cplusplus
}
#endif

#endif
