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
 * Local store: 128 KiB staging + 18 KiB voices + 16 KiB period + code. */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#ifdef MS_WORKER_SPURS
#include <cell/spurs/spu_task.h>
#else
#include <sys/spu_thread.h>
#endif
#include "ms_job.h"   /* through -I. so the depfile names ./ms_job.h, which make matches */

#define TAG 1u
#define DMA_MAX 16384u

static ms_job job __attribute__((aligned(128)));
static ms_voice voices[MS_JOB_MAX_VOICES] __attribute__((aligned(128)));
static uint8_t stage[MS_JOB_STAGE_BYTES] __attribute__((aligned(128)));
static float period[MS_PERIOD_FRAMES * MS_CHANNELS] __attribute__((aligned(128)));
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
		const uint32_t count = job.count <= MS_JOB_MAX_VOICES ? job.count : MS_JOB_MAX_VOICES;
		const uint32_t staged = job.staging_bytes <= MS_JOB_STAGE_BYTES ? job.staging_bytes : MS_JOB_STAGE_BYTES;
		const uint32_t frames = job.frames <= MS_PERIOD_FRAMES ? job.frames : MS_PERIOD_FRAMES;
		if (count) dma(0, voices, job.voices_ea, count * (uint32_t)sizeof(ms_voice));
		if (count && staged) dma(0, stage, job.staging_ea, staged);
		dma_wait();
		ms_render_period(voices, count, stage, period, frames, job.accumulate != 0);
		if (job.final) {
			if (job.block_ea[0] && job.block_ea[1]) {
				dma(1, period, job.block_ea[0], MS_JOB_PERIOD_BYTES / 2u);
				dma(1, (uint8_t *)period + MS_JOB_PERIOD_BYTES / 2u, job.block_ea[1], MS_JOB_PERIOD_BYTES / 2u);
			} else {
				dma(1, period, job.period_ea, MS_JOB_PERIOD_BYTES);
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
