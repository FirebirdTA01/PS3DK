/* PPU: what the inflate and the deflate queue have in common.  A handle is the
   address of the queue object; its entries follow it.  */
#ifndef PS3DK_EDGE_PPU_QUEUE_H
#define PS3DK_EDGE_PPU_QUEUE_H

#include <stdint.h>
#include <string.h>
#include <cell/spurs.h>
#include <cell/spurs/lfqueue.h>
#include <cell/spurs/task.h>
#include <edge/edge_assert.h>
#include "family.h"

static inline uint32_t ez_ea(const void *p)
{
    return (uint32_t)(uintptr_t)p;
}

static inline bool ez_push(void *handle, const void *element, int block)
{
    CellSpursLFQueue *queue = (CellSpursLFQueue *)handle;
    int rc = block ? cellSpursLFQueuePush(queue, element) : cellSpursLFQueueTryPush(queue, element);

    EDGE_ASSERT_MSG(rc == 0 || (!block && (rc == (int)CELL_SPURS_TASK_ERROR_AGAIN
                                           || rc == (int)CELL_SPURS_TASK_ERROR_BUSY)),
                    (FAMILY_NAME ": push to a queue failed: %08x\n", (unsigned)rc));
    return rc == 0;
}

static inline void *ez_create_queue(CellSpurs *spurs, uint32_t depth, void *buffer,
                                    uint32_t size, uint32_t entry)
{
    CellSpursLFQueue *queue = (CellSpursLFQueue *)buffer;

    if (depth == 0 || depth > 32767 || size < sizeof *queue + depth * entry)
        return NULL;
    memset(queue, 0, sizeof *queue);
    if (cellSpursLFQueueInitializeIWL(spurs, queue, queue + 1, entry, depth,
                                      CELL_SPURS_LFQUEUE_ANY2ANY) != 0)
        return NULL;
    /* A PPU thread that finds the queue full sleeps on an event queue.  */
    if (cellSpursLFQueueAttachLv2EventQueue(queue) != 0)
        return NULL;
    return queue;
}

static inline void ez_shutdown_queue(void *handle)
{
    int rc = cellSpursLFQueueDetachLv2EventQueue((CellSpursLFQueue *)handle);

    EDGE_ASSERT_MSG(rc == 0, (FAMILY_NAME ": shutdown of a queue failed: %08x\n", (unsigned)rc));
    (void)rc;
}

/* A sleeping task keeps only the last 2 KB of local store, its stack.  */
static const CellSpursTaskLsPattern ez_stack_only = { { 0, 0, 0, 1 } };

#define TASK_CONTEXT_SIZE (1024 + 2048)
#define QUEUE_SIZE(entries) (sizeof(CellSpursLFQueue) + (entries) * 32)

#define EZ_NO_TASK ((CellSpursTaskId)-1)

static inline CellSpursTaskId ez_create_task(CellSpursTaskset *taskset, void *context,
                                             void *handle, const void *elf)
{
    CellSpursTaskArgument arg = { { ez_ea(handle), 0, 0, 0 } };
    CellSpursTaskId id;
    int rc = cellSpursCreateTask(taskset, &id, elf, context,
                                 TASK_CONTEXT_SIZE, &ez_stack_only, &arg);

    EDGE_ASSERT_MSG(rc == 0, (FAMILY_NAME ": a task was not created: %08x\n", (unsigned)rc));
    return rc == 0 ? id : EZ_NO_TASK;
}

static inline CellSpursTaskId ez_create_task2(CellSpursTaskset2 *taskset, void *context,
                                              void *handle, const void *elf, const char *name)
{
    CellSpursTaskArgument arg = { { ez_ea(handle), 0, 0, 0 } };
    CellSpursTaskAttribute2 attr;
    CellSpursTaskId id;
    int rc;

    cellSpursTaskAttribute2Initialize(&attr);
    attr.eaContext = ez_ea(context);
    attr.sizeContext = TASK_CONTEXT_SIZE;
    attr.lsPattern = ez_stack_only;
    attr.name = name;
    rc = cellSpursCreateTask2(taskset, &id, elf, &arg, &attr);
    EDGE_ASSERT_MSG(rc == 0, (FAMILY_NAME ": a task was not created: %08x\n", (unsigned)rc));
    return rc == 0 ? id : EZ_NO_TASK;
}

#endif
