/*
 * Shared PPU-side implementation of the SPURS hash APIs:
 *   - Single-task (4 functions): CreateTask2, ProcessData, CheckStatus, EndTask2
 *   - Concurrent streaming (6 functions): CreateStreamingTasks, ProcessStreamData,
 *     CheckStreamStatus, GetStreamTaskStatus, GetStreamResult,
 *     TerminateStreamingTasks
 *
 * Stamped out per algorithm by PS3TC_DEFINE_SPURS_HASH.  Every internal helper
 * is static so linking multiple lib*SPURS.a archives together produces zero
 * symbol collisions, and callers define PS3TC_SPURS_INST_TYPE /
 * PS3TC_SPURS_STREAMS_INST_TYPE before including this header so no cross-struct
 * pointer casts are needed.
 *
 * Host unit tests define PS3TC_HASH_SPURS_HOST_TEST before including this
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
#include <sys/timer.h>
#include <cell/hash/libhash.h>
#include <cell/spurs/task.h>
#include <cell/spurs/queue.h>
#include <cell/spurs/event_flag.h>
#include <cell/spurs/error.h>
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

#ifndef PS3TC_HASH_SPURS_YIELD
#define PS3TC_HASH_SPURS_YIELD() sys_timer_usleep(50)
#endif

#if defined(__GNUC__) || defined(__clang__)
static inline uint8_t ps3tc_atomic_load_u8(const uint8_t *p)
{
	return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
static inline void ps3tc_atomic_store_u8(uint8_t *p, uint8_t v)
{
	__atomic_store_n(p, v, __ATOMIC_RELEASE);
}
static inline uint32_t ps3tc_atomic_load_u32(const uint32_t *p)
{
	return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
static inline uint32_t ps3tc_atomic_next_seq(uint32_t *p)
{
	uint32_t v = __atomic_add_fetch(p, 1u, __ATOMIC_RELAXED);
	if (v == 0u)
		v = __atomic_add_fetch(p, 1u, __ATOMIC_RELAXED);
	return v;
}
#else
static inline uint8_t ps3tc_atomic_load_u8(const uint8_t *p)
{
	return *(const volatile uint8_t *)p;
}
static inline void ps3tc_atomic_store_u8(uint8_t *p, uint8_t v)
{
	*(volatile uint8_t *)p = v;
}
static inline uint32_t ps3tc_atomic_load_u32(const uint32_t *p)
{
	return *(const volatile uint32_t *)p;
}
static inline uint32_t ps3tc_atomic_next_seq(uint32_t *p)
{
	uint32_t v = ++(*p);
	if (v == 0u)
		v = ++(*p);
	return v;
}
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

#ifndef PS3TC_SPURS_STREAMS_INST_TYPE
typedef struct ps3tc_spurs_hash_streams_inst {
	CellSpursTaskset2  *taskset;
	CellSpursQueue     *queues;
	CellSpursEventFlag *wake_events;
	void               *queue_bufs;
	void               *task_ctxs;
	void               *spu_cfgs;
	void               *stream_slots;
	void               *seen_bit_seqs;
	CellSpursTaskId     task_ids[PS3TC_HASH_SPU_MAX_TASKS];
	uint32_t            num_streams;
	uint32_t            num_tasks;
	uint32_t            num_wake_events;
	uint32_t            flags;
	uint32_t            tasks_created_mask;
	uint32_t            task_pushed_term;
	uint32_t            task_joined;
	uint32_t            q_attached_mask;
	uint32_t            wev_attached_mask;
	int                 exit_code;
	uint64_t            stream_finish_hash[PS3TC_HASH_SPU_MAX_STREAMS];
	uint32_t            result_seq[PS3TC_HASH_SPU_MAX_STREAMS];
	uint8_t             stream_busy[PS3TC_HASH_SPU_MAX_STREAMS];
} ps3tc_spurs_hash_streams_inst;
#define PS3TC_SPURS_STREAMS_INST_TYPE ps3tc_spurs_hash_streams_inst
#endif

/* ========================================================================
 * Single-task API
 * ======================================================================== */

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

	cfg->ea_queue        = (uint64_t)(uintptr_t)q;
	cfg->ea_event        = (uint64_t)(uintptr_t)ev;
	cfg->ea_stream_slots = 0u;
	cfg->dma_buf_size    = dma_size;
	cfg->wake_bit_base   = 0u;
	cfg->num_lanes       = 1u;
	cfg->mode            = PS3TC_HASH_SPU_MODE_SINGLE;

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
		return (int)CELL_ERROR_HASH_INVALID_STATE;
	}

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

/* ========================================================================
 * Concurrent multi-stream API (up to 64 streams, 4 streams per SPURS task,
 * using at most 16 queues + 4 shared wake_events = 20 LV2 event queues)
 * ======================================================================== */

static int ps3tc_spurs_hash_try_cleanup_streams(PS3TC_SPURS_STREAMS_INST_TYPE *inst)
{
	uint32_t t;
	uint32_t w;
	int first_err = CELL_OK;
	int exit_code;

	for (t = 0u; t < inst->num_tasks; ++t) {
		uint32_t bit = 1u << t;
		if ((inst->tasks_created_mask & bit) != 0u &&
		    (inst->task_pushed_term & bit) == 0u) {
			ps3tc_hash_cmd cmd;
			int rc;
			cmd.ea   = 0u;
			cmd.size = 0u;
			cmd.flag = 0u;
			cmd.cmd  = PS3TC_HASH_CMD_TERMINATE;
			cmd.lane = 0u;
			rc = cellSpursQueuePush(&inst->queues[t], &cmd);
			if (rc == CELL_OK)
				inst->task_pushed_term |= bit;
			else if (first_err == CELL_OK)
				first_err = rc;
		}
	}

	for (t = 0u; t < inst->num_tasks; ++t) {
		uint32_t bit = 1u << t;
		if ((inst->tasks_created_mask & bit) != 0u &&
		    (inst->task_pushed_term & bit) != 0u &&
		    (inst->task_joined & bit) == 0u) {
			int tc = 0;
			int rc = cellSpursJoinTask2(inst->taskset, inst->task_ids[t], &tc);
			if (rc == CELL_OK) {
				inst->task_joined |= bit;
				if (tc != 0 && inst->exit_code == 0)
					inst->exit_code = tc;
			} else if (first_err == CELL_OK) {
				first_err = rc;
			}
		}
	}

	if ((inst->task_joined & inst->tasks_created_mask) != inst->tasks_created_mask)
		return first_err;

	/* Every created task has exited: detach only still-attached LV2 queues. */
	for (w = 0u; w < inst->num_wake_events; ++w) {
		uint32_t bit = 1u << w;
		if ((inst->wev_attached_mask & bit) != 0u && inst->wake_events != NULL) {
			int rc = cellSpursEventFlagDetachLv2EventQueue(&inst->wake_events[w]);
			if (rc == CELL_OK)
				inst->wev_attached_mask &= ~bit;
			else if (first_err == CELL_OK)
				first_err = rc;
		}
	}
	for (t = 0u; t < inst->num_tasks; ++t) {
		uint32_t bit = 1u << t;
		if ((inst->q_attached_mask & bit) != 0u && inst->queues != NULL) {
			int rc = cellSpursQueueDetachLv2EventQueue(&inst->queues[t]);
			if (rc == CELL_OK)
				inst->q_attached_mask &= ~bit;
			else if (first_err == CELL_OK)
				first_err = rc;
		}
	}

	if (inst->wev_attached_mask != 0u || inst->q_attached_mask != 0u)
		return first_err;

	exit_code = inst->exit_code;

	if (inst->task_ctxs != NULL)     PS3TC_HASH_SPURS_FREE(inst->task_ctxs);
	if (inst->seen_bit_seqs != NULL) PS3TC_HASH_SPURS_FREE(inst->seen_bit_seqs);
	if (inst->stream_slots != NULL)  PS3TC_HASH_SPURS_FREE(inst->stream_slots);
	if (inst->spu_cfgs != NULL)      PS3TC_HASH_SPURS_FREE(inst->spu_cfgs);
	if (inst->queue_bufs != NULL)    PS3TC_HASH_SPURS_FREE(inst->queue_bufs);
	if (inst->wake_events != NULL)   PS3TC_HASH_SPURS_FREE(inst->wake_events);
	if (inst->queues != NULL)        PS3TC_HASH_SPURS_FREE(inst->queues);

	memset(inst, 0, sizeof(*inst));
	if (exit_code != 0)
		return exit_code;
	return CELL_OK;
}

static int ps3tc_spurs_hash_create_streaming(PS3TC_SPURS_STREAMS_INST_TYPE *inst,
                                             CellSpursTaskset2 *taskset,
                                             uint32_t num_stream,
                                             const void *spu_elf,
                                             const char *task_name)
{
	uint32_t num_tasks;
	uint32_t num_wake_events;
	CellSpursQueue *queues = NULL;
	CellSpursEventFlag *wake_events = NULL;
	unsigned char *queue_bufs = NULL;
	unsigned char *task_ctxs = NULL;
	ps3tc_hash_spu_cfg *spu_cfgs = NULL;
	ps3tc_hash_stream_slot *stream_slots = NULL;
	uint32_t *seen_bit_seqs = NULL;
	CellSpursTaskId tids[PS3TC_HASH_SPU_MAX_TASKS];
	uint32_t q_attached_mask = 0u;
	uint32_t wev_attached_mask = 0u;
	uint32_t tasks_created_mask = 0u;
	uint32_t t;
	uint32_t w;
	size_t qbytes_per_task;
	size_t seen_bytes;
	int rc;
	int ret;

	if (inst == NULL || taskset == NULL)
		return (int)CELL_ERROR_HASH_NULL_POINTER;
	if (num_stream == 0u || num_stream > PS3TC_HASH_SPU_MAX_STREAMS)
		return (int)CELL_ERROR_HASH_INVALID_STREAM_ID;

	num_tasks = (num_stream + PS3TC_HASH_SPU_STREAMS_PER_TASK - 1u) /
	            PS3TC_HASH_SPU_STREAMS_PER_TASK;
	num_wake_events = (num_stream + 15u) / 16u;
	qbytes_per_task = (size_t)PS3TC_HASH_SPU_STREAM_Q_DEPTH * sizeof(ps3tc_hash_cmd);
	seen_bytes      = (size_t)num_stream * 16u * sizeof(uint32_t);

	memset(inst, 0, sizeof(*inst));
	memset(tids, 0, sizeof(tids));

	queues = (CellSpursQueue *)PS3TC_HASH_SPURS_MEMALIGN(
	    CELL_SPURS_QUEUE_ALIGN, (size_t)num_tasks * sizeof(CellSpursQueue));
	if (queues == NULL) { ret = (int)CELL_ERROR_HASH_INVALID_NOMEM; goto fail; }
	memset(queues, 0, (size_t)num_tasks * sizeof(CellSpursQueue));

	wake_events = (CellSpursEventFlag *)PS3TC_HASH_SPURS_MEMALIGN(
	    CELL_SPURS_EVENT_FLAG_ALIGN, (size_t)num_wake_events * sizeof(CellSpursEventFlag));
	if (wake_events == NULL) { ret = (int)CELL_ERROR_HASH_INVALID_NOMEM; goto fail; }
	memset(wake_events, 0, (size_t)num_wake_events * sizeof(CellSpursEventFlag));

	queue_bufs = (unsigned char *)PS3TC_HASH_SPURS_MEMALIGN(
	    128u, (size_t)num_tasks * qbytes_per_task);
	if (queue_bufs == NULL) { ret = (int)CELL_ERROR_HASH_INVALID_NOMEM; goto fail; }
	memset(queue_bufs, 0, (size_t)num_tasks * qbytes_per_task);

	spu_cfgs = (ps3tc_hash_spu_cfg *)PS3TC_HASH_SPURS_MEMALIGN(
	    128u, (size_t)num_tasks * sizeof(ps3tc_hash_spu_cfg));
	if (spu_cfgs == NULL) { ret = (int)CELL_ERROR_HASH_INVALID_NOMEM; goto fail; }
	memset(spu_cfgs, 0, (size_t)num_tasks * sizeof(ps3tc_hash_spu_cfg));

	stream_slots = (ps3tc_hash_stream_slot *)PS3TC_HASH_SPURS_MEMALIGN(
	    128u, (size_t)num_stream * sizeof(ps3tc_hash_stream_slot));
	if (stream_slots == NULL) { ret = (int)CELL_ERROR_HASH_INVALID_NOMEM; goto fail; }
	memset(stream_slots, 0, (size_t)num_stream * sizeof(ps3tc_hash_stream_slot));

	seen_bit_seqs = (uint32_t *)PS3TC_HASH_SPURS_MEMALIGN(16u, seen_bytes);
	if (seen_bit_seqs == NULL) { ret = (int)CELL_ERROR_HASH_INVALID_NOMEM; goto fail; }
	memset(seen_bit_seqs, 0, seen_bytes);

	task_ctxs = (unsigned char *)PS3TC_HASH_SPURS_MEMALIGN(
	    CELL_SPURS_TASK_CONTEXT_ALIGN,
	    (size_t)num_tasks * (size_t)CELL_SPURS_TASK_CONTEXT_SIZE_ALL);
	if (task_ctxs == NULL) { ret = (int)CELL_ERROR_HASH_INVALID_NOMEM; goto fail; }

	for (t = 0u; t < num_tasks; ++t) {
		rc = cellSpursQueueInitialize((CellSpursTaskset *)taskset,
		                              &queues[t],
		                              queue_bufs + (size_t)t * qbytes_per_task,
		                              (unsigned int)sizeof(ps3tc_hash_cmd),
		                              PS3TC_HASH_SPU_STREAM_Q_DEPTH,
		                              CELL_SPURS_QUEUE_PPU2SPU);
		if (rc != CELL_OK) { ret = (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED; goto fail; }
		rc = cellSpursQueueAttachLv2EventQueue(&queues[t]);
		if (rc != CELL_OK) { ret = (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED; goto fail; }
		q_attached_mask |= (1u << t);
	}

	for (w = 0u; w < num_wake_events; ++w) {
		rc = cellSpursEventFlagInitialize((CellSpursTaskset *)taskset,
		                                  &wake_events[w],
		                                  CELL_SPURS_EVENT_FLAG_CLEAR_AUTO,
		                                  CELL_SPURS_EVENT_FLAG_SPU2PPU);
		if (rc != CELL_OK) { ret = (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED; goto fail; }
		rc = cellSpursEventFlagAttachLv2EventQueue(&wake_events[w]);
		if (rc != CELL_OK) { ret = (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED; goto fail; }
		wev_attached_mask |= (1u << w);
	}

	for (t = 0u; t < num_tasks; ++t) {
		uint32_t base_s = t * PS3TC_HASH_SPU_STREAMS_PER_TASK;
		uint32_t nlanes = num_stream - base_s;
		CellSpursTaskAttribute2 attr;
		CellSpursTaskArgument arg;

		if (nlanes > PS3TC_HASH_SPU_STREAMS_PER_TASK)
			nlanes = PS3TC_HASH_SPU_STREAMS_PER_TASK;

		spu_cfgs[t].ea_queue        = (uint64_t)(uintptr_t)&queues[t];
		spu_cfgs[t].ea_event        = (uint64_t)(uintptr_t)&wake_events[base_s >> 4];
		spu_cfgs[t].ea_stream_slots = (uint64_t)(uintptr_t)&stream_slots[base_s];
		spu_cfgs[t].dma_buf_size    = PS3TC_HASH_SPU_STREAM_DMA_SIZE;
		spu_cfgs[t].wake_bit_base   = (uint16_t)(base_s & 15u);
		spu_cfgs[t].num_lanes       = (uint8_t)nlanes;
		spu_cfgs[t].mode            = PS3TC_HASH_SPU_MODE_STREAM;

		cellSpursTaskAttribute2Initialize(&attr);
		attr.sizeContext      = CELL_SPURS_TASK_CONTEXT_SIZE_ALL;
		attr.eaContext        = (uint64_t)(uintptr_t)(task_ctxs + (size_t)t * (size_t)CELL_SPURS_TASK_CONTEXT_SIZE_ALL);
		attr.lsPattern.u32[0] = CELL_SPURS_TASK_TOP_MASK;
		attr.lsPattern.u32[1] = 0xffffffffu;
		attr.lsPattern.u32[2] = 0xffffffffu;
		attr.lsPattern.u32[3] = 0xffffffffu;
		attr.name             = task_name;

		memset(&arg, 0, sizeof(arg));
		arg.u64[0] = (uint64_t)(uintptr_t)&spu_cfgs[t];

		rc = cellSpursCreateTask2(taskset, &tids[t], spu_elf, &arg, &attr);
		if (rc != CELL_OK) {
			ret = (int)CELL_ERROR_HASH_TASK_CREATE_FAILED;
			goto fail;
		}
		tasks_created_mask |= (1u << t);
	}

	inst->taskset            = taskset;
	inst->queues             = queues;
	inst->wake_events        = wake_events;
	inst->queue_bufs         = queue_bufs;
	inst->task_ctxs          = task_ctxs;
	inst->spu_cfgs           = spu_cfgs;
	inst->stream_slots       = stream_slots;
	inst->seen_bit_seqs      = seen_bit_seqs;
	inst->num_streams        = num_stream;
	inst->num_tasks          = num_tasks;
	inst->num_wake_events    = num_wake_events;
	inst->flags              = PS3TC_HASH_SPU_FLAG_ACTIVE;
	inst->tasks_created_mask = tasks_created_mask;
	inst->q_attached_mask    = q_attached_mask;
	inst->wev_attached_mask  = wev_attached_mask;
	for (t = 0u; t < num_tasks; ++t)
		inst->task_ids[t] = tids[t];
	return CELL_OK;

fail:
	inst->taskset            = taskset;
	inst->queues             = queues;
	inst->wake_events        = wake_events;
	inst->queue_bufs         = queue_bufs;
	inst->task_ctxs          = task_ctxs;
	inst->spu_cfgs           = spu_cfgs;
	inst->stream_slots       = stream_slots;
	inst->seen_bit_seqs      = seen_bit_seqs;
	inst->num_streams        = num_stream;
	inst->num_tasks          = num_tasks;
	inst->num_wake_events    = num_wake_events;
	inst->flags              = PS3TC_HASH_SPU_FLAG_CLEANUP;
	inst->tasks_created_mask = tasks_created_mask;
	inst->q_attached_mask    = q_attached_mask;
	inst->wev_attached_mask  = wev_attached_mask;
	for (t = 0u; t < num_tasks; ++t)
		inst->task_ids[t] = tids[t];
	(void)ps3tc_spurs_hash_try_cleanup_streams(inst);
	return ret;
}

static int ps3tc_spurs_hash_process_stream_data(PS3TC_SPURS_STREAMS_INST_TYPE *inst,
                                                uint64_t data,
                                                unsigned int size,
                                                uint64_t stream_id,
                                                uint16_t flag,
                                                int wait)
{
	ps3tc_hash_cmd cmd;
	uint32_t s;
	uint32_t t;
	int rc;

	if (inst == NULL || data == 0u)
		return (int)CELL_ERROR_HASH_NULL_POINTER;
	if ((data & 15u) != 0u)
		return (int)CELL_ERROR_HASH_INVALID_ALIGN;
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ACTIVE) == 0u ||
	    (inst->flags & PS3TC_HASH_SPU_FLAG_ENDING) != 0u ||
	    inst->queues == NULL)
		return (int)CELL_ERROR_HASH_INVALID_STATE;
	if (stream_id >= (uint64_t)inst->num_streams)
		return (int)CELL_ERROR_HASH_INVALID_STREAM_ID;

	s = (uint32_t)stream_id;
	if (inst->stream_finish_hash[s] != 0u)
		return (int)CELL_ERROR_HASH_INVALID_STATE;

	t = s >> 2;

	cmd.ea   = data;
	cmd.size = (uint32_t)size;
	cmd.flag = flag;
	cmd.cmd  = PS3TC_HASH_CMD_PROCESS;
	cmd.lane = (uint8_t)(s & 3u);

	rc = (wait != 0)
	         ? cellSpursQueuePush(&inst->queues[t], &cmd)
	         : cellSpursQueueTryPush(&inst->queues[t], &cmd);
	if (rc == CELL_OK)
		ps3tc_atomic_store_u8(&inst->stream_busy[s], 1u);
	return rc;
}

static int ps3tc_spurs_hash_check_stream_bits(const ps3tc_hash_stream_slot *slot,
                                              uint32_t *seen,
                                              uint16_t flag)
{
	uint32_t obs[16];
	unsigned int b;

	for (b = 0u; b < 16u; ++b) {
		if ((flag & (uint16_t)(1u << b)) != 0u) {
			obs[b] = ps3tc_atomic_load_u32(&slot->bit_seq[b]);
			if (obs[b] == seen[b])
				return 0;
		}
	}
	for (b = 0u; b < 16u; ++b) {
		if ((flag & (uint16_t)(1u << b)) != 0u)
			seen[b] = obs[b];
	}
	return 1;
}

static int ps3tc_spurs_hash_check_stream_status(PS3TC_SPURS_STREAMS_INST_TYPE *inst,
                                                uint16_t flag,
                                                uint64_t stream_id,
                                                int wait)
{
	const ps3tc_hash_stream_slot *slots;
	uint32_t *seen;
	uint32_t s;
	uint32_t we;
	uint16_t wake_bit;

	if (inst == NULL)
		return (int)CELL_ERROR_HASH_NULL_POINTER;
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ACTIVE) == 0u ||
	    (inst->flags & PS3TC_HASH_SPU_FLAG_ENDING) != 0u ||
	    inst->wake_events == NULL || inst->stream_slots == NULL ||
	    inst->seen_bit_seqs == NULL)
		return (int)CELL_ERROR_HASH_INVALID_STATE;
	if (stream_id >= (uint64_t)inst->num_streams)
		return (int)CELL_ERROR_HASH_INVALID_STREAM_ID;
	if (flag == 0u)
		return (int)CELL_SPURS_TASK_ERROR_INVAL;

	s        = (uint32_t)stream_id;
	we       = s >> 4;
	wake_bit = (uint16_t)(1u << (s & 15u));
	slots    = (const ps3tc_hash_stream_slot *)inst->stream_slots;
	seen     = (uint32_t *)inst->seen_bit_seqs + (size_t)s * 16u;

	for (;;) {
		uint16_t bits;
		int rc;

		if (ps3tc_spurs_hash_check_stream_bits(&slots[s], seen, flag))
			return CELL_OK;
		if (wait == 0)
			return (int)CELL_SPURS_TASK_ERROR_BUSY;

		bits = wake_bit;
		rc = cellSpursEventFlagWait(&inst->wake_events[we], &bits,
		                            CELL_SPURS_EVENT_FLAG_OR);
		if (rc == (int)CELL_SPURS_TASK_ERROR_BUSY ||
		    rc == (int)CELL_SPURS_TASK_ERROR_AGAIN) {
			PS3TC_HASH_SPURS_YIELD();
			continue;
		}
		if (rc != CELL_OK)
			return rc;
	}
}

static int ps3tc_spurs_hash_get_stream_task_status(PS3TC_SPURS_STREAMS_INST_TYPE *inst,
                                                   uint64_t stream_id,
                                                   int *idle)
{
	if (inst == NULL || idle == NULL)
		return (int)CELL_ERROR_HASH_NULL_POINTER;
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ACTIVE) == 0u ||
	    (inst->flags & PS3TC_HASH_SPU_FLAG_ENDING) != 0u)
		return (int)CELL_ERROR_HASH_INVALID_STATE;
	if (stream_id >= (uint64_t)inst->num_streams)
		return (int)CELL_ERROR_HASH_INVALID_STREAM_ID;

	*idle = (ps3tc_atomic_load_u8(&inst->stream_busy[(uint32_t)stream_id]) == 0u) ? 1 : 0;
	return CELL_OK;
}

static int ps3tc_spurs_hash_get_stream_result(PS3TC_SPURS_STREAMS_INST_TYPE *inst,
                                              uint64_t stream_id,
                                              uint64_t hash)
{
	ps3tc_hash_cmd cmd;
	const ps3tc_hash_stream_slot *slots;
	uint32_t s;
	uint32_t t;
	uint32_t we;
	uint32_t seq;
	uint16_t wake_bit;
	int rc;

	if (inst == NULL || hash == 0u)
		return (int)CELL_ERROR_HASH_NULL_POINTER;
	if ((hash & 15u) != 0u)
		return (int)CELL_ERROR_HASH_INVALID_ALIGN;
	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ACTIVE) == 0u ||
	    (inst->flags & PS3TC_HASH_SPU_FLAG_ENDING) != 0u ||
	    inst->queues == NULL || inst->wake_events == NULL ||
	    inst->stream_slots == NULL || inst->seen_bit_seqs == NULL)
		return (int)CELL_ERROR_HASH_INVALID_STATE;
	if (stream_id >= (uint64_t)inst->num_streams)
		return (int)CELL_ERROR_HASH_INVALID_STREAM_ID;

	s        = (uint32_t)stream_id;
	t        = s >> 2;
	we       = s >> 4;
	wake_bit = (uint16_t)(1u << (s & 15u));
	slots    = (const ps3tc_hash_stream_slot *)inst->stream_slots;

	if (inst->stream_finish_hash[s] == 0u) {
		seq = ps3tc_atomic_next_seq(&inst->result_seq[s]);

		cmd.ea   = hash;
		cmd.size = seq;
		cmd.flag = 0u;
		cmd.cmd  = PS3TC_HASH_CMD_FINISH_STREAM;
		cmd.lane = (uint8_t)(s & 3u);

		rc = cellSpursQueuePush(&inst->queues[t], &cmd);
		if (rc != CELL_OK)
			return rc;
		inst->stream_finish_hash[s] = hash;
	} else if (hash != inst->stream_finish_hash[s]) {
		return (int)CELL_ERROR_HASH_INVALID_STATE;
	} else {
		seq = inst->result_seq[s];
	}

	for (;;) {
		uint16_t bits;
		if (ps3tc_atomic_load_u32(&slots[s].done_seq) == seq)
			break;
		bits = wake_bit;
		rc = cellSpursEventFlagWait(&inst->wake_events[we], &bits,
		                            CELL_SPURS_EVENT_FLAG_OR);
		if (rc == (int)CELL_SPURS_TASK_ERROR_BUSY ||
		    rc == (int)CELL_SPURS_TASK_ERROR_AGAIN) {
			PS3TC_HASH_SPURS_YIELD();
			continue;
		}
		if (rc != CELL_OK)
			return rc;
	}

	/* Consume every per-bit completion counter produced before FINISH_STREAM
	 * so reusing this stream without calling CheckStreamStatus first cannot
	 * mistake an old completion for new queued work. */
	{
		uint32_t *seen = (uint32_t *)inst->seen_bit_seqs + (size_t)s * 16u;
		unsigned int b;
		for (b = 0u; b < 16u; ++b)
			seen[b] = ps3tc_atomic_load_u32(&slots[s].bit_seq[b]);
	}

	inst->stream_finish_hash[s] = 0u;
	ps3tc_atomic_store_u8(&inst->stream_busy[s], 0u);
	return CELL_OK;
}

static int ps3tc_spurs_hash_terminate_streaming(PS3TC_SPURS_STREAMS_INST_TYPE *inst)
{
	if (inst == NULL)
		return (int)CELL_ERROR_HASH_NULL_POINTER;

	if ((inst->flags & PS3TC_HASH_SPU_FLAG_CLEANUP) != 0u)
		return ps3tc_spurs_hash_try_cleanup_streams(inst);

	if ((inst->flags & PS3TC_HASH_SPU_FLAG_ACTIVE) == 0u ||
	    inst->taskset == NULL || inst->queues == NULL)
		return (int)CELL_ERROR_HASH_INVALID_STATE;

	inst->flags |= PS3TC_HASH_SPU_FLAG_ENDING;
	return ps3tc_spurs_hash_try_cleanup_streams(inst);
}

#define PS3TC_DEFINE_SPURS_HASH(Name, InstType, StreamsType, ElfSym, TaskName)       \
	int cell##Name##SpuCreateTask2(InstType *inst,                                   \
	                               CellSpursTaskset2 *taskset,                       \
	                               CellSpursQueue *queue,                            \
	                               CellSpursEventFlag *event,                        \
	                               int queue_depth,                                  \
	                               int spu_dma_buffer_size)                          \
	{                                                                                \
		return ps3tc_spurs_hash_create_task2(                                        \
		    inst, taskset, queue, event,                                             \
		    queue_depth, spu_dma_buffer_size, (const void *)(ElfSym), (TaskName));   \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuProcessData(InstType *inst,                                   \
	                               uint64_t data,                                    \
	                               unsigned int size,                                \
	                               uint16_t flag,                                    \
	                               int wait)                                         \
	{                                                                                \
		return ps3tc_spurs_hash_process_data(inst, data, size, flag, wait);          \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuCheckStatus(InstType *inst,                                   \
	                               uint16_t flag,                                    \
	                               int wait)                                         \
	{                                                                                \
		return ps3tc_spurs_hash_check_status(inst, flag, wait);                      \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuEndTask2(InstType *inst,                                      \
	                            uint64_t hash)                                       \
	{                                                                                \
		return ps3tc_spurs_hash_end_task2(inst, hash);                               \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuCreateStreamingTasks(StreamsType *inst,                       \
	                                        CellSpursTaskset2 *taskset,              \
	                                        uint32_t num_stream)                     \
	{                                                                                \
		return ps3tc_spurs_hash_create_streaming(                                    \
		    inst, taskset, num_stream, (const void *)(ElfSym), (TaskName));          \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuProcessStreamData(StreamsType *inst,                          \
	                                     uint64_t data,                              \
	                                     unsigned int size,                          \
	                                     uint64_t stream_id,                         \
	                                     uint16_t flag,                              \
	                                     int wait)                                   \
	{                                                                                \
		return ps3tc_spurs_hash_process_stream_data(                                 \
		    inst, data, size, stream_id, flag, wait);                                \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuCheckStreamStatus(StreamsType *inst,                          \
	                                     uint16_t flag,                              \
	                                     uint64_t stream_id,                         \
	                                     int wait)                                   \
	{                                                                                \
		return ps3tc_spurs_hash_check_stream_status(inst, flag, stream_id, wait);    \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuGetStreamTaskStatus(StreamsType *inst,                        \
	                                       uint64_t stream_id,                       \
	                                       int *idle)                                \
	{                                                                                \
		return ps3tc_spurs_hash_get_stream_task_status(inst, stream_id, idle);       \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuGetStreamResult(StreamsType *inst,                            \
	                                   uint64_t stream_id,                           \
	                                   uint64_t hash)                                \
	{                                                                                \
		return ps3tc_spurs_hash_get_stream_result(inst, stream_id, hash);            \
	}                                                                                \
	                                                                                 \
	int cell##Name##SpuTerminateStreamingTasks(StreamsType *inst)                    \
	{                                                                                \
		return ps3tc_spurs_hash_terminate_streaming(inst);                           \
	}

#endif /* PS3TC_LIBHASH_SPURS_PPU_H */
