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
#define MS_IN_ADPCM    3   /* a stream's; its voices read what ms_adpcm.h decodes, as MS_IN_PCM16_BE */

/* Where a voice goes (only the worker with effects, ms_fx.h, knows more than the first). */
#define MS_TARGET_OUTPUT 0
#define MS_TARGET_BUS(b) ((b) + 1)   /* the block of a bus with effects */
#define MS_TARGET_CHAIN  (-1)        /* the input of a stream's effects */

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
	int32_t fade;                          /* MS_FADE_IN / MS_FADE_OUT over this period, or 0 (an equalised
	                                        * voice fades by its window) */
	uint32_t eq_offset;                    /* bytes into the staging area of the 512 band factors, 0: no equaliser */
	int32_t target;                        /* MS_TARGET_*: where the sound goes (0 without effects) */
	int32_t raw;                           /* the target is a bus that works on samples: no window */
	uint32_t adpcm;                        /* 1 + the place of its ms_adpcm record in the staging area; 0: none */
} __attribute__((aligned(16))) ms_voice;

/* Bytes one input frame occupies (all channels), 0 for formats not handled. */
uint32_t ms_frame_bytes(int input_type, int channels);

/* which batch of a period */
#define MS_BATCH_FIRST   0      /* clears the period and adds what the last one kept */
#define MS_BATCH_MORE    1      /* adds to the period */
#define MS_BATCH_RESTART 2      /* the first one after a period that failed: clears, and drops what that period kept,
                                 * because it may hold parts of streams that were never committed */

/* Render the planned voices into out[frames][MS_CHANNELS]: cleared first when
 * `batch` is MS_BATCH_FIRST or _RESTART, added to for MS_BATCH_MORE.
 * Equalised voices leave half of their last block for the next period; it is kept
 * here, for all voices together, and added by the next period's first batch. */
void ms_render_period(const ms_voice *voices, uint32_t count, const uint8_t *staging, float *out, uint32_t frames,
                      int batch);

/* Forget the part kept for the next period (a new system). */
void ms_render_reset(void);

#endif
