/* libmstream mixer, in two halves so the expensive half can run on an SPU:
 *
 *   ms_plan_period   (PPU)  for each playing stream, copy the input bytes this
 *                           period reads into one contiguous staging area and
 *                           advance the stream's cursor (buffer ends queue their
 *                           callbacks); describe each stream as an ms_voice.
 *   ms_render_period (any)  decode, resample and matrix-mix the staged input
 *                           into an 8-channel float period.  No pointers to the
 *                           application's buffers: only the staging area and the
 *                           voices, so an SPU can DMA them in.
 *
 * ms_mix_period runs both (the PPU development backend and the host tests). */
#ifndef MS_MIX_H
#define MS_MIX_H

#include "ms_core.h"

#include "ms_voice.h"

/* Plan one batch of a period of `frames` output frames, starting at stream
 * *next: fills up to max_voices voices and the staging area (capacity
 * staging_cap bytes), stops at the first stream that does not fit, and sets
 * *next to the stream to continue from (config.streams when the period is
 * fully planned).  Returns the voice count; sets *staging_used.  Call with
 * *next = 0 for the first batch of a period.  A system pause plans nothing;
 * a stream's pending stop is applied when the plan reaches that stream. */
uint32_t ms_plan_period(ms_system *sys, uint32_t frames, int *next, ms_voice *voices, uint32_t max_voices,
                        uint8_t *staging, uint32_t staging_cap, uint32_t *staging_used);

/* Plan and render a whole period, batch by batch, on the calling processor. */
void ms_mix_period(ms_system *sys, float *out, uint32_t frames);

#endif
