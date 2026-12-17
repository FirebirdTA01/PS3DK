/* edge/post/edgepost_rsxtile.h - the order of pixels in tiled memory of the RSX.

   128 x 64 pixels of four bytes at a time, 32 KB.  Output is not the input.  */
#ifndef PS3DK_EDGEPOST_RSXTILE_H
#define PS3DK_EDGEPOST_RSXTILE_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

void edgePostDetileFBTile(void *output, const void *input);
void edgePostTileFBTile(void *output, const void *input);

#ifdef __cplusplus
}
#endif

#endif
