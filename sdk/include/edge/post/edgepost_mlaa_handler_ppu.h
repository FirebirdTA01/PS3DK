/* edge/post/edgepost_mlaa_handler_ppu.h -- morphological antialiasing on SPURS,
   for the PPU.  See docs/edge-post.md.  */
#ifndef PS3DK_EDGE_POST_EDGEPOST_MLAA_HANDLER_PPU_H
#define PS3DK_EDGE_POST_EDGEPOST_MLAA_HANDLER_PPU_H

#include <stddef.h>
#include <stdint.h>
#include <cell/spurs.h>
#include <cell/spurs/task.h>
#include <edge/post/edgepost_mlaa.h>

typedef struct EdgePostMlaaContext {
    CellSpurs *spurs;
    CellSpursTaskset2 *taskSet;                 /* 0: not initialized */
    CellSpursTaskId *taskIds;
    EdgePostMlaaTaskParameters *taskParameters;
    CellSpursBarrier *barrier;
    uint32_t rsxLabel;
    volatile uint32_t *rsxLabelAddress;
    uint32_t tasksReady;                        /* tasks at the end of this picture */
    uint32_t picturesDone, picturesStarted;
    uint32_t tasksCreated;
    EdgePostMlaaSpuCountController spuCountController;
    CellSpursWorkloadId tasksetWorkloadId;
} EdgePostMlaaContext;

#define EDGE_POST_MLAA_ALIGN(alignment, value)   (((uint32_t)(value) + ((alignment) - 1)) & ~((uint32_t)(alignment) - 1))
#define EDGE_POST_MLAA_HANDLER_BUFFER_ALIGN      128
/* What a task keeps while it waits: the top 20 KB of its local store.  */
#define EDGE_POST_MLAA_HANDLER_TASK_SAVE_SIZE    CELL_SPURS_TASK_CONTEXT_SIZE(20 * 1024)
#define EDGE_POST_MLAA_HANDLER_BASE_BUFFER_SIZE  (EDGE_POST_MLAA_ALIGN(128, CELL_SPURS_TASKSET2_SIZE) + CELL_SPURS_BARRIER_SIZE)
/* The memory for SPUS tasks, all of it.  */
#define EDGE_POST_MLAA_HANDLER_SPU_BUFFER_SIZE(spus) \
    (EDGE_POST_MLAA_HANDLER_BASE_BUFFER_SIZE + \
     EDGE_POST_MLAA_ALIGN(128, (spus) * (sizeof(EdgePostMlaaTaskParameters) + sizeof(CellSpursTaskId))) + \
     (spus) * EDGE_POST_MLAA_ALIGN(128, EDGE_POST_MLAA_HANDLER_TASK_SAVE_SIZE))

/* For the user command of the RSX: its handler can call edgePostMlaaKickTasks.  */
#define EDGE_POST_MLAA_USER_COMMAND 0xF5AAC0DE

#ifdef __cplusplus
extern "C" {
#endif
/* SPUS tasks, 1 to 8, not more than the SPUs that priorities allows.  rsxLabel: the
   label that gets rsxLabelValue at the end; 0: none.  After an error call
   edgePostMlaaDestroyContext too.  */
int edgePostMlaaInitializeContext(EdgePostMlaaContext *context, uint32_t spus, CellSpurs *spurs, const uint8_t *priorities,
                                  uint32_t rsxLabel, void *memBlock, size_t memBlockSize);
/* Waits for the tasks to end.  */
int edgePostMlaaDestroyContext(EdgePostMlaaContext *context);
/* Not while the tasks work.  Pixels of a, r, g, b bytes; SRC and DST can be the same.
   Two pixels have an edge between them if a color differs by more than the smaller of
   their thresholds: the larger one of BASE and the largest color * SCALE / 256.  */
void edgePostMlaaPrepareWithRelativeThreshold(EdgePostMlaaContext *context, const void *src, void *dst, uint32_t width, uint32_t height,
                                              uint32_t pitch, uint8_t base, uint8_t scale, uint32_t mode, uint32_t rsxLabelValue);
/* Prepare and start the next picture when edgePostMlaaWait has returned for the one
   before, or when its label is written.  */
void edgePostMlaaKickTasks(EdgePostMlaaContext *context);
/* Until all started pictures are done.  */
void edgePostMlaaWait(EdgePostMlaaContext *context);
/* How many of the tasks work, from the next edgePostMlaaKickTasks on.  */
void edgePostMlaaSetNumProcessingTasks(EdgePostMlaaContext *context, uint32_t requestedNumProcesingTasks);
void edgePostMlaaSetPriorities(EdgePostMlaaContext *context, const uint8_t newPriorities[CELL_SPURS_MAX_SPU]);
#ifdef __cplusplus
}
#endif

#endif
