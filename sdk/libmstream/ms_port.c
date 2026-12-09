/* libmstream: audio port binding and start-up (see ms_port.h). */
#include <stddef.h>
#include <cell/audio.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_port.h"

ms_port_state ms_port;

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

int ms_start(const void *systemMemory, const CellMSSystemConfig *c)
{
	if (!systemMemory || !c) ms_fatal("cellMSSystemInit", "argument", 0);
	const ms_config mc = { c->channelCount, c->subCount, c->dspPageCount, c->flags };
	(void)cellMSSystemGetNeededMemorySize(c);   /* range checks (stops on an invalid config) */
	if (ms_system_init(&ms_sys, (void *)systemMemory, &mc) != 0) { ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL); return -1; }
	ms_sys_live = 1;
	return 0;
}

void ms_port_period_blocks(float **first, float **second)
{
	const uint32_t blk = (uint32_t)((*ms_port.read_index + 1u) % ms_port.blocks);
	const size_t block_floats = (size_t)CELL_AUDIO_BLOCK_SAMPLES * ms_port.channels;
	*first = ms_port.ring + (size_t)blk * block_floats;
	*second = ms_port.ring + (size_t)((blk + 1u) % ms_port.blocks) * block_floats;
}
