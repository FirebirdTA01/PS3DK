/* Compressor: two effects that share one record in the application's memory.  The one set up with
 * InitCalc measures the bands and works out the gain, its sound passes; the one set up with InitApply
 * multiplies the bands by it.  On a bus each call does this in turn with the same record. */
#include "fx_level.h"

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	ms_fx_compressor_record *r = work;
	const ms_fx_compressor_param *p = (const ms_fx_compressor_param *)param;
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	(void)info;
	if (!p->record) {                                         /* not set up, or refused */
		for (int q = 0; q < QUADS; q++) y[q] = x[q];
		return 0;
	}
	fx_get(r, p->record, sizeof *r);
	fx_wait();
	const int a = r->first_band < 0 ? 0 : r->first_band, b = r->last_band > 511 ? 511 : r->last_band;
	const vi first = { a, a, a, a }, last = { b, b, b, b };

	if (!p->calc) {
		const vf gain = fx_splat(r->mult_by);
		for (int q = 0; q < QUADS; q++) y[q] = fx_pick(in_bands(q, first, last), x[q] * gain, x[q]);
		return 0;
	}
	vf sum = fx_splat(0.0f);
	for (int q = 0; q < QUADS; q++) {
		const vf v = fx_pick(in_bands(q, first, last), x[q], fx_splat(0.0f));
		sum += v * v;
		y[q] = x[q];
	}
	const float power2 = (sum[0] + sum[1] + sum[2] + sum[3]) * SCALE2;
	const int loud = power2 > 1e-30f;
	const float l = loud ? log2_of(power2) : 0.0f;
	r->power = loud ? exp2_of(0.5f * l) : 0.0f;
	fx_put(&r->power, p->record, sizeof r->power);
	fx_compress(r, p->record, loud, l);
	fx_wait();
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_FREQUENCY; }
