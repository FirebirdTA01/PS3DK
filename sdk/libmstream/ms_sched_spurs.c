/* libmstream SPURS adapter (see ms_sched.h): cellMSSystemInitSPURS creates a
 * taskset on the caller's SPURS instance, with the caller's eight priorities,
 * and one task running the worker (spu/ms_worker.c built with -DMS_WORKER_SPURS,
 * embedded by the Makefile as ms_worker_task_elf), woken with
 * cellSpursSendSignal.  The task blocks between periods, so it has a full
 * context save area.  The SPURS instance stays the caller's: close shuts down
 * and joins only our taskset.
 *
 * Not compiled with -DMS_PPU_DEV_BACKEND (ms_ppu_dev.c replaces it). */
#ifndef MS_PPU_DEV_BACKEND

#include <stdint.h>
#include <string.h>
#include <cell/spurs.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_port.h"
#include "ms_sched.h"

/* The worker's SPURS task ELF and the one with effects, embedded by ms_worker_task_image.S. */
extern const uint8_t ms_worker_task_elf[], ms_fx_worker_task_elf[];

static CellSpursTaskset ms_taskset __attribute__((aligned(CELL_SPURS_TASKSET_ALIGN)));
static uint8_t ms_context[CELL_SPURS_TASK_CONTEXT_SIZE_ALL] __attribute__((aligned(CELL_SPURS_TASK_CONTEXT_ALIGN)));
static CellSpursTaskId ms_task;
static int ms_task_running;

int ms_sched_running(void) { return ms_task_running; }

int ms_sched_wake(void)
{
	return cellSpursSendSignal(&ms_taskset, ms_task) != 0 ? -1 : 0;
}

int ms_sched_stop(void)
{
	if (!ms_task_running) return 0;
	ms_jobrec.cmd = MS_JOB_CMD_QUIT;
	__sync_synchronize();
	if (ms_sched_wake() != 0) return -1;
	if (cellSpursShutdownTaskset(&ms_taskset) != 0) return -1;
	if (cellSpursJoinTaskset(&ms_taskset) != 0) return -1;
	ms_task_running = 0;
	return 0;
}

int cellMSSystemInitSPURS(const void *systemMemory, const CellMSSystemConfig *systemConfig, const CellSpurs *spurs,
                          const uint8_t *priorities)
{
	ms_set_error(0);
	if (!spurs || !priorities) { ms_set_error(CELL_MS_ERROR_INVAL); return -1; }
	if (ms_start(systemMemory, systemConfig) != 0) return -1;
	uint8_t prio[8];
	memcpy(prio, priorities, sizeof prio);
	if (cellSpursCreateTaskset((CellSpurs *)spurs, &ms_taskset, 0, prio, 1) != 0) {
		ms_sys_live = 0;
		ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL);
		return -1;
	}
	CellSpursTaskArgument arg;
	memset(&arg, 0, sizeof arg);
	arg.u64[0] = ms_ea(&ms_jobrec);
	const int fx = ms_sys.config.dsp_pages > 0;   /* without effect pages the smaller, faster worker */
	if (cellSpursCreateTask(&ms_taskset, &ms_task, fx ? ms_fx_worker_task_elf : ms_worker_task_elf, ms_context, sizeof ms_context,
	                        &gCellSpursTaskLsAll, &arg) != 0) {
		cellSpursShutdownTaskset(&ms_taskset);
		cellSpursJoinTaskset(&ms_taskset);
		ms_sys_live = 0;
		ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL);
		return -1;
	}
	ms_sys.fx_ready = fx;
	ms_task_running = 1;
	return 0;
}

#endif /* !MS_PPU_DEV_BACKEND */
