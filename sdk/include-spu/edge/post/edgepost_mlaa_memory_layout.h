/* edge/post/edgepost_mlaa_memory_layout.h -- local store of an antialiasing pass.
   Nothing in it has to be kept between two passes.  */
#ifndef PS3DK_EDGE_POST_EDGEPOST_MLAA_MEMORY_LAYOUT_H
#define PS3DK_EDGE_POST_EDGEPOST_MLAA_MEMORY_LAYOUT_H

#include <edge/post/edgepost_inplace_transpose.h>
#include <edge/post/edgepost_mlaa.h>

#define EDGE_POST_MLAA_MAX_WIDTH 1920       /* and height, in whole blocks */
#define EDGE_POST_MLAA_ROWS      8

typedef struct EdgePostMlaaMemoryLayout {
    uint32_t Source[EDGE_POST_MLAA_ROWS][EDGE_POST_MLAA_MAX_WIDTH] __attribute__((aligned(128)));
    uint32_t Target[EDGE_POST_MLAA_ROWS][EDGE_POST_MLAA_MAX_WIDTH] __attribute__((aligned(128)));
    uint32_t Limit[2][EDGE_POST_MLAA_MAX_WIDTH] __attribute__((aligned(128)));
    mfc_list_element_t DmaList[2 * EDGE_POST_MLAA_ROWS][EDGE_POST_MLAA_MAX_WIDTH / EDGEPOST_TRANSPOSE_MIN_BLOCK_SIZE + 1] __attribute__((aligned(8)));
} EdgePostMlaaMemoryLayout;

#endif
