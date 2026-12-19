/* edge/post/edgepost_motionblur.h - blur along a motion vector.  */
#ifndef PS3DK_EDGEPOST_MOTIONBLUR_H
#define PS3DK_EDGEPOST_MOTIONBLUR_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One row.  INPUT: four floats, MOTION: a and r of argb8 are x and y, 128 is none,
   0 and 255 are one whole unit, 12 pixels to both sides.  Alpha becomes the length of the vector if
   that is more.  The input needs a border of 16 pixels and rows.  To argb8 or fx16.  */
void edgePostMotionblur(void *output, const void *input, const void *motion, uint32_t stride, uint32_t count);
void edgePostMotionblur_FX16(void *output, const void *input, const void *motion, uint32_t stride, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif
