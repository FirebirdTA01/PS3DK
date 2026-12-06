/*
 * PS3 Custom Toolchain - <cell/hash/libsha1SPURS.h> SHA-1 message digest on
 * SPU via SPURS Taskset2 (FIPS 180-4).
 *
 * Single-task lifecycle:
 *   cellSha1SpuCreateTask2 -> cellSha1SpuProcessData (0..N times) ->
 *   cellSha1SpuCheckStatus -> cellSha1SpuEndTask2.
 *
 * All data buffers passed to cellSha1SpuProcessData and the digest buffer
 * passed to cellSha1SpuEndTask2 must be 16-byte aligned.  Optional caller-
 * supplied queue and event objects must be 128-byte aligned; pass NULL to
 * allocate them internally with memalign().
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
 * members directly. */
typedef struct CellSha1SpuInstance {
	CellSpursTaskset2  *taskset;
	CellSpursQueue     *queue;
	CellSpursEventFlag *event;
	void               *queue_buf;
	void               *task_ctx;
	void               *spu_cfg;
	CellSpursTaskId     task_id;
	uint32_t            flags;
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
