/* libmstream PPU development backend: start-up, audio-port binding, one mixed
 * period per cellMSSystemSignalSPU, and close - all on the PPU.
 *
 * For bring-up and the host-side behaviour checks ONLY: it is compiled only
 * with -DMS_PPU_DEV_BACKEND and is never shipped as SPU-thread or SPURS
 * support (the SPU worker replaces it). */
#ifdef MS_PPU_DEV_BACKEND

#include <string.h>
#include <sys/ppu_thread.h>
#include <cell/audio.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_mix.h"

static struct {
	int bound;
	uint32_t channels;          /* port channels (8) */
	uint32_t blocks;            /* port ring blocks */
	float *ring;                /* the port's sample ring */
	const uint64_t *read_index; /* the port's read position (block) */
} ms_port;

static float ms_period[MS_PERIOD_FRAMES * MS_CHANNELS];

int cellMSSystemConfigureLibAudio(CellAudioPortParam *audioParam, CellAudioPortConfig *portConfig)
{
	if (!audioParam || !portConfig || portConfig->nChannel != CELL_AUDIO_PORT_8CH || !portConfig->portAddr) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return -1;
	}
	ms_port.channels = (uint32_t)portConfig->nChannel;
	ms_port.blocks = (uint32_t)portConfig->nBlock;
	ms_port.ring = (float *)(uintptr_t)portConfig->portAddr;
	ms_port.read_index = (const uint64_t *)(uintptr_t)portConfig->readIndexAddr;
	ms_port.bound = 1;
	return 0;
}

static int start(const void *systemMemory, const CellMSSystemConfig *c)
{
	if (!systemMemory || !c) ms_fatal("cellMSSystemInit", "argument", 0);
	const ms_config mc = { c->channelCount, c->subCount, c->dspPageCount, c->flags };
	(void)cellMSSystemGetNeededMemorySize(c);   /* range checks (stops on an invalid config) */
	if (ms_system_init(&ms_sys, (void *)systemMemory, &mc) != 0) { ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL); return -1; }
	ms_sys_live = 1;
	return 0;
}

int cellMSSystemInitSPUThread(const void *systemMemory, const CellMSSystemConfig *systemConfig, const int priority)
{
	(void)priority;
	return start(systemMemory, systemConfig);
}

int cellMSSystemInitSPURS(const void *systemMemory, const CellMSSystemConfig *systemConfig, const CellSpurs *spurs,
                          const uint8_t *priorities)
{
	(void)spurs; (void)priorities;
	return start(systemMemory, systemConfig);
}

float *cellMSSystemSignalSPU(void)
{
	if (!ms_sys_live) return 0;
	while (ms_sys.needed_held)   /* measured: no mixing while the needed array is held */
		sys_ppu_thread_yield();
	ms_mix_period(&ms_sys, ms_period, MS_PERIOD_FRAMES);
	if (!ms_port.bound) return ms_period;
	/* a period is two blocks: write them after the one the hardware is reading */
	const uint32_t blk = (uint32_t)((*ms_port.read_index + 1u) % ms_port.blocks);
	const size_t block_floats = (size_t)CELL_AUDIO_BLOCK_SAMPLES * ms_port.channels;
	float *dst = ms_port.ring + (size_t)blk * block_floats;
	memcpy(dst, ms_period, block_floats * sizeof(float));
	memcpy(ms_port.ring + (size_t)((blk + 1u) % ms_port.blocks) * block_floats, ms_period + block_floats,
	       block_floats * sizeof(float));
	return dst;
}

void *cellMSSystemClose(void)
{
	if (!ms_sys_live) return 0;
	void *mem = ms_sys.memory;
	ms_sys_live = 0;
	ms_port.bound = 0;
	return mem;
}

#endif /* MS_PPU_DEV_BACKEND */
