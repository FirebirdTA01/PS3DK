/* Filter: one two-pole filter for each channel.  The factors and the last samples are in the
 * application's memory. */
#include "fx_dsp.h"

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	ms_fx_filter_channel *c = work;
	const uint32_t memory = ((const ms_fx_filter_param *)param)->memory, ea = memory + (uint32_t)fx_channel(info) * (uint32_t)sizeof *c;
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	if (memory) {
		fx_get(c, ea, sizeof *c);
		fx_wait();
	}
	if (!memory || !c->factors.on) {
		for (int i = 0; i < QUADS; i++) y[i] = x[i];
		return 0;
	}
	fx_biquad f;
	fx_biquad_init(&f, &c->factors);
	vf px = { 0, 0, c->past.x2, c->past.x1 }, py = { 0, 0, c->past.y2, c->past.y1 };
	for (int i = 0; i < HALF_QUADS; i++) y[i] = fx_biquad_step(&f, x[i], &px, &py);
	c->past = (ms_fx_past){ px[2], px[3], py[2], py[3] };
	fx_put(&c->past, ea + (uint32_t)offsetof(ms_fx_filter_channel, past), sizeof c->past);
	for (int i = HALF_QUADS; i < QUADS; i++) y[i] = fx_biquad_step(&f, x[i], &px, &py);
	fx_wait();
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
