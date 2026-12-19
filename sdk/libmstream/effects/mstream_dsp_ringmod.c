/* Ring modulator: the sound times a sine.  The phase is a 32-bit fraction of a turn, so it never
 * loses precision; it is kept for each channel in the part of the parameters the SPU writes. */
#include "fx_dsp.h"

#define HIGHEST 4.8e9f              /* Hz; above, and for what is not a number, the sine stands still */
static inline float fabsf_(float a) { return a < 0.0f ? -a : a; }

static void init(char *param, void *work, CellMSEffectInfo *info)
{
	uint32_t *phase = (uint32_t *)(param + CELL_MS_EFFECT_PARAM_OWN);
	(void)work; (void)info;
	for (int c = 0; c < MS_FX_CHANNELS; c++) phase[c] = 0;
}

/* sin(2 pi t / 2^32) for a signed t: folded to a quarter turn, then a polynomial. */
static inline vf sine(vu t)
{
	const vu half = { 0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u };
	const vf s = fx_float((vi)t), quarter = fx_splat(1073741824.0f);
	const vf x = fx_pick(fx_abs(s) > quarter, fx_float((vi)(half - t)), s) * fx_splat(1.4629180792671596e-9f);   /* radians */
	const vf q = x * x;
	/* good to 2e-9 up to a quarter turn, before rounding */
	const vf r = fx_splat(-1.984090e-4f) + q * (fx_splat(2.7526e-6f) + q * fx_splat(-2.39e-8f));
	return x + x * q * (fx_splat(-1.666666664e-1f) + q * (fx_splat(8.3333315e-3f) + q * r));
}

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	const int c = fx_channel(info);
	const ms_fx_ringmod_param *s = (const ms_fx_ringmod_param *)param + c;
	uint32_t *phase = (uint32_t *)(param + CELL_MS_EFFECT_PARAM_OWN) + c;
	/* turns per sample: the whole turns do not matter, and the fraction has 32 bits */
	float turns = fabsf_(s->hz) < HIGHEST ? s->hz * (1.0f / MS_FX_RATE) : 0.0f;
	turns -= (float)(int)turns;
	const uint32_t step = (uint32_t)(int32_t)(turns * 2147483648.0f) << 1, p = *phase;
	const vf amp = fx_splat(s->amplitude);
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	vu t = { p, p + step, p + 2 * step, p + 3 * step };
	const vu four = { 4 * step, 4 * step, 4 * step, 4 * step };
	(void)work;
	for (int i = 0; i < QUADS; i++) {
		y[i] = fx_unit(x[i] * amp * sine(t));
		t += four;
	}
	*phase = p + 512u * step;
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = init; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
