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
#include "ms_mix.h"
#include "ms_port.h"
#include "ms_sched.h"

ms_job ms_jobrec;
static volatile ms_done ms_donerec;
static ms_voice ms_tvoices[MS_JOB_MAX_VOICES] __attribute__((aligned(128)));
static uint8_t ms_tstage[MS_JOB_STAGE_BYTES] __attribute__((aligned(128)));
static float ms_tperiod[MS_PERIOD_FRAMES * MS_CHANNELS] __attribute__((aligned(128)));
static uint32_t ms_seq;

/* Run one batch on the worker and wait for it. */
static void run_batch(uint32_t count, uint32_t staged, int accumulate, int final, float *blk0, float *blk1)
{
	ms_jobrec.voices_ea = ms_ea(ms_tvoices);
	ms_jobrec.staging_ea = ms_ea(ms_tstage);
	ms_jobrec.block_ea[0] = ms_ea(blk0);
	ms_jobrec.block_ea[1] = ms_ea(blk1);
	ms_jobrec.period_ea = ms_ea(ms_tperiod);
	ms_jobrec.done_ea = ms_ea(&ms_donerec);
	ms_jobrec.count = count;
	ms_jobrec.staging_bytes = staged;
	ms_jobrec.frames = MS_PERIOD_FRAMES;
	ms_jobrec.accumulate = accumulate ? 1u : 0u;
	ms_jobrec.final = final ? 1u : 0u;
	ms_jobrec.seq = ++ms_seq;
	ms_jobrec.cmd = MS_JOB_CMD_RUN;
	__sync_synchronize();   /* the record, voices and staging are visible before the worker starts */
	if (ms_sched_wake() != 0) return;
	while (ms_donerec.seq != ms_seq)
		sys_ppu_thread_yield();
	__sync_synchronize();   /* read what the worker wrote only after its completion */
}

float *cellMSSystemSignalSPU(void)
{
	if (!ms_sys_live || !ms_sched_running()) return 0;
	while (ms_sys.needed_held)   /* measured: no mixing while the needed array is held */
		sys_ppu_thread_yield();
	float *a = 0, *b = 0;
	if (ms_port.bound) ms_port_period_blocks(&a, &b);
	int next = 0, batch = 0, final;
	do {
		uint32_t used = 0;
		const uint32_t n = ms_plan_period(&ms_sys, MS_PERIOD_FRAMES, &next, ms_tvoices, MS_JOB_MAX_VOICES,
		                                  ms_tstage, sizeof ms_tstage, &used);
		final = next >= ms_sys.config.streams;
		run_batch(n, used, batch++ > 0, final, a, b);
	} while (!final);
	return ms_port.bound ? a : ms_tperiod;
}

void *cellMSSystemClose(void)
{
	if (!ms_sys_live) return 0;
	if (ms_sched_stop() != 0) return 0;   /* the worker still owns the memory: keep it */
	void *mem = ms_sys.memory;
	ms_sys_live = 0;
	ms_port.bound = 0;
	return mem;
}

#endif /* !MS_PPU_DEV_BACKEND */
