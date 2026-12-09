/* libmstream SPU-thread scheduler: cellMSSystemInitSPUThread owns one SPU
 * thread group running the worker (spu/ms_worker.c, embedded by the Makefile);
 * cellMSSystemSignalSPU plans each batch on the PPU and has the worker render
 * it, the final batch going straight into the audio ring.
 *
 * SignalSPU waits for the worker to finish the period before it returns.
 * PENDING: overlap the render with the caller (return at once, wait at the next
 * call) once the console timing shows it is worth it.
 *
 * Not compiled with -DMS_PPU_DEV_BACKEND (ms_ppu_dev.c replaces this file). */
#ifndef MS_PPU_DEV_BACKEND

#include <stdint.h>
#include <string.h>
#include <sys/ppu_thread.h>
#include <sys/spu_image.h>
#include <sys/spu_thread.h>
#include <cell/audio.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_job.h"
#include "ms_mix.h"
#include "ms_port.h"

/* The worker's SPU ELF, embedded by ms_worker_image.S. */
extern const uint8_t ms_worker_spu_elf[];

static ms_job ms_jobrec;
static volatile ms_done ms_donerec;
static ms_voice ms_tvoices[MS_JOB_MAX_VOICES] __attribute__((aligned(128)));
static uint8_t ms_tstage[MS_JOB_STAGE_BYTES] __attribute__((aligned(128)));
static float ms_tperiod[MS_PERIOD_FRAMES * MS_CHANNELS] __attribute__((aligned(128)));

static struct {
	int running;
	sys_spu_image_t image;
	sys_spu_thread_group_t group;
	sys_spu_thread_t thread;
	uint32_t seq;
} ms_spu;

static uint64_t ea(const volatile void *p) { return (uint64_t)(uintptr_t)p; }

static int spu_start(int priority)
{
	if (sys_spu_image_import(&ms_spu.image, ms_worker_spu_elf, SYS_SPU_IMAGE_DIRECT) != 0) return -1;
	sys_spu_thread_group_attribute_t ga;
	memset(&ga, 0, sizeof ga);
	ga.name = "cellMS"; ga.nsize = sizeof "cellMS";
	if (sys_spu_thread_group_create(&ms_spu.group, 1, priority, &ga) != 0) {
		sys_spu_image_close(&ms_spu.image);
		return -1;
	}
	sys_spu_thread_attribute_t ta;
	memset(&ta, 0, sizeof ta);
	ta.name = "cellMSWorker"; ta.nsize = sizeof "cellMSWorker"; ta.option = SPU_THREAD_ATTR_NONE;
	sys_spu_thread_argument_t arg = { ea(&ms_jobrec), 0, 0, 0 };
	if (sys_spu_thread_initialize(&ms_spu.thread, ms_spu.group, 0, &ms_spu.image, &ta, &arg) != 0 ||
	    sys_spu_thread_group_start(ms_spu.group) != 0) {
		sys_spu_thread_group_destroy(ms_spu.group);
		sys_spu_image_close(&ms_spu.image);
		return -1;
	}
	ms_spu.running = 1;
	return 0;
}

/* Stop the worker; keeps everything (and reports failure) if it does not exit. */
static int spu_stop(void)
{
	if (!ms_spu.running) return 0;
	if (sys_spu_thread_write_spu_mb(ms_spu.thread, MS_JOB_CMD_QUIT) != 0) return -1;
	int cause = -1, status = -1;
	if (sys_spu_thread_group_join(ms_spu.group, &cause, &status) != 0) return -1;
	sys_spu_thread_group_destroy(ms_spu.group);
	sys_spu_image_close(&ms_spu.image);
	ms_spu.running = 0;
	return 0;
}

int cellMSSystemInitSPUThread(const void *systemMemory, const CellMSSystemConfig *systemConfig, const int priority)
{
	if (ms_start(systemMemory, systemConfig) != 0) return -1;
	if (spu_start(priority) != 0) {
		ms_sys_live = 0;
		ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL);
		return -1;
	}
	return 0;
}

/* Run one batch on the worker and wait for it. */
static void run_batch(uint32_t count, uint32_t staged, int accumulate, int final, float *blk0, float *blk1)
{
	ms_jobrec.voices_ea = ea(ms_tvoices);
	ms_jobrec.staging_ea = ea(ms_tstage);
	ms_jobrec.block_ea[0] = ea(blk0);
	ms_jobrec.block_ea[1] = ea(blk1);
	ms_jobrec.period_ea = ea(ms_tperiod);
	ms_jobrec.done_ea = ea(&ms_donerec);
	ms_jobrec.count = count;
	ms_jobrec.staging_bytes = staged;
	ms_jobrec.frames = MS_PERIOD_FRAMES;
	ms_jobrec.accumulate = accumulate ? 1u : 0u;
	ms_jobrec.final = final ? 1u : 0u;
	ms_jobrec.seq = ++ms_spu.seq;
	__sync_synchronize();   /* the record, voices and staging are visible before the worker starts */
	sys_spu_thread_write_spu_mb(ms_spu.thread, MS_JOB_CMD_RUN);
	while (ms_donerec.seq != ms_spu.seq)
		sys_ppu_thread_yield();
	__sync_synchronize();   /* read what the worker wrote only after its completion */
}

float *cellMSSystemSignalSPU(void)
{
	if (!ms_sys_live || !ms_spu.running) return 0;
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

int cellMSSystemInitSPURS(const void *systemMemory, const CellMSSystemConfig *systemConfig, const CellSpurs *spurs,
                          const uint8_t *priorities)
{
	/* PENDING: the SPURS adapter (a task on the caller's SPURS instance) */
	(void)systemMemory; (void)systemConfig; (void)spurs; (void)priorities;
	ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL);
	return -1;
}

void *cellMSSystemClose(void)
{
	if (!ms_sys_live) return 0;
	if (spu_stop() != 0) return 0;   /* the worker still owns the memory: keep it */
	void *mem = ms_sys.memory;
	ms_sys_live = 0;
	ms_port.bound = 0;
	return mem;
}

#endif /* !MS_PPU_DEV_BACKEND */
