/* libmstream mixer: renders one output period from the open streams.
 * Portable C11; the same source runs in the host tests, the PPU development
 * backend and the SPU worker. */
#ifndef MS_MIX_H
#define MS_MIX_H

#include "ms_core.h"

#define MS_OUTPUT_RATE 48000
#define MS_PERIOD_FRAMES 512   /* output frames per SignalSPU: two cellAudio blocks (measured) */

/* Input formats (CellMSInfo.inputType values handled here). */
#define MS_IN_PCM16_BE 0
#define MS_IN_PCM16_LE 1
#define MS_IN_FLOAT32  2

/* Bytes one input frame occupies (all channels), 0 for formats not handled. */
uint32_t ms_frame_bytes(int input_type, int channels);

/* Mix every playing, unpaused stream into out[frames][MS_CHANNELS] (cleared
 * first), consuming input through ms_stream_consume so buffer ends queue their
 * callbacks.  `frames` is the period length: MS_PERIOD_FRAMES per SignalSPU. */
void ms_mix_period(ms_system *sys, float *out, uint32_t frames);

#endif
