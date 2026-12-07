/*
 * PS3 Custom Toolchain - <cell/hash/libsha1SPURS.h> SHA-1 message digest on
 * SPU via SPURS Taskset2 (FIPS 180-4).
 *
 * Single-task lifecycle:
 *   cellSha1SpuCreateTask2 -> cellSha1SpuProcessData (0..N times) ->
 *   cellSha1SpuCheckStatus -> cellSha1SpuEndTask2.
 *
 * All data buffers passed to cellSha1SpuProcessData and the digest buffer
 * passed to cellSha1SpuEndTask2 must be 16-byte aligned (project policy;
 * returns CELL_ERROR_HASH_INVALID_ALIGN otherwise).  Optional caller-
 * supplied queue and event objects must be 128-byte aligned; pass NULL to
 * allocate them internally with memalign().
 *
 * Retry / lifetime rules:
 *   - If cellSha1SpuEndTask2(sha1, hash) fails after queuing the finish
 *     command (for example, cellSpursJoinTask2 fails), both `hash` and any
 *     previously queued `data` buffers must remain live until a retry of
 *     cellSha1SpuEndTask2(sha1, hash) with the SAME `hash` address succeeds.
 *     Retrying with a different `hash` address returns
 *     CELL_ERROR_HASH_INVALID_STATE without pushing a second finish command.
 *   - If LV2 event-queue detachment fails during CreateTask2 unwind or
 *     EndTask2, internal allocations remain live until a subsequent
 *     cellSha1SpuEndTask2 retry detaches the remaining queue(s).
 */

#ifndef PS3TC_CELL_HASH_SHA1_SPURS_H
#define PS3TC_CELL_HASH_SHA1_SPURS_H

#include <stdint.h>
#include <cell/hash/libhash.h>
#include <cell/hash/libsha1.h>
#include <cell/spurs/task.h>
#include <cell/spurs/queue.h>
#include <cell/spurs/event_flag.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque SPURS task instance; callers allocate storage but do not access
 * members directly.  Layout is identical to CellMd5SpuInstance. */
typedef struct CellSha1SpuInstance {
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
} CellSha1SpuInstance;

int cellSha1SpuCreateTask2(CellSha1SpuInstance *sha1,
                           CellSpursTaskset2 *taskset,
                           CellSpursQueue *queue,
                           CellSpursEventFlag *event,
                           int queue_depth,
                           int spu_dma_buffer_size);

int cellSha1SpuProcessData(CellSha1SpuInstance *sha1,
                           uint64_t data,
                           unsigned int size,
                           uint16_t flag,
                           int wait);

int cellSha1SpuCheckStatus(CellSha1SpuInstance *sha1,
                           uint16_t flag,
                           int wait);

int cellSha1SpuEndTask2(CellSha1SpuInstance *sha1,
                        uint64_t hash);

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_HASH_SHA1_SPURS_H */
