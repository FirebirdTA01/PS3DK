/* mixer.h - runs the SPU program (spu/worker.c) from the PPU.
 *
 * Orders have the numbers 1, 2, 3 ... and are taken back in the same way.
 * Two may be under way.  The memory of order n is free for order n + 2 once n
 * was taken.
 */
#ifndef MIXER_H
#define MIXER_H

#include <stdint.h>

#include "mix.h"

/* Starts the SPU.  Returns 0, or the error that was printed. */
int mixer_start(void);

/* The memory of order `number`.  Fill in the master gain and the voices. */
mix_order *mixer_order(uint32_t number);
int mixer_send(uint32_t number);

/* Waits until order `number` is done and returns its sound, or NULL when the
 * SPU does not answer.  *waited: it was not ready yet. */
const mix_out *mixer_take(uint32_t number, mix_answer *answer, int *waited);

/* Takes back the orders under way, then ends the SPU program.  The sounds may be
 * released only after it has returned 0. */
int mixer_stop(void);

#endif /* MIXER_H */
