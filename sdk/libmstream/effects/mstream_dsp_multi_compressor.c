/* Compressor for the channels of a bus, two effects that share one record for each channel.  The one set
 * up with InitCalc writes the level of each channel, its sound passes.  The one set up with InitApply makes
 * a gain of the levels of the channels that the application chose, and multiplies its channel by it.
 * This source works on the bands of a spectrum; with MULTI_TIME, on samples (mstream_dsp_multi_compressor_TD.c). */
#include "fx_level.h"

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	ms_fx_compressor_record *all = work;
	const ms_fx_multi_param *p = (const ms_fx_multi_param *)param;
	const uint32_t channel = (uint32_t)fx_channel(info), channels = p->channels, mine = p->records + channel * (uint32_t)sizeof *all;
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	if (channel >= channels) {                                /* passes a measuring effect, not the other one */
		for (int q = 0; q < QUADS; q++) y[q] = p->calc || !channels ? x[q] : fx_splat(0.0f);
		return 0;
	}
	ms_fx_compressor_record *r = &all[channel];
	const uint32_t inputs = p->calc ? 0 : p->inputs[channel];
	uint32_t records = channel + 1;
	while (inputs >> records) records++;
	fx_get(all, p->records, records * (uint32_t)sizeof *all);
	fx_wait();
#ifdef MULTI_TIME
	const int quads = info->samples > 0 && info->samples < CELL_MS_EFFECT_BLOCK ? info->samples / 4 : QUADS;
	const float before = r->mult_by;
#else
	const int a = r->first_band < 0 ? 0 : r->first_band, b = r->last_band > 511 ? 511 : r->last_band;
	const vi first = { a, a, a, a }, last = { b, b, b, b };
#endif

	if (p->calc) {
		vf sum = fx_splat(0.0f);
#ifdef MULTI_TIME
		vf peak = sum;
		for (int q = 0; q < quads; q++) { sum += x[q] * x[q]; peak = fx_max(peak, fx_abs(x[q])); y[q] = x[q]; }
		for (int q = quads; q < QUADS; q++) y[q] = x[q];
		const float top = peak[0] > peak[1] ? peak[0] : peak[1], top2 = peak[2] > peak[3] ? peak[2] : peak[3];
		r->power = r->flags & MS_FX_COMPRESSOR_PEAK ? (top > top2 ? top : top2)
			: root_of((sum[0] + sum[1] + sum[2] + sum[3]) / (float)(4 * quads));
#else
		for (int q = 0; q < QUADS; q++) {
			const vf v = fx_pick(in_bands(q, first, last), x[q], fx_splat(0.0f));
			sum += v * v;
			y[q] = x[q];
		}
		r->power = root_of((sum[0] + sum[1] + sum[2] + sum[3]) * SCALE2);
#endif
		fx_put(&r->power, mine, sizeof r->power);
		fx_wait();
		return 0;
	}

	float sum = 0.0f, most = 0.0f;
	int count = 0;
	for (uint32_t c = 0; c < records; c++) if (inputs >> c & 1) {
		sum += all[c].power;
		if (all[c].power > most) most = all[c].power;
		count++;
	}
	const float power = r->flags & MS_FX_COMPRESSOR_MAX ? most : count ? sum / (float)count : 0.0f;
	const int loud = power > 1e-15f;
	fx_compress(r, mine, loud, loud ? 2.0f * log2_of(power) : 0.0f);
	const vf gain = fx_splat(r->mult_by);
#ifdef MULTI_TIME
	int q = 0;
	if (quads < QUADS) {                                      /* short blocks do not overlap: no step in the gain */
		const float step = (r->mult_by - before) / (float)(4 * quads);
		vf now = fx_splat(before) + fx_splat(step) * (vf){ 1.0f, 2.0f, 3.0f, 4.0f };
		for (; q < quads; q++, now += fx_splat(4.0f * step)) y[q] = x[q] * now;
	}
	for (; q < QUADS; q++) y[q] = x[q] * gain;
#else
	for (int q = 0; q < QUADS; q++) y[q] = fx_pick(in_bands(q, first, last), x[q] * gain, x[q]);
#endif
	fx_wait();
	return 0;
}

#ifdef MULTI_TIME
void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
#else
void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_FREQUENCY; }
#endif
