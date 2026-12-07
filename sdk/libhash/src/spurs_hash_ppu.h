/*
 * Shared PPU-side implementation of the SPURS single-task hash API
 * (CreateTask2, ProcessData, CheckStatus, EndTask2), stamped out per
 * algorithm by PS3TC_DEFINE_SPURS_HASH_SINGLE.
 *
 * Every internal helper is static so linking multiple lib*SPURS.a archives
 * together produces zero symbol collisions.
 *
 * Host unit tests can define PS3TC_HASH_SPURS_HOST_TEST before including this
 * header to supply mock SPURS primitives and allocation hooks.
 */

#ifndef PS3TC_LIBHASH_SPURS_PPU_H
#define PS3TC_LIBHASH_SPURS_PPU_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef PS3TC_HASH_SPURS_HOST_TEST
#include <malloc.h>
#include <cell/hash/libhash.h>
#include <cell/spurs/task.h>
#include <cell/spurs/queue.h>
#include <cell/spurs/event_flag.h>
#endif

#include "spurs_hash_proto.h"

#ifndef CELL_OK
#define CELL_OK 0
#endif

#ifndef PS3TC_HASH_SPURS_MEMALIGN
#define PS3TC_HASH_SPURS_MEMALIGN(align, size) memalign((align), (size))
#endif

#ifndef PS3TC_HASH_SPURS_FREE
#define PS3TC_HASH_SPURS_FREE(ptr) free(ptr)
#endif

#ifndef PS3TC_SPURS_INST_TYPE
typedef struct ps3tc_spurs_hash_inst {
	CellSpursTaskset2  *taskset;
	CellSpursQueue     *queue;
	CellSpursEventFlag *event;
	void               *queue_buf;
	void               *task_ctx;
	void               *spu_cfg;
	uint64_t            finish_hash;
	CellSpursTaskId     task_id;
	uint32_t            flags;
	int                 exit_code;
} ps3tc_spurs_hash_inst;
#define PS3TC_SPURS_INST_TYPE ps3tc_spurs_hash_inst
#endif

/* Attempt to detach any still-attached LV2 event queues on inst.
 * Each successful detach clears its own attachment bit so retries never
 * detach an already-detached object.  Backing allocations and inst state
 * are freed/cleared ONLY once both detaches have succeeded. */
static int ps3tc_spurs_hash_try_cleanup(PS3TC_SPURS_INST_TYPE *inst)
{
	int first_err = CELL_OK;
	int rc;

	if ((inst->flags & PS3TC_HASH_SPU_FLAG_EV_ATTACHED) != 0u &&
	    inst->event != NULL) {
		rc = cellSpursEventFlagDetachLv2EventQueue(inst->event);
		if (rc == CELL_OK) {
			inst->flags &= ~PS3TC_HASH_SPU_FLAG_EV_ATTACHED;
		} else if (first_err == CELL_OK) {
			first_err = rc;
		}
	}

	if ((inst->flags & PS3TC_HASH_SPU_FLAG_Q_ATTACHED) != 0u &&
	    inst->queue != NULL) {
		rc = cellSpursQueueDetachLv2EventQueue(inst->queue);
		if (rc == CELL_OK) {
			inst->flags &= ~PS3TC_HASH_SPU_FLAG_Q_ATTACHED;
		} else if (first_err == CELL_OK) {
			first_err = rc;
		}
	}

	if ((inst->flags & (PS3TC_HASH_SPU_FLAG_EV_ATTACHED |
	                    PS3TC_HASH_SPU_FLAG_Q_ATTACHED)) != 0u) {
		return first_err;
	}

	if (inst->task_ctx != NULL)
		PS3TC_HASH_SPURS_FREE(inst->task_ctx);
	if (inst->spu_cfg != NULL)
		PS3TC_HASH_SPURS_FREE(inst->spu_cfg);
	if (inst->queue_buf != NULL)
		PS3TC_HASH_SPURS_FREE(inst->queue_buf);
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_OWN_EVENT) != 0u &&
	    inst->event != NULL)
		PS3TC_HASH_SPURS_FREE(inst->event);
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_OWN_QUEUE) != 0u &&
	    inst->queue != NULL)
		PS3TC_HASH_SPURS_FREE(inst->queue);

	memset(inst, 0, sizeof(*inst));
	return CELL_OK;
}

static int ps3tc_spurs_hash_create_task2(PS3TC_SPURS_INST_TYPE *inst,
                                         CellSpursTaskset2 *taskset,
                                         CellSpursQueue *queue,
                                         CellSpursEventFlag *event,
                                         int queue_depth,
                                         int spu_dma_buffer_size,
                                         const void *spu_elf,
                                         const char *task_name)
{
	CellSpursQueue *q = NULL;
	CellSpursEventFlag *ev = NULL;
	void *queue_buf = NULL;
	void *task_ctx = NULL;
	ps3tc_hash_spu_cfg *cfg = NULL;
	uint32_t flags = 0u;
	uint32_t dma_size;
	size_t qbytes;
	int q_attached = 0;
	int ev_attached = 0;
	int rc;
	int ret;
	CellSpursTaskAttribute2 attr;
	CellSpursTaskArgument arg;
	CellSpursTaskId tid = 0;

	if (inst == NULL || taskset == NULL)
		return (int)CELL_ERROR_HASH_NULL_POINTER;

	if (queue != NULL && (((uintptr_t)queue & 127u) != 0u))
		return (int)CELL_ERROR_HASH_INVALID_ALIGN;
	if (event != NULL && (((uintptr_t)event & 127u) != 0u))
		return (int)CELL_ERROR_HASH_INVALID_ALIGN;

	if (spu_dma_buffer_size < 0 ||
	    (spu_dma_buffer_size & 15) != 0 ||
	    (uint32_t)spu_dma_buffer_size > PS3TC_HASH_SPU_MAX_DMA_SIZE)
		return (int)CELL_ERROR_HASH_INVALID_BUFFER_SIZE;

	if (queue_depth <= 0)
		return (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED;

	if ((size_t)queue_depth > (SIZE_MAX / sizeof(ps3tc_hash_cmd)))
		return (int)CELL_ERROR_HASH_INVALID_NOMEM;

	dma_size = (spu_dma_buffer_size == 0)
	               ? PS3TC_HASH_SPU_DEFAULT_DMA_SIZE
	               : (uint32_t)spu_dma_buffer_size;

	memset(inst, 0, sizeof(*inst));

	if (queue == NULL) {
		q = (CellSpursQueue *)PS3TC_HASH_SPURS_MEMALIGN(
		    CELL_SPURS_QUEUE_ALIGN, sizeof(CellSpursQueue));
		if (q == NULL) {
			ret = (int)CELL_ERROR_HASH_INVALID_NOMEM;
			goto fail;
		}
		memset(q, 0, sizeof(*q));
		flags |= PS3TC_HASH_SPU_FLAG_OWN_QUEUE;
	} else {
		q = queue;
	}

	if (event == NULL) {
		ev = (CellSpursEventFlag *)PS3TC_HASH_SPURS_MEMALIGN(
		    CELL_SPURS_EVENT_FLAG_ALIGN, sizeof(CellSpursEventFlag));
		if (ev == NULL) {
			ret = (int)CELL_ERROR_HASH_INVALID_NOMEM;
			goto fail;
		}
		memset(ev, 0, sizeof(*ev));
		flags |= PS3TC_HASH_SPU_FLAG_OWN_EVENT;
	} else {
		ev = event;
	}

	qbytes = (size_t)queue_depth * sizeof(ps3tc_hash_cmd);
	queue_buf = PS3TC_HASH_SPURS_MEMALIGN(128u, qbytes);
	if (queue_buf == NULL) {
		ret = (int)CELL_ERROR_HASH_INVALID_NOMEM;
		goto fail;
	}
	memset(queue_buf, 0, qbytes);

	cfg = (ps3tc_hash_spu_cfg *)PS3TC_HASH_SPURS_MEMALIGN(
	    128u, sizeof(ps3tc_hash_spu_cfg));
	if (cfg == NULL) {
		ret = (int)CELL_ERROR_HASH_INVALID_NOMEM;
		goto fail;
	}
	memset(cfg, 0, sizeof(*cfg));

	task_ctx = PS3TC_HASH_SPURS_MEMALIGN(
	    CELL_SPURS_TASK_CONTEXT_ALIGN, CELL_SPURS_TASK_CONTEXT_SIZE_ALL);
	if (task_ctx == NULL) {
		ret = (int)CELL_ERROR_HASH_INVALID_NOMEM;
		goto fail;
	}

	rc = cellSpursQueueInitialize((CellSpursTaskset *)taskset, q, queue_buf,
	                              (unsigned int)sizeof(ps3tc_hash_cmd),
	                              (unsigned int)queue_depth,
	                              CELL_SPURS_QUEUE_PPU2SPU);
	if (rc != CELL_OK) {
		ret = (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED;
		goto fail;
	}
	rc = cellSpursQueueAttachLv2EventQueue(q);
	if (rc != CELL_OK) {
		ret = (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED;
		goto fail;
	}
	q_attached = 1;

	rc = cellSpursEventFlagInitialize((CellSpursTaskset *)taskset, ev,
	                                  CELL_SPURS_EVENT_FLAG_CLEAR_AUTO,
	                                  CELL_SPURS_EVENT_FLAG_SPU2PPU);
	if (rc != CELL_OK) {
		ret = (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED;
		goto fail;
	}
	rc = cellSpursEventFlagAttachLv2EventQueue(ev);
	if (rc != CELL_OK) {
		ret = (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED;
		goto fail;
	}
	ev_attached = 1;

	cfg->ea_queue     = (uint64_t)(uintptr_t)q;
	cfg->ea_event     = (uint64_t)(uintptr_t)ev;
	cfg->dma_buf_size = dma_size;

	cellSpursTaskAttribute2Initialize(&attr);
	attr.sizeContext      = CELL_SPURS_TASK_CONTEXT_SIZE_ALL;
	attr.eaContext        = (uint64_t)(uintptr_t)task_ctx;
	attr.lsPattern.u32[0] = CELL_SPURS_TASK_TOP_MASK;
	attr.lsPattern.u32[1] = 0xffffffffu;
	attr.lsPattern.u32[2] = 0xffffffffu;
	attr.lsPattern.u32[3] = 0xffffffffu;
	attr.name             = task_name;

	memset(&arg, 0, sizeof(arg));
	arg.u64[0] = (uint64_t)(uintptr_t)cfg;

	rc = cellSpursCreateTask2(taskset, &tid, spu_elf, &arg, &attr);
	if (rc != CELL_OK) {
		ret = (int)CELL_ERROR_HASH_TASK_CREATE_FAILED;
		goto fail;
	}

	inst->taskset     = taskset;
	inst->queue       = q;
	inst->event       = ev;
	inst->queue_buf   = queue_buf;
	inst->task_ctx    = task_ctx;
	inst->spu_cfg     = cfg;
	inst->finish_hash = 0u;
	inst->task_id     = tid;
	inst->flags       = flags |
	                    PS3TC_HASH_SPU_FLAG_ACTIVE |
	                    PS3TC_HASH_SPU_FLAG_Q_ATTACHED |
	                    PS3TC_HASH_SPU_FLAG_EV_ATTACHED;
	inst->exit_code   = 0;
	return CELL_OK;

fail:
	inst->taskset     = taskset;
	inst->queue       = q;
	inst->event       = ev;
	inst->queue_buf   = queue_buf;
	inst->task_ctx    = task_ctx;
	inst->spu_cfg     = cfg;
	inst->finish_hash = 0u;
	inst->task_id     = 0;
	inst->flags       = flags |
	                    PS3TC_HASH_SPU_FLAG_CLEANUP |
	                    PS3TC_HASH_SPU_FLAG_JOINED |
	                    (q_attached  ? PS3TC_HASH_SPU_FLAG_Q_ATTACHED  : 0u) |
	                    (ev_attached ? PS3TC_HASH_SPU_FLAG_EV_ATTACHED : 0u);
	inst->exit_code   = 0;
	/* If every attached LV2 queue detaches cleanly, try_cleanup frees all
	 * allocations and zeroes inst.  If a detach fails, inst retains CLEANUP
	 * plus the still-attached object(s) and backing so EndTask2 can retry. */
	(void)ps3tc_spurs_hash_try_cleanup(inst);
	return ret;
}

static int ps3tc_spurs_hash_process_data(PS3TC_SPURS_INST_TYPE *inst,
                                         uint64_t data,
                                         unsigned int size,
                                         uint16_t flag,
                                         int wait)
{
	ps3tc_hash_cmd cmd;

	if (inst == NULL || data == 0u)
		return (int)CELL_ERROR_HASH_NULL_POINTER;
	if ((data & 15u) != 0u)
		return (int)CELL_ERROR_HASH_INVALID_ALIGN;
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ACTIVE) == 0u ||
	    (inst->flags & PS3TC_HASH_SPU_FLAG_ENDING) != 0u ||
	    inst->queue == NULL)
		return (int)CELL_ERROR_HASH_INVALID_STATE;

	cmd.ea   = data;
	cmd.size = (uint32_t)size;
	cmd.flag = flag;
	cmd.cmd  = PS3TC_HASH_CMD_PROCESS;
	cmd.lane = 0u;

	if (wait != 0)
		return cellSpursQueuePush(inst->queue, &cmd);
	return cellSpursQueueTryPush(inst->queue, &cmd);
}

static int ps3tc_spurs_hash_check_status(PS3TC_SPURS_INST_TYPE *inst,
                                         uint16_t flag,
                                         int wait)
{
	uint16_t bits = flag;

	if (inst == NULL)
		return (int)CELL_ERROR_HASH_NULL_POINTER;
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ACTIVE) == 0u ||
	    (inst->flags & PS3TC_HASH_SPU_FLAG_ENDING) != 0u ||
	    inst->event == NULL)
		return (int)CELL_ERROR_HASH_INVALID_STATE;

	if (wait != 0)
		return cellSpursEventFlagWait(inst->event, &bits, CELL_SPURS_EVENT_FLAG_AND);
	return cellSpursEventFlagTryWait(inst->event, &bits, CELL_SPURS_EVENT_FLAG_AND);
}

static int ps3tc_spurs_hash_end_task2(PS3TC_SPURS_INST_TYPE *inst,
                                      uint64_t hash)
{
	ps3tc_hash_cmd cmd;
	int exit_code = 0;
	int rc;

	if (inst == NULL)
		return (int)CELL_ERROR_HASH_NULL_POINTER;

	/* Retry path for a failed CreateTask2 whose unwind detach failed: no
	 * SPU task was created, so never push FINISH or call JoinTask2. */
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_CLEANUP) != 0u)
		return ps3tc_spurs_hash_try_cleanup(inst);

	if (hash == 0u)
		return (int)CELL_ERROR_HASH_NULL_POINTER;
	if ((hash & 15u) != 0u)
		return (int)CELL_ERROR_HASH_INVALID_ALIGN;
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ACTIVE) == 0u ||
	    inst->taskset == NULL || inst->queue == NULL || inst->event == NULL)
		return (int)CELL_ERROR_HASH_INVALID_STATE;

	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ENDING) == 0u) {
		cmd.ea   = hash;
		cmd.size = 0u;
		cmd.flag = 0u;
		cmd.cmd  = PS3TC_HASH_CMD_FINISH;
		cmd.lane = 0u;

		rc = cellSpursQueuePush(inst->queue, &cmd);
		if (rc != CELL_OK)
			return rc;
		inst->finish_hash = hash;
		inst->flags |= PS3TC_HASH_SPU_FLAG_ENDING;
	} else if (hash != inst->finish_hash) {
		/* The accepted FINISH command is bound to inst->finish_hash;
		 * reject a different destination without pushing a second
		 * FINISH or discarding state. */
		return (int)CELL_ERROR_HASH_INVALID_STATE;
	}

	/* Only detach/free once the SPU task is proven exited via JoinTask2;
	 * otherwise retain allocations (and the caller must keep `hash` and
	 * queued data live) so a running task cannot DMA into freed RAM.
	 * Record JOINED so a detach-failure retry never rejoins the task. */
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_JOINED) == 0u) {
		rc = cellSpursJoinTask2(inst->taskset, inst->task_id, &exit_code);
		if (rc != CELL_OK)
			return rc;
		inst->exit_code = exit_code;
		inst->flags |= PS3TC_HASH_SPU_FLAG_JOINED;
	}

	exit_code = inst->exit_code;
	rc = ps3tc_spurs_hash_try_cleanup(inst);
	if (rc != CELL_OK)
		return rc;

	if (exit_code != 0)
		return exit_code;
	return CELL_OK;
}

#define PS3TC_DEFINE_SPURS_HASH_SINGLE(Name, InstType, ElfSym, TaskName)            \
	int cell##Name##SpuCreateTask2(InstType *inst,                                  \
	                               CellSpursTaskset2 *taskset,                      \
	                               CellSpursQueue *queue,                           \
	                               CellSpursEventFlag *event,                       \
	                               int queue_depth,                                 \
	                               int spu_dma_buffer_size)                         \
	{                                                                               \
		return ps3tc_spurs_hash_create_task2(                                       \
		    inst, taskset, queue, event,                                            \
		    queue_depth, spu_dma_buffer_size, (const void *)(ElfSym), (TaskName));  \
	}                                                                               \
	                                                                                \
	int cell##Name##SpuProcessData(InstType *inst,                                  \
	                               uint64_t data,                                   \
	                               unsigned int size,                               \
	                               uint16_t flag,                                   \
	                               int wait)                                        \
	{                                                                               \
		return ps3tc_spurs_hash_process_data(inst, data, size, flag, wait);         \
	}                                                                               \
	                                                                                \
	int cell##Name##SpuCheckStatus(InstType *inst,                                  \
	                               uint16_t flag,                                   \
	                               int wait)                                        \
	{                                                                               \
		return ps3tc_spurs_hash_check_status(inst, flag, wait);                     \
	}                                                                               \
	                                                                                \
	int cell##Name##SpuEndTask2(InstType *inst,                                     \
	                            uint64_t hash)                                      \
	{                                                                               \
		return ps3tc_spurs_hash_end_task2(inst, hash);                              \
	}

#endif /* PS3TC_LIBHASH_SPURS_PPU_H */
