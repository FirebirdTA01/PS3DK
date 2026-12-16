/*
 * PS3 Custom Toolchain - <cell/hash/libsha512SPURS.h> SHA-512 message digest on
 * SPU via SPURS Taskset2 (FIPS 180-4).
 *
 * Single-task lifecycle:
 *   cellSha512SpuCreateTask2 -> cellSha512SpuProcessData (0..N times) ->
 *   cellSha512SpuCheckStatus -> cellSha512SpuEndTask2.
 *
 * Concurrent multi-stream lifecycle (up to 64 streams, 4 per SPURS task):
 *   cellSha512SpuCreateStreamingTasks -> cellSha512SpuProcessStreamData ->
 *   cellSha512SpuCheckStreamStatus / cellSha512SpuGetStreamTaskStatus ->
 *   cellSha512SpuGetStreamResult -> cellSha512SpuTerminateStreamingTasks.
 *
 * All data buffers passed to ProcessData/ProcessStreamData and digest buffers
 * passed to EndTask2/GetStreamResult must be 16-byte aligned (project policy;
 * returns CELL_ERROR_HASH_INVALID_ALIGN otherwise).  Optional caller-supplied
 * queue and event objects must be 128-byte aligned; pass NULL to allocate
 * them internally with memalign().
 *
 * Retry / lifetime rules:
 *   - If cellSha512SpuEndTask2(inst, hash) or cellSha512SpuGetStreamResult(inst,
 *     stream_id, hash) fails after queuing its finish command (for example,
 *     JoinTask2 or EventFlagWait fails), both `hash` and any previously queued
 *     `data` buffers must remain live until a retry with the SAME `hash`
 *     address succeeds.  Retrying with a different `hash` address returns
 *     CELL_ERROR_HASH_INVALID_STATE without pushing a second finish command.
 *   - If LV2 event-queue detachment fails during Create* unwind, EndTask2, or
 *     TerminateStreamingTasks, internal allocations remain live until a
 *     subsequent EndTask2 / TerminateStreamingTasks retry detaches the
 *     remaining queue(s).
 */

#ifndef PS3TC_CELL_HASH_SHA512_SPURS_H
#define PS3TC_CELL_HASH_SHA512_SPURS_H

#include <stdint.h>
#include <cell/hash/libhash.h>
#include <cell/hash/libsha512.h>
#include <cell/spurs/task.h>
#include <cell/spurs/queue.h>
#include <cell/spurs/event_flag.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The SPURS queue buffer size for this digest (cells of the queue). */
#ifndef CELL_SHA512_BUFFQSIZE
#define CELL_SHA512_BUFFQSIZE 32
#endif

/* Opaque SPURS task instance; callers allocate storage but do not access
 * members directly.  Layout is identical across all six lib*SPURS.h headers. */
typedef struct CellSha512SpuInstance {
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
} CellSha512SpuInstance;

/* Opaque SPURS concurrent streaming instance (up to 64 data streams).
 * Layout is identical across all six lib*SPURS.h headers. */
typedef struct CellSha512SpuStreamsInstance {
	CellSpursTaskset2  *taskset;
	CellSpursQueue     *queues;
	CellSpursEventFlag *wake_events;
	void               *queue_bufs;
	void               *task_ctxs;
	void               *spu_cfgs;
	void               *stream_slots;
	void               *seen_bit_seqs;
	CellSpursTaskId     task_ids[16];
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
	uint64_t            stream_finish_hash[64];
	uint32_t            result_seq[64];
	uint8_t             stream_busy[64];
} CellSha512SpuStreamsInstance;

/* Single-task API */
int cellSha512SpuCreateTask2(CellSha512SpuInstance *sha512,
                             CellSpursTaskset2 *taskset,
                             CellSpursQueue *queue,
                             CellSpursEventFlag *event,
                             int queue_depth,
                             int spu_dma_buffer_size);

int cellSha512SpuProcessData(CellSha512SpuInstance *sha512,
                             uint64_t data,
                             unsigned int size,
                             uint16_t flag,
                             int wait);

int cellSha512SpuCheckStatus(CellSha512SpuInstance *sha512,
                             uint16_t flag,
                             int wait);

int cellSha512SpuEndTask2(CellSha512SpuInstance *sha512,
                          uint64_t hash);

/* Concurrent multi-stream API */
int cellSha512SpuCreateStreamingTasks(CellSha512SpuStreamsInstance *sha512,
                                      CellSpursTaskset2 *taskset,
                                      uint32_t num_stream);

int cellSha512SpuProcessStreamData(CellSha512SpuStreamsInstance *sha512,
                                   uint64_t data,
                                   unsigned int size,
                                   uint64_t stream_id,
                                   uint16_t flag,
                                   int wait);

int cellSha512SpuCheckStreamStatus(CellSha512SpuStreamsInstance *sha512,
                                   uint16_t flag,
                                   uint64_t stream_id,
                                   int wait);

int cellSha512SpuGetStreamTaskStatus(CellSha512SpuStreamsInstance *sha512,
                                     uint64_t stream_id,
                                     int *idle);

int cellSha512SpuGetStreamResult(CellSha512SpuStreamsInstance *sha512,
                                 uint64_t stream_id,
                                 uint64_t hash);

int cellSha512SpuTerminateStreamingTasks(CellSha512SpuStreamsInstance *sha512);

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_HASH_SHA512_SPURS_H */
