/* libmstream: audio port binding and start-up (see ms_port.h). */
#include <stddef.h>
#include <sys/timer.h>
#include <cell/audio.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_lock.h"
#include "ms_port.h"

ms_port_state ms_port;

int cellMSSystemConfigureLibAudio(CellAudioPortParam *audioParam, CellAudioPortConfig *portConfig)
{
	ms_set_error(0);
	MS_LOCKED();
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

void ms_stop(void)
{
	ms_sys_live = 0;
	ms_lock_end();
}

int ms_start(const void *systemMemory, const CellMSSystemConfig *c)
{
	if (!systemMemory || !c) ms_fatal("cellMSSystemInit", "argument", 0);
	const ms_config mc = { c->channelCount, c->subCount, c->dspPageCount, c->flags };
	(void)cellMSSystemGetNeededMemorySize(c);   /* range checks (stops on an invalid config) */
	if (ms_lock_make() != 0) { ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL); return -1; }
	if (ms_system_init(&ms_sys, (void *)systemMemory, &mc) != 0) { if (!ms_sys_live) ms_lock_end(); ms_set_error(CELL_MS_ERROR_RESOURCEUNAVAIL); return -1; }
	ms_sys_live = 1;
	return 0;
}

/* Measured: periods go into fixed pairs of blocks (0, 2, 4, ...) in strict order,
 * whatever the read index is, so that early or late calls neither repeat nor skip
 * a period and a period is always contiguous.  The call waits only while the pair
 * it is about to write is being played. */
void ms_port_period_blocks(float **first, float **second)
{
	ms_lock();
	const ms_port_state p = ms_port;
	ms_unlock();
	*first = *second = 0;
	if (!p.bound) return;
	const size_t block_floats = (size_t)CELL_AUDIO_BLOCK_SAMPLES * p.channels;
	while (((uint32_t)*(const volatile uint64_t *)p.read_index & ~1u) == p.next_block) sys_timer_usleep(200);
	*first = p.ring + (size_t)p.next_block * block_floats;
	*second = *first + block_floats;
	MS_LOCKED();
	if (ms_port.ring == p.ring && ms_port.next_block == p.next_block) ms_port.next_block = (p.next_block + 2u) % p.blocks;   /* not when another port was bound meanwhile */
}

void ms_port_wait_free(void)
{
	MS_LOCKED_WHEN_FREE(&ms_sys.needed_held);
}
