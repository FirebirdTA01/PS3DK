/*
 * Host unit test for sdk/libhash/src/spurs_hash_ppu.h across all 6 algorithms
 * (MD5, SHA-1, SHA-224, SHA-256, SHA-384, SHA-512) and both single-task and
 * concurrent multi-stream SPURS APIs (all 60 documented functions).
 *
 * Exercises:
 *   - Single-task argument/alignment validation, OOM & SPURS init/end unwind
 *     (zero leaks, zero un-detached LV2 queues), ENDING state & JoinTask2 retry
 *   - Streaming argument/alignment/range validation (num_stream 0/65, bad
 *     stream_id, NULL idle/data/hash), OOM at every allocation index, mid-batch
 *     CreateTask2 failure cleanup, TerminateStreamingTasks partial-join retry,
 *     and GetStreamResult BUSY fallback via per-stream done_seq
 *   - End-to-end single-task AND concurrent streaming digests for all 6
 *     algorithms (including 64 concurrent streams across 16 tasks, stream slot
 *     reuse after GetStreamResult + GetStreamTaskStatus idle transitions, and
 *     exact digest length canary checks: 16/20/28/32/48/64 B) compared against
 *     PPU cell*Digest
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/hash/libhash.h>
#include <cell/hash/libmd5.h>
#include <cell/hash/libsha1.h>
#include <cell/hash/libsha224.h>
#include <cell/hash/libsha256.h>
#include <cell/hash/libsha384.h>
#include <cell/hash/libsha512.h>

#include "spurs_hash_proto.h"
#include "spurs_teardown.h"

static int g_fails = 0;

/* ---- Mock SPURS types & constants ---- */

#ifndef CELL_OK
#define CELL_OK 0
#endif

#define CELL_SPURS_TASK_ERROR_AGAIN      ((int)0x80410901u)
#define CELL_SPURS_TASK_ERROR_INVAL      ((int)0x80410902u)
#define CELL_SPURS_TASK_ERROR_STAT       ((int)0x80410907u)
#define CELL_SPURS_TASK_ERROR_BUSY       ((int)0x8041090au)

#define CELL_SPURS_QUEUE_ALIGN           128
#define CELL_SPURS_EVENT_FLAG_ALIGN      128
#define CELL_SPURS_TASK_CONTEXT_ALIGN    128
#define CELL_SPURS_TASK_CONTEXT_SIZE_ALL 4096u
#define CELL_SPURS_TASK_TOP_MASK         0x03ffffffu

typedef unsigned int CellSpursTaskId;

typedef enum CellSpursQueueDirection {
	CELL_SPURS_QUEUE_SPU2SPU = 0,
	CELL_SPURS_QUEUE_SPU2PPU = 1,
	CELL_SPURS_QUEUE_PPU2SPU = 2
} CellSpursQueueDirection;

typedef enum CellSpursEventFlagWaitMode {
	CELL_SPURS_EVENT_FLAG_OR  = 0,
	CELL_SPURS_EVENT_FLAG_AND = 1
} CellSpursEventFlagWaitMode;

typedef enum CellSpursEventFlagClearMode {
	CELL_SPURS_EVENT_FLAG_CLEAR_AUTO   = 0,
	CELL_SPURS_EVENT_FLAG_CLEAR_MANUAL = 1
} CellSpursEventFlagClearMode;

typedef enum CellSpursEventFlagDirection {
	CELL_SPURS_EVENT_FLAG_SPU2SPU = 0,
	CELL_SPURS_EVENT_FLAG_SPU2PPU = 1,
	CELL_SPURS_EVENT_FLAG_PPU2SPU = 2,
	CELL_SPURS_EVENT_FLAG_ANY2ANY = 3
} CellSpursEventFlagDirection;

typedef union CellSpursTaskArgument {
	uint32_t u32[4];
	uint64_t u64[2];
} CellSpursTaskArgument;

typedef union CellSpursTaskLsPattern {
	uint32_t u32[4];
	uint64_t u64[2];
} CellSpursTaskLsPattern;

typedef struct CellSpursTaskAttribute2 {
	uint32_t               revision;
	uint32_t               sizeContext;
	uint64_t               eaContext;
	CellSpursTaskLsPattern lsPattern;
	const char            *name;
} CellSpursTaskAttribute2;

typedef struct CellSpursTaskset {
	int dummy;
} CellSpursTaskset;

typedef struct CellSpursTaskset2 {
	int dummy;
} CellSpursTaskset2;

typedef struct CellSpursQueue {
	unsigned char *buf;
	unsigned int   entry_size;
	unsigned int   depth;
	unsigned int   head;
	unsigned int   count;
	int            attached;
	CellSpursQueueDirection dir;
	unsigned char  pad[80];
} CellSpursQueue;

typedef struct CellSpursEventFlag {
	uint16_t                    bits;
	int                         attached;
	CellSpursEventFlagClearMode clear_mode;
	CellSpursEventFlagDirection dir;
	unsigned char               pad[112];
} CellSpursEventFlag;

/* ---- Allocation tracker with aligned blocks + fault injection ---- */

#define MAX_ALLOCS 256

typedef struct MockAlloc {
	void *raw;
	void *aligned;
} MockAlloc;

static MockAlloc g_allocs[MAX_ALLOCS];
static int g_live_allocs = 0;
static int g_alloc_seq = 0;
static int g_fail_alloc_at = -1;

static void *mock_memalign(size_t align, size_t size)
{
	int seq = g_alloc_seq++;
	if (g_fail_alloc_at == seq)
		return NULL;
	if (align < 16u)
		align = 16u;
	void *raw = malloc(size + align);
	if (raw == NULL)
		return NULL;
	uintptr_t addr = ((uintptr_t)raw + (align - 1u)) & ~(uintptr_t)(align - 1u);
	void *aligned = (void *)addr;
	for (int i = 0; i < MAX_ALLOCS; ++i) {
		if (g_allocs[i].aligned == NULL) {
			g_allocs[i].raw     = raw;
			g_allocs[i].aligned = aligned;
			++g_live_allocs;
			return aligned;
		}
	}
	free(raw);
	return NULL;
}

static void mock_free(void *ptr)
{
	if (ptr == NULL)
		return;
	for (int i = 0; i < MAX_ALLOCS; ++i) {
		if (g_allocs[i].aligned == ptr) {
			free(g_allocs[i].raw);
			g_allocs[i].raw     = NULL;
			g_allocs[i].aligned = NULL;
			--g_live_allocs;
			return;
		}
	}
	printf("FAIL: mock_free unknown pointer %p\n", ptr);
	exit(1);
}

/* ---- Mock SPURS runtime + multi-task SPU worker simulator ---- */

enum {
	ALG_MD5 = 0,
	ALG_SHA1 = 1,
	ALG_SHA224 = 2,
	ALG_SHA256 = 3,
	ALG_SHA384 = 4,
	ALG_SHA512 = 5
};

static const unsigned char mock_elf[6][16] = {
	{ 'M','D','5',0 },
	{ 'S','1',0 },
	{ 'S','2','2','4' },
	{ 'S','2','5','6' },
	{ 'S','3','8','4' },
	{ 'S','5','1','2' }
};

static int g_fail_q_init        = 0;
static int g_fail_q_attach      = 0;
static int g_fail_ev_init_at    = -1;
static int g_ev_init_seq        = 0;
static int g_fail_ev_attach_at  = -1;
static int g_ev_attach_seq      = 0;
static int g_fail_task_at       = -1;
static int g_task_create_seq    = 0;
static int g_fail_q_push        = 0;
static int g_fail_join_at       = -1;
static int g_fail_join_all      = 0;
static int g_join_seq           = 0;
static int g_fail_ev_detach     = 0;
static int g_fail_q_detach      = 0;
static int g_fail_ev_wait_busy  = 0;
static int g_fail_ev_wait_stat  = 0;
static int g_mock_exit_code     = 0;
static int g_auto_drain_on_push = 1;
static int g_live_attached_q    = 0;
static int g_live_attached_ev   = 0;
static int g_finish_push_calls  = 0;
static int g_join_calls         = 0;
static int g_ev_detach_calls    = 0;
static int g_q_detach_calls     = 0;

typedef union MockWork {
	CellMd5WorkArea    md5;
	CellSha1WorkArea   sha1;
	CellSha224WorkArea sha224;
	CellSha256WorkArea sha256;
	CellSha384WorkArea sha384;
	CellSha512WorkArea sha512;
} MockWork;

typedef struct MockTask {
	int      active;
	int      alg;
	uint64_t cfg_ea;
	MockWork work[4];
} MockTask;

#define MOCK_MAX_TASKS 16
static MockTask g_tasks[MOCK_MAX_TASKS];

static void mock_reset_faults(void)
{
	g_fail_alloc_at      = -1;
	g_alloc_seq          = 0;
	g_fail_q_init        = 0;
	g_fail_q_attach      = 0;
	g_fail_ev_init_at    = -1;
	g_ev_init_seq        = 0;
	g_fail_ev_attach_at  = -1;
	g_ev_attach_seq      = 0;
	g_fail_task_at       = -1;
	g_task_create_seq    = 0;
	g_fail_q_push        = 0;
	g_fail_join_at       = -1;
	g_fail_join_all      = 0;
	g_join_seq           = 0;
	g_fail_ev_detach     = 0;
	g_fail_q_detach      = 0;
	g_fail_ev_wait_busy  = 0;
	g_fail_ev_wait_stat  = 0;
	g_mock_exit_code     = 0;
	g_auto_drain_on_push = 1;
	g_finish_push_calls  = 0;
	g_join_calls         = 0;
	g_ev_detach_calls    = 0;
	g_q_detach_calls     = 0;
}

static void mock_work_init(int alg, MockWork *w)
{
	switch (alg) {
	case ALG_MD5:    cellMd5BlockInit(&w->md5); break;
	case ALG_SHA1:   cellSha1BlockInit(&w->sha1); break;
	case ALG_SHA224: cellSha224BlockInit(&w->sha224); break;
	case ALG_SHA256: cellSha256BlockInit(&w->sha256); break;
	case ALG_SHA384: cellSha384BlockInit(&w->sha384); break;
	case ALG_SHA512: cellSha512BlockInit(&w->sha512); break;
	}
}

static void mock_work_update(int alg, MockWork *w, const void *p, unsigned int n)
{
	switch (alg) {
	case ALG_MD5:    cellMd5BlockUpdate(&w->md5, p, n); break;
	case ALG_SHA1:   cellSha1BlockUpdate(&w->sha1, p, n); break;
	case ALG_SHA224: cellSha224BlockUpdate(&w->sha224, p, n); break;
	case ALG_SHA256: cellSha256BlockUpdate(&w->sha256, p, n); break;
	case ALG_SHA384: cellSha384BlockUpdate(&w->sha384, p, n); break;
	case ALG_SHA512: cellSha512BlockUpdate(&w->sha512, p, n); break;
	}
}

static void mock_work_result(int alg, MockWork *w, unsigned char *out)
{
	switch (alg) {
	case ALG_MD5:    cellMd5BlockResult(&w->md5, out); break;
	case ALG_SHA1:   cellSha1BlockResult(&w->sha1, out); break;
	case ALG_SHA224: cellSha224BlockResult(&w->sha224, out); break;
	case ALG_SHA256: cellSha256BlockResult(&w->sha256, out); break;
	case ALG_SHA384: cellSha384BlockResult(&w->sha384, out); break;
	case ALG_SHA512: cellSha512BlockResult(&w->sha512, out); break;
	}
}

static void cellSpursTaskAttribute2Initialize(CellSpursTaskAttribute2 *attr)
{
	memset(attr, 0, sizeof(*attr));
}

static int cellSpursQueueInitialize(CellSpursTaskset *ts, CellSpursQueue *q,
                                    const void *buf, unsigned int entry_size,
                                    unsigned int depth, CellSpursQueueDirection dir)
{
	(void)ts;
	if (g_fail_q_init)
		return CELL_SPURS_TASK_ERROR_INVAL;
	memset(q, 0, sizeof(*q));
	q->buf        = (unsigned char *)buf;
	q->entry_size = entry_size;
	q->depth      = depth;
	q->dir        = dir;
	return CELL_OK;
}

static int cellSpursQueueAttachLv2EventQueue(CellSpursQueue *q)
{
	if (g_fail_q_attach)
		return CELL_SPURS_TASK_ERROR_STAT;
	q->attached = 1;
	++g_live_attached_q;
	return CELL_OK;
}

static int cellSpursQueueDetachLv2EventQueue(CellSpursQueue *q)
{
	++g_q_detach_calls;
	if (!q->attached) {
		printf("FAIL: double detach on CellSpursQueue\n");
		++g_fails;
		return CELL_SPURS_TASK_ERROR_STAT;
	}
	if (g_fail_q_detach)
		return CELL_SPURS_TASK_ERROR_STAT;
	q->attached = 0;
	--g_live_attached_q;
	return CELL_OK;
}

static int cellSpursEventFlagInitialize(CellSpursTaskset *ts, CellSpursEventFlag *ev,
                                        CellSpursEventFlagClearMode mode,
                                        CellSpursEventFlagDirection dir)
{
	(void)ts;
	int seq = g_ev_init_seq++;
	if (g_fail_ev_init_at == seq)
		return CELL_SPURS_TASK_ERROR_INVAL;
	memset(ev, 0, sizeof(*ev));
	ev->clear_mode = mode;
	ev->dir        = dir;
	return CELL_OK;
}

static int cellSpursEventFlagAttachLv2EventQueue(CellSpursEventFlag *ev)
{
	int seq = g_ev_attach_seq++;
	if (g_fail_ev_attach_at == seq)
		return CELL_SPURS_TASK_ERROR_STAT;
	ev->attached = 1;
	++g_live_attached_ev;
	return CELL_OK;
}

static int cellSpursEventFlagDetachLv2EventQueue(CellSpursEventFlag *ev)
{
	++g_ev_detach_calls;
	if (!ev->attached) {
		printf("FAIL: double detach on CellSpursEventFlag\n");
		++g_fails;
		return CELL_SPURS_TASK_ERROR_STAT;
	}
	if (g_fail_ev_detach)
		return CELL_SPURS_TASK_ERROR_STAT;
	ev->attached = 0;
	--g_live_attached_ev;
	return CELL_OK;
}

static void mock_spu_drain_all(void);

static int cellSpursQueuePush(CellSpursQueue *q, const void *entry)
{
	if (g_fail_q_push)
		return CELL_SPURS_TASK_ERROR_STAT;
	if (q->count >= q->depth)
		mock_spu_drain_all();
	if (q->count >= q->depth)
		return CELL_SPURS_TASK_ERROR_BUSY;
	unsigned int slot = (q->head + q->count) % q->depth;
	memcpy(q->buf + slot * q->entry_size, entry, q->entry_size);
	++q->count;
	{
		uint8_t c = ((const ps3tc_hash_cmd *)entry)->cmd;
		if (c == PS3TC_HASH_CMD_FINISH || c == PS3TC_HASH_CMD_FINISH_STREAM)
			++g_finish_push_calls;
	}
	if (g_auto_drain_on_push)
		mock_spu_drain_all();
	return CELL_OK;
}

static int cellSpursQueueTryPush(CellSpursQueue *q, const void *entry)
{
	if (g_fail_q_push)
		return CELL_SPURS_TASK_ERROR_STAT;
	if (q->count >= q->depth)
		return CELL_SPURS_TASK_ERROR_BUSY;
	unsigned int slot = (q->head + q->count) % q->depth;
	memcpy(q->buf + slot * q->entry_size, entry, q->entry_size);
	++q->count;
	{
		uint8_t c = ((const ps3tc_hash_cmd *)entry)->cmd;
		if (c == PS3TC_HASH_CMD_FINISH || c == PS3TC_HASH_CMD_FINISH_STREAM)
			++g_finish_push_calls;
	}
	if (g_auto_drain_on_push)
		mock_spu_drain_all();
	return CELL_OK;
}

static int cellSpursEventFlagWait(CellSpursEventFlag *ev, uint16_t *bits,
                                  CellSpursEventFlagWaitMode mode)
{
	if (g_fail_ev_wait_stat)
		return CELL_SPURS_TASK_ERROR_STAT;
	mock_spu_drain_all();
	if (g_fail_ev_wait_busy)
		return CELL_SPURS_TASK_ERROR_BUSY;
	uint16_t want = *bits;
	if (want == 0u)
		return CELL_SPURS_TASK_ERROR_INVAL;
	int hit = (mode == CELL_SPURS_EVENT_FLAG_AND)
	              ? ((ev->bits & want) == want)
	              : ((ev->bits & want) != 0u);
	if (!hit)
		return CELL_SPURS_TASK_ERROR_BUSY;
	*bits = (uint16_t)(ev->bits & want);
	if (ev->clear_mode == CELL_SPURS_EVENT_FLAG_CLEAR_AUTO)
		ev->bits = (uint16_t)(ev->bits & ~want);
	return CELL_OK;
}

static int cellSpursEventFlagTryWait(CellSpursEventFlag *ev, uint16_t *bits,
                                     CellSpursEventFlagWaitMode mode)
{
	uint16_t want = *bits;
	if (want == 0u)
		return CELL_SPURS_TASK_ERROR_INVAL;
	int hit = (mode == CELL_SPURS_EVENT_FLAG_AND)
	              ? ((ev->bits & want) == want)
	              : ((ev->bits & want) != 0u);
	if (!hit)
		return CELL_SPURS_TASK_ERROR_BUSY;
	*bits = (uint16_t)(ev->bits & want);
	if (ev->clear_mode == CELL_SPURS_EVENT_FLAG_CLEAR_AUTO)
		ev->bits = (uint16_t)(ev->bits & ~want);
	return CELL_OK;
}

static int cellSpursCreateTask2(CellSpursTaskset2 *ts, CellSpursTaskId *tid,
                                const void *eaElf,
                                const CellSpursTaskArgument *arg,
                                const CellSpursTaskAttribute2 *attr)
{
	(void)ts;
	(void)attr;
	int seq = g_task_create_seq++;
	if (g_fail_task_at == seq)
		return CELL_SPURS_TASK_ERROR_STAT;
	int alg = ALG_MD5;
	for (int a = 0; a < 6; ++a)
		if (eaElf == mock_elf[a])
			alg = a;
	for (int i = 0; i < MOCK_MAX_TASKS; ++i) {
		if (!g_tasks[i].active) {
			memset(&g_tasks[i], 0, sizeof(g_tasks[i]));
			g_tasks[i].active = 1;
			g_tasks[i].alg    = alg;
			g_tasks[i].cfg_ea = arg->u64[0];
			for (int l = 0; l < 4; ++l)
				mock_work_init(alg, &g_tasks[i].work[l]);
			*tid = (CellSpursTaskId)i;
			return CELL_OK;
		}
	}
	return CELL_SPURS_TASK_ERROR_BUSY;
}

static int cellSpursJoinTask2(CellSpursTaskset2 *ts, CellSpursTaskId tid,
                              int *exit_code)
{
	(void)ts;
	++g_join_calls;
	if (tid >= MOCK_MAX_TASKS || !g_tasks[tid].active) {
		printf("FAIL: cellSpursJoinTask2 called on inactive/already-joined task %u\n", tid);
		++g_fails;
		return CELL_SPURS_TASK_ERROR_STAT;
	}
	int seq = g_join_seq++;
	if (g_fail_join_all || g_fail_join_at == seq)
		return CELL_SPURS_TASK_ERROR_STAT;
	mock_spu_drain_all();
	g_tasks[tid].active = 0;
	if (exit_code != NULL)
		*exit_code = g_mock_exit_code;
	return CELL_OK;
}

/* ---- Include the real PPU wrapper under test ---- */

#define PS3TC_HASH_SPURS_HOST_TEST 1
#define PS3TC_HASH_SPURS_MEMALIGN(a, s) mock_memalign((a), (s))
#define PS3TC_HASH_SPURS_FREE(p)        mock_free(p)
#define PS3TC_HASH_SPURS_YIELD()        mock_spu_drain_all()
#include "spurs_hash_ppu.h"

typedef ps3tc_spurs_hash_inst         CellMd5SpuInstance;
typedef ps3tc_spurs_hash_inst         CellSha1SpuInstance;
typedef ps3tc_spurs_hash_inst         CellSha224SpuInstance;
typedef ps3tc_spurs_hash_inst         CellSha256SpuInstance;
typedef ps3tc_spurs_hash_inst         CellSha384SpuInstance;
typedef ps3tc_spurs_hash_inst         CellSha512SpuInstance;

typedef ps3tc_spurs_hash_streams_inst CellMd5SpuStreamsInstance;
typedef ps3tc_spurs_hash_streams_inst CellSha1SpuStreamsInstance;
typedef ps3tc_spurs_hash_streams_inst CellSha224SpuStreamsInstance;
typedef ps3tc_spurs_hash_streams_inst CellSha256SpuStreamsInstance;
typedef ps3tc_spurs_hash_streams_inst CellSha384SpuStreamsInstance;
typedef ps3tc_spurs_hash_streams_inst CellSha512SpuStreamsInstance;

PS3TC_DEFINE_SPURS_HASH(Md5,    CellMd5SpuInstance,    CellMd5SpuStreamsInstance,    mock_elf[ALG_MD5],    "hash_md5")
PS3TC_DEFINE_SPURS_HASH(Sha1,   CellSha1SpuInstance,   CellSha1SpuStreamsInstance,   mock_elf[ALG_SHA1],   "hash_sha1")
PS3TC_DEFINE_SPURS_HASH(Sha224, CellSha224SpuInstance, CellSha224SpuStreamsInstance, mock_elf[ALG_SHA224], "hash_sha224")
PS3TC_DEFINE_SPURS_HASH(Sha256, CellSha256SpuInstance, CellSha256SpuStreamsInstance, mock_elf[ALG_SHA256], "hash_sha256")
PS3TC_DEFINE_SPURS_HASH(Sha384, CellSha384SpuInstance, CellSha384SpuStreamsInstance, mock_elf[ALG_SHA384], "hash_sha384")
PS3TC_DEFINE_SPURS_HASH(Sha512, CellSha512SpuInstance, CellSha512SpuStreamsInstance, mock_elf[ALG_SHA512], "hash_sha512")

/* Simulated SPU tasks draining all active PPU2SPU queues via the exact wire
 * protocol from spurs_hash_proto.h. */
static void mock_spu_drain_all(void)
{
	for (int i = 0; i < MOCK_MAX_TASKS; ++i) {
		MockTask *tk = &g_tasks[i];
		if (!tk->active)
			continue;
		const ps3tc_hash_spu_cfg *cfg =
		    (const ps3tc_hash_spu_cfg *)(uintptr_t)tk->cfg_ea;
		CellSpursQueue *q = (CellSpursQueue *)(uintptr_t)cfg->ea_queue;

		while (q->count > 0u) {
			ps3tc_hash_cmd cmd;
			memcpy(&cmd, q->buf + q->head * q->entry_size, sizeof(cmd));
			q->head = (q->head + 1u) % q->depth;
			--q->count;

			if (cmd.cmd == PS3TC_HASH_CMD_PROCESS) {
				const unsigned char *p = (const unsigned char *)(uintptr_t)cmd.ea;
				unsigned int rem = cmd.size;
				unsigned int cap = cfg->dma_buf_size;
				while (rem > 0u) {
					unsigned int n = (rem > cap) ? cap : rem;
					mock_work_update(tk->alg, &tk->work[cmd.lane], p, n);
					p   += n;
					rem -= n;
				}
				if (cmd.flag != 0u) {
					if (cfg->mode == PS3TC_HASH_SPU_MODE_SINGLE) {
						CellSpursEventFlag *ev =
						    (CellSpursEventFlag *)(uintptr_t)cfg->ea_event;
						ev->bits = (uint16_t)(ev->bits | cmd.flag);
					} else {
						ps3tc_hash_stream_slot *slots =
						    (ps3tc_hash_stream_slot *)(uintptr_t)cfg->ea_stream_slots;
						for (unsigned int b = 0u; b < 16u; ++b) {
							if ((cmd.flag & (uint16_t)(1u << b)) != 0u)
								++slots[cmd.lane].bit_seq[b];
						}
						if (cfg->ea_event != 0u) {
							CellSpursEventFlag *wev =
							    (CellSpursEventFlag *)(uintptr_t)cfg->ea_event;
							uint16_t bit = (uint16_t)(1u << (cfg->wake_bit_base + cmd.lane));
							wev->bits = (uint16_t)(wev->bits | bit);
						}
					}
				}
			} else if (cmd.cmd == PS3TC_HASH_CMD_FINISH) {
				unsigned char *out = (unsigned char *)(uintptr_t)cmd.ea;
				mock_work_result(tk->alg, &tk->work[0], out);
				break;
			} else if (cmd.cmd == PS3TC_HASH_CMD_FINISH_STREAM) {
				unsigned char *out = (unsigned char *)(uintptr_t)cmd.ea;
				mock_work_result(tk->alg, &tk->work[cmd.lane], out);
				mock_work_init(tk->alg, &tk->work[cmd.lane]);
				if (cfg->ea_stream_slots != 0u) {
					ps3tc_hash_stream_slot *slots =
					    (ps3tc_hash_stream_slot *)(uintptr_t)cfg->ea_stream_slots;
					slots[cmd.lane].done_seq = cmd.size;
				}
				if (cfg->ea_event != 0u) {
					CellSpursEventFlag *wev =
					    (CellSpursEventFlag *)(uintptr_t)cfg->ea_event;
					uint16_t bit = (uint16_t)(1u << (cfg->wake_bit_base + cmd.lane));
					wev->bits = (uint16_t)(wev->bits | bit);
				}
			} else if (cmd.cmd == PS3TC_HASH_CMD_TERMINATE) {
				break;
			}
		}
	}
}

/* ---- Test helpers ---- */

static void check(int cond, const char *label)
{
	if (!cond) {
		printf("FAIL: %s\n", label);
		++g_fails;
	}
}

static void check_eq_int(int got, int want, const char *label)
{
	if (got != want) {
		printf("FAIL: %s (got=0x%08x want=0x%08x)\n",
		       label, (unsigned)got, (unsigned)want);
		++g_fails;
	}
}

/* Algorithm dispatch table so every test covers all 6 algorithms uniformly. */
typedef struct AlgOps {
	const char  *name;
	unsigned int digest_size;
	int (*ppu_digest)(const void *, unsigned int, unsigned char *);
	int (*create_task2)(ps3tc_spurs_hash_inst *, CellSpursTaskset2 *,
	                    CellSpursQueue *, CellSpursEventFlag *, int, int);
	int (*process_data)(ps3tc_spurs_hash_inst *, uint64_t, unsigned int, uint16_t, int);
	int (*check_status)(ps3tc_spurs_hash_inst *, uint16_t, int);
	int (*end_task2)(ps3tc_spurs_hash_inst *, uint64_t);
	int (*create_streams)(ps3tc_spurs_hash_streams_inst *, CellSpursTaskset2 *, uint32_t);
	int (*process_stream)(ps3tc_spurs_hash_streams_inst *, uint64_t, unsigned int,
	                      uint64_t, uint16_t, int);
	int (*check_stream)(ps3tc_spurs_hash_streams_inst *, uint16_t, uint64_t, int);
	int (*get_stream_status)(ps3tc_spurs_hash_streams_inst *, uint64_t, int *);
	int (*get_stream_result)(ps3tc_spurs_hash_streams_inst *, uint64_t, uint64_t);
	int (*terminate_streams)(ps3tc_spurs_hash_streams_inst *);
} AlgOps;

static const AlgOps kAlgs[6] = {
	{ "md5",    CELL_MD5_DIGEST_SIZE,    cellMd5Digest,
	  cellMd5SpuCreateTask2,    cellMd5SpuProcessData,    cellMd5SpuCheckStatus,    cellMd5SpuEndTask2,
	  cellMd5SpuCreateStreamingTasks,    cellMd5SpuProcessStreamData,    cellMd5SpuCheckStreamStatus,
	  cellMd5SpuGetStreamTaskStatus,    cellMd5SpuGetStreamResult,    cellMd5SpuTerminateStreamingTasks },
	{ "sha1",   CELL_SHA1_DIGEST_SIZE,   cellSha1Digest,
	  cellSha1SpuCreateTask2,   cellSha1SpuProcessData,   cellSha1SpuCheckStatus,   cellSha1SpuEndTask2,
	  cellSha1SpuCreateStreamingTasks,   cellSha1SpuProcessStreamData,   cellSha1SpuCheckStreamStatus,
	  cellSha1SpuGetStreamTaskStatus,   cellSha1SpuGetStreamResult,   cellSha1SpuTerminateStreamingTasks },
	{ "sha224", CELL_SHA224_DIGEST_SIZE, cellSha224Digest,
	  cellSha224SpuCreateTask2, cellSha224SpuProcessData, cellSha224SpuCheckStatus, cellSha224SpuEndTask2,
	  cellSha224SpuCreateStreamingTasks, cellSha224SpuProcessStreamData, cellSha224SpuCheckStreamStatus,
	  cellSha224SpuGetStreamTaskStatus, cellSha224SpuGetStreamResult, cellSha224SpuTerminateStreamingTasks },
	{ "sha256", CELL_SHA256_DIGEST_SIZE, cellSha256Digest,
	  cellSha256SpuCreateTask2, cellSha256SpuProcessData, cellSha256SpuCheckStatus, cellSha256SpuEndTask2,
	  cellSha256SpuCreateStreamingTasks, cellSha256SpuProcessStreamData, cellSha256SpuCheckStreamStatus,
	  cellSha256SpuGetStreamTaskStatus, cellSha256SpuGetStreamResult, cellSha256SpuTerminateStreamingTasks },
	{ "sha384", CELL_SHA384_DIGEST_SIZE, cellSha384Digest,
	  cellSha384SpuCreateTask2, cellSha384SpuProcessData, cellSha384SpuCheckStatus, cellSha384SpuEndTask2,
	  cellSha384SpuCreateStreamingTasks, cellSha384SpuProcessStreamData, cellSha384SpuCheckStreamStatus,
	  cellSha384SpuGetStreamTaskStatus, cellSha384SpuGetStreamResult, cellSha384SpuTerminateStreamingTasks },
	{ "sha512", CELL_SHA512_DIGEST_SIZE, cellSha512Digest,
	  cellSha512SpuCreateTask2, cellSha512SpuProcessData, cellSha512SpuCheckStatus, cellSha512SpuEndTask2,
	  cellSha512SpuCreateStreamingTasks, cellSha512SpuProcessStreamData, cellSha512SpuCheckStreamStatus,
	  cellSha512SpuGetStreamTaskStatus, cellSha512SpuGetStreamResult, cellSha512SpuTerminateStreamingTasks },
};

static void test_single_validation_and_faults(void)
{
	CellSpursTaskset2 ts;
	CellMd5SpuInstance inst;
	unsigned char raw_q[sizeof(CellSpursQueue) + 256];
	unsigned char raw_ev[sizeof(CellSpursEventFlag) + 256];
	uintptr_t aq  = ((uintptr_t)raw_q  + 127u) & ~(uintptr_t)127u;
	uintptr_t aev = ((uintptr_t)raw_ev + 127u) & ~(uintptr_t)127u;
	CellSpursQueue *aligned_q      = (CellSpursQueue *)aq;
	CellSpursEventFlag *aligned_ev = (CellSpursEventFlag *)aev;
	CellSpursQueue *bad_q          = (CellSpursQueue *)(aq + 16u);
	CellSpursEventFlag *bad_ev     = (CellSpursEventFlag *)(aev + 64u);
	unsigned char raw_buf[256];
	uint64_t aligned_buf   = (uint64_t)(((uintptr_t)raw_buf + 15u) & ~(uintptr_t)15u);
	uint64_t aligned_buf_b = aligned_buf + 64u;
	unsigned char *buf_a   = (unsigned char *)(uintptr_t)aligned_buf;
	unsigned char *buf_b   = (unsigned char *)(uintptr_t)aligned_buf_b;
	unsigned char want_md5[CELL_MD5_DIGEST_SIZE];
	unsigned char msg_buf_raw[64];
	unsigned char *msg_buf = (unsigned char *)(((uintptr_t)msg_buf_raw + 15u) & ~(uintptr_t)15u);

	mock_reset_faults();
	check_eq_int(cellMd5SpuCreateTask2(NULL, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "CreateTask2 NULL inst");
	check_eq_int(cellMd5SpuCreateTask2(&inst, NULL, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "CreateTask2 NULL taskset");
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, bad_q, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_INVALID_ALIGN, "CreateTask2 unaligned queue");
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, bad_ev, 4, 0),
	             (int)CELL_ERROR_HASH_INVALID_ALIGN, "CreateTask2 unaligned event");
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, -16),
	             (int)CELL_ERROR_HASH_INVALID_BUFFER_SIZE, "CreateTask2 negative dma size");
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 17),
	             (int)CELL_ERROR_HASH_INVALID_BUFFER_SIZE, "CreateTask2 non-16 dma size");
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 16384 + 16),
	             (int)CELL_ERROR_HASH_INVALID_BUFFER_SIZE, "CreateTask2 >16KB dma size");
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 0, 0),
	             (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED, "CreateTask2 depth 0");

	for (int fail_idx = 0; fail_idx < 5; ++fail_idx) {
		mock_reset_faults();
		g_fail_alloc_at = fail_idx;
		check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
		             (int)CELL_ERROR_HASH_INVALID_NOMEM, "CreateTask2 OOM unwind");
		check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
		      "no leaks after single OOM");
	}

	mock_reset_faults(); g_fail_q_init = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED, "QueueInit fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0, "unwind q_init");

	mock_reset_faults(); g_fail_q_attach = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED, "QueueAttach fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0, "unwind q_attach");

	mock_reset_faults(); g_fail_ev_init_at = 0;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED, "EventFlagInit fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0, "unwind ev_init");

	mock_reset_faults(); g_fail_ev_attach_at = 0;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED, "EventFlagAttach fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0, "unwind ev_attach");

	mock_reset_faults(); g_fail_task_at = 0;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, aligned_q, aligned_ev, 4, 2048),
	             (int)CELL_ERROR_HASH_TASK_CREATE_FAILED, "CreateTask2 task fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0, "unwind task_create");

	/* F2: Partial CreateTask2 unwind where q_detach fails (only queue attached) */
	mock_reset_faults();
	g_fail_ev_attach_at = 0;
	g_fail_q_detach     = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED, "partial single create unwind q_detach fail");
	check(g_live_attached_q == 1 && g_live_attached_ev == 0 && g_live_allocs > 0,
	      "partial single create unwind keeps q attached and backing live");
	check_eq_int(cellMd5SpuEndTask2(&inst, 0u), CELL_SPURS_TASK_ERROR_STAT,
	             "single CLEANUP retry fails while q_detach fails");
	g_fail_q_detach = 0;
	check_eq_int(cellMd5SpuEndTask2(&inst, 0u), CELL_OK, "single CLEANUP retry succeeds");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0 &&
	      g_join_calls == 0 && g_ev_detach_calls == 0,
	      "zero leaks after partial single create unwind retry");

	/* F2: Partial CreateTask2 unwind where BOTH attached, ev detaches, q fails */
	mock_reset_faults();
	g_fail_task_at  = 0;
	g_fail_q_detach = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_TASK_CREATE_FAILED, "single task fail with q_detach fail");
	check(g_live_attached_ev == 0 && g_live_attached_q == 1 && g_live_allocs > 0,
	      "ev detached while q + backing kept live");
	int ev_det_before = g_ev_detach_calls;
	g_fail_q_detach = 0;
	check_eq_int(cellMd5SpuEndTask2(&inst, 0u), CELL_OK, "single partial unwind retry detaches q only");
	check(g_ev_detach_calls == ev_det_before && g_join_calls == 0 &&
	      g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "no double-detach ev, no join, zero leaks");

	/* F1: ENDING state + JoinTask2 retry bound to FINISH destination + non-blocking BUSY */
	mock_reset_faults();
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 2, 0), CELL_OK, "single create");
	g_auto_drain_on_push = 0;
	memcpy(msg_buf, "hello spurs!", 12);
	cellMd5Digest(msg_buf, 12, want_md5);
	check_eq_int(cellMd5SpuProcessData(&inst, (uint64_t)(uintptr_t)msg_buf, 6u, 1u << 0, 0), CELL_OK, "TryPush 0");
	check_eq_int(cellMd5SpuProcessData(&inst, (uint64_t)(uintptr_t)(msg_buf + 16), 0u, 1u << 1, 0), CELL_OK, "TryPush 1");
	check_eq_int(cellMd5SpuProcessData(&inst, aligned_buf, 16, 1u << 2, 0),
	             CELL_SPURS_TASK_ERROR_BUSY, "TryPush full -> BUSY");
	check_eq_int(cellMd5SpuCheckStatus(&inst, 1u << 0, 0),
	             CELL_SPURS_TASK_ERROR_BUSY, "CheckStatus(0) before drain -> BUSY");
	check_eq_int(cellMd5SpuCheckStatus(&inst, (1u << 0) | (1u << 1), 1), CELL_OK, "CheckStatus(1) drains");
	check_eq_int(cellMd5SpuCheckStatus(&inst, 1u << 0, 0),
	             CELL_SPURS_TASK_ERROR_BUSY, "CheckStatus auto-cleared");

	memcpy(msg_buf + 16, msg_buf + 6, 6);
	check_eq_int(cellMd5SpuProcessData(&inst, (uint64_t)(uintptr_t)(msg_buf + 16), 6u, 1u << 3, 0),
	             CELL_OK, "TryPush remaining 6 bytes");

	memset(buf_a, 0xAA, 32);
	memset(buf_b, 0xEE, 32);
	int live_before = g_live_allocs;
	g_fail_join_at = 0; g_join_seq = 0;
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf),
	             CELL_SPURS_TASK_ERROR_STAT, "EndTask2(A) JoinTask2 fail");
	check(g_live_allocs == live_before && g_finish_push_calls == 1,
	      "EndTask2(A) pushed FINISH once and retained memory");
	check_eq_int(cellMd5SpuProcessData(&inst, aligned_buf, 16, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "ProcessData rejected during ENDING");
	check_eq_int(cellMd5SpuCheckStatus(&inst, 1, 0),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "CheckStatus rejected during ENDING");

	g_fail_join_at = -1;
	int joins_before = g_join_calls;
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf_b),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "EndTask2(B) changed destination rejected");
	check(g_finish_push_calls == 1 && g_join_calls == joins_before &&
	      g_live_allocs == live_before && buf_b[0] == 0xEE && buf_b[15] == 0xEE,
	      "EndTask2(B) pushed nothing, did not join, left B untouched");

	g_fail_q_push = 1;
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf), CELL_OK, "EndTask2(A) retry skips re-push");
	g_fail_q_push = 0;
	check(g_finish_push_calls == 1 && memcmp(buf_a, want_md5, CELL_MD5_DIGEST_SIZE) == 0 &&
	      buf_a[CELL_MD5_DIGEST_SIZE] == 0xAA && buf_b[0] == 0xEE,
	      "EndTask2(A) exact digest in A, B untouched, 1 push");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0, "zero leaks");

	/* F2: EndTask2 detach failure with non-zero exit code -> retry without rejoining */
	mock_reset_faults();
	check_eq_int(cellSha1SpuCreateTask2(&inst, &ts, NULL, NULL, 2, 64), CELL_OK, "sha1 create detach test");
	g_mock_exit_code = -77;
	g_fail_ev_detach = 1;
	g_fail_q_detach  = 1;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf), CELL_SPURS_TASK_ERROR_STAT,
	             "EndTask2 both detaches fail");
	check(g_live_attached_ev == 1 && g_live_attached_q == 1 && g_live_allocs > 0 && g_join_calls == 1,
	      "EndTask2 keeps both attached and backing live");
	g_fail_q_detach = 0;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf), CELL_SPURS_TASK_ERROR_STAT,
	             "EndTask2 retry 1 detaches q, ev still fails");
	check(g_live_attached_ev == 1 && g_live_attached_q == 0 && g_live_allocs > 0 && g_join_calls == 1,
	      "EndTask2 retry 1 detached q only and did not rejoin");
	int q_det_before = g_q_detach_calls;
	g_fail_ev_detach = 0;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf), -77,
	             "EndTask2 retry 2 finishes ev_detach and surfaces saved exit_code");
	check(g_join_calls == 1 && g_q_detach_calls == q_det_before &&
	      g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "EndTask2 retry 2 zero leaks, single join, no double detach");
}

static void test_streaming_validation_and_faults(void)
{
	CellSpursTaskset2 ts;
	CellSha256SpuStreamsInstance st;
	unsigned char raw_buf[256];
	uint64_t aligned_buf   = (uint64_t)(((uintptr_t)raw_buf + 15u) & ~(uintptr_t)15u);
	uint64_t aligned_buf_b = aligned_buf + 64u;
	unsigned char *buf_a   = (unsigned char *)(uintptr_t)aligned_buf;
	unsigned char *buf_b   = (unsigned char *)(uintptr_t)aligned_buf_b;
	unsigned char want_sha256[CELL_SHA256_DIGEST_SIZE];
	int idle = -1;

	mock_reset_faults();
	check_eq_int(cellSha256SpuCreateStreamingTasks(NULL, &ts, 4),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "CreateStreaming NULL inst");
	check_eq_int(cellSha256SpuCreateStreamingTasks(&st, NULL, 4),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "CreateStreaming NULL taskset");
	check_eq_int(cellSha256SpuCreateStreamingTasks(&st, &ts, 0),
	             (int)CELL_ERROR_HASH_INVALID_STREAM_ID, "CreateStreaming num=0");
	check_eq_int(cellSha256SpuCreateStreamingTasks(&st, &ts, 65),
	             (int)CELL_ERROR_HASH_INVALID_STREAM_ID, "CreateStreaming num=65");

	/* OOM at each of the 7 allocations inside CreateStreamingTasks */
	for (int fail_idx = 0; fail_idx < 7; ++fail_idx) {
		mock_reset_faults();
		g_fail_alloc_at = fail_idx;
		check_eq_int(cellSha256SpuCreateStreamingTasks(&st, &ts, 8),
		             (int)CELL_ERROR_HASH_INVALID_NOMEM, "CreateStreaming OOM unwind");
		check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
		      "no leaks after streaming OOM");
	}

	/* Mid-batch CreateTask2 failure (task 2 of 4 fails -> tasks 0 & 1 stopped cleanly) */
	mock_reset_faults();
	g_fail_task_at = 2;
	check_eq_int(cellSha256SpuCreateStreamingTasks(&st, &ts, 16),
	             (int)CELL_ERROR_HASH_TASK_CREATE_FAILED, "CreateStreaming mid-batch task fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "no leaks after mid-batch task fail");

	/* Wake-event attach failure unwinds queues + prior wake_events cleanly */
	mock_reset_faults();
	g_fail_ev_attach_at = 1; /* 2nd wake_event fails for 20 streams (2 wake_events) */
	check_eq_int(cellSha256SpuCreateStreamingTasks(&st, &ts, 20),
	             (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED, "CreateStreaming wake_event attach fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "no leaks after wake_event attach fail");

	/* F2: Partial CreateStreamingTasks unwind where q_detach fails -> keeps backing
	 * live in CLEANUP state until TerminateStreamingTasks retry finishes cleanup. */
	mock_reset_faults();
	g_fail_task_at  = 1; /* task 0 created, task 1 fails */
	g_fail_q_detach = 1;
	check_eq_int(cellSha256SpuCreateStreamingTasks(&st, &ts, 6),
	             (int)CELL_ERROR_HASH_TASK_CREATE_FAILED, "CreateStreaming mid-batch fail + q_detach fail");
	check(g_live_attached_ev == 0 && g_live_attached_q == 2 && g_live_allocs > 0 && g_join_calls == 1,
	      "partial streaming unwind joined task 0 + detached events, kept queues + backing live");
	int ev_det_before = g_ev_detach_calls;
	g_fail_q_detach = 0;
	check_eq_int(cellSha256SpuTerminateStreamingTasks(&st), CELL_OK,
	             "TerminateStreamingTasks retry finishes partial create unwind");
	check(g_join_calls == 1 && g_ev_detach_calls == ev_det_before &&
	      g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "partial streaming unwind retry did not rejoin or double-detach events, zero leaks");

	/* Per-call argument validation + GetStreamResult F1 finish binding + BUSY fallback + F2 detach retry */
	mock_reset_faults();
	check_eq_int(cellSha256SpuCreateStreamingTasks(&st, &ts, 6), CELL_OK, "CreateStreaming 6");
	check_eq_int(cellSha256SpuProcessStreamData(NULL, aligned_buf, 16, 0, 1, 1),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "ProcessStream NULL inst");
	check_eq_int(cellSha256SpuProcessStreamData(&st, 0u, 16, 0, 1, 1),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "ProcessStream data==0");
	check_eq_int(cellSha256SpuProcessStreamData(&st, aligned_buf + 2u, 16, 0, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_ALIGN, "ProcessStream unaligned data");
	check_eq_int(cellSha256SpuProcessStreamData(&st, aligned_buf, 16, 6, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_STREAM_ID, "ProcessStream bad stream_id");
	check_eq_int(cellSha256SpuCheckStreamStatus(&st, 1, 6, 0),
	             (int)CELL_ERROR_HASH_INVALID_STREAM_ID, "CheckStream bad stream_id");
	check_eq_int(cellSha256SpuGetStreamTaskStatus(&st, 0, NULL),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "GetStreamTaskStatus NULL idle");
	check_eq_int(cellSha256SpuGetStreamTaskStatus(&st, 6, &idle),
	             (int)CELL_ERROR_HASH_INVALID_STREAM_ID, "GetStreamTaskStatus bad stream_id");
	check_eq_int(cellSha256SpuGetStreamResult(&st, 0, 0u),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "GetStreamResult hash==0");
	check_eq_int(cellSha256SpuGetStreamResult(&st, 0, aligned_buf + 4u),
	             (int)CELL_ERROR_HASH_INVALID_ALIGN, "GetStreamResult unaligned hash");
	check_eq_int(cellSha256SpuGetStreamResult(&st, 6, aligned_buf),
	             (int)CELL_ERROR_HASH_INVALID_STREAM_ID, "GetStreamResult bad stream_id");

	/* F1 (streaming): GetStreamResult wait failure binds destination A, rejects B,
	 * and retries A with exactly one FINISH_STREAM push. */
	cellSha256Digest("", 0u, want_sha256);
	memset(buf_a, 0xAA, 48);
	memset(buf_b, 0xEE, 48);
	g_auto_drain_on_push = 0;
	g_fail_ev_wait_stat  = 1;
	check_eq_int(cellSha256SpuGetStreamResult(&st, 2, aligned_buf),
	             CELL_SPURS_TASK_ERROR_STAT, "GetStreamResult(A) wait failure");
	check(g_finish_push_calls == 1, "GetStreamResult(A) pushed FINISH_STREAM once");
	check_eq_int(cellSha256SpuProcessStreamData(&st, aligned_buf, 16, 2, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "ProcessStreamData rejected while stream finishing");
	g_fail_ev_wait_stat = 0;
	check_eq_int(cellSha256SpuGetStreamResult(&st, 2, aligned_buf_b),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "GetStreamResult(B) changed destination rejected");
	check(g_finish_push_calls == 1 && buf_b[0] == 0xEE && buf_b[31] == 0xEE,
	      "GetStreamResult(B) pushed nothing and left B untouched");
	g_fail_q_push = 1;
	check_eq_int(cellSha256SpuGetStreamResult(&st, 2, aligned_buf),
	             CELL_OK, "GetStreamResult(A) retry succeeds without re-pushing");
	g_fail_q_push = 0;
	g_auto_drain_on_push = 1;
	check(g_finish_push_calls == 1 &&
	      memcmp(buf_a, want_sha256, CELL_SHA256_DIGEST_SIZE) == 0 &&
	      buf_a[CELL_SHA256_DIGEST_SIZE] == 0xAA && buf_b[0] == 0xEE,
	      "GetStreamResult(A) exact digest in A, B untouched, 1 push");

	/* Verify CheckStreamStatus non-blocking BUSY, auto-clear, and BUSY contention fallback */
	g_auto_drain_on_push = 0;
	check_eq_int(cellSha256SpuProcessStreamData(&st, aligned_buf, 16, 1, 1u << 0, 1),
	             CELL_OK, "stream 1 process chunk");
	check_eq_int(cellSha256SpuCheckStreamStatus(&st, 1u << 0, 1, 0),
	             CELL_SPURS_TASK_ERROR_BUSY, "CheckStreamStatus(wait=0) before drain -> BUSY");
	g_fail_ev_wait_busy = 1;
	check_eq_int(cellSha256SpuCheckStreamStatus(&st, 1u << 0, 1, 1),
	             CELL_OK, "CheckStreamStatus(wait=1) succeeds via slot fallback on BUSY");
	g_fail_ev_wait_busy = 0;
	check_eq_int(cellSha256SpuCheckStreamStatus(&st, 1u << 0, 1, 0),
	             CELL_SPURS_TASK_ERROR_BUSY, "CheckStreamStatus auto-cleared bit 0");
	g_auto_drain_on_push = 1;

	/* Verify GetStreamResult succeeds via done_seq fallback when EventFlagWait returns BUSY */
	g_auto_drain_on_push = 0;
	g_fail_ev_wait_busy = 1;
	check_eq_int(cellSha256SpuGetStreamResult(&st, 3, aligned_buf),
	             CELL_OK, "GetStreamResult done_seq fallback on EventFlag BUSY");
	g_fail_ev_wait_busy = 0;
	g_auto_drain_on_push = 1;

	/* Stream reuse after GetStreamResult WITHOUT prior CheckStreamStatus:
	 * GetStreamResult must consume old bit_seq counters so reusing the same
	 * stream and flag while new work is still queued reports BUSY, not OK. */
	{
		unsigned char raw_in[64];
		unsigned char *in_buf = (unsigned char *)(((uintptr_t)raw_in + 15u) & ~(uintptr_t)15u);
		unsigned char want_p1[CELL_SHA256_DIGEST_SIZE];
		unsigned char want_p2[CELL_SHA256_DIGEST_SIZE];

		memcpy(in_buf, "pass-one-payload", 16);
		cellSha256Digest(in_buf, 16u, want_p1);
		g_auto_drain_on_push = 1;
		check_eq_int(cellSha256SpuProcessStreamData(&st, (uint64_t)(uintptr_t)in_buf, 16u, 4, (1u << 0) | (1u << 3), 1),
		             CELL_OK, "reuse pass 1 push with unconsumed flags");
		/* Intentionally skip CheckStreamStatus and go straight to GetStreamResult */
		memset(buf_a, 0xAA, 48);
		check_eq_int(cellSha256SpuGetStreamResult(&st, 4, aligned_buf),
		             CELL_OK, "reuse pass 1 GetStreamResult without CheckStreamStatus");
		check(memcmp(buf_a, want_p1, CELL_SHA256_DIGEST_SIZE) == 0,
		      "reuse pass 1 digest exact");

		/* Now queue pass 2 with auto-drain OFF using same flag bit 0 (and bit 3) */
		g_auto_drain_on_push = 0;
		memcpy(in_buf, "PASS-TWO-PAYLOAD", 16);
		cellSha256Digest(in_buf, 16u, want_p2);
		check_eq_int(cellSha256SpuProcessStreamData(&st, (uint64_t)(uintptr_t)in_buf, 16u, 4, 1u << 0, 1),
		             CELL_OK, "reuse pass 2 queued while undrained");
		check_eq_int(cellSha256SpuCheckStreamStatus(&st, 1u << 0, 4, 0),
		             CELL_SPURS_TASK_ERROR_BUSY,
		             "reuse CheckStreamStatus(flag=1, wait=0) must be BUSY (not stale pass 1)");
		check_eq_int(cellSha256SpuCheckStreamStatus(&st, 1u << 3, 4, 0),
		             CELL_SPURS_TASK_ERROR_BUSY,
		             "reuse CheckStreamStatus(flag=8, wait=0) also consumed");
		check_eq_int(cellSha256SpuCheckStreamStatus(&st, 1u << 0, 4, 1),
		             CELL_OK, "reuse CheckStreamStatus(flag=1, wait=1) drains pass 2");
		memset(buf_b, 0xEE, 48);
		check_eq_int(cellSha256SpuGetStreamResult(&st, 4, aligned_buf_b),
		             CELL_OK, "reuse pass 2 GetStreamResult");
		check(memcmp(buf_b, want_p2, CELL_SHA256_DIGEST_SIZE) == 0 &&
		      memcmp(buf_b, want_p1, CELL_SHA256_DIGEST_SIZE) != 0,
		      "reuse pass 2 digest matches pass 2 payload");
		g_auto_drain_on_push = 1;
	}

	/* Partial join failure + F2 detach failure in TerminateStreamingTasks */
	int live_before = g_live_allocs;
	g_fail_join_at = 1; g_join_seq = 0;
	check_eq_int(cellSha256SpuTerminateStreamingTasks(&st),
	             CELL_SPURS_TASK_ERROR_STAT, "TerminateStreaming partial join fail");
	check(g_live_allocs == live_before, "TerminateStreaming retains memory on partial join");
	check_eq_int(cellSha256SpuProcessStreamData(&st, aligned_buf, 16, 0, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "ProcessStream rejected while terminating");

	g_fail_join_at   = -1;
	g_fail_q_push    = 1; /* both tasks already received TERMINATE */
	g_fail_ev_detach = 1; /* join task 1 succeeds, queues detach, wake_event stays attached */
	check_eq_int(cellSha256SpuTerminateStreamingTasks(&st),
	             CELL_SPURS_TASK_ERROR_STAT, "TerminateStreaming retry joins task 1, ev_detach fails");
	check(g_live_attached_q == 0 && g_live_attached_ev == 1 && g_live_allocs == live_before,
	      "queues detached while wake_event + backing retained on ev_detach failure");
	int joins_after_all = g_join_calls;
	int q_det_after_all = g_q_detach_calls;
	g_fail_ev_detach = 0;
	check_eq_int(cellSha256SpuTerminateStreamingTasks(&st),
	             CELL_OK, "TerminateStreaming final retry detaches remaining events");
	g_fail_q_push = 0;
	check(g_join_calls == joins_after_all && g_q_detach_calls == q_det_after_all &&
	      g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "zero leaks, no rejoin, no double-detach q after TerminateStreaming retry");
	check_eq_int(cellSha256SpuTerminateStreamingTasks(&st),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "double TerminateStreaming");
}

/* ---- Test cases: F3 sample case runner and Taskset2/Spurs2 teardown ---- */

typedef struct FakeRunCtx {
	SpursHashCaseStatus results[4];
	int                 ran[4];
	int                 run_count;
} FakeRunCtx;

static SpursHashCaseStatus fake_run_case(int idx, void *ctx)
{
	FakeRunCtx *f = (FakeRunCtx *)ctx;
	f->ran[idx] = 1;
	++f->run_count;
	return f->results[idx];
}

static int fake_end_rc_cb(void *ctx)
{
	return *(const int *)ctx;
}

typedef struct CreateUnwindCaseCtx {
	CellSpursTaskset2  ts;
	CellMd5SpuInstance inst;
	SpursHashRunState *run;
	uint64_t           digest_ea;
	int                clear_q_detach_on_retry;
	int                cleanup_attempts;
	int                last_cleanup_rc;
	int                case_ran[2];
} CreateUnwindCaseCtx;

static int create_unwind_cleanup_cb(void *ctx)
{
	CreateUnwindCaseCtx *c = (CreateUnwindCaseCtx *)ctx;
	++c->cleanup_attempts;
	if (c->clear_q_detach_on_retry > 0 &&
	    c->cleanup_attempts >= c->clear_q_detach_on_retry) {
		g_fail_q_detach = 0;
	}
	return cellMd5SpuEndTask2(&c->inst, c->digest_ea);
}

static SpursHashCaseStatus create_unwind_run_case(int idx, void *ctx)
{
	CreateUnwindCaseCtx *c = (CreateUnwindCaseCtx *)ctx;
	int rc;

	++c->run->cases;
	c->case_ran[idx] = 1;
	memset(&c->inst, 0, sizeof(c->inst));

	/* Fault CreateTask2 on case 0 only; case 1 tests whether continuation is clean. */
	g_task_create_seq = 0;
	g_fail_task_at    = (idx == 0) ? 0 : -1;
	rc = cellMd5SpuCreateTask2(&c->inst, &c->ts, NULL, NULL, 4, 0);
	if (rc != CELL_OK) {
		++c->run->fails;
		return spurs_hash_handle_create_failure(
		    create_unwind_cleanup_cb, c,
		    (int)CELL_ERROR_HASH_INVALID_STATE, 3, &c->last_cleanup_rc);
	}
	rc = cellMd5SpuEndTask2(&c->inst, c->digest_ea);
	if (rc != CELL_OK) {
		++c->run->fails;
		return SPURS_HASH_CASE_UNJOINED;
	}
	return SPURS_HASH_CASE_OK;
}

typedef struct StreamCreateUnwindCtx {
	CellSpursTaskset2            ts;
	CellSha512SpuStreamsInstance st;
	SpursHashRunState           *run;
	int                          clear_join_on_retry;
	int                          cleanup_attempts;
	int                          last_cleanup_rc;
	int                          case_ran[2];
} StreamCreateUnwindCtx;

static int stream_create_unwind_cleanup_cb(void *ctx)
{
	StreamCreateUnwindCtx *c = (StreamCreateUnwindCtx *)ctx;
	++c->cleanup_attempts;
	if (c->clear_join_on_retry > 0 &&
	    c->cleanup_attempts >= c->clear_join_on_retry) {
		g_fail_join_all = 0;
	}
	return cellSha512SpuTerminateStreamingTasks(&c->st);
}

static SpursHashCaseStatus stream_create_unwind_run_case(int idx, void *ctx)
{
	StreamCreateUnwindCtx *c = (StreamCreateUnwindCtx *)ctx;
	int rc;

	++c->run->cases;
	c->case_ran[idx] = 1;
	memset(&c->st, 0, sizeof(c->st));

	/* Fault 2nd task creation on case 0 (task 0 already created -> partial unwind). */
	g_task_create_seq = 0;
	g_fail_task_at    = (idx == 0) ? 1 : -1;
	rc = cellSha512SpuCreateStreamingTasks(&c->st, &c->ts, 6u);
	if (rc != CELL_OK) {
		++c->run->fails;
		return spurs_hash_handle_create_failure(
		    stream_create_unwind_cleanup_cb, c,
		    (int)CELL_ERROR_HASH_INVALID_STATE, 3, &c->last_cleanup_rc);
	}
	rc = cellSha512SpuTerminateStreamingTasks(&c->st);
	if (rc != CELL_OK) {
		++c->run->fails;
		return SPURS_HASH_CASE_UNJOINED;
	}
	return SPURS_HASH_CASE_OK;
}

typedef struct FakeTdCtx {
	int  fail_shutdown;
	int  fail_join;
	int  fail_finalize;
	char order[16];
	int  order_len;
} FakeTdCtx;

static int fake_ts2_shutdown(void *ctx)
{
	FakeTdCtx *f = (FakeTdCtx *)ctx;
	f->order[f->order_len++] = 'S';
	return f->fail_shutdown;
}
static int fake_ts2_join(void *ctx)
{
	FakeTdCtx *f = (FakeTdCtx *)ctx;
	f->order[f->order_len++] = 'J';
	return f->fail_join;
}
static void fake_ts2_free(void *ctx)
{
	FakeTdCtx *f = (FakeTdCtx *)ctx;
	f->order[f->order_len++] = 'f';
}
static int fake_spurs_finalize(void *ctx)
{
	FakeTdCtx *f = (FakeTdCtx *)ctx;
	f->order[f->order_len++] = 'F';
	return f->fail_finalize;
}
static void fake_spurs_delete(void *ctx)
{
	FakeTdCtx *f = (FakeTdCtx *)ctx;
	f->order[f->order_len++] = 'd';
}
static void fake_spu_printf_fin(void *ctx)
{
	FakeTdCtx *f = (FakeTdCtx *)ctx;
	f->order[f->order_len++] = 'P';
}

static const SpursHashTeardownOps kFakeTdOps = {
	fake_ts2_shutdown,
	fake_ts2_join,
	fake_ts2_free,
	fake_spurs_finalize,
	fake_spurs_delete,
	fake_spu_printf_fin
};

static void test_sample_teardown(void)
{
	{
		SpursHashRunState st = { 0, 0, 0, 0 };
		FakeRunCtx ctx;
		memset(&ctx, 0, sizeof(ctx));
		ctx.results[0] = SPURS_HASH_CASE_OK;
		ctx.results[1] = SPURS_HASH_CASE_FAIL;
		ctx.results[2] = SPURS_HASH_CASE_OK;
		ctx.results[3] = SPURS_HASH_CASE_OK;
		spurs_hash_run_cases(&st, 4, fake_run_case, &ctx);
		check(ctx.run_count == 4 && st.unjoined_tasks == 0 && st.stopped == 0,
		      "run_cases continues after clean CASE_FAIL");
	}
	{
		SpursHashRunState st = { 0, 0, 0, 0 };
		FakeRunCtx ctx;
		memset(&ctx, 0, sizeof(ctx));
		ctx.results[0] = SPURS_HASH_CASE_OK;
		ctx.results[1] = SPURS_HASH_CASE_UNJOINED;
		ctx.results[2] = SPURS_HASH_CASE_OK;
		ctx.results[3] = SPURS_HASH_CASE_OK;
		spurs_hash_run_cases(&st, 4, fake_run_case, &ctx);
		check(ctx.run_count == 2 && ctx.ran[0] && ctx.ran[1] &&
		      !ctx.ran[2] && !ctx.ran[3] &&
		      st.unjoined_tasks == 1 && st.stopped == 1,
		      "run_cases stops immediately after unjoined task");
	}
	{
		int ok_rc = 0, bad_rc = -9, out_rc = 0;
		check_eq_int((int)spurs_hash_end_validation_task(1, fake_end_rc_cb, &ok_rc, &out_rc),
		             (int)SPURS_HASH_CASE_FAIL, "validation fail + cleanup ok -> FAIL");
		check_eq_int((int)spurs_hash_end_validation_task(1, fake_end_rc_cb, &bad_rc, &out_rc),
		             (int)SPURS_HASH_CASE_UNJOINED, "validation fail + cleanup fail -> UNJOINED");
		check_eq_int(out_rc, -9, "validation cleanup fail out_rc");
		check_eq_int((int)spurs_hash_end_validation_task(0, fake_end_rc_cb, &bad_rc, &out_rc),
		             (int)SPURS_HASH_CASE_UNJOINED, "validation ok + cleanup fail -> UNJOINED");
		check_eq_int((int)spurs_hash_end_validation_task(0, fake_end_rc_cb, &ok_rc, &out_rc),
		             (int)SPURS_HASH_CASE_OK, "validation ok + cleanup ok -> OK");
	}
	{
		FakeTdCtx ctx;
		SpursHashTeardownResult res;
		memset(&ctx, 0, sizeof(ctx));
		spurs_hash_teardown(&kFakeTdOps, &ctx, 0, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == 0 && strcmp(ctx.order, "SJfFdP") == 0, "teardown happy path SJfFdP");

		memset(&ctx, 0, sizeof(ctx));
		spurs_hash_teardown(&kFakeTdOps, &ctx, 1, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == 0 && strcmp(ctx.order, "P") == 0, "teardown skips SPURS ops when unjoined");

		memset(&ctx, 0, sizeof(ctx));
		ctx.fail_shutdown = -11;
		spurs_hash_teardown(&kFakeTdOps, &ctx, 0, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == -11 && strcmp(ctx.order, "SP") == 0, "teardown failed shutdown skips join/free/fin/del");

		memset(&ctx, 0, sizeof(ctx));
		ctx.fail_join = -12;
		spurs_hash_teardown(&kFakeTdOps, &ctx, 0, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == -12 && strcmp(ctx.order, "SJP") == 0, "teardown failed join skips free/fin/del");

		memset(&ctx, 0, sizeof(ctx));
		ctx.fail_finalize = -13;
		spurs_hash_teardown(&kFakeTdOps, &ctx, 0, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == -13 && strcmp(ctx.order, "SJfFP") == 0, "teardown failed finalize frees ts2, skips del");

		memset(&ctx, 0, sizeof(ctx));
		ctx.fail_finalize = -14;
		spurs_hash_finalize_spurs_only(&kFakeTdOps, &ctx, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == -14 && strcmp(ctx.order, "FP") == 0, "finalize_spurs_only skips del on fail");

		memset(&ctx, 0, sizeof(ctx));
		spurs_hash_finalize_spurs_only(&kFakeTdOps, &ctx, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == 0 && strcmp(ctx.order, "FdP") == 0, "finalize_spurs_only deletes on ok");
	}

	/* 9. CreateTask2 unwind-failure control tests through spurs_hash_run_cases */
	{
		unsigned char raw_digest[64];
		uint64_t digest_ea = (uint64_t)(((uintptr_t)raw_digest + 15u) & ~(uintptr_t)15u);

		/* 9a. Clean CreateTask2 unwind -> cleanup sees INVALID_STATE -> continues cleanly */
		{
			SpursHashRunState st = { 0, 0, 0, 0 };
			CreateUnwindCaseCtx cctx;
			memset(&cctx, 0, sizeof(cctx));
			cctx.run       = &st;
			cctx.digest_ea = digest_ea;
			mock_reset_faults();
			spurs_hash_run_cases(&st, 2, create_unwind_run_case, &cctx);
			check(st.cases == 2 && st.fails == 1 && st.stopped == 0 &&
			      st.unjoined_tasks == 0 && cctx.case_ran[0] && cctx.case_ran[1] &&
			      cctx.cleanup_attempts == 1 &&
			      cctx.last_cleanup_rc == (int)CELL_ERROR_HASH_INVALID_STATE &&
			      g_live_attached_q == 0 && g_live_attached_ev == 0 &&
			      g_live_allocs == 0,
			      "create clean unwind continues to case 2 with zero leaks");
		}

		/* 9b. Transient q_detach failure during CreateTask2 unwind -> retry succeeds -> continues */
		{
			SpursHashRunState st = { 0, 0, 0, 0 };
			CreateUnwindCaseCtx cctx;
			memset(&cctx, 0, sizeof(cctx));
			cctx.run                     = &st;
			cctx.digest_ea               = digest_ea;
			cctx.clear_q_detach_on_retry = 2; /* fail 1st retry, succeed on 2nd */
			mock_reset_faults();
			g_fail_q_detach = 1;
			spurs_hash_run_cases(&st, 2, create_unwind_run_case, &cctx);
			check(st.cases == 2 && st.fails == 1 && st.stopped == 0 &&
			      st.unjoined_tasks == 0 && cctx.case_ran[0] && cctx.case_ran[1] &&
			      cctx.cleanup_attempts == 2 && cctx.last_cleanup_rc == CELL_OK &&
			      g_live_attached_q == 0 && g_live_attached_ev == 0 &&
			      g_live_allocs == 0,
			      "transient create-unwind failure retried to completion before case 2");
		}

		/* 9c. Persistent q_detach failure during CreateTask2 unwind -> stops after case 0,
		 * skips Taskset2/Spurs2 teardown, and keeps persistent inst + backing live. */
		{
			SpursHashRunState st = { 0, 0, 0, 0 };
			CreateUnwindCaseCtx cctx;
			FakeTdCtx td;
			SpursHashTeardownResult res;
			memset(&cctx, 0, sizeof(cctx));
			cctx.run       = &st;
			cctx.digest_ea = digest_ea;
			mock_reset_faults();
			g_fail_q_detach = 1;
			spurs_hash_run_cases(&st, 2, create_unwind_run_case, &cctx);
			check(st.cases == 1 && st.fails == 1 && st.stopped == 1 &&
			      st.unjoined_tasks == 1 && cctx.case_ran[0] && !cctx.case_ran[1] &&
			      cctx.cleanup_attempts == 3 &&
			      cctx.last_cleanup_rc == CELL_SPURS_TASK_ERROR_STAT &&
			      g_live_attached_q == 1 && g_live_attached_ev == 0 &&
			      g_live_allocs == 5,
			      "persistent create-unwind failure stops run_cases and keeps 1 live inst");

			memset(&td, 0, sizeof(td));
			spurs_hash_teardown(&kFakeTdOps, &td, st.unjoined_tasks, &res);
			td.order[td.order_len] = '\0';
			check(res.rc == 0 && strcmp(td.order, "P") == 0,
			      "persistent create-unwind failure skips Taskset2/Spurs2 teardown");

			/* Persistent instance storage is intact: once fault clears, EndTask2 releases all. */
			g_fail_q_detach = 0;
			check_eq_int(cellMd5SpuEndTask2(&cctx.inst, digest_ea), CELL_OK,
			             "preserved inst finishes cleanup once fault clears");
			check(g_live_attached_q == 0 && g_live_attached_ev == 0 &&
			      g_live_allocs == 0,
			      "zero leaks after final cleanup of preserved inst");
		}
	}

	/* 10. CreateStreamingTasks unwind-failure control tests through spurs_hash_run_cases */
	{
		/* 10a. Clean CreateStreamingTasks unwind -> Terminate sees INVALID_STATE -> continues */
		{
			SpursHashRunState st = { 0, 0, 0, 0 };
			StreamCreateUnwindCtx sctx;
			memset(&sctx, 0, sizeof(sctx));
			sctx.run = &st;
			mock_reset_faults();
			spurs_hash_run_cases(&st, 2, stream_create_unwind_run_case, &sctx);
			check(st.cases == 2 && st.fails == 1 && st.stopped == 0 &&
			      st.unjoined_tasks == 0 && sctx.case_ran[0] && sctx.case_ran[1] &&
			      sctx.cleanup_attempts == 1 &&
			      sctx.last_cleanup_rc == (int)CELL_ERROR_HASH_INVALID_STATE &&
			      g_live_attached_q == 0 && g_live_attached_ev == 0 &&
			      g_live_allocs == 0,
			      "streaming create clean unwind continues to case 2 with zero leaks");
		}

		/* 10b. Transient Join failure during CreateStreamingTasks unwind -> retry succeeds */
		{
			SpursHashRunState st = { 0, 0, 0, 0 };
			StreamCreateUnwindCtx sctx;
			memset(&sctx, 0, sizeof(sctx));
			sctx.run                 = &st;
			sctx.clear_join_on_retry = 2; /* fail 1st retry, succeed on 2nd */
			mock_reset_faults();
			g_fail_join_all = 1;
			spurs_hash_run_cases(&st, 2, stream_create_unwind_run_case, &sctx);
			check(st.cases == 2 && st.fails == 1 && st.stopped == 0 &&
			      st.unjoined_tasks == 0 && sctx.case_ran[0] && sctx.case_ran[1] &&
			      sctx.cleanup_attempts == 2 && sctx.last_cleanup_rc == CELL_OK &&
			      g_live_attached_q == 0 && g_live_attached_ev == 0 &&
			      g_live_allocs == 0,
			      "transient streaming create-unwind failure retried to completion");
		}

		/* 10c. Persistent Join failure during CreateStreamingTasks unwind (task 0 unjoined,
		 * flags=CLEANUP, 7 live allocs) -> stops run_cases, skips teardown, preserves st. */
		{
			SpursHashRunState st = { 0, 0, 0, 0 };
			StreamCreateUnwindCtx sctx;
			FakeTdCtx td;
			SpursHashTeardownResult res;
			memset(&sctx, 0, sizeof(sctx));
			sctx.run = &st;
			mock_reset_faults();
			g_fail_join_all = 1;
			spurs_hash_run_cases(&st, 2, stream_create_unwind_run_case, &sctx);
			check(st.cases == 1 && st.fails == 1 && st.stopped == 1 &&
			      st.unjoined_tasks == 1 && sctx.case_ran[0] && !sctx.case_ran[1] &&
			      sctx.cleanup_attempts == 3 &&
			      sctx.last_cleanup_rc == CELL_SPURS_TASK_ERROR_STAT &&
			      sctx.st.flags == PS3TC_HASH_SPU_FLAG_CLEANUP &&
			      sctx.st.tasks_created_mask == 1u && sctx.st.task_joined == 0u &&
			      g_live_allocs == 7,
			      "persistent streaming create-unwind failure stops run_cases and keeps st live");

			memset(&td, 0, sizeof(td));
			spurs_hash_teardown(&kFakeTdOps, &td, st.unjoined_tasks, &res);
			td.order[td.order_len] = '\0';
			check(res.rc == 0 && strcmp(td.order, "P") == 0,
			      "persistent streaming create-unwind failure skips Taskset2/Spurs2 teardown");

			g_fail_join_all = 0;
			check_eq_int(cellSha512SpuTerminateStreamingTasks(&sctx.st), CELL_OK,
			             "preserved streaming inst finishes cleanup once join fault clears");
			check(g_live_attached_q == 0 && g_live_attached_ev == 0 &&
			      g_live_allocs == 0,
			      "zero leaks after final cleanup of preserved streaming inst");
		}
	}
}

static void test_all_six_algorithms_single_and_streaming(void)
{
	static const unsigned int lengths[] = { 0, 1, 15, 16, 55, 64, 65, 111, 128, 129, 4097 };
	CellSpursTaskset2 ts;
	unsigned char *msg   = (unsigned char *)mock_memalign(128u, 8192u);
	unsigned char *chunk = (unsigned char *)mock_memalign(128u, 4096u);
	unsigned char *got   = (unsigned char *)mock_memalign(128u, 128u);
	unsigned char want[64];
	uint32_t x = 0x53484132u;

	for (unsigned int i = 0; i < 8192u; ++i) {
		x = x * 1103515245u + 12345u;
		msg[i] = (unsigned char)(x >> 16);
	}

	mock_reset_faults();

	for (int ai = 0; ai < 6; ++ai) {
		const AlgOps *ops = &kAlgs[ai];

		/* Single-task across all lengths */
		for (size_t li = 0; li < sizeof(lengths) / sizeof(lengths[0]); ++li) {
			unsigned int len = lengths[li];
			ps3tc_spurs_hash_inst inst;

			ops->ppu_digest(msg, len, want);
			memset(got, 0xCC, 128u);
			check_eq_int(ops->create_task2(&inst, &ts, NULL, NULL, 4, (li & 1u) ? 64 : 0),
			             CELL_OK, ops->name);
			if (len > 0u) {
				unsigned int off = 0u;
				unsigned int step = 19u;
				while (off < len) {
					unsigned int n = len - off;
					if (n > step) n = step;
					memcpy(chunk, msg + off, n);
					check_eq_int(ops->process_data(&inst, (uint64_t)(uintptr_t)chunk, n, 1u, 1),
					             CELL_OK, ops->name);
					check_eq_int(ops->check_status(&inst, 1u, 1), CELL_OK, ops->name);
					off += n;
					step = (step * 3u + 11u) % 512u + 1u;
				}
			}
			check_eq_int(ops->end_task2(&inst, (uint64_t)(uintptr_t)got), CELL_OK, ops->name);
			check(memcmp(got, want, ops->digest_size) == 0, ops->name);
			check(got[ops->digest_size] == 0xCC, "single-task digest canary intact");
		}

		/* Concurrent streaming: 6 streams (2 tasks), idle transitions + reuse */
		{
			ps3tc_spurs_hash_streams_inst st;
			check_eq_int(ops->create_streams(&st, &ts, 6u), CELL_OK, "create 6 streams");

			for (unsigned int s = 0; s < 6u; ++s) {
				int idle = 0;
				check_eq_int(ops->get_stream_status(&st, s, &idle), CELL_OK, "initial idle status");
				check(idle == 1, "stream starts idle");

				unsigned int len = 37u * (s + 1u);
				memcpy(chunk, msg + s * 16u, len);
				check_eq_int(ops->process_stream(&st, (uint64_t)(uintptr_t)chunk, len, s, 1u << 0, 1),
				             CELL_OK, "stream pass 1 chunk 0");
				check_eq_int(ops->check_stream(&st, 1u << 0, s, 1), CELL_OK, "stream pass 1 check");
				check_eq_int(ops->get_stream_status(&st, s, &idle), CELL_OK, "active busy status");
				check(idle == 0, "stream is busy before GetStreamResult");
			}

			for (unsigned int s = 0; s < 6u; ++s) {
				int idle = 0;
				unsigned int len = 37u * (s + 1u);
				ops->ppu_digest(msg + s * 16u, len, want);
				memset(got, 0xA5, 128u);
				check_eq_int(ops->get_stream_result(&st, s, (uint64_t)(uintptr_t)got),
				             CELL_OK, "stream pass 1 result");
				check(memcmp(got, want, ops->digest_size) == 0, "stream pass 1 digest matches");
				check(got[ops->digest_size] == 0xA5, "stream digest canary intact");
				check_eq_int(ops->get_stream_status(&st, s, &idle), CELL_OK, "post-result idle status");
				check(idle == 1, "stream returns to idle after GetStreamResult");

				/* Reuse same idle stream slot for a second distinct payload */
				unsigned int len2 = 129u + s * 13u;
				memcpy(chunk, msg + 1024u + s * 16u, len2);
				ops->ppu_digest(chunk, len2, want);
				check_eq_int(ops->process_stream(&st, (uint64_t)(uintptr_t)chunk, len2, s, 1u << 1, 1),
				             CELL_OK, "stream reuse chunk");
				check_eq_int(ops->check_stream(&st, 1u << 1, s, 1), CELL_OK, "stream reuse check");
				memset(got, 0x5A, 128u);
				check_eq_int(ops->get_stream_result(&st, s, (uint64_t)(uintptr_t)got),
				             CELL_OK, "stream reuse result");
				check(memcmp(got, want, ops->digest_size) == 0, "stream reuse digest matches");
				check(got[ops->digest_size] == 0x5A, "stream reuse canary intact");
			}

			check_eq_int(ops->terminate_streams(&st), CELL_OK, "terminate 6 streams");
		}
	}

	/* 64-stream max-concurrency test across 16 tasks (SHA-512) */
	{
		CellSha512SpuStreamsInstance st64;
		check_eq_int(cellSha512SpuCreateStreamingTasks(&st64, &ts, 64u), CELL_OK, "create 64 streams");
		check(g_live_attached_q == 16 && g_live_attached_ev == 4, "64-stream LV2 queue budget = 16+4=20");

		for (unsigned int s = 0; s < 64u; ++s) {
			unsigned int len = s * 17u;
			if (len > 0u)
				memcpy(chunk, msg + s * 16u, len);
			check_eq_int(cellSha512SpuProcessStreamData(&st64, (uint64_t)(uintptr_t)chunk, len, s, 1u, 1),
			             CELL_OK, "64-stream process");
			check_eq_int(cellSha512SpuCheckStreamStatus(&st64, 1u, s, 1), CELL_OK, "64-stream check");
		}
		for (unsigned int s = 0; s < 64u; ++s) {
			unsigned int len = s * 17u;
			cellSha512Digest(msg + s * 16u, len, want);
			memset(got, 0x3C, 128u);
			check_eq_int(cellSha512SpuGetStreamResult(&st64, s, (uint64_t)(uintptr_t)got),
			             CELL_OK, "64-stream result");
			check(memcmp(got, want, CELL_SHA512_DIGEST_SIZE) == 0, "64-stream digest matches");
			check(got[CELL_SHA512_DIGEST_SIZE] == 0x3C, "64-stream canary intact");
		}
		check_eq_int(cellSha512SpuTerminateStreamingTasks(&st64), CELL_OK, "terminate 64 streams");
	}

	mock_free(got);
	mock_free(chunk);
	mock_free(msg);
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "zero leaks after full 6-algorithm suite");
}

int main(void)
{
	test_single_validation_and_faults();
	test_streaming_validation_and_faults();
	test_sample_teardown();
	test_all_six_algorithms_single_and_streaming();

	if (g_fails != 0) {
		printf("hash-spurs-test: FAIL (%d failures)\n", g_fails);
		return 1;
	}
	printf("hash-spurs-test: OK\n");
	return 0;
}
