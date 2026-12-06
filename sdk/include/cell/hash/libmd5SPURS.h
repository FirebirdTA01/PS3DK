/*
 * PS3 Custom Toolchain - <cell/hash/libmd5SPURS.h> MD5 message digest on SPU
 * via SPURS Taskset2 (RFC 1321).
 *
 * Single-task lifecycle:
 *   cellMd5SpuCreateTask2 -> cellMd5SpuProcessData (0..N times) ->
 *   cellMd5SpuCheckStatus -> cellMd5SpuEndTask2.
 *
 * All data buffers passed to cellMd5SpuProcessData and the digest buffer
 * passed to cellMd5SpuEndTask2 must be 16-byte aligned.  Optional caller-
 * supplied queue and event objects must be 128-byte aligned; pass NULL to
 * allocate them internally with memalign().
 */

#ifndef PS3TC_CELL_HASH_MD5_SPURS_H
#define PS3TC_CELL_HASH_MD5_SPURS_H

#include <stdint.h>
#include <cell/hash/libhash.h>
#include <cell/hash/libmd5.h>
#include <cell/spurs/task.h>
#include <cell/spurs/queue.h>
#include <cell/spurs/event_flag.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque SPURS task instance; callers allocate storage but do not access
 * members directly. */
typedef struct CellMd5SpuInstance {
	CellSpursTaskset2  *taskset;
	CellSpursQueue     *queue;
	CellSpursEventFlag *event;
	void               *queue_buf;
	void               *task_ctx;
	void               *spu_cfg;
	CellSpursTaskId     task_id;
	uint32_t            flags;
} CellMd5SpuInstance;

int cellMd5SpuCreateTask2(CellMd5SpuInstance *md5,
                          CellSpursTaskset2 *taskset,
                          CellSpursQueue *queue,
                          CellSpursEventFlag *event,
                          int queue_depth,
                          int spu_dma_buffer_size);

int cellMd5SpuProcessData(CellMd5SpuInstance *md5,
                          uint64_t data,
                          unsigned int size,
                          uint16_t flag,
                          int wait);

int cellMd5SpuCheckStatus(CellMd5SpuInstance *md5,
                          uint16_t flag,
                          int wait);

int cellMd5SpuEndTask2(CellMd5SpuInstance *md5,
                       uint64_t hash);

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_HASH_MD5_SPURS_H */
