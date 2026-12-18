/* libmstream SPU scheduling, shared by the adapters (see ms_sched.h):
 * cellMSSystemSignalSPU plans each batch of a period on the PPU and has the
 * worker render it, the final batch going straight into the audio ring;
 * cellMSSystemClose stops the worker.
 *
 * SignalSPU waits for the worker to finish the period before it returns.
 * PENDING: overlap the render with the caller (return at once, wait at the next
 * call) once the console timing shows it is worth it.
 *
 * Not compiled with -DMS_PPU_DEV_BACKEND (ms_ppu_dev.c replaces it). */
#ifndef MS_PPU_DEV_BACKEND

#include <stdint.h>
#include <sys/ppu_thread.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_fx_plan.h"
#include "ms_mix.h"
#include "ms_port.h"
#include "ms_sched.h"

ms_job ms_jobrec;
static volatile ms_done ms_donerec;
static ms_voice ms_tvoices[MS_JOB_MAX_VOICES] __attribute__((aligned(128)));
static uint8_t ms_tstage[MS_JOB_STAGE_BYTES] __attribute__((aligned(128)));
static float ms_tperiod[MS_PERIOD_FRAMES * MS_CHANNELS] __attribute__((aligned(128)));
static uint32_t ms_seq;

struct ms_spu_period { float *blk0, *blk1; };

/* Run one batch on the worker and wait for it (an ms_batch_fn).  A failed
 * wake-up returns nonzero at once: nothing will write the completion. */
static int run_batch(void *ctx, uint32_t count, uint32_t staged, int batch, int final)
{
	const struct ms_spu_period *p = ctx;
	ms_jobrec.voices_ea = ms_ea(ms_tvoices);
	ms_jobrec.staging_ea = ms_ea(ms_tstage);
	ms_jobrec.block_ea[0] = ms_ea(p->blk0);
	ms_jobrec.block_ea[1] = ms_ea(p->blk1);
	ms_jobrec.period_ea = ms_ea(ms_tperiod);
	ms_jobrec.done_ea = ms_ea(&ms_donerec);
	ms_jobrec.count = count;
	ms_jobrec.staging_bytes = staged;
	ms_jobrec.frames = MS_PERIOD_FRAMES;
	ms_jobrec.batch = (uint32_t)batch;
	ms_jobrec.final = final ? 1u : 0u;
	ms_jobrec.seq = ++ms_seq;
	ms_jobrec.cmd = MS_JOB_CMD_RUN;
	ms_jobrec.fx_ea = ms_ea(ms_fx_current());
	__sync_synchronize();   /* the record, voices and staging are visible before the worker starts */
	if (ms_sched_wake() != 0) return -1;
	while (ms_donerec.seq != ms_seq)
		sys_ppu_thread_yield();
	__sync_synchronize();   /* read what the worker wrote only after its completion */
	ms_sys.fx_alive = ms_donerec.alive;
	return 0;
}

/* Returns 0 with CELL_MS_ERROR_RESOURCEUNAVAIL when the worker could not be
 * woken: that period is not played (its planned input and queued callbacks
 * stand; see ms_signal_period). */
float *cellMSSystemSignalSPU(void)
{
	ms_set_error(0);
	if (!ms_sys_live || !ms_sched_running()) return 0;
	while (ms_sys.needed_held)   /* measured: no mixing while the needed array is held */
		sys_ppu_thread_yield();
	struct ms_spu_period p = { 0, 0 };
	if (ms_port.bound) ms_port_period_blocks(&p.blk0, &p.blk1);
	if (ms_signal_period(&ms_sys, MS_PERIOD_FRAMES, ms_tvoices, ms_sys.fx_ready ? MS_FX_MAX_VOICES : MS_JOB_MAX_VOICES,
	                     ms_tstage, sizeof ms_tstage, run_batch, &p) != 0) {
		ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL);
		return 0;
	}
	return ms_port.bound ? p.blk0 : ms_tperiod;
}

void *cellMSSystemClose(void)
{
	ms_set_error(0);
	if (!ms_sys_live) return 0;
	if (ms_sched_stop() != 0) return 0;   /* the worker still owns the memory: keep it */
	void *mem = ms_sys.memory;
	ms_sys_live = 0;
	ms_port.bound = 0;
	return mem;
}

#endif /* !MS_PPU_DEV_BACKEND */
