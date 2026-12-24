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

/* A two-pole filter, four samples at a time.  Each output depends on the two before it; written
 * out over four samples it depends on the two before the group, with products of the factors. */
typedef struct fx_biquad {
	vf b0, b1, b2, w0, w1, w2, y1, y2;
} fx_biquad;

static inline void fx_biquad_init(fx_biquad *f, const ms_fx_factors *c)
{
	const float p = c->na1, q = c->na2, h2 = p * p + q, h3 = p * h2 + q * p;
	f->b0 = fx_splat(c->b0); f->b1 = fx_splat(c->b1); f->b2 = fx_splat(c->b2);
	f->w0 = (vf){ 1.0f, p, h2, h3 };
	f->w1 = (vf){ 0.0f, 1.0f, p, h2 };
	f->w2 = (vf){ 0.0f, 0.0f, 1.0f, p };
	f->y1 = (vf){ p, h2, h3, p * h3 + q * h2 };
	f->y2 = (vf){ q, p * q, q * h2, q * h3 };
}

/* `x` and `y` hold the last four inputs and outputs. */
static inline vf fx_biquad_step(const fx_biquad *f, vf in, vf *x, vf *y)
{
	const vf in1 = __builtin_shuffle(*x, in, (vi){ 3, 4, 5, 6 }), in2 = __builtin_shuffle(*x, in, (vi){ 2, 3, 4, 5 });
	const vf w = f->b0 * in + f->b1 * in1 + f->b2 * in2;
	const vf w3 = (vf)((vi)w & (vi){ 0, 0, 0, -1 });
	const vf out = w3 + f->w0 * fx_splat(w[0]) + f->w1 * fx_splat(w[1]) + f->w2 * fx_splat(w[2])
	             + f->y1 * fx_splat((*y)[3]) + f->y2 * fx_splat((*y)[2]);
	*x = in;
	*y = out;
	return out;
}

#endif
