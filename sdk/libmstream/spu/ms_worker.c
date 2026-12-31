/* libmstream SPU worker: renders the batches the PPU plans (see ../ms_job.h).
 *
 * Built twice from this file: as an SPU thread (the default; woken through its
 * inbound mailbox, started with the job record's effective address as its
 * first argument) and, with -DMS_WORKER_SPURS, as a SPURS task (woken with
 * cellSpursWaitSignal; the record's address is argTask.u64[0]).
 *
 * Each wake-up DMAs the job record.  MS_JOB_CMD_RUN is one batch: DMA the
 * voices and the staging bytes in, render them into the period kept in local
 * store (cleared on the first batch, added to after), and on the final batch
 * DMA the period out.  Completion is the job's seq written to the PPU's
 * ms_done record.  MS_JOB_CMD_QUIT ends the worker.
 *
 * With -DMS_FX_WORKER it is the worker with effects (../ms_fx.h): built both ways too, and
 * started only when the application asked for effect pages.  The effects are programs that
 * lie in `pages` and are called there.
 *
 * Local store: 132 KiB staging + 21 KiB voices + 16 KiB period + code; with effects 84 KiB pages,
 * 64 KiB for the effects' own use, shared with the block that is being mixed, and 58 KiB of
 * other blocks (ms_fx_render.c). */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#ifdef MS_WORKER_SPURS
#include <cell/spurs/spu_task.h>
#else
#include <sys/spu_thread.h>
#endif
#include "ms_adpcm.h"
#include "ms_resample.h"   /* MS_RUN_SPARE */
#include "ms_job.h"   /* through -I. so the depfile names ./ms_job.h, which make matches */
#ifdef MS_FX_WORKER
#include <stddef.h>
#include <cell/mstream_effect.h>
#include "ms_fx.h"
/* what effects are compiled against is what the renderer calls them with */
#define SAME(field) (offsetof(ms_fx_info, field) == offsetof(CellMSEffectInfo, field))
_Static_assert(sizeof(ms_fx_info) == sizeof(CellMSEffectInfo) && SAME(call) && SAME(in_mask) && SAME(out_mask) && SAME(state) && SAME(samples), "effect info");
_Static_assert(sizeof(ms_fx_plug) == sizeof(CellMSEffect) && offsetof(ms_fx_plug, apply) == offsetof(CellMSEffect, apply) &&
               offsetof(ms_fx_plug, domain) == offsetof(CellMSEffect, domain), "effect");
_Static_assert(MS_FX_BLOCK == CELL_MS_EFFECT_BLOCK && MS_FX_WORK_BYTES >= CELL_MS_EFFECT_WORK_BYTES && MS_DSP_PARAM_BYTES == CELL_MS_EFFECT_PARAM_BYTES, "effect memory");
#endif

#define TAG 1u
#define DMA_MAX 16384u

static ms_job job __attribute__((aligned(128)));
#ifdef MS_FX_WORKER
#define MAX_VOICES MS_FX_MAX_VOICES
static ms_fx_job fx __attribute__((aligned(128)));
static uint8_t pages[MS_DSP_MAX_PAGES][MS_DSP_PAGE_BYTES] __attribute__((aligned(128)));
#else
#define MAX_VOICES MS_JOB_MAX_VOICES
/* The transfers fill at most MS_JOB_STAGE_BYTES.  A batch may fill all of them, and resample_run reads
 * MS_RUN_SPARE bytes behind the last sample (ms_resample.h): they lie here, never transferred, never used. */
static uint8_t stage[MS_JOB_STAGE_BYTES + MS_RUN_SPARE] __attribute__((aligned(128)));
_Static_assert(MS_JOB_STAGE_BYTES % 16u == 0 && sizeof stage - MS_JOB_STAGE_BYTES >= MS_RUN_SPARE, "room behind a full staging area for the run's loads");
static float period[MS_PERIOD_FRAMES * MS_CHANNELS] __attribute__((aligned(128)));
#endif
static ms_voice voices[MAX_VOICES] __attribute__((aligned(128)));
static ms_done done __attribute__((aligned(128)));

/* Transfers of any 16-byte multiple, split into the 16 KiB the MFC allows. */
static void dma(int put, volatile void *ls, uint64_t ea, uint32_t bytes)
{
	bytes = (bytes + 15u) & ~15u;
	for (uint32_t off = 0; off < bytes; off += DMA_MAX) {
		const uint32_t n = bytes - off < DMA_MAX ? bytes - off : DMA_MAX;
		volatile uint8_t *p = (volatile uint8_t *)ls + off;
		if (put) mfc_put(p, ea + off, n, TAG, 0, 0);
		else mfc_get(p, ea + off, n, TAG, 0, 0);
	}
}

static void dma_wait(void)
{
	mfc_write_tag_mask(1u << TAG);
	mfc_read_tag_status_all();
}

#ifdef MS_FX_WORKER
void ms_fx_get(void *ls, uint64_t ea, uint32_t bytes) { dma(0, ls, ea, bytes); dma_wait(); }
void ms_fx_put(const void *ls, uint64_t ea, uint32_t bytes) { dma(1, (void *)(uintptr_t)ls, ea, bytes); dma_wait(); }

/* The last 8 bytes of the block are the library's: they stay as they are in main memory. */
void ms_fx_put_params(const uint8_t *ls, uint64_t ea)
{
	uint8_t *p = (uint8_t *)(uintptr_t)ls;
	mfc_put(p + 128, ea + 128, 112, TAG, 0, 0);
	mfc_put(p + 240, ea + 240, 8, TAG, 0, 0);
	dma_wait();
}

/* Only what is new is fetched: an effect's own data, in its page, lives as long as the page. */
void ms_fx_pages(const ms_fx_job *j)
{
	static uint32_t epoch[MS_DSP_MAX_PAGES], used[MS_DSP_MAX_PAGES];
	for (uint32_t i = 0; i < j->pages; i++) {
		const ms_fx_page *p = &j->page[i];
		if (p->epoch != epoch[i]) { epoch[i] = p->epoch; used[i] = 0; }
		if (p->used == used[i]) continue;
		dma(0, pages[i] + used[i], j->pages_ea + (uint64_t)i * MS_DSP_PAGE_BYTES + used[i], p->used - used[i]);
		used[i] = p->used;
	}
	dma_wait();
	spu_sync();   /* the new code is not in the instruction buffers yet */
}

void ms_fx_setup(int page, uint32_t entry, ms_fx_plug *plug)
{
	((void (*)(ms_fx_plug *))(uintptr_t)(pages[page] + entry))(plug);
}
#endif

static void wait_for_work(void)
{
#ifdef MS_WORKER_SPURS
	(void)cellSpursWaitSignal();
#else
	(void)spu_read_in_mbox();
#endif
}

static void serve(uint64_t job_ea)
{
	for (;;) {
		wait_for_work();
		dma(0, &job, job_ea, sizeof job);
		dma_wait();
		if (job.cmd != MS_JOB_CMD_RUN) return;
		const uint32_t count = job.count <= MAX_VOICES ? job.count : MAX_VOICES;
#ifdef MS_FX_WORKER
		const float *period = 0;
		dma(0, &fx, job.fx_ea, sizeof fx);
		if (count) dma(0, voices, job.voices_ea, count * (uint32_t)sizeof(ms_voice));
		dma_wait();
		done.alive = ms_fx_render(&fx, voices, count, job.staging_ea, &period, (int)job.batch, (int)job.final);
#else
		const uint32_t staged = job.staging_bytes <= MS_JOB_STAGE_BYTES ? job.staging_bytes : MS_JOB_STAGE_BYTES;
		const uint32_t frames = job.frames <= MS_PERIOD_FRAMES ? job.frames : MS_PERIOD_FRAMES;
		if (count) dma(0, voices, job.voices_ea, count * (uint32_t)sizeof(ms_voice));
		if (count && staged) dma(0, stage, job.staging_ea, staged);
		dma_wait();
		ms_adpcm_batch(voices, count, stage);
		for (uint32_t i = 0; i < count; i++)   /* their histories go back; the PPU reads them after the completion below */
			if (voices[i].adpcm && (!i || voices[i].adpcm != voices[i - 1].adpcm))
				dma(1, stage + MS_ADPCM_AT(&voices[i]), job.staging_ea + MS_ADPCM_AT(&voices[i]), sizeof(((ms_adpcm *)0)->next));
		ms_render_period(voices, count, stage, period, frames, (int)job.batch);
#endif
		if (job.final) {
			if (job.block_ea[0] && job.block_ea[1]) {
				dma(1, (void *)(uintptr_t)period, job.block_ea[0], MS_JOB_PERIOD_BYTES / 2u);
				dma(1, (uint8_t *)(uintptr_t)period + MS_JOB_PERIOD_BYTES / 2u, job.block_ea[1], MS_JOB_PERIOD_BYTES / 2u);
			} else {
				dma(1, (void *)(uintptr_t)period, job.period_ea, MS_JOB_PERIOD_BYTES);
			}
			dma_wait();   /* the period is visible before the completion below */
		}
		done.seq = job.seq;
		mfc_putf(&done, job.done_ea, sizeof done, TAG, 0, 0);   /* fenced: after every earlier put */
		dma_wait();
	}
}

#ifdef MS_WORKER_SPURS
/* The canonical task entry: libspurs_task.a's crt (crt_spurs_task.o)
 * branches here on task start and passes the return value to
 * cellSpursTaskExit.  The legacy cellSpursMain name collides with the
 * archive's own bridge member (spurs_task_main.o), so the worker uses
 * the canonical entry instead. */
int cellSpursTaskMain(qword argTask, uint64_t argTaskset)
{
	(void)argTaskset;
	CellSpursTaskArgument arg;
	*(qword *)&arg = argTask;
	serve(arg.u64[0]);
	return 0;
}
#else
int main(uint64_t job_ea, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	(void)arg2; (void)arg3; (void)arg4;
	serve(job_ea);
	sys_spu_thread_exit(0);
	return 0;
}
#endif
