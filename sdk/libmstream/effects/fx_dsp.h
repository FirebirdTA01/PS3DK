/* libmstream's ready-made effects: what their SPU programs share.
 *
 * The code uses the compiler's vector types, so that the host tests build the same sources.
 * An effect is called for blocks of 1024 samples that start 512 apart.  Whatever it remembers
 * is therefore the state after 512 samples: the next block starts there. */
#ifndef MS_FX_DSP_H
#define MS_FX_DSP_H

#include <stddef.h>
#include <stdint.h>

#include <cell/mstream_effect.h>

#include "ms_fxlib.h"

typedef float   vf __attribute__((vector_size(16)));
typedef int32_t vi __attribute__((vector_size(16)));
typedef uint32_t vu __attribute__((vector_size(16)));

#define QUADS      (CELL_MS_EFFECT_BLOCK / 4)
#define HALF_QUADS (QUADS / 2)

/* How much of a block of samples an effect reads and writes: a short block has fewer than 1024. */
static inline int fx_quads(const CellMSEffectInfo *info)
{
	return info->samples > 0 && info->samples < CELL_MS_EFFECT_BLOCK ? info->samples / 4 : QUADS;
}

#ifdef __SPU__
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#define FX_TAG 2u
static inline void fx_get(void *ls, uint32_t ea, uint32_t bytes) { mfc_get(ls, ea, bytes, FX_TAG, 0, 0); }
static inline void fx_put(const void *ls, uint32_t ea, uint32_t bytes) { mfc_put((volatile void *)ls, ea, bytes, FX_TAG, 0, 0); }
static inline void fx_wait(void) { mfc_write_tag_mask(1u << FX_TAG); (void)mfc_read_tag_status_all(); }
static inline vf fx_float(vi a) { return (vf)spu_convtf((vec_int4)a, 0); }
#else
void fx_get(void *ls, uint32_t ea, uint32_t bytes);
void fx_put(const void *ls, uint32_t ea, uint32_t bytes);
static inline void fx_wait(void) { }
static inline vf fx_float(vi a) { return __builtin_convertvector(a, vf); }
#endif

static inline vf fx_splat(float a) { return (vf){ a, a, a, a }; }
static inline vf fx_pick(vi mask, vf yes, vf no) { return (vf)((mask & (vi)yes) | (~mask & (vi)no)); }
static inline vf fx_min(vf a, vf b) { return fx_pick(a < b, a, b); }
static inline vf fx_max(vf a, vf b) { return fx_pick(a > b, a, b); }
static inline vf fx_abs(vf a) { return (vf)((vi)a & (vi){ 0x7fffffff, 0x7fffffff, 0x7fffffff, 0x7fffffff }); }
static inline vf fx_sign_of(vf mag, vf sign)
{
	const vi s = { INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN };
	return (vf)((vi)mag | ((vi)sign & s));
}
static inline vf fx_unit(vf a) { return fx_max(fx_min(a, fx_splat(1.0f)), fx_splat(-1.0f)); }

/* The channel a call works for: a stream is channel 0. */
static inline int fx_channel(const CellMSEffectInfo *info) { return info->call < 0 ? 0 : info->call & 7; }

/* The filter of ms_fx_factors, four samples at a time: the outputs and what the integrators hold after them
 * are sums of the four inputs and the two values held before, each times what it alone would give. */
typedef struct fx_filter { vf gives[6], leaves[6]; } fx_filter;

static inline void fx_filter_init(fx_filter *f, const ms_fx_factors *c)
{
	const vf a1 = fx_splat(c->a1), a2 = fx_splat(c->a2), a3 = fx_splat(c->a3), m0 = fx_splat(c->m0), m1 = fx_splat(c->m1), m2 = fx_splat(c->m2);
	/* three filters side by side: one gets a click, one starts with a = 1, one with b = 1 */
	vf x = { 1.0f, 0.0f, 0.0f, 0.0f }, a = { 0.0f, 1.0f, 0.0f, 0.0f }, b = { 0.0f, 0.0f, 1.0f, 0.0f }, y[4];
	for (int i = 0; i < 4; i++) {
		const vf d = x - b, band = a1 * a + a2 * d, low = b + a2 * a + a3 * d;
		y[i] = m0 * x + m1 * band + m2 * low;
		a = band + band - a;
		b = low + low - b;
		f->leaves[3 - i] = __builtin_shuffle(a, b, (vi){ 0, 4, 3, 7 });       /* a click i samples before the end */
		x = fx_splat(0.0f);
	}
	f->leaves[4] = __builtin_shuffle(a, b, (vi){ 1, 5, 3, 7 });
	f->leaves[5] = __builtin_shuffle(a, b, (vi){ 2, 6, 3, 7 });
	const vf y01 = __builtin_shuffle(y[0], y[1], (vi){ 0, 4, 1, 5 }), y23 = __builtin_shuffle(y[2], y[3], (vi){ 0, 4, 1, 5 });
	const vf none = fx_splat(0.0f), click = __builtin_shuffle(y01, y23, (vi){ 0, 1, 4, 5 });
	f->gives[0] = click;
	f->gives[1] = __builtin_shuffle(none, click, (vi){ 0, 4, 5, 6 });
	f->gives[2] = __builtin_shuffle(none, click, (vi){ 0, 0, 4, 5 });
	f->gives[3] = __builtin_shuffle(none, click, (vi){ 0, 0, 0, 4 });
	f->gives[4] = __builtin_shuffle(y01, y23, (vi){ 2, 3, 6, 7 });
	f->gives[5] = (vf){ y[0][2], y[1][2], y[2][2], y[3][2] };
}

/* `held` holds a and b. */
static inline vf fx_filter_step(const fx_filter *f, vf in, vf *held)
{
	const vf x0 = fx_splat(in[0]), x1 = fx_splat(in[1]), x2 = fx_splat(in[2]), x3 = fx_splat(in[3]), a = fx_splat((*held)[0]), b = fx_splat((*held)[1]);
	*held = f->leaves[0] * x0 + f->leaves[1] * x1 + f->leaves[2] * x2 + f->leaves[3] * x3 + f->leaves[4] * a + f->leaves[5] * b;
	return f->gives[0] * x0 + f->gives[1] * x1 + f->gives[2] * x2 + f->gives[3] * x3 + f->gives[4] * a + f->gives[5] * b;
}

static inline vf fx_held(const ms_fx_past *p) { return (vf){ p->a, p->b, 0.0f, 0.0f }; }

#endif
