/* echo.c - a feedback echo for libmstream, working on samples.
 *
 * A block is 1024 samples and the next one starts 512 samples later, so the
 * echo reads 512 new samples in, writes them straight out, and folds the
 * feedback back into a delay line that is 40 ms long (1920 samples at
 * 48 kHz).  The delay line is static data of the effect: it lives in the
 * effect's page, and every slot that loads this image shares it.  The sample
 * puts the echo in ONE slot only, so the line is never shared by two voices.
 *
 * The effect returns 1 while the echo still sounds, so an auto-close stream
 * stays open until the tail has faded; then it returns 0 and the stream
 * closes.
 *
 * Link (the recipe ps3_add_spu_image runs, spelled out here):
 *   spu-elf-gcc -O2 -fpic -nostartfiles -nostdlib \
 *       -Wl,-entry=DSPPlugInSetup echo.c -o echo.bin
 */
#include <cell/mstream_effect.h>

#define RATE        48000
#define DELAY       (RATE * 40 / 1000)   /* 40 ms = 1920 samples */
#define FEEDBACK    0.5f                 /* one echo per 6 dB of gain */

/* The delay line: static data of the effect, shared by every slot that uses
 * this image.  One slot only, so two voices never write it at once. */
static float delay[DELAY] __attribute__((aligned(16)));
static int primed;

static int echo_apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	(void)param; (void)work; (void)info;
	if (!primed) {
		for (int i = 0; i < DELAY; i++) delay[i] = 0.0f;
		primed = 1;
	}
	/* read index of the oldest sample, advanced by the 512 new ones each block */
	static int rd;
	float tail = 0.0f;
	for (int i = 0; i < CELL_MS_EFFECT_BLOCK; i++) {
		const float fb = delay[rd];
		delay[rd] = in[i] + fb * FEEDBACK;
		out[i] = in[i] + fb;
		if (fb != 0.0f) tail = 1.0f;
		if (++rd == DELAY) rd = 0;
	}
	return tail != 0.0f;
}

static void echo_init(char *param, void *work, CellMSEffectInfo *info)
{
	(void)param; (void)work; (void)info;
	primed = 0;
}

static CellMSEffect effect;

void DSPPlugInSetup(CellMSEffect *e)
{
	effect.apply = echo_apply;
	effect.init = echo_init;
	effect.domain = CELL_MS_EFFECT_TIME;
	*e = effect;
}
