// libedgepost: the PPU side of the antialiasing task.
#include <edge/post/edgepost_mlaa_handler_ppu.h>

#include <cell/gcm.h>
#include <edge/edge_assert.h>
#include <string.h>
#include <sys/timer.h>

extern "C" const uint8_t ps3dk_edgepost_mlaa_task_elf[];

namespace {

enum { STACK = 20 * 1024, TOP = 0x40000 };

uint32_t ea(const volatile void *p) { return (uint32_t)(uintptr_t)p; }

void signal(EdgePostMlaaContext *c)
{
    __sync_synchronize();
    for (uint32_t i = 0; i < c->tasksCreated; ++i) cellSpursSendSignal(c->taskSet, c->taskIds[i]);
}

} // namespace

extern "C" {

int edgePostMlaaInitializeContext(EdgePostMlaaContext *c, uint32_t spus, CellSpurs *spurs, const uint8_t *priorities, uint32_t label,
                                  void *memory, size_t size)
{
    memset(c, 0, sizeof *c);
    if (!spurs || !priorities || !memory || !spus || spus > CELL_SPURS_MAX_SPU) return CELL_SPURS_TASK_ERROR_INVAL;
    if ((uintptr_t)memory & (EDGE_POST_MLAA_HANDLER_BUFFER_ALIGN - 1)) return CELL_SPURS_TASK_ERROR_ALIGN;
    if (size < EDGE_POST_MLAA_HANDLER_SPU_BUFFER_SIZE(spus)) return CELL_SPURS_TASK_ERROR_NOMEM;
    memset(memory, 0, EDGE_POST_MLAA_HANDLER_SPU_BUFFER_SIZE(spus));

    uint8_t *at = (uint8_t *)memory;
    const auto take = [&](uint32_t bytes) { uint8_t *const p = at; at += bytes; return p; };
    CellSpursTaskset2 *const set = (CellSpursTaskset2 *)take(EDGE_POST_MLAA_ALIGN(128, CELL_SPURS_TASKSET2_SIZE));
    c->barrier = (CellSpursBarrier *)take(CELL_SPURS_BARRIER_SIZE);
    c->taskParameters = (EdgePostMlaaTaskParameters *)at;
    c->taskIds = (CellSpursTaskId *)(at + spus * sizeof(EdgePostMlaaTaskParameters));
    take(EDGE_POST_MLAA_ALIGN(128, spus * (sizeof(EdgePostMlaaTaskParameters) + sizeof(CellSpursTaskId))));

    c->spurs = spurs;
    c->rsxLabel = label;
    c->rsxLabelAddress = label ? (volatile uint32_t *)cellGcmGetLabelAddress((uint8_t)label) : 0;
    c->spuCountController.numTasksForMlaa = c->spuCountController.numSpusRequestedToProcessOn = (uint8_t)spus;

    CellSpursTasksetAttribute2 of_set;
    cellSpursTasksetAttribute2Initialize(&of_set);
    of_set.name = "edgePostMlaa";
    memcpy(of_set.priority, priorities, sizeof of_set.priority);
    of_set.maxContention = spus;
    int error = cellSpursCreateTaskset2(spurs, set, &of_set);
    if (error) return error;
    c->taskSet = set;
    if ((error = cellSpursGetTasksetId(set, &c->tasksetWorkloadId))) return error;
    if ((error = cellSpursBarrierInitialize(set, c->barrier, spus))) return error;

    CellSpursTaskAttribute2 of_task;
    cellSpursTaskAttribute2Initialize(&of_task);
    of_task.sizeContext = EDGE_POST_MLAA_HANDLER_TASK_SAVE_SIZE;
    if ((error = cellSpursTaskGenerateLsPattern(&of_task.lsPattern, TOP - STACK, STACK))) return error;
    of_task.name = "edgePostMlaa";
    for (uint32_t i = 0; i < spus; ++i) {
        CellSpursTaskArgument argument;
        memset(&argument, 0, sizeof argument);
        argument.u32[0] = ea(c->taskParameters + i);
        of_task.eaContext = ea(take(EDGE_POST_MLAA_ALIGN(128, EDGE_POST_MLAA_HANDLER_TASK_SAVE_SIZE)));
        error = cellSpursCreateTask2(set, &c->taskIds[i], ps3dk_edgepost_mlaa_task_elf, &argument, &of_task);
        if (error) return error;
        ++c->tasksCreated;
    }
    return CELL_OK;
}

int edgePostMlaaDestroyContext(EdgePostMlaaContext *c)
{
    if (!c->taskSet) return CELL_OK;
    if (c->tasksCreated == c->spuCountController.numTasksForMlaa) edgePostMlaaWait(c);
    for (uint32_t i = 0; i < c->tasksCreated; ++i) c->taskParameters[i].mode = EDGE_POST_MLAA_MODE_EXIT_TASK;
    signal(c);
    int error = CELL_OK;
    for (uint32_t i = 0; i < c->tasksCreated; ++i) {
        int code;
        const int e = cellSpursJoinTask2(c->taskSet, c->taskIds[i], &code);
        if (!error) error = e;
    }
    const int e = cellSpursDestroyTaskset2(c->taskSet);
    if (!error) error = e;
    c->taskSet = 0;
    c->tasksCreated = 0;
    return error;
}

void edgePostMlaaPrepareWithRelativeThreshold(EdgePostMlaaContext *c, const void *src, void *dst, uint32_t width, uint32_t height,
                                              uint32_t pitch, uint8_t base, uint8_t scale, uint32_t mode, uint32_t value)
{
    const uint32_t block = mode & EDGE_POST_MLAA_MODE_TRANSPOSE_64 ? 64 : 128, n = c->spuCountController.numTasksForMlaa;
    (void)block;
    EDGE_ASSERT(width && height && width <= 1920 && height <= 1920 && width % block == 0);
    EDGE_ASSERT(pitch % (block * 4) == 0 && pitch >= width * 4 && pitch < 65536);
    EDGE_ASSERT(((ea(src) | ea(dst)) & 15) == 0);
    for (uint32_t i = 0; i < n; ++i) {
        EdgePostMlaaTaskParameters &p = c->taskParameters[i];
        memset(&p, 0, sizeof p);
        p.rsxLabelValue = value;
        p.rsxLabelAddress = ea(c->rsxLabelAddress);
        p.taskCounterAddress = ea(&c->tasksReady);
        p.pictureCounterAddress = ea(&c->picturesDone);
        p.taskCount = n;
        p.imageAddress = ea(src);
        p.destAddress = ea(dst);
        p.barrierAddress = n > 1 ? ea(c->barrier) : 0;
        p.imageWidth = width;
        p.imageHeight = height;
        p.imagePitch = pitch;
        p.mode = mode & ~EDGE_POST_MLAA_MODE_EXIT_TASK;
        p.spuId = i;
        p.spuCount = n;
        p.parameter0 = base;
        p.parameter1 = scale;
    }
}

void edgePostMlaaKickTasks(EdgePostMlaaContext *c)
{
    EdgePostMlaaSpuCountController &k = c->spuCountController;
    k.numSpusWeWillBeProcessingOn = k.numSpusRequestedToProcessOn;
    for (uint32_t i = 0; i < k.numTasksForMlaa; ++i) c->taskParameters[i].spuCount = k.numSpusWeWillBeProcessingOn;
    ++c->picturesStarted;
    signal(c);
}

void edgePostMlaaWait(EdgePostMlaaContext *c)
{
    while (__atomic_load_n(&c->picturesDone, __ATOMIC_ACQUIRE) != c->picturesStarted) sys_timer_usleep(20);
}

void edgePostMlaaSetNumProcessingTasks(EdgePostMlaaContext *c, uint32_t count)
{
    const uint32_t most = c->spuCountController.numTasksForMlaa;
    c->spuCountController.numSpusRequestedToProcessOn = (uint8_t)(count < 1 ? 1 : count > most ? most : count);
}

void edgePostMlaaSetPriorities(EdgePostMlaaContext *c, const uint8_t priorities[CELL_SPURS_MAX_SPU])
{
    cellSpursSetPriorities(c->spurs, c->tasksetWorkloadId, priorities);
}

} // extern "C"
