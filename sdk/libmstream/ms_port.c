/* libmstream: audio port binding and start-up (see ms_port.h). */
#include <stddef.h>
#include <sys/timer.h>
#include <cell/audio.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_port.h"

ms_port_state ms_port;

int cellMSSystemConfigureLibAudio(CellAudioPortParam *audioParam, CellAudioPortConfig *portConfig)
{
	ms_set_error(0);
	/* a period takes a pair of blocks, and one pair plays while the next is written */
	if (!audioParam || !portConfig || portConfig->nChannel != CELL_AUDIO_PORT_8CH || !portConfig->portAddr ||
	    !portConfig->readIndexAddr || portConfig->nBlock < 4 || portConfig->nBlock > UINT32_MAX || portConfig->nBlock % 2) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return -1;
	}
	ms_port.channels = (uint32_t)portConfig->nChannel;
	ms_port.blocks = (uint32_t)portConfig->nBlock;
	ms_port.ring = (float *)(uintptr_t)portConfig->portAddr;
	ms_port.read_index = (const uint64_t *)(uintptr_t)portConfig->readIndexAddr;
	ms_port.next_block = 0;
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

/* Measured: periods go into fixed pairs of blocks (0, 2, 4, ...) in strict order,
 * whatever the read index is, so that early or late calls neither repeat nor skip
 * a period and a period is always contiguous.  The call waits only while the pair
 * it is about to write is being played. */
void ms_port_period_blocks(float **first, float **second)
{
	const size_t block_floats = (size_t)CELL_AUDIO_BLOCK_SAMPLES * ms_port.channels;
	const uint32_t blk = ms_port.next_block;
	while (((uint32_t)*(const volatile uint64_t *)ms_port.read_index & ~1u) == blk) sys_timer_usleep(200);
	ms_port.next_block = (blk + 2u) % ms_port.blocks;
	*first = ms_port.ring + (size_t)blk * block_floats;
	*second = *first + block_floats;
}
