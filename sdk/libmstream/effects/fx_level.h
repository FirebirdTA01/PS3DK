/* libmstream's ready-made effects: levels, and the gain that a compressor makes of one. */
#ifndef MS_FX_LEVEL_H
#define MS_FX_LEVEL_H

#include "fx_dsp.h"

#define STEP        (1024.0f / MS_FX_RATE)                    /* seconds that one block counts for */
#define SCALE2      (0.00338291f * 0.00338291f)               /* of the power of a spectrum, squared (measured) */
#define DB_OF_LOG2  3.0102999566f                             /* 10 log10(x) = this times log2(x) */

static inline float root_of(float x)
{
	if (!(x > 1e-30f)) return 0.0f;
	union { float f; int32_t i; } u = { x };
	u.i = 0x5f3759df - (u.i >> 1);
	float r = u.f;
	for (int k = 0; k < 3; k++) r = r * (1.5f - 0.5f * x * r * r);
	return x * r;
}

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

/* One step of the gain (current, mult_by) for a level whose square has the logarithm `l` to base 2; `loud`
 * is 0 for silence.  The application's record gets these two only: it may change the others at any time. */
static inline void fx_compress(ms_fx_compressor_record *r, uint32_t ea, int loud, float l)
{
	float target = 1.0f;
	if (loud) {
		const float over = l * DB_OF_LOG2 - r->threshold, knee = r->soft_knee > 0.0f ? r->soft_knee : 0.0f;
		float cut = 0.0f;                                     /* dB above the threshold that the ratio works on */
		if (over + over >= knee) cut = over;
		else if (over + over > -knee) cut = (over + 0.5f * knee) * (over + 0.5f * knee) / (knee + knee);
		target = exp2_of((r->ratio - 1.0f) * cut * (0.5f / DB_OF_LOG2));
	}
	const float time = target < r->current ? r->attack : r->release;
	if (time > STEP) target = r->current + (target - r->current) * (STEP / time);
	r->current = target;
	r->mult_by = target * r->makeup_gain;
	fx_put(&r->current, ea + (uint32_t)offsetof(ms_fx_compressor_record, current), 2 * sizeof r->current);
}

#endif
