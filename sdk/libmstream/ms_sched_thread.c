/* libmstream SPU-thread adapter (see ms_sched.h): cellMSSystemInitSPUThread
 * owns one SPU thread group running the worker (spu/ms_worker.c, embedded by
 * the Makefile as ms_worker_spu_elf), woken through its inbound mailbox.
 *
 * Not compiled with -DMS_PPU_DEV_BACKEND (ms_ppu_dev.c replaces it). */
#ifndef MS_PPU_DEV_BACKEND

#include <stdint.h>
#include <string.h>
#include <sys/spu_image.h>
#include <sys/spu_thread.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_port.h"
#include "ms_sched.h"

/* The worker's SPU ELF and the one with effects, embedded by ms_worker_image.S. */
extern const uint8_t ms_worker_spu_elf[], ms_fx_worker_spu_elf[];

static struct {
	int running;
	sys_spu_image_t image;
	sys_spu_thread_group_t group;
	sys_spu_thread_t thread;
} ms_spu;

static int spu_start(int priority, const uint8_t *elf)
{
	if (sys_spu_image_import(&ms_spu.image, elf, SYS_SPU_IMAGE_DIRECT) != 0) return -1;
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
	sys_spu_thread_argument_t arg = { ms_ea(&ms_jobrec), 0, 0, 0 };
	if (sys_spu_thread_initialize(&ms_spu.thread, ms_spu.group, 0, &ms_spu.image, &ta, &arg) != 0 ||
	    sys_spu_thread_group_start(ms_spu.group) != 0) {
		sys_spu_thread_group_destroy(ms_spu.group);
		sys_spu_image_close(&ms_spu.image);
		return -1;
	}
	ms_spu.running = 1;
	return 0;
}

int ms_sched_running(void) { return ms_spu.running; }

int ms_sched_wake(void)
{
	return sys_spu_thread_write_spu_mb(ms_spu.thread, ms_jobrec.cmd) != 0 ? -1 : 0;
}

int ms_sched_stop(void)
{
	if (!ms_spu.running) return 0;
	ms_jobrec.cmd = MS_JOB_CMD_QUIT;
	__sync_synchronize();
	if (ms_sched_wake() != 0) return -1;
	int cause = -1, status = -1;
	if (sys_spu_thread_group_join(ms_spu.group, &cause, &status) != 0) return -1;
	sys_spu_thread_group_destroy(ms_spu.group);
	sys_spu_image_close(&ms_spu.image);
	ms_spu.running = 0;
	return 0;
}

int cellMSSystemInitSPUThread(const void *systemMemory, const CellMSSystemConfig *systemConfig, const int priority)
{
	ms_set_error(0);
	if (ms_start(systemMemory, systemConfig) != 0) return -1;
	const int fx = ms_sys.config.dsp_pages > 0;   /* without effect pages the smaller, faster worker */
	if (spu_start(priority, fx ? ms_fx_worker_spu_elf : ms_worker_spu_elf) != 0) {
		ms_sys_live = 0;
		ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL);
		return -1;
	}
	ms_sys.fx_ready = fx;
	return 0;
}

#endif /* !MS_PPU_DEV_BACKEND */
