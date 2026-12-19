/* edge/post/edgepost_mlaa.h -- morphological antialiasing: what the PPU hands to
   the SPU task.  See docs/edge-post.md.  */
#ifndef PS3DK_EDGE_POST_EDGEPOST_MLAA_H
#define PS3DK_EDGE_POST_EDGEPOST_MLAA_H

#include <stdint.h>

#define EDGE_POST_MLAA_MODE_ENABLED              (1 << 0)   /* without it the picture is only copied */
#define EDGE_POST_MLAA_MODE_SHOW_EDGES           (1 << 1)   /* draw the edges, alpha becomes 255 */
#define EDGE_POST_MLAA_MODE_SINGLE_SPU_TRANSPOSE (1 << 2)   /* one SPU turns the picture, not two */
#define EDGE_POST_MLAA_MODE_TRANSPOSE_64         (1 << 3)   /* blocks of 64 pixels, not 128 */
#define EDGE_POST_MLAA_MODE_LOW_QUALITY          (1 << 4)   /* leave edges of one pixel */
#define EDGE_POST_MLAA_MODE_EXIT_TASK            (1 << 5)   /* the task ends */

/* A threshold from the alpha of the pixels is not supported.  */
#define EDGE_POST_MLAA_PREDICATED_EDGE_DETECTION 0

typedef struct EdgePostMlaaSpuCountController {
    uint8_t numTasksForMlaa;
    uint8_t numSpusRequestedToProcessOn;
    uint8_t numSpusWeWillBeProcessingOn;
    uint8_t numSpusSoFarThisRun;
} __attribute__((aligned(4))) EdgePostMlaaSpuCountController;

typedef struct EdgePostMlaaTaskParameters {
    uint32_t rsxLabelValue, rsxLabelAddress;    /* written at the end; address 0: none */
    uint32_t taskCounterAddress;                /* a 32-bit word, 0: counts the tasks at the end */
    uint32_t imageAddress, destAddress;         /* may be the same */
    uint32_t barrierAddress;                    /* SPURS barrier of all the tasks; 0 if there is one */
    uint32_t directionLockAddress;              /* not used */
    uint16_t imageWidth, imageHeight;           /* in pixels */
    uint16_t imagePitch;                        /* in bytes */
    uint8_t mode;                               /* EDGE_POST_MLAA_MODE_* */
    uint8_t spuId : 4;
    uint8_t spuCount : 4;                       /* tasks that work; the others only meet them */
    uint16_t parameter0, parameter1;            /* threshold: base, and scale in 1/256 */
    uint32_t spuCountControllerAddres;          /* not used */
    uint32_t pictureCounterAddress;             /* a 32-bit word, plus 1 after the label */
    uint8_t taskCount;                          /* all tasks, also those that do not work */
    uint8_t reserved[15];
} __attribute__((aligned(16))) EdgePostMlaaTaskParameters;

enum { kEdgePostMlaaTask_ExitCodeSuccess = 0 };

#ifdef __SPU__
struct EdgePostMlaaMemoryLayout;                /* edgepost_mlaa_memory_layout.h */
struct EdgePostInplaceTranposeMemoryLayout;     /* edgepost_inplace_transpose.h */
#ifdef __cplusplus
extern "C" {
#endif
/* Every task of the barrier calls the same passes in the same order.  FIRST: read
   imageAddress, else destAddress.  */
/* Turn each block in its place, with at most maxSpus SPUs; 3 DMA tags.  */
void edgePostTransposePass(struct EdgePostInplaceTranposeMemoryLayout *layout, const EdgePostMlaaTaskParameters *parameter,
                           uint32_t first, uint32_t maxSpus, uint32_t baseDmaTag);
/* PASS 0: the edges between rows; 1: between columns, in the turned picture.
   16 DMA tags, and 17 KB of stack that must be kept while the task waits.  */
void edgePostMlaaPass(struct EdgePostMlaaMemoryLayout *layout, const EdgePostMlaaTaskParameters *parameter,
                      uint32_t pass, uint32_t first, uint32_t baseDmaTag);
#ifdef __cplusplus
}
#endif
#endif

#endif
