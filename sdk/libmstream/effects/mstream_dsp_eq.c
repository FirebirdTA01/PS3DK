/* Graphic equaliser: a gain for each of the 512 bands, from a table in the application's memory. */
#include "fx_dsp.h"

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	const uint32_t table = ((const ms_fx_eq_param *)param)->table[fx_channel(info)];
	const vf *x = (const vf *)in, *gain = work;
	vf *y = (vf *)out;
	if (!table) {
		for (int q = 0; q < QUADS; q++) y[q] = x[q];
		return 0;
	}
	fx_get(work, table, MS_FX_BANDS * (uint32_t)sizeof(float));
	fx_wait();
	for (int q = 0; q < QUADS; q += 2) {                       /* a band is two numbers */
		const vf g = gain[q / 2];
		y[q] = x[q] * __builtin_shuffle(g, (vi){ 0, 0, 1, 1 });
		y[q + 1] = x[q + 1] * __builtin_shuffle(g, (vi){ 2, 2, 3, 3 });
	}
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_FREQUENCY; }
