/*
 * Host unit test for sdk/libhash/src/spurs_hash_ppu.h (MD5 + SHA-1 SPURS
 * single-task API: CreateTask2, ProcessData, CheckStatus, EndTask2) and
 * samples/spurs/hello-spurs-hash/source/spurs_teardown.h.
 *
 * Supplies a deterministic mock SPURS runtime (Taskset2, Queue, EventFlag)
 * and allocation tracker, executing queued commands against the real
 * cellMd5Block* / cellSha1Block* cores from sdk/libhash/src/{md5,sha1}.c.
 *
 * Exercises:
 *   - Every argument validation & alignment check (NULL, 128B queue/event,
 *     16B data/hash, spu_dma_buffer_size bounds/alignment, queue_depth <= 0)
 *   - Fault injection for OOM at each allocation index, Queue/EventFlag/Task
 *     creation failures, QueuePush/JoinTask2 failures (no premature free),
 *     EndTask2 FINISH destination binding (changed-address rejection +
 *     same-address retry with exactly one push), non-zero SPU exit code
 *   - DetachLv2EventQueue failure WITHOUT detaching on both EndTask2 and
 *     partial CreateTask2 unwind, verifying backing/state stay live across
 *     retries, successful detaches are never repeated, joined tasks are never
 *     rejoined, and zero leaks hold after the successful retry
 *   - Sample case-runner abort on EndTask2 failure, validation-error cleanup
 *     EndTask2 tracking, and ordered Taskset2/Spurs2 teardown failure paths
 *   - Caller-provided vs NULL-allocated queue/event, non-blocking busy return
 *     propagation (wait=0), event-flag auto-clear semantics, and INVALID_STATE
 *     after EndTask2
 *   - End-to-end MD5 and SHA-1 digests across 0, 1, 15, 16, 63, 64, 65, 128,
 *     and multi-chunk payloads compared against cellMd5Digest / cellSha1Digest
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/hash/libhash.h>
#include <cell/hash/libmd5.h>
#include <cell/hash/libsha1.h>

#include "spurs_hash_proto.h"
#include "spurs_teardown.h"

/* ---- Mock SPURS types & constants ---- */

#ifndef CELL_OK
#define CELL_OK 0
#endif

#define CELL_SPURS_TASK_ERROR_BUSY      ((int)0x8041090au)
#define CELL_SPURS_TASK_ERROR_INVAL     ((int)0x80410902u)
#define CELL_SPURS_TASK_ERROR_STAT      ((int)0x80410907u)

#define CELL_SPURS_QUEUE_ALIGN          128
#define CELL_SPURS_EVENT_FLAG_ALIGN     128
#define CELL_SPURS_TASK_CONTEXT_ALIGN   128
#define CELL_SPURS_TASK_CONTEXT_SIZE_ALL 4096u
#define CELL_SPURS_TASK_TOP_MASK        0x03ffffffu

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

static int g_fails = 0;

/* ---- Allocation tracker with aligned blocks + fault injection ---- */

#define MAX_ALLOCS 128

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

/* ---- Mock SPURS runtime + simulated SPU worker ---- */

static const unsigned char mock_md5_elf[16]  = { 'M', 'D', '5', 0 };
static const unsigned char mock_sha1_elf[16] = { 'S', 'H', 'A', '1' };

static int g_fail_q_init        = 0;
static int g_fail_q_attach      = 0;
static int g_fail_ev_init       = 0;
static int g_fail_ev_attach     = 0;
static int g_fail_task_create   = 0;
static int g_fail_q_push        = 0;
static int g_fail_join          = 0;
static int g_fail_ev_detach     = 0;
static int g_fail_q_detach      = 0;
static int g_mock_exit_code     = 0;
static int g_auto_drain_on_push = 1;
static int g_live_attached_q    = 0;
static int g_live_attached_ev   = 0;
static int g_finish_push_calls  = 0;
static int g_join_calls         = 0;
static int g_ev_detach_calls    = 0;
static int g_q_detach_calls     = 0;

typedef struct MockTask {
	int              active;
	int              is_sha1;
	uint64_t         cfg_ea;
	CellMd5WorkArea  md5_w;
	CellSha1WorkArea sha1_w;
	int              finished;
} MockTask;

static MockTask g_task;

static void mock_reset_faults(void)
{
	g_fail_alloc_at      = -1;
	g_alloc_seq          = 0;
	g_fail_q_init        = 0;
	g_fail_q_attach      = 0;
	g_fail_ev_init       = 0;
	g_fail_ev_attach     = 0;
	g_fail_task_create   = 0;
	g_fail_q_push        = 0;
	g_fail_join          = 0;
	g_fail_ev_detach     = 0;
	g_fail_q_detach      = 0;
	g_mock_exit_code     = 0;
	g_auto_drain_on_push = 1;
	g_finish_push_calls  = 0;
	g_join_calls         = 0;
	g_ev_detach_calls    = 0;
	g_q_detach_calls     = 0;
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
	if (g_fail_ev_init)
		return CELL_SPURS_TASK_ERROR_INVAL;
	memset(ev, 0, sizeof(*ev));
	ev->clear_mode = mode;
	ev->dir        = dir;
	return CELL_OK;
}

static int cellSpursEventFlagAttachLv2EventQueue(CellSpursEventFlag *ev)
{
	if (g_fail_ev_attach)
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

static void mock_spu_drain_queue(void);

static int cellSpursQueuePush(CellSpursQueue *q, const void *entry)
{
	if (g_fail_q_push)
		return CELL_SPURS_TASK_ERROR_STAT;
	if (q->count >= q->depth)
		mock_spu_drain_queue();
	if (q->count >= q->depth)
		return CELL_SPURS_TASK_ERROR_BUSY;
	unsigned int slot = (q->head + q->count) % q->depth;
	memcpy(q->buf + slot * q->entry_size, entry, q->entry_size);
	++q->count;
	if (((const ps3tc_hash_cmd *)entry)->cmd == PS3TC_HASH_CMD_FINISH)
		++g_finish_push_calls;
	if (g_auto_drain_on_push)
		mock_spu_drain_queue();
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
	if (((const ps3tc_hash_cmd *)entry)->cmd == PS3TC_HASH_CMD_FINISH)
		++g_finish_push_calls;
	if (g_auto_drain_on_push)
		mock_spu_drain_queue();
	return CELL_OK;
}

static int cellSpursEventFlagWait(CellSpursEventFlag *ev, uint16_t *bits,
                                  CellSpursEventFlagWaitMode mode)
{
	mock_spu_drain_queue();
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
	if (g_fail_task_create)
		return CELL_SPURS_TASK_ERROR_STAT;
	memset(&g_task, 0, sizeof(g_task));
	g_task.active  = 1;
	g_task.is_sha1 = (eaElf == mock_sha1_elf) ? 1 : 0;
	g_task.cfg_ea  = arg->u64[0];
	if (g_task.is_sha1)
		cellSha1BlockInit(&g_task.sha1_w);
	else
		cellMd5BlockInit(&g_task.md5_w);
	*tid = 7u;
	return CELL_OK;
}

static int cellSpursJoinTask2(CellSpursTaskset2 *ts, CellSpursTaskId tid,
                              int *exit_code)
{
	(void)ts;
	(void)tid;
	++g_join_calls;
	if (!g_task.active) {
		printf("FAIL: cellSpursJoinTask2 called on inactive/already-joined task\n");
		++g_fails;
		return CELL_SPURS_TASK_ERROR_STAT;
	}
	if (g_fail_join)
		return CELL_SPURS_TASK_ERROR_STAT;
	mock_spu_drain_queue();
	g_task.active = 0;
	if (exit_code != NULL)
		*exit_code = g_mock_exit_code;
	return CELL_OK;
}

/* ---- Include the real PPU wrapper under test ---- */

#define PS3TC_HASH_SPURS_HOST_TEST 1
#define PS3TC_HASH_SPURS_MEMALIGN(a, s) mock_memalign((a), (s))
#define PS3TC_HASH_SPURS_FREE(p)        mock_free(p)
#include "spurs_hash_ppu.h"

typedef ps3tc_spurs_hash_inst CellMd5SpuInstance;
typedef ps3tc_spurs_hash_inst CellSha1SpuInstance;

PS3TC_DEFINE_SPURS_HASH_SINGLE(Md5,  CellMd5SpuInstance,  mock_md5_elf,  "hash_md5")
PS3TC_DEFINE_SPURS_HASH_SINGLE(Sha1, CellSha1SpuInstance, mock_sha1_elf, "hash_sha1")

/* Simulated SPU task draining the mock PPU2SPU queue using the exact protocol
 * from spurs_hash_proto.h (including chunked dma_buf_size streaming). */
static void mock_spu_drain_queue(void)
{
	if (!g_task.active)
		return;
	const ps3tc_hash_spu_cfg *cfg =
	    (const ps3tc_hash_spu_cfg *)(uintptr_t)g_task.cfg_ea;
	CellSpursQueue *q = (CellSpursQueue *)(uintptr_t)cfg->ea_queue;
	CellSpursEventFlag *ev = (CellSpursEventFlag *)(uintptr_t)cfg->ea_event;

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
				if (g_task.is_sha1)
					cellSha1BlockUpdate(&g_task.sha1_w, p, n);
				else
					cellMd5BlockUpdate(&g_task.md5_w, p, n);
				p   += n;
				rem -= n;
			}
			if (cmd.flag != 0u)
				ev->bits = (uint16_t)(ev->bits | cmd.flag);
		} else if (cmd.cmd == PS3TC_HASH_CMD_FINISH) {
			unsigned char *out = (unsigned char *)(uintptr_t)cmd.ea;
			if (g_task.is_sha1)
				cellSha1BlockResult(&g_task.sha1_w, out);
			else
				cellMd5BlockResult(&g_task.md5_w, out);
			g_task.finished = 1;
			break;
		}
	}
}

/* ---- Assertion helpers ---- */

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

/* ---- Test cases: validation, F1 finish binding, F2 detach retries ---- */

static void test_validation_and_faults(void)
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

	/* CreateTask2 argument validation */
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
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, -2, 0),
	             (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED, "CreateTask2 negative depth");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "no leaks after validation failures");

	/* OOM at every single internal allocation (0..4 when queue==NULL && event==NULL) */
	for (int fail_idx = 0; fail_idx < 5; ++fail_idx) {
		mock_reset_faults();
		g_fail_alloc_at = fail_idx;
		check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
		             (int)CELL_ERROR_HASH_INVALID_NOMEM, "CreateTask2 OOM unwind");
		check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
		      "no leaks after OOM");
	}

	/* Queue/EventFlag/Task creation failure unwind (detaches succeed) */
	mock_reset_faults(); g_fail_q_init = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED, "QueueInitialize fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0, "unwind after q_init fail");

	mock_reset_faults(); g_fail_q_attach = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_QUEUE_CREATE_FAILED, "QueueAttach fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0, "unwind after q_attach fail");

	mock_reset_faults(); g_fail_ev_init = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED, "EventFlagInitialize fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "unwind after ev_init fail");

	mock_reset_faults(); g_fail_ev_attach = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED, "EventFlagAttach fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "unwind after ev_attach fail");

	mock_reset_faults(); g_fail_task_create = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, aligned_q, aligned_ev, 4, 2048),
	             (int)CELL_ERROR_HASH_TASK_CREATE_FAILED, "CreateTask2 fail");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "unwind after task_create fail");

	/* F2: Partial CreateTask2 unwind where Queue detach fails (only queue was attached) */
	mock_reset_faults();
	g_fail_ev_attach = 1;
	g_fail_q_detach  = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_FLAG_CREATE_FAILED, "partial create unwind q_detach fail");
	check(g_live_attached_q == 1 && g_live_attached_ev == 0 && g_live_allocs > 0,
	      "partial create unwind keeps q attached and backing live");
	check_eq_int(cellMd5SpuProcessData(&inst, aligned_buf, 16, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "ProcessData rejected during CLEANUP");
	check_eq_int(cellMd5SpuCheckStatus(&inst, 1, 0),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "CheckStatus rejected during CLEANUP");
	/* Retry while q_detach still fails keeps resources live and never joins */
	check_eq_int(cellMd5SpuEndTask2(&inst, 0u),
	             CELL_SPURS_TASK_ERROR_STAT, "CLEANUP retry still fails while q_detach fails");
	check(g_live_attached_q == 1 && g_live_allocs > 0 && g_join_calls == 0,
	      "CLEANUP failed retry preserves backing and never joins");
	/* Restore q_detach -> retry finishes cleanup cleanly with zero leaks */
	g_fail_q_detach = 0;
	check_eq_int(cellMd5SpuEndTask2(&inst, 0u), CELL_OK, "CLEANUP retry succeeds");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0 &&
	      g_join_calls == 0 && g_ev_detach_calls == 0,
	      "zero leaks and no spurious join/ev_detach after partial create unwind retry");
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "EndTask2 after CLEANUP done");

	/* F2: Partial CreateTask2 unwind where BOTH attached, ev detaches, q detach fails */
	mock_reset_faults();
	g_fail_task_create = 1;
	g_fail_q_detach    = 1;
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 4, 0),
	             (int)CELL_ERROR_HASH_TASK_CREATE_FAILED, "create task fail with q_detach fail");
	check(g_live_attached_ev == 0 && g_live_attached_q == 1 && g_live_allocs > 0,
	      "ev detached cleanly while q + backing kept live");
	int ev_det_before = g_ev_detach_calls;
	g_fail_q_detach = 0;
	check_eq_int(cellMd5SpuEndTask2(&inst, 0u), CELL_OK, "partial create unwind retry detaches q only");
	check(g_ev_detach_calls == ev_det_before && g_join_calls == 0 &&
	      g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "retry does not double-detach ev, does not join, zero leaks");

	/* ProcessData / CheckStatus / EndTask2 NULL, alignment, and state checks */
	mock_reset_faults();
	check_eq_int(cellMd5SpuCreateTask2(&inst, &ts, NULL, NULL, 2, 0), CELL_OK, "create valid");
	check_eq_int(cellMd5SpuProcessData(NULL, aligned_buf, 16, 1, 1),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "ProcessData NULL inst");
	check_eq_int(cellMd5SpuProcessData(&inst, 0u, 16, 1, 1),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "ProcessData data==0");
	check_eq_int(cellMd5SpuProcessData(&inst, aligned_buf + 1u, 16, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_ALIGN, "ProcessData unaligned data");
	check_eq_int(cellMd5SpuCheckStatus(NULL, 1, 0),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "CheckStatus NULL inst");
	check_eq_int(cellMd5SpuEndTask2(NULL, aligned_buf),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "EndTask2 NULL inst");
	check_eq_int(cellMd5SpuEndTask2(&inst, 0u),
	             (int)CELL_ERROR_HASH_NULL_POINTER, "EndTask2 hash==0");
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf + 4u),
	             (int)CELL_ERROR_HASH_INVALID_ALIGN, "EndTask2 unaligned hash");

	/* Non-blocking queue full (wait=0) and event not ready (wait=0) */
	g_auto_drain_on_push = 0;
	memcpy(msg_buf, "hello spurs!", 12);
	cellMd5Digest(msg_buf, 12, want_md5);
	check_eq_int(cellMd5SpuProcessData(&inst, (uint64_t)(uintptr_t)msg_buf, 6u, 1u << 0, 0),
	             CELL_OK, "TryPush slot 0");
	check_eq_int(cellMd5SpuProcessData(&inst, (uint64_t)(uintptr_t)(msg_buf + 16), 0u, 1u << 1, 0),
	             CELL_OK, "TryPush slot 1");
	check_eq_int(cellMd5SpuProcessData(&inst, aligned_buf, 16, 1u << 2, 0),
	             CELL_SPURS_TASK_ERROR_BUSY, "TryPush full -> BUSY");
	check_eq_int(cellMd5SpuCheckStatus(&inst, 1u << 0, 0),
	             CELL_SPURS_TASK_ERROR_BUSY, "CheckStatus(wait=0) before drain -> BUSY");
	check_eq_int(cellMd5SpuCheckStatus(&inst, (1u << 0) | (1u << 1), 1),
	             CELL_OK, "CheckStatus(wait=1) drains and sees both bits");
	check_eq_int(cellMd5SpuCheckStatus(&inst, 1u << 0, 0),
	             CELL_SPURS_TASK_ERROR_BUSY, "CheckStatus auto-cleared bit 0");

	/* Feed the remaining 6 bytes (non-drained) so queued data stays live through failed Join */
	memcpy(msg_buf + 16, msg_buf + 6, 6);
	check_eq_int(cellMd5SpuProcessData(&inst, (uint64_t)(uintptr_t)(msg_buf + 16), 6u, 1u << 3, 0),
	             CELL_OK, "TryPush remaining 6 bytes");

	/* QueuePush failure in EndTask2 must NOT free resources prematurely */
	g_fail_q_push = 1;
	int live_before = g_live_allocs;
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf),
	             CELL_SPURS_TASK_ERROR_STAT, "EndTask2 QueuePush failure");
	check(g_live_allocs == live_before && g_finish_push_calls == 0,
	      "EndTask2 retains memory on QueuePush failure");
	g_fail_q_push = 0;

	/* F1: Disable auto-drain, fail Join, End(A), restore Join, reject End(B),
	 * then retry End(A) with QueuePush faulted (exactly one FINISH push). */
	memset(buf_a, 0xAA, 32);
	memset(buf_b, 0xEE, 32);
	g_fail_join = 1;
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf),
	             CELL_SPURS_TASK_ERROR_STAT, "EndTask2(A) JoinTask2 failure");
	check(g_live_allocs == live_before && g_finish_push_calls == 1,
	      "EndTask2(A) pushed FINISH once and retained memory");
	check_eq_int(cellMd5SpuProcessData(&inst, aligned_buf, 16, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "ProcessData rejected during ENDING");
	check_eq_int(cellMd5SpuCheckStatus(&inst, 1, 0),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "CheckStatus rejected during ENDING");

	g_fail_join = 0;
	int joins_before = g_join_calls;
	/* Changed destination B must be rejected without pushing or joining or touching B */
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf_b),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "EndTask2(B) rejected on retry");
	check(g_finish_push_calls == 1 && g_join_calls == joins_before &&
	      g_live_allocs == live_before,
	      "EndTask2(B) pushed nothing, did not join, preserved state");
	{
		int b_untouched = 1;
		for (int i = 0; i < 32; ++i) {
			if (buf_b[i] != 0xEE) b_untouched = 0;
		}
		check(b_untouched, "EndTask2(B) left B untouched");
	}

	/* Retry EndTask2(A) with QueuePush faulted proves exactly one FINISH push */
	g_fail_q_push = 1;
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf), CELL_OK,
	             "EndTask2(A) retry joins without re-pushing");
	g_fail_q_push = 0;
	check(g_finish_push_calls == 1, "exactly one FINISH command pushed");
	check(memcmp(buf_a, want_md5, CELL_MD5_DIGEST_SIZE) == 0,
	      "EndTask2(A) wrote exact MD5 digest into A");
	check(buf_a[CELL_MD5_DIGEST_SIZE] == 0xAA && buf_b[0] == 0xEE,
	      "EndTask2(A) preserved canary in A and left B untouched");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "zero leaks after clean EndTask2");

	/* Calls after EndTask2 return INVALID_STATE */
	check_eq_int(cellMd5SpuProcessData(&inst, aligned_buf, 16, 1, 1),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "ProcessData after EndTask2");
	check_eq_int(cellMd5SpuCheckStatus(&inst, 1, 0),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "CheckStatus after EndTask2");
	check_eq_int(cellMd5SpuEndTask2(&inst, aligned_buf),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "double EndTask2");

	/* Non-zero SPU exit code surfaced cleanly when detaches succeed */
	mock_reset_faults();
	check_eq_int(cellSha1SpuCreateTask2(&inst, &ts, NULL, NULL, 2, 16384), CELL_OK, "sha1 create");
	g_mock_exit_code = -42;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf), -42, "EndTask2 surfaces task exit code");
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "zero leaks on non-zero exit code");

	/* F2: EndTask2 ev_detach fails (q_detach succeeds) -> keeps state/backing,
	 * retry detaches ev ONLY, never rejoins, never double-detaches q -> 0 leaks. */
	mock_reset_faults();
	check_eq_int(cellSha1SpuCreateTask2(&inst, &ts, NULL, NULL, 2, 64), CELL_OK, "sha1 create 2");
	g_fail_ev_detach = 1;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf),
	             CELL_SPURS_TASK_ERROR_STAT, "EndTask2 ev_detach failure");
	check(g_live_attached_ev == 1 && g_live_attached_q == 0 && g_live_allocs > 0 &&
	      g_join_calls == 1,
	      "ev_detach failure keeps ev attached + backing live, q already detached");
	/* Changed destination still rejected during detach retry */
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf_b),
	             (int)CELL_ERROR_HASH_INVALID_STATE, "EndTask2(B) rejected during detach retry");
	int q_det_before = g_q_detach_calls;
	g_fail_ev_detach = 0;
	g_fail_q_push    = 1;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf), CELL_OK,
	             "EndTask2 retry completes ev_detach");
	g_fail_q_push = 0;
	check(g_join_calls == 1 && g_q_detach_calls == q_det_before &&
	      g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "EndTask2 detach retry never rejoined, never double-detached q, zero leaks");

	/* F2: EndTask2 BOTH detaches fail with non-zero task exit code ->
	 * retry 1 detaches q (still fails on ev), retry 2 detaches ev and surfaces exit code */
	mock_reset_faults();
	check_eq_int(cellSha1SpuCreateTask2(&inst, &ts, NULL, NULL, 2, 64), CELL_OK, "sha1 create 3");
	g_mock_exit_code = -77;
	g_fail_ev_detach = 1;
	g_fail_q_detach  = 1;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf),
	             CELL_SPURS_TASK_ERROR_STAT, "EndTask2 both detaches fail");
	check(g_live_attached_ev == 1 && g_live_attached_q == 1 && g_live_allocs > 0 &&
	      g_join_calls == 1,
	      "both detaches still attached and backing live");
	g_fail_q_detach = 0;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf),
	             CELL_SPURS_TASK_ERROR_STAT, "EndTask2 retry 1 detaches q, ev still fails");
	check(g_live_attached_ev == 1 && g_live_attached_q == 0 && g_live_allocs > 0 &&
	      g_join_calls == 1,
	      "retry 1 detached q only, never rejoined");
	q_det_before = g_q_detach_calls;
	g_fail_ev_detach = 0;
	check_eq_int(cellSha1SpuEndTask2(&inst, aligned_buf), -77,
	             "EndTask2 retry 2 finishes ev_detach and returns saved exit_code");
	check(g_join_calls == 1 && g_q_detach_calls == q_det_before &&
	      g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "retry 2 zero leaks, single join, no double detach");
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
	g_fail_task_create = (idx == 0) ? 1 : 0;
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
	/* 1. Case runner continues after clean CASE_FAIL, stops immediately after CASE_UNJOINED */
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
		      "run_cases stops immediately after EndTask2 failure (no buffer reuse)");
	}

	/* 2. Validation-error cleanup checks EndTask2 rc and counts unjoined */
	{
		int ok_rc = 0;
		int bad_rc = -9;
		int out_rc = 0;
		check_eq_int((int)spurs_hash_end_validation_task(1, fake_end_rc_cb, &ok_rc, &out_rc),
		             (int)SPURS_HASH_CASE_FAIL, "validation fail + cleanup ok -> CASE_FAIL");
		check_eq_int(out_rc, 0, "validation cleanup ok out_rc");

		check_eq_int((int)spurs_hash_end_validation_task(1, fake_end_rc_cb, &bad_rc, &out_rc),
		             (int)SPURS_HASH_CASE_UNJOINED, "validation fail + cleanup fail -> UNJOINED");
		check_eq_int(out_rc, -9, "validation cleanup fail out_rc");

		check_eq_int((int)spurs_hash_end_validation_task(0, fake_end_rc_cb, &bad_rc, &out_rc),
		             (int)SPURS_HASH_CASE_UNJOINED, "validation ok + cleanup fail -> UNJOINED");
		check_eq_int((int)spurs_hash_end_validation_task(0, fake_end_rc_cb, &ok_rc, &out_rc),
		             (int)SPURS_HASH_CASE_OK, "validation ok + cleanup ok -> OK");
	}

	/* 3. Teardown happy path: S -> J -> f -> F -> d -> P */
	{
		FakeTdCtx ctx;
		SpursHashTeardownResult res;
		memset(&ctx, 0, sizeof(ctx));
		spurs_hash_teardown(&kFakeTdOps, &ctx, 0, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == 0 && strcmp(ctx.order, "SJfFdP") == 0 &&
		      res.shutdown_called && res.join_called && res.ts2_freed &&
		      res.finalize_called && res.spurs_deleted && res.spu_printf_finalized,
		      "teardown happy path order SJfFdP");
	}

	/* 4. Teardown with unjoined tasks: skip all SPURS ops, only spu_printf_fin */
	{
		FakeTdCtx ctx;
		SpursHashTeardownResult res;
		memset(&ctx, 0, sizeof(ctx));
		spurs_hash_teardown(&kFakeTdOps, &ctx, 1, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == 0 && strcmp(ctx.order, "P") == 0 &&
		      !res.shutdown_called && !res.join_called && !res.ts2_freed &&
		      !res.finalize_called && !res.spurs_deleted && res.spu_printf_finalized,
		      "teardown skips SPURS ops when unjoined_tasks > 0");
	}

	/* 5. Teardown shutdown fails: NO join, NO free ts2, NO finalize, NO delete spurs */
	{
		FakeTdCtx ctx;
		SpursHashTeardownResult res;
		memset(&ctx, 0, sizeof(ctx));
		ctx.fail_shutdown = -11;
		spurs_hash_teardown(&kFakeTdOps, &ctx, 0, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == -11 && strcmp(ctx.order, "SP") == 0 &&
		      res.shutdown_called && !res.join_called && !res.ts2_freed &&
		      !res.finalize_called && !res.spurs_deleted && res.spu_printf_finalized,
		      "teardown failed shutdown skips join/free/finalize/delete");
	}

	/* 6. Teardown join fails: NO free ts2, NO finalize, NO delete spurs */
	{
		FakeTdCtx ctx;
		SpursHashTeardownResult res;
		memset(&ctx, 0, sizeof(ctx));
		ctx.fail_join = -12;
		spurs_hash_teardown(&kFakeTdOps, &ctx, 0, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == -12 && strcmp(ctx.order, "SJP") == 0 &&
		      res.shutdown_called && res.join_called && !res.ts2_freed &&
		      !res.finalize_called && !res.spurs_deleted && res.spu_printf_finalized,
		      "teardown failed join skips free/finalize/delete");
	}

	/* 7. Teardown finalize fails: ts2 WAS freed, NO delete spurs */
	{
		FakeTdCtx ctx;
		SpursHashTeardownResult res;
		memset(&ctx, 0, sizeof(ctx));
		ctx.fail_finalize = -13;
		spurs_hash_teardown(&kFakeTdOps, &ctx, 0, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == -13 && strcmp(ctx.order, "SJfFP") == 0 &&
		      res.shutdown_called && res.join_called && res.ts2_freed &&
		      res.finalize_called && !res.spurs_deleted && res.spu_printf_finalized,
		      "teardown failed finalize frees ts2 but skips delete spurs");
	}

	/* 8. Early-exit finalize_spurs_only: delete spurs ONLY if finalize succeeds */
	{
		FakeTdCtx ctx;
		SpursHashTeardownResult res;
		memset(&ctx, 0, sizeof(ctx));
		ctx.fail_finalize = -14;
		spurs_hash_finalize_spurs_only(&kFakeTdOps, &ctx, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == -14 && strcmp(ctx.order, "FP") == 0 &&
		      res.finalize_called && !res.spurs_deleted && res.spu_printf_finalized,
		      "finalize_spurs_only skips delete on finalize failure");

		memset(&ctx, 0, sizeof(ctx));
		spurs_hash_finalize_spurs_only(&kFakeTdOps, &ctx, &res);
		ctx.order[ctx.order_len] = '\0';
		check(res.rc == 0 && strcmp(ctx.order, "FdP") == 0 &&
		      res.finalize_called && res.spurs_deleted && res.spu_printf_finalized,
		      "finalize_spurs_only deletes spurs on finalize success");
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
}

/* ---- Test cases: end-to-end digests ---- */

static void test_end_to_end_digests(void)
{
	static const unsigned int lengths[] = { 0, 1, 15, 16, 17, 55, 56, 63, 64, 65, 128, 4097, 20000 };
	static const int dma_sizes[] = { 0, 16, 64, 16384 };
	CellSpursTaskset2 ts;
	unsigned char *msg = (unsigned char *)mock_memalign(128u, 20480u);
	unsigned char *chunk = (unsigned char *)mock_memalign(128u, 4096u);
	unsigned char *got = (unsigned char *)mock_memalign(128u, 64u);
	unsigned char raw_q[sizeof(CellSpursQueue) + 256];
	unsigned char raw_ev[sizeof(CellSpursEventFlag) + 256];
	CellSpursQueue *caller_q      = (CellSpursQueue *)(((uintptr_t)raw_q  + 127u) & ~(uintptr_t)127u);
	CellSpursEventFlag *caller_ev = (CellSpursEventFlag *)(((uintptr_t)raw_ev + 127u) & ~(uintptr_t)127u);
	unsigned char want_md5[CELL_MD5_DIGEST_SIZE];
	unsigned char want_sha1[CELL_SHA1_DIGEST_SIZE];
	uint32_t x = 0x12345678u;

	for (unsigned int i = 0; i < 20480u; ++i) {
		x = x * 1103515245u + 12345u;
		msg[i] = (unsigned char)(x >> 16);
	}

	mock_reset_faults();

	for (size_t li = 0; li < sizeof(lengths) / sizeof(lengths[0]); ++li) {
		unsigned int len = lengths[li];
		int dma_sz = dma_sizes[li % (sizeof(dma_sizes) / sizeof(dma_sizes[0]))];
		int use_caller = (li & 1u) != 0u;
		CellMd5SpuInstance md5;
		CellSha1SpuInstance sha1;

		/* MD5 single-shot + multi-chunk */
		cellMd5Digest(msg, len, want_md5);
		memset(got, 0xCC, 64u);
		check_eq_int(cellMd5SpuCreateTask2(&md5, &ts,
		                                   use_caller ? caller_q : NULL,
		                                   use_caller ? caller_ev : NULL,
		                                   4, dma_sz),
		             CELL_OK, "md5 CreateTask2");
		if (len == 0u) {
			check_eq_int(cellMd5SpuProcessData(&md5, (uint64_t)(uintptr_t)msg, 0u, 1u, 1),
			             CELL_OK, "md5 0-byte chunk");
			check_eq_int(cellMd5SpuCheckStatus(&md5, 1u, 1), CELL_OK, "md5 0-byte status");
		} else {
			unsigned int off = 0u;
			unsigned int step = 1u;
			while (off < len) {
				unsigned int n = len - off;
				if (n > step) n = step;
				if (n > 4096u) n = 4096u;
				memcpy(chunk, msg + off, n);
				check_eq_int(cellMd5SpuProcessData(&md5, (uint64_t)(uintptr_t)chunk, n, 1u, 1),
				             CELL_OK, "md5 ProcessData");
				check_eq_int(cellMd5SpuCheckStatus(&md5, 1u, 1), CELL_OK, "md5 CheckStatus");
				off += n;
				step = (step * 3u + 13u) % 1024u + 1u;
			}
		}
		check_eq_int(cellMd5SpuEndTask2(&md5, (uint64_t)(uintptr_t)got), CELL_OK, "md5 EndTask2");
		check(memcmp(got, want_md5, CELL_MD5_DIGEST_SIZE) == 0, "md5 digest matches PPU");
		check(got[CELL_MD5_DIGEST_SIZE] == 0xCC, "md5 digest did not clobber past 16B");

		/* SHA-1 single-shot + multi-chunk */
		cellSha1Digest(msg, len, want_sha1);
		memset(got, 0xCC, 64u);
		check_eq_int(cellSha1SpuCreateTask2(&sha1, &ts,
		                                    use_caller ? caller_q : NULL,
		                                    use_caller ? caller_ev : NULL,
		                                    4, dma_sz),
		             CELL_OK, "sha1 CreateTask2");
		if (len == 0u) {
			check_eq_int(cellSha1SpuProcessData(&sha1, (uint64_t)(uintptr_t)msg, 0u, 2u, 1),
			             CELL_OK, "sha1 0-byte chunk");
			check_eq_int(cellSha1SpuCheckStatus(&sha1, 2u, 1), CELL_OK, "sha1 0-byte status");
		} else {
			unsigned int off = 0u;
			unsigned int step = 7u;
			while (off < len) {
				unsigned int n = len - off;
				if (n > step) n = step;
				if (n > 4096u) n = 4096u;
				memcpy(chunk, msg + off, n);
				check_eq_int(cellSha1SpuProcessData(&sha1, (uint64_t)(uintptr_t)chunk, n, 2u, 1),
				             CELL_OK, "sha1 ProcessData");
				check_eq_int(cellSha1SpuCheckStatus(&sha1, 2u, 1), CELL_OK, "sha1 CheckStatus");
				off += n;
				step = (step * 5u + 17u) % 1024u + 1u;
			}
		}
		check_eq_int(cellSha1SpuEndTask2(&sha1, (uint64_t)(uintptr_t)got), CELL_OK, "sha1 EndTask2");
		check(memcmp(got, want_sha1, CELL_SHA1_DIGEST_SIZE) == 0, "sha1 digest matches PPU");
		check(got[CELL_SHA1_DIGEST_SIZE] == 0xCC, "sha1 digest did not clobber past 20B");
	}

	mock_free(got);
	mock_free(chunk);
	mock_free(msg);
	check(g_live_allocs == 0 && g_live_attached_q == 0 && g_live_attached_ev == 0,
	      "zero leaks after digest suite");
}

int main(void)
{
	test_validation_and_faults();
	test_sample_teardown();
	test_end_to_end_digests();

	if (g_fails != 0) {
		printf("hash-spurs-test: FAIL (%d failures)\n", g_fails);
		return 1;
	}
	printf("hash-spurs-test: OK\n");
	return 0;
}
