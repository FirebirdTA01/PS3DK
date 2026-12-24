/* Soft clip: straight up to a third, a parabola to two thirds, then flat. */
#include "fx_dsp.h"

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	const ms_fx_softclip_param *s = (const ms_fx_softclip_param *)param + fx_channel(info);
	const vf drive = fx_splat(s->drive), gain = fx_splat(s->gain), one = fx_splat(1.0f), two = fx_splat(2.0f), three = fx_splat(3.0f), third = fx_splat(1.0f / 3.0f);
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	(void)work;
	for (int i = 0; i < QUADS; i++) {
		const vf u = fx_abs(x[i]) * drive, r = two - u * three;
		const vf v = fx_pick(u < third, u * two, fx_pick(r > fx_splat(0.0f), (three - r * r) * third, one));
		y[i] = fx_unit(fx_sign_of(v, x[i]) * gain);
	}
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
