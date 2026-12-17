/* edge/post/edgepost_ilr.h - reflections in the lens, and dark corners.  For a whole picture.  */
#ifndef PS3DK_EDGEPOST_ILR_H
#define PS3DK_EDGEPOST_ILR_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The sum of eight copies of the input: pixel x, y of the output takes
   width / 2 + (x * 2 / width - 1) * scale[0], the same for y with scale[1], times
   the tint (a, r, g, b).  Between two pixels it is the one nearer to the middle;
   outside it is the last one.  argb8; _hdr from fx16 to Luv.  */
void edgePostIlr(void *output, void *input, uint32_t width, uint32_t height, const vec_float4 *tints, const vec_float4 *scales);
void edgePostIlr_hdr(void *output, void *input, uint32_t width, uint32_t height, const vec_float4 *tints, const vec_float4 *scales);

/* Times 1 - (x * x + y * y)^2; x and y are -1 in the first column and row, 0 in
   the middle.  Output can be the input.  */
void edgePostVignette(void *output, void *input, uint32_t width, uint32_t height);
void edgePostVignetteFX16(void *output, void *input, uint32_t width, uint32_t height);

#ifdef __cplusplus
}
#endif

#endif
