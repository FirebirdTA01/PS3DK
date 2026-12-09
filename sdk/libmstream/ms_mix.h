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

#define MS_OUTPUT_RATE   48000
#define MS_PERIOD_FRAMES 512     /* output frames per SignalSPU: two cellAudio blocks (measured) */

/* Input formats (CellMSInfo.inputType values handled here). */
#define MS_IN_PCM16_BE 0
#define MS_IN_PCM16_LE 1
#define MS_IN_FLOAT32  2

/* One stream's input for one period. */
typedef struct ms_voice {
	uint32_t in_offset;      /* bytes into the staging area (16-byte aligned) */
	uint32_t in_frames;      /* frames staged (silence past the stream's data) */
	uint32_t phase;          /* start position below one frame (16.16) */
	uint32_t step;           /* input frames per output frame (16.16) */
	int32_t input_type, channels;
	float dry[MS_CHANNELS][MS_CHANNELS];   /* [input channel][speaker] */
} __attribute__((aligned(16))) ms_voice;

/* Bytes one input frame occupies (all channels), 0 for formats not handled. */
uint32_t ms_frame_bytes(int input_type, int channels);

/* Plan one batch of a period of `frames` output frames, starting at stream
 * *next: fills up to max_voices voices and the staging area (capacity
 * staging_cap bytes), stops at the first stream that does not fit, and sets
 * *next to the stream to continue from (config.streams when the period is
 * fully planned).  Returns the voice count; sets *staging_used.  Call with
 * *next = 0 for the first batch of a period.  A system pause plans nothing;
 * a stream's pending stop is applied when the plan reaches that stream. */
uint32_t ms_plan_period(ms_system *sys, uint32_t frames, int *next, ms_voice *voices, uint32_t max_voices,
                        uint8_t *staging, uint32_t staging_cap, uint32_t *staging_used);

/* Render the planned voices into out[frames][MS_CHANNELS]: cleared first when
 * `accumulate` is 0, added to otherwise (later batches of the same period). */
void ms_render_period(const ms_voice *voices, uint32_t count, const uint8_t *staging, float *out, uint32_t frames,
                      int accumulate);

/* Plan and render a whole period, batch by batch, on the calling processor. */
void ms_mix_period(ms_system *sys, float *out, uint32_t frames);

#endif
