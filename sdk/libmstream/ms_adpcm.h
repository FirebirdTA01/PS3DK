/* libmstream: CELL_MS_ADPCM, the 16-byte blocks of a VAG file (28 samples each).
 *
 * The planner stages, for each such stream and batch, one ms_adpcm record, the blocks behind it and room for
 * the samples behind those.  Whoever renders the batch first decodes (ms_adpcm_batch); after that the voice
 * reads 16-bit PCM like any other.  The record brings the history back for the next period.
 *
 * The rule is measured, and it is not the integer rule of vagconv:
 *   v = (nibble * 4096 / 2^shift + h2 * F1 / 64) + h1 * F0 / 64
 * in single precision, each sum cut toward zero, the product not rounded; h1 and h2 are the two values before,
 * neither rounded to integers nor limited; the sample is v rounded down and limited to 16 bits.
 * That is what the SPU's multiply-and-add does.  Everywhere else the same is done with integers, so neither the
 * rounding mode of the caller nor a compiler that joins operations can change a bit.
 * A short buffer that repeats can make them grow without end; they stop at the SPU's largest number, and the next
 * block with filter 0 starts anew.
 *
 * Any byte is safe: filters above 4 are filter 0 (what the platform does with most of them), shifts 13 to 15
 * go on dividing (measured).  The flags in the second byte do nothing (measured); in the staged copy that byte
 * says how many samples the block has: 28, or fewer where the buffer ends inside it (two for each data byte that
 * is there, measured).  The first channel's block says it for the group; a channel that has fewer is silent then. */
#ifndef MS_ADPCM_H
#define MS_ADPCM_H
#include "ms_names.h"

#include <stdint.h>
#include "ms_voice.h"
#ifdef __SPU__
#include <spu_intrinsics.h>
#endif

#define MS_ADPCM_BLOCK    16u
#define MS_ADPCM_SAMPLES  28u
#define MS_ADPCM_MAX_PITCH 96000   /* above it a stream moves as at it, up to MS_MAX_PITCH (measured) */
#define MS_ADPCM_CHANNELS 2       /* one block for each channel in turn (measured) */

typedef struct ms_adpcm {
	uint32_t next[MS_ADPCM_CHANNELS][2];   /* back: the history before group `keep`, newest first; single-precision bits */
	uint32_t hist[MS_ADPCM_CHANNELS][2];   /* the history before the first group */
	uint32_t groups;                       /* staged; a group is one block of each channel */
	uint32_t keep;                         /* 0 .. groups */
	uint32_t channels;
	int32_t stream;                        /* whose history `next` is; -1: nobody's, the stream has not moved */
	uint32_t state;                        /* its adpcm_state when it was planned */
	uint32_t pad[3];
} ms_adpcm;
_Static_assert(sizeof(ms_adpcm) == 64, "ms_adpcm: same layout on PPU and SPU; `next` is one 16-byte transfer");

/* Behind the record: the blocks, one frame that repeats the newest history, then the samples (big-endian). */
static inline uint32_t ms_adpcm_pcm_at(uint32_t groups, int channels)
{
	return (uint32_t)sizeof(ms_adpcm) + groups * (uint32_t)channels * MS_ADPCM_BLOCK;
}
static inline uint32_t ms_adpcm_bytes(uint32_t groups, int channels)
{
	return ms_adpcm_pcm_at(groups, channels) + (groups * MS_ADPCM_SAMPLES + 1u) * 2u * (uint32_t)channels;
}
/* The samples of a block of which `bytes` are there. */
static inline uint32_t ms_adpcm_samples(uint32_t bytes)
{
	return bytes >= MS_ADPCM_BLOCK ? MS_ADPCM_SAMPLES : bytes > 2u ? (bytes - 2u) * 2u : 0;
}
/* ms_voice.adpcm is the record's place + 1, so that 0 means none */
#define MS_ADPCM_AT(v) ((v)->adpcm - 1u)

/* Decodes the record's groups; writes the samples and `next`. */
void ms_adpcm_decode(ms_adpcm *r);
/* Decodes what the batch needs, each record once.  Before ms_render_period. */
void ms_adpcm_batch(const ms_voice *voices, uint32_t count, uint8_t *staging);

#endif
