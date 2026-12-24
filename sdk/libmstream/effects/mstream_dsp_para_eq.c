/* Parametric equaliser: four two-pole filters in a row for each channel.  The factors and the last
 * samples are in the application's memory. */
#include "fx_dsp.h"

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	ms_fx_para_eq_channel *c = work;
	const ms_fx_para_eq_param *p = (const ms_fx_para_eq_param *)param;
	const uint32_t channel = (uint32_t)fx_channel(info), ea = p->memory + channel * (uint32_t)sizeof *c;
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	const int there = channel < p->channels;
	if (there) {
		fx_get(c, ea, sizeof *c);
		fx_wait();
	}
	for (int k = 0; there && k < MS_FX_PARA_EQ_FILTERS; k++) {
		ms_fx_filter_channel *s = &c->filter[k];
		if (!s->factors.on) continue;
		fx_biquad f;
		fx_biquad_init(&f, &s->factors);
		vf px = { 0, 0, s->past.x2, s->past.x1 }, py = { 0, 0, s->past.y2, s->past.y1 };
		for (int i = 0; i < HALF_QUADS; i++) y[i] = fx_biquad_step(&f, x[i], &px, &py);
		s->past = (ms_fx_past){ px[2], px[3], py[2], py[3] };
		/* only this: the application may change the factors at any time */
		fx_put(&s->past, ea + (uint32_t)((const char *)&s->past - (const char *)c), sizeof s->past);
		for (int i = HALF_QUADS; i < QUADS; i++) y[i] = fx_biquad_step(&f, x[i], &px, &py);
		x = y;
	}
	if (x != y) for (int i = 0; i < QUADS; i++) y[i] = x[i];
	fx_wait();
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
