/* libmstream: the audio port binding and system start-up shared by the
 * scheduler adapters (SPU thread, and the PPU development backend). */
#ifndef MS_PORT_H
#define MS_PORT_H
#include "ms_names.h"

#include <stdint.h>
#include <cell/mstream.h>

typedef struct ms_port_state {
	int bound;
	uint32_t channels;          /* port channels (8) */
	uint32_t blocks;            /* port ring blocks */
	float *ring;                /* the port's sample ring */
	const uint64_t *read_index; /* the port's read position (block) */
	uint32_t next_block;        /* first block of the pair the next period goes into */
} ms_port_state;

extern ms_port_state ms_port;

/* Validate the configuration and lay the system out in the caller's memory.
 * Stops (MULTISTREAM ASSERT) on an invalid configuration, as measured. */
int ms_start(const void *systemMemory, const CellMSSystemConfig *systemConfig);
/* Takes back what ms_start made: after the worker has ended, or when it could not start. */
void ms_stop(void);

/* The two ring blocks the next period goes to; waits while they are being
 * played, without the lock.  Leaves both 0 when no port is bound. */
void ms_port_period_blocks(float **first, float **second);

/* Waits, without the lock, while the application holds the array of cellMSSystemGetCallbacksNeeded
 * (measured: no mixing meanwhile). */
void ms_port_wait_free(void);

#endif
