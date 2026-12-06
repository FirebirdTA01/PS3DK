/*
 * SPU SPURS Task2 body for the hash task libraries (libmd5SPURS, libsha1SPURS).
 *
 * Compiled once per algorithm with -DPS3TC_HASH_ALG_MD5 or
 * -DPS3TC_HASH_ALG_SHA1 and linked against the existing algorithm object
 * (md5.o / sha1.o) plus libspurs_task.a so PPU and SPU share one hash core.
 */

#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <cell/spurs/task.h>
#include <cell/spurs/queue.h>
#include <cell/spurs/event_flag.h>

#include "spurs_hash_proto.h"

#if defined(PS3TC_HASH_ALG_MD5)
#include <cell/hash/libmd5.h>
typedef CellMd5WorkArea ps3tc_spu_work_t;
#define HASH_DIGEST_SIZE  CELL_MD5_DIGEST_SIZE
#define HASH_BLOCK_INIT   cellMd5BlockInit
#define HASH_BLOCK_UPDATE cellMd5BlockUpdate
#define HASH_BLOCK_RESULT cellMd5BlockResult
#elif defined(PS3TC_HASH_ALG_SHA1)
#include <cell/hash/libsha1.h>
typedef CellSha1WorkArea ps3tc_spu_work_t;
#define HASH_DIGEST_SIZE  CELL_SHA1_DIGEST_SIZE
#define HASH_BLOCK_INIT   cellSha1BlockInit
#define HASH_BLOCK_UPDATE cellSha1BlockUpdate
#define HASH_BLOCK_RESULT cellSha1BlockResult
#else
#error "Define PS3TC_HASH_ALG_MD5 or PS3TC_HASH_ALG_SHA1"
#endif

#define TAG_Q    0u
#define TAG_DMA0 1u
#define TAG_DMA1 2u

static ps3tc_hash_spu_cfg g_cfg;
static ps3tc_hash_cmd     g_cmd;
static unsigned char      g_dma_buf[2][PS3TC_HASH_SPU_MAX_DMA_SIZE] __attribute__((aligned(128)));
static unsigned char      g_digest[64] __attribute__((aligned(16)));
static ps3tc_spu_work_t   g_work;

static void dma_wait_tag(unsigned int tag)
{
	mfc_write_tag_mask(1u << tag);
	mfc_read_tag_status_all();
}

/* Fetch len bytes (1..16384) from 16-byte-aligned ea into 16-byte-aligned dst.
 * Any non-16-byte tail is decomposed into naturally aligned 8/4/2/1-byte
 * transfers so the SPU never reads past ea + len. */
static void dma_get_exact(unsigned char *dst, uint64_t ea, unsigned int len,
                          unsigned int tag)
{
	unsigned int full = len & ~15u;
	unsigned int rem  = len & 15u;

	if (full != 0u)
		mfc_get(dst, ea, full, tag, 0, 0);
	if (rem != 0u) {
		uint64_t tea        = ea + full;
		unsigned char *tdst = dst + full;
		if (rem & 8u) { mfc_get(tdst, tea, 8u, tag, 0, 0); tea += 8u; tdst += 8u; }
		if (rem & 4u) { mfc_get(tdst, tea, 4u, tag, 0, 0); tea += 4u; tdst += 4u; }
		if (rem & 2u) { mfc_get(tdst, tea, 2u, tag, 0, 0); tea += 2u; tdst += 2u; }
		if (rem & 1u) { mfc_get(tdst, tea, 1u, tag, 0, 0); }
	}
}

/* Write exact digest length (16B MD5, 20B SHA-1, ...) to 16-byte-aligned ea. */
static void dma_put_exact(uint64_t ea, const unsigned char *src,
                          unsigned int len, unsigned int tag)
{
	unsigned int full = len & ~15u;
	unsigned int rem  = len & 15u;

	if (full != 0u)
		mfc_put((void *)src, ea, full, tag, 0, 0);
	if (rem != 0u) {
		uint64_t tea        = ea + full;
		const unsigned char *tsrc = src + full;
		if (rem & 8u) { mfc_put((void *)tsrc, tea, 8u, tag, 0, 0); tea += 8u; tsrc += 8u; }
		if (rem & 4u) { mfc_put((void *)tsrc, tea, 4u, tag, 0, 0); tea += 4u; tsrc += 4u; }
		if (rem & 2u) { mfc_put((void *)tsrc, tea, 2u, tag, 0, 0); tea += 2u; tsrc += 2u; }
		if (rem & 1u) { mfc_put((void *)tsrc, tea, 1u, tag, 0, 0); }
	}
}

static void process_chunk_ea(uint64_t ea, unsigned int total, unsigned int cap)
{
	unsigned int tags[2] = { TAG_DMA0, TAG_DMA1 };
	unsigned int cur = 0u;
	unsigned int rem = total;
	unsigned int n_cur;

	if (total == 0u)
		return;

	n_cur = (rem > cap) ? cap : rem;
	dma_get_exact(g_dma_buf[0], ea, n_cur, tags[0]);
	ea  += n_cur;
	rem -= n_cur;

	for (;;) {
		unsigned int next = cur ^ 1u;
		unsigned int n_next = 0u;

		dma_wait_tag(tags[cur]);
		if (rem != 0u) {
			n_next = (rem > cap) ? cap : rem;
			dma_get_exact(g_dma_buf[next], ea, n_next, tags[next]);
			ea  += n_next;
			rem -= n_next;
		}
		HASH_BLOCK_UPDATE(&g_work, g_dma_buf[cur], n_cur);
		if (n_next == 0u)
			break;
		cur   = next;
		n_cur = n_next;
	}
}

int cellSpursTaskMain(qword argTask, uint64_t argTaskset)
{
	CellSpursTaskArgument arg;
	unsigned int cap;
	int rc;

	(void)argTaskset;
	*(qword *)&arg = argTask;

	mfc_get(&g_cfg, arg.u64[0], sizeof(g_cfg), TAG_DMA0, 0, 0);
	dma_wait_tag(TAG_DMA0);

	cap = g_cfg.dma_buf_size;
	if (cap == 0u || cap > PS3TC_HASH_SPU_MAX_DMA_SIZE || (cap & 15u) != 0u)
		cap = PS3TC_HASH_SPU_DEFAULT_DMA_SIZE;

	HASH_BLOCK_INIT(&g_work);

	for (;;) {
		rc = cellSpursQueuePopBegin(g_cfg.ea_queue, &g_cmd, TAG_Q);
		if (rc != CELL_OK)
			return rc;
		rc = cellSpursQueuePopEnd(g_cfg.ea_queue, TAG_Q);
		if (rc != CELL_OK)
			return rc;

		if (g_cmd.cmd == PS3TC_HASH_CMD_PROCESS) {
			process_chunk_ea(g_cmd.ea, g_cmd.size, cap);
			if (g_cmd.flag != 0u) {
				rc = cellSpursEventFlagSet(g_cfg.ea_event, g_cmd.flag);
				if (rc != CELL_OK)
					return rc;
			}
		} else if (g_cmd.cmd == PS3TC_HASH_CMD_FINISH) {
			HASH_BLOCK_RESULT(&g_work, g_digest);
			dma_put_exact(g_cmd.ea, g_digest, HASH_DIGEST_SIZE, TAG_DMA0);
			dma_wait_tag(TAG_DMA0);
			return 0;
		} else {
			return -1;
		}
	}
}
