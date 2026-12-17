/* edge/post/edgepost_framework_spu.h - the tiles of a workload on an SPU.  */
#ifndef PS3DK_EDGEPOST_FRAMEWORK_SPU_H
#define PS3DK_EDGEPOST_FRAMEWORK_SPU_H

#include <edge/post/edgepost.h>

/* Results of edgePostRunWorkload */
#define EDGEPOST_WORKLOAD_ENDED     0
#define EDGEPOST_WORKLOAD_PREEMPTED 1   /* pollCallback wanted the SPU */
#define EDGEPOST_WORKLOAD_IDLE      2   /* other SPUs finish the last tiles of a stage; call again */

typedef struct EdgePostTileInfo {
    EdgePostProcessStage *stage;
    uint32_t tile_x, tile_y;
    uint8_t *tiles[EDGE_POST_MAX_TILES];    /* the first pixel inside the border; null if not there */
    void    *parameters;
} EdgePostTileInfo;

/* The work of the program: one tile of each picture.  */
typedef void (*EdgePostTileCallback)(EdgePostTileInfo *tileInfo);
/* Not 0: give the SPU back.  */
typedef unsigned int (*EdgePostPollCallback)(void);
/* At the start of a stage on this SPU, with the code of the stage.  Returns the
   function for its tiles.  */
typedef EdgePostTileCallback (*EdgePostStageEnterCallback)(const EdgePostProcessStage *stage, void *effectCodeArea);
typedef void (*EdgePostStageExitCallback)(const EdgePostProcessStage *stage, void *effectCodeArea);
/* On the one SPU that ends the last stage.  */
typedef void (*EdgePostWorkloadEndCallback)(void);

typedef struct EdgePostSpuConfig {
    void    *heapStart;             /* 16-byte aligned */
    uint32_t heapSize;              /* as given to edgePostSetupStage */
    uint16_t controlDmaTag, inputDmaTag, outputDmaTag;      /* three different ones */
    EdgePostPollCallback        pollCallback;               /* all but stageEnterCallback can be null */
    EdgePostStageEnterCallback  stageEnterCallback;
    EdgePostStageExitCallback   stageExitCallback;
    EdgePostWorkloadEndCallback workloadEndCallback;
} __attribute__((aligned(16))) EdgePostSpuConfig;

#ifdef __cplusplus
void edgePostSetSpuConfig(const EdgePostSpuConfig *config);
/* Works on tiles until the workload is done or there is a reason to return.  */
int edgePostRunWorkload(uint32_t workloadEa);
/* The stage that this SPU works on.  */
EdgePostProcessStage *edgePostGetCurrentStage();
#endif

#endif
