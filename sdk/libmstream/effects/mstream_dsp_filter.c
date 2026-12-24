/* Filter: one two-pole filter for each channel.  The factors and what it holds are in the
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
	fx_filter f;
	fx_filter_init(&f, &c->factors);
	fx_state held = fx_held(&c->past, &c->factors);
	for (int i = 0; i < HALF_QUADS; i++) y[i] = fx_filter_step(&f, x[i], &held);
	c->past = fx_past(&held, &c->factors);
	fx_put(&c->past, ea + (uint32_t)offsetof(ms_fx_filter_channel, past), sizeof c->past);
	for (int i = HALF_QUADS; i < QUADS; i++) y[i] = fx_filter_step(&f, x[i], &held);
	fx_wait();
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
