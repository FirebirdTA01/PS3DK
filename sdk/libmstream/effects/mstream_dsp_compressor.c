/* Compressor: two effects that share one record in the application's memory.  The one set up with
 * InitCalc measures the bands and works out the gain, its sound passes; the one set up with InitApply
 * multiplies the bands by it.  On a bus each call does this in turn with the same record. */
#include "fx_dsp.h"

#define STEP        (1024.0f / MS_FX_RATE)                    /* seconds that one block counts for */
#define SCALE2      (0.00338291f * 0.00338291f)               /* of the power, squared (measured) */
#define DB_OF_LOG2  3.0102999566f                             /* 10 log10(x) = this times log2(x) */

static inline float log2_of(float x)
{
	union { float f; int32_t i; } u = { x };
	const int32_t e = (u.i - 0x3f3504f3) >> 23;               /* leaves a factor between sqrt(1/2) and sqrt(2) */
	u.i -= e * (1 << 23);
	const float s = (u.f - 1.0f) / (u.f + 1.0f), q = s * s;
	return (float)e + s * (2.8853900818f + q * (0.9617966939f + q * (0.5770780164f + q * 0.4121985831f)));
}

static inline float exp2_of(float x)
{
	const float y = x > -100.0f ? (x < 100.0f ? x : 100.0f) : -100.0f;   /* also for what is not a number */
	const int32_t n = (int32_t)(y + (y < 0.0f ? -0.5f : 0.5f));
	const float r = y - (float)n;
	union { float f; int32_t i; } u;
	u.f = 1.0f + r * (0.6931471806f + r * (0.2402265070f + r * (0.0555041087f + r * (0.0096181291f + r * (0.0013333558f + r * 0.0001540353f)))));
	u.i += n * (1 << 23);
	return u.f;
}

/* All ones for the numbers of quad `q` (two bands) that are between first and last. */
static inline vi in_bands(int q, vi first, vi last)
{
	const vi band = { 2 * q, 2 * q, 2 * q + 1, 2 * q + 1 };
	return (band >= first) & (band <= last);
}

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	ms_fx_compressor_record *r = work;
	const ms_fx_compressor_param *p = (const ms_fx_compressor_param *)param;
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	(void)info;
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
	float target = 1.0f, power = 0.0f;
	if (power2 > 1e-30f) {
		const float l = log2_of(power2), over = l * DB_OF_LOG2 - r->threshold, knee = r->soft_knee > 0.0f ? r->soft_knee : 0.0f;
		float cut = 0.0f;                                     /* dB above the threshold that the ratio works on */
		if (over + over >= knee) cut = over;
		else if (over + over > -knee) cut = (over + 0.5f * knee) * (over + 0.5f * knee) / (knee + knee);
		power = exp2_of(0.5f * l);
		target = exp2_of((r->ratio - 1.0f) * cut * (0.5f / DB_OF_LOG2));
	}
	const float time = target < r->current ? r->attack : r->release;
	if (time > STEP) target = r->current + (target - r->current) * (STEP / time);
	/* only these three: the application may change the others at any time */
	r->power = power;
	r->current = target;
	r->mult_by = target * r->makeup_gain;
	fx_put(&r->power, p->record, sizeof r->power);
	fx_put(&r->current, p->record + (uint32_t)offsetof(ms_fx_compressor_record, current), 2 * sizeof r->current);
	fx_wait();
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_FREQUENCY; }
