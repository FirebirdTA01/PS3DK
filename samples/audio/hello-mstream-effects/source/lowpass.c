/* lowpass.c - a low-pass filter for libmstream, working on frequencies.
 *
 * A block is 512 (real, imaginary) pairs of the windowed samples of everything
 * playing into the bus.  The effect scales each pair by a smooth first-order
 * curve from a cutoff frequency in its parameters: a pair at frequency f gets
 * the gain fc^2 / (fc^2 + f^2), which is 1 well below the cutoff and falls
 * off above it.  The bin frequencies are k * RATE / 1024 for bin k.
 *
 * The effect returns 0: it has no tail of its own, so it never keeps a stream
 * open.
 *
 * Link (the recipe ps3_add_spu_image runs, spelled out here):
 *   spu-elf-gcc -O2 -fpic -nostartfiles -nostdlib \
 *       -Wl,-entry=DSPPlugInSetup lowpass.c -o lowpass.bin
 */
#include <cell/mstream_effect.h>

#define RATE        48000
#define BINS        (CELL_MS_EFFECT_BLOCK / 2)   /* 512 pairs */
#define HALF        (CELL_MS_EFFECT_BLOCK / 2)

/* The cutoff in Hz lives in the slot's parameters; the effect reads it from
 * the parameter block the library keeps for the slot. */
#define PARAM_CUTOFF_HZ  0

static float cutoff = 1000.0f;

static int lowpass_apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	(void)work; (void)info;
	/* the cutoff comes from the slot's parameter block (a float at offset 0) */
	const float fc = *(const float *)(param + PARAM_CUTOFF_HZ);
	const float fc2 = fc * fc;
	for (int k = 0; k < BINS; k++) {
		const float f = (float)k * ((float)RATE / (float)CELL_MS_EFFECT_BLOCK);
		const float g = fc2 / (fc2 + f * f);
		out[2 * k] = in[2 * k] * g;
		out[2 * k + 1] = in[2 * k + 1] * g;
	}
	return 0;
}

static void lowpass_init(char *param, void *work, CellMSEffectInfo *info)
{
	(void)work; (void)info;
	/* the library zeroes the parameter block before init; set the default cutoff */
	*(float *)(param + PARAM_CUTOFF_HZ) = cutoff;
}

static CellMSEffect effect;

void DSPPlugInSetup(CellMSEffect *e)
{
	effect.apply = lowpass_apply;
	effect.init = lowpass_init;
	effect.domain = CELL_MS_EFFECT_FREQUENCY;
	*e = effect;
}
