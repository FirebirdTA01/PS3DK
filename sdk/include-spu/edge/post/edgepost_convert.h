/* edge/post/edgepost_convert.h - from one pixel format to another.

   argb8     four bytes
   floats    four floats, a, r, g, b
   fx16      four halfwords, 2048 is 1.0
   FP16      four half floats
   Luv       two bytes x and y, then the luminance, 2048 is 1.0
   FP16Luv   the luminance as a half float, its low byte last; x and y between
   LogLuv    the same with (2 * log2(luminance) + 127) * 256, low byte first

   The last three have no alpha; reading them gives 0.  x and y are those of the
   well-known LogLuv encoding for shaders, as bytes.  COUNT is in pixels, a
   multiple of 4.  Output and input can be the same address; if the pixels get
   larger there must be room for them.  Values that a format cannot hold become
   the nearest one; others are rounded towards 0.  */
#ifndef PS3DK_EDGEPOST_CONVERT_H
#define PS3DK_EDGEPOST_CONVERT_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The depth buffer of the RSX (24 bits and stencil): 0 at NEAR, 1 at FAR.  */
void edgePostExtractDepth(void *output, const void *input, uint32_t count, float near, float far);
/* One float for each pixel; alpha is 0.  */
void edgePostFloatToGrayscale(void *output, const void *input, uint32_t count);

void edgePostArgb8ToFloats(void *output, const void *input, uint32_t count);
void edgePostFloatsToArgb8(void *output, const void *input, uint32_t count);
void edgePostFX16ToFloats(void *output, const void *input, uint32_t count);
void edgePostFX16ToArgb8(void *output, const void *input, uint32_t count);

/* One half float of each pixel of four bytes.  */
void edgePostFP16LoToFloats(void *output, const void *input, uint32_t count);
void edgePostFP16HiToFloats(void *output, const void *input, uint32_t count);

void edgePostFP16ToFloats(void *output, const void *input, uint32_t count);
void edgePostFloatsToFP16(void *output, const void *input, uint32_t count);
void edgePostFX16ToFP16(void *output, const void *input, uint32_t count);

void edgePostLogLuvToFloats(void *output, const void *input, uint32_t count);
void edgePostLogLuvToFX16(void *output, const void *input, uint32_t count);
void edgePostLogLuvToArgb(void *output, const void *input, uint32_t count);
void edgePostFloatsToLogLuv(void *output, const void *input, uint32_t count);
void edgePostFX16ToLogLuv(void *output, const void *input, uint32_t count);

void edgePostFloatsToLuv(void *output, const void *input, uint32_t count);
void edgePostFX16ToLuv(void *output, const void *input, uint32_t count);
void edgePostLuvToFloats(void *output, const void *input, uint32_t count);
void edgePostLuvToFX16(void *output, const void *input, uint32_t count);
void edgePostLuvToArgb(void *output, const void *input, uint32_t count);

void edgePostFP16LuvToFloats(void *output, const void *input, uint32_t count);
void edgePostFP16LuvToFX16(void *output, const void *input, uint32_t count);
void edgePostFloatsToFP16Luv(void *output, const void *input, uint32_t count);
void edgePostFX16ToFP16Luv(void *output, const void *input, uint32_t count);

#ifdef __cplusplus
}
#endif

/* Another spelling that is in use.  */
#define edgePostFP16hiToFloats edgePostFP16HiToFloats

#endif
