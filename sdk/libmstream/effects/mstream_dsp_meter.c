/* Meter: the sound passes, its level goes to a record in the application's memory.  Each call measures
 * the 512 samples that are new. */
#include "fx_dsp.h"

#define SMOOTH 0.0510126f                                     /* 1 - exp(-pi / 60) (measured) */

static inline float root_of(float x)
{
	if (!(x > 1e-30f)) return 0.0f;
	union { float f; int32_t i; } u = { x };
	u.i = 0x5f3759df - (u.i >> 1);
	float r = u.f;
	for (int k = 0; k < 3; k++) r = r * (1.5f - 0.5f * x * r * r);
	return x * r;
}

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	ms_fx_meter_record *r = work;
	const ms_fx_meter_param *p = (const ms_fx_meter_param *)param;
	const uint32_t channel = (uint32_t)fx_channel(info), ea = p->records + channel * (uint32_t)sizeof *r;
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	for (int i = 0; i < QUADS; i++) y[i] = x[i];
	if (channel >= p->channels) return 0;
	fx_get(r, ea, sizeof *r);
	fx_wait();
	const vf limit = fx_splat(r->threshold);
	vf peak = fx_splat(0.0f), sum = peak;
	vi over = { 0, 0, 0, 0 };
	for (int i = 0; i < HALF_QUADS; i++) {
		const vf size = fx_abs(x[i]);
		peak = fx_max(peak, size);
		sum += size * size;
		over -= (vi)(size > limit);
	}
	const float a = peak[0] > peak[1] ? peak[0] : peak[1], b = peak[2] > peak[3] ? peak[2] : peak[3];
	r->peak = a > b ? a : b;
	r->rms = root_of((sum[0] + sum[1] + sum[2] + sum[3]) * (1.0f / 512.0f));
	r->over = over[0] + over[1] + over[2] + over[3];
	r->average += (r->rms - r->average) * SMOOTH;
	if (r->peak > r->max_peak) r->max_peak = r->peak;
	if (r->rms > r->max_rms) r->max_rms = r->rms;
	if (r->over > r->max_over) r->max_over = r->over;
	/* not the threshold: the application may change it at any time */
	fx_put(&r->peak, ea + 4, 4);
	fx_put(&r->rms, ea + 8, 8);
	fx_put(&r->average, ea + 16, 16);
	fx_wait();
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
