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
#define FX_TAG ((unsigned)CELL_MS_EFFECT_DMA_TAG)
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
static inline float fabsf_(float a) { return a < 0.0f ? -a : a; }
static inline vf fx_abs(vf a) { return (vf)((vi)a & (vi){ 0x7fffffff, 0x7fffffff, 0x7fffffff, 0x7fffffff }); }
static inline vf fx_sign_of(vf mag, vf sign)
{
	const vi s = { INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN };
	return (vf)((vi)mag | ((vi)sign & s));
}
static inline vf fx_unit(vf a) { return fx_max(fx_min(a, fx_splat(1.0f)), fx_splat(-1.0f)); }

/* The channel a call works for: a stream is channel 0. */
static inline int fx_channel(const CellMSEffectInfo *info) { return info->call < 0 ? 0 : info->call & 7; }

/* The filter of ms_fx_factors, four samples at a time.  `gives` and `leaves` are what comes out and what the
 * integrators hold after a click in each of the four samples. */
typedef struct fx_filter { vf gives[4], leaves[4], low, high; } fx_filter;

static inline void fx_filter_init(fx_filter *f, const ms_fx_factors *s)
{
	const vf wide = fx_splat(s->wide), deep = fx_splat(s->deep), first = fx_splat(s->first), none = fx_splat(0.0f);
	const vf high = fx_splat(s->high);
	f->low = fx_splat(s->low);
	f->high = high * (vf){ 1.0f, -1.0f, 1.0f, -1.0f };
	vf c = none - wide, b = deep, y[4] = { first };
	f->leaves[3] = __builtin_shuffle(c, b, (vi){ 0, 4, 0, 4 });
	for (int i = 1; i < 4; i++) {
		const vf d = none - b - c;
		y[i] = first * d + f->low * b + high * c;
		b = b + deep * d;
		c = none - (c + wide * d);
		f->leaves[3 - i] = __builtin_shuffle(c, b, (vi){ 0, 4, 0, 4 });       /* a click i samples before the end */
	}
	const vf click = __builtin_shuffle(__builtin_shuffle(y[0], y[1], (vi){ 0, 4, 0, 4 }), __builtin_shuffle(y[2], y[3], (vi){ 0, 4, 0, 4 }), (vi){ 0, 1, 4, 5 });
	f->gives[0] = click;
	f->gives[1] = __builtin_shuffle(none, click, (vi){ 0, 4, 5, 6 });
	f->gives[2] = __builtin_shuffle(none, click, (vi){ 0, 0, 4, 5 });
	f->gives[3] = __builtin_shuffle(none, click, (vi){ 0, 0, 0, 4 });
}

/* What the integrators hold: c and b, twice, and what the last rounding took from them. */
typedef struct fx_state { vf held, rest; } fx_state;

/* One value in all four places; the SPU needs fewer instructions for this than for fx_splat() of an element. */
static inline vf fx_lane0(vf a) { return __builtin_shuffle(a, (vi){ 0, 0, 0, 0 }); }
static inline vf fx_lane1(vf a) { return __builtin_shuffle(a, (vi){ 1, 1, 1, 1 }); }

static inline vf fx_filter_step(const fx_filter *f, vf in, fx_state *s)
{
	const vf turns = { 1.0f, -1.0f, 1.0f, -1.0f }, c = fx_lane0(s->held), b = fx_lane1(s->held);
	/* The larger one first: where it is all of the input, the rest of the other one must still die away. */
	const vi steady = fx_abs(b) > fx_abs(c);
	const vf d = in - fx_pick(steady, b, c * turns) - fx_pick(steady, c * turns, b) - (fx_lane1(s->rest) + fx_lane0(s->rest) * turns);
	const vf d0 = fx_splat(d[0]), d1 = fx_splat(d[1]), d2 = fx_splat(d[2]), d3 = fx_splat(d[3]);
	const vf more = s->rest + (f->leaves[0] * d0 + f->leaves[1] * d1 + f->leaves[2] * d2 + f->leaves[3] * d3), held = s->held + more;
	s->rest = more - (held - s->held);
	s->held = held;
	return f->low * b + f->high * c + (f->gives[0] * d0 + f->gives[1] * d1 + f->gives[2] * d2 + f->gives[3] * d3);
}

/* From the last block and for the next.  A new corner keeps g c.  There is room for one rest: the larger one's,
 * the other is as small as what it belongs to. */
static inline fx_state fx_held(const ms_fx_past *p, const ms_fx_factors *f)
{
	const float c = p->g == f->g ? p->c : p->c * p->g * f->per_g;
	const int steady = fabsf_(p->b) > fabsf_(p->c);
	const float rc = steady || p->g != f->g ? 0.0f : p->rest, rb = steady ? p->rest : 0.0f;
	return (fx_state){ { c, p->b, c, p->b }, { rc, rb, rc, rb } };
}
static inline ms_fx_past fx_past(const fx_state *s, const ms_fx_factors *f)
{
	return (ms_fx_past){ s->held[0], s->held[1], f->g, s->rest[fabsf_(s->held[1]) > fabsf_(s->held[0])] };
}

#endif
