/* libmstream PPU development backend: one mixed period per
 * cellMSSystemSignalSPU, rendered on the PPU.
 *
 * For bring-up and the host-side behaviour checks ONLY: it is compiled only
 * with -DMS_PPU_DEV_BACKEND and is never shipped as SPU-thread or SPURS
 * support (ms_sched_thread.c and the SPU worker replace it). */
#ifdef MS_PPU_DEV_BACKEND

#include <string.h>
#include <sys/ppu_thread.h>
#include <cell/audio.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_mix.h"
#include "ms_port.h"

static float ms_period[MS_PERIOD_FRAMES * MS_CHANNELS];

int cellMSSystemInitSPUThread(const void *systemMemory, const CellMSSystemConfig *systemConfig, const int priority)
{
	ms_set_error(0);
	(void)priority;
	return ms_start(systemMemory, systemConfig);
}

int cellMSSystemInitSPURS(const void *systemMemory, const CellMSSystemConfig *systemConfig, const CellSpurs *spurs,
                          const uint8_t *priorities)
{
	ms_set_error(0);
	(void)spurs; (void)priorities;
	return ms_start(systemMemory, systemConfig);
}

float *cellMSSystemSignalSPU(void)
{
	ms_set_error(0);
	if (!ms_sys_live) return 0;
	while (ms_sys.needed_held)   /* measured: no mixing while the needed array is held */
		sys_ppu_thread_yield();
	ms_mix_period(&ms_sys, ms_period, MS_PERIOD_FRAMES);
	if (!ms_port.bound) return ms_period;
	float *a, *b;
	ms_port_period_blocks(&a, &b);
	const size_t half = sizeof ms_period / 2;
	memcpy(a, ms_period, half);
	memcpy(b, (const char *)ms_period + half, half);
	return a;
}

void *cellMSSystemClose(void)
{
	ms_set_error(0);
	if (!ms_sys_live) return 0;
	void *mem = ms_sys.memory;
	ms_sys_live = 0;
	ms_port.bound = 0;
	return mem;
}

#endif /* MS_PPU_DEV_BACKEND */
