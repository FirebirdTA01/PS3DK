/* libmstream voices: one stream's staged input for one period, and the render
 * half of the mixer.  No pointers and no PS3 headers, so the PPU, the SPU worker
 * and the host tests share the layout (ms_job.h asserts its size). */
#ifndef MS_VOICE_H
#define MS_VOICE_H
#include "ms_names.h"

#include <stdint.h>

#define MS_CHANNELS      8       /* input channels and output speakers (as in ms_core.h) */
#define MS_OUTPUT_RATE   48000
#define MS_MAX_PITCH     (4 * MS_OUTPUT_RATE) /* above this a stream does not advance (measured) */
#define MS_PERIOD_FRAMES 512     /* output frames per SignalSPU: two cellAudio blocks (measured) */
#define MS_ENV_BLOCK     128     /* frames per envelope value (measured) */
#define MS_ENV_BLOCKS    (MS_PERIOD_FRAMES / MS_ENV_BLOCK)
#define MS_FADE_IN       1       /* the first period after play or resume (measured) */
#define MS_FADE_OUT      2       /* the period after pause or STOP: the mirror (measured) */

/* Input formats (CellMSInfo.inputType values handled here). */
#define MS_IN_PCM16_BE 0
#define MS_IN_PCM16_LE 1
#define MS_IN_FLOAT32  2

/* One stream's input for one period. */
typedef struct ms_voice {
	uint32_t in_offset;      /* bytes into the staging area (16-byte aligned) */
	uint32_t in_frames;      /* frames staged: the stream's previous frame, then from its cursor
	                          * (silence past the stream's data) */
	uint32_t phase;          /* start position below one frame (16.16) */
	uint32_t step;           /* input frames per output frame (16.16) */
	int32_t input_type, channels;
	float dry[MS_CHANNELS][MS_CHANNELS];   /* [input channel][speaker] */
	float gain[MS_ENV_BLOCKS];             /* per 128-frame block: the envelope (1 without one) */
	int32_t fade;                          /* MS_FADE_IN / MS_FADE_OUT over this period, or 0 */
	int32_t pad[3];
} __attribute__((aligned(16))) ms_voice;

/* Bytes one input frame occupies (all channels), 0 for formats not handled. */
uint32_t ms_frame_bytes(int input_type, int channels);

/* Render the planned voices into out[frames][MS_CHANNELS]: cleared first when
 * `accumulate` is 0, added to otherwise (later batches of the same period). */
void ms_render_period(const ms_voice *voices, uint32_t count, const uint8_t *staging, float *out, uint32_t frames,
                      int accumulate);

#endif
