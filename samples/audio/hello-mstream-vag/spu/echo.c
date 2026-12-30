/* echo.c - an effect for libmstream: each sound comes back after 384 ms, again and again, quieter
 * each time.  It gives the repeats alone; the sound itself goes past it, on the dry path of the bus.
 *
 * What an effect may use, and what this one does with it:
 *   param   248 bytes of its slot.  From byte 128 on they are kept: the place in the line.
 *   work    40960 bytes of local store, for this call only: the part of the line that is worked on.
 *   stack   small, shared with the library: no arrays here.
 * The line itself, 72 KiB for each channel, lies in main memory and comes and goes by DMA.
 *
 * A block has 1024 samples, and the next one starts 512 samples later.  So every sample arrives
 * twice, and only the first half of a block is written into the line.  The line is exactly as long
 * as the delay: the place where a sample goes still holds the one from 384 ms before. */
#include <stdint.h>
#include <spu_mfcio.h>
#include <cell/mstream_effect.h>

#include "echo.h"

#define BLOCK  CELL_MS_EFFECT_BLOCK
#define HALF   (BLOCK / 2)
#define TAG    CELL_MS_EFFECT_DMA_TAG

typedef struct work_area {
	float old[BLOCK];                     /* what sounded 384 ms ago */
	float line[HALF];                     /* what goes into the line */
} work_area;

_Static_assert(sizeof(work_area) <= CELL_MS_EFFECT_WORK_BYTES, "the work memory is too small");
_Static_assert(sizeof(echo_param) <= CELL_MS_EFFECT_PARAM_BYTES, "too many parameters");
_Static_assert(__builtin_offsetof(echo_param, at) >= CELL_MS_EFFECT_PARAM_OWN, "`at` would not be kept");
_Static_assert(ECHO_SAMPLES % HALF == 0 && ECHO_SAMPLES >= BLOCK, "a block would read what it has not written yet");

static void wait_for_dma(void)
{
	mfc_write_tag_mask(1u << TAG);
	(void)mfc_read_tag_status_all();
}

/* On a bus the library calls this 8 times for each block, once for each channel. */
static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	echo_param *p = (echo_param *)param;
	work_area *w = work;
	const uint32_t channel = (uint32_t)info->call;

	if (channel >= ECHO_CHANNELS) {
		for (int i = 0; i < BLOCK; i++) out[i] = 0.0f;
		return 0;
	}

	const uint32_t line = p->line + channel * ECHO_SAMPLES * (uint32_t)sizeof(float);
	const uint32_t at = p->at[channel], next = (at + HALF) % ECHO_SAMPLES;

	mfc_get(w->old, line + at * sizeof(float), HALF * sizeof(float), TAG, 0, 0);
	mfc_get(w->old + HALF, line + next * sizeof(float), HALF * sizeof(float), TAG, 0, 0);
	wait_for_dma();

	for (int i = 0; i < BLOCK; i++) out[i] = w->old[i];
	for (int i = 0; i < HALF; i++) w->line[i] = in[i] + p->feedback * w->old[i];

	mfc_put(w->line, line + at * sizeof(float), HALF * sizeof(float), TAG, 0, 0);
	wait_for_dma();                       /* `work` belongs to the next effect from here on */
	p->at[channel] = next;
	return 0;                             /* 1 would keep a stream open; a bus always runs */
}

void DSPPlugInSetup(CellMSEffect *effect)
{
	effect->init = 0;
	effect->apply = apply;
	effect->domain = CELL_MS_EFFECT_TIME;
}
