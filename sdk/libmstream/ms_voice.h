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
#define MS_EQ_LOOKAHEAD  512     /* output frames an equalised voice reads ahead (measured) */
#define MS_FADE_IN       1       /* the first period after play or resume (measured) */
#define MS_FADE_OUT      2       /* the period after pause or STOP: the mirror (measured) */

/* One batch's staging.  The largest voice is an equalised 8-channel float one at 4x
 * pitch: 4100 frames * 32 bytes (two periods, the history frame and the two the
 * interpolation reads ahead) and its 2 KiB of band factors = 133248 bytes. */
#define MS_STAGE_BYTES (132u * 1024u)

/* Input formats (CellMSInfo.inputType values handled here). */
#define MS_IN_PCM16_BE 0
#define MS_IN_PCM16_LE 1
#define MS_IN_FLOAT32  2

/* One stream's input for one period. */
typedef struct ms_voice {
	float dry[MS_CHANNELS][MS_CHANNELS];   /* [input channel][speaker]; first: the SPU loads it 16-byte aligned */
	uint32_t in_offset;      /* bytes into the staging area (16-byte aligned) */
	uint32_t in_frames;      /* frames staged: the stream's previous frame, then from its cursor
	                          * (silence past the stream's data) */
	uint32_t phase;          /* start position below one frame (16.16) */
	uint32_t step;           /* input frames per output frame (16.16) */
	int32_t input_type, channels;
	float gain[2 * MS_ENV_BLOCKS];         /* per 128-frame block: the envelope (1 without one);
	                                        * the second half is the look-ahead of the equaliser */
	int32_t fade;                          /* MS_FADE_IN / MS_FADE_OUT over this period, or 0 */
	uint32_t eq_offset;                    /* bytes into the staging area of the 512 band factors, 0: no equaliser */
	int32_t eq_start;                      /* 1: the equaliser was just switched on, so the plain sound
	                                        * fades out beside it */
	int32_t pad;
} __attribute__((aligned(16))) ms_voice;

/* Bytes one input frame occupies (all channels), 0 for formats not handled. */
uint32_t ms_frame_bytes(int input_type, int channels);

/* Render the planned voices into out[frames][MS_CHANNELS]: cleared first when
 * `accumulate` is 0, added to otherwise (later batches of the same period).
 * Equalised voices leave half of their last block for the next period; it is kept
 * here, for all voices together, and added by the next period's first batch. */
void ms_render_period(const ms_voice *voices, uint32_t count, const uint8_t *staging, float *out, uint32_t frames,
                      int accumulate);

/* Forget the part kept for the next period (a new system). */
void ms_render_reset(void);

#endif
