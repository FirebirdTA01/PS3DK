/* Distortion: a polynomial of the level, a gate and a limit on the result, then the mix with the dry sound.
 * A negative level at the limit gives silence, not -limit: measured, and part of the sound. */
#include "fx_dsp.h"

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	const ms_fx_distortion_param *s = (const ms_fx_distortion_param *)param;
	const vf a = fx_splat(s->a), b = fx_splat(s->b), limit = fx_splat(s->limit), gate = fx_splat(s->gate), wet = fx_splat(s->wet), dry = fx_splat(s->dry);
	const vf zero = fx_splat(0.0f);
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	(void)work; (void)info;
	for (int i = 0; i < QUADS; i++) {
		const vf v = x[i], level = fx_abs(v), p = level * a - level * level * b;
		const vi below = v < zero;
		const vf up = fx_min(p, limit), down = fx_pick(p < limit, zero - p, zero);
		const vf shaped = fx_pick(fx_abs(p) < gate, zero, fx_pick(below, down, up));
		y[i] = fx_unit(shaped * wet + v * dry);
	}
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
