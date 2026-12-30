/* Stand-ins for the few SPU intrinsics of ms_adpcm.c, one element wide, on the bits and with the SPU's numbers:
 * exponent 255 is an ordinary one, there are no infinities and no values below the smallest normal one, a sum is cut
 * toward zero once, and what is too large becomes the largest number. */
#ifndef ADPCM_SPU_STANDIN_H
#define ADPCM_SPU_STANDIN_H
#include <stdint.h>
#include <string.h>
typedef float spu_float __attribute__((vector_size(16)));
typedef int32_t spu_int __attribute__((vector_size(16)));
typedef uint32_t spu_uint __attribute__((vector_size(16)));
#define vector __attribute__((vector_size(16)))

static inline uint32_t standin_madd(uint32_t a, uint32_t b, uint32_t c)
{
	const uint32_t x[3] = { a, b, c };
	unsigned __int128 m[3]; int e[3];
	for (int i = 0; i < 3; i++) {
		e[i] = (int)(x[i] >> 23 & 255u) - 150;
		m[i] = e[i] > -150 ? (x[i] & 0x7FFFFFu) | 0x800000u : 0;
	}
	unsigned __int128 p = m[0] * m[1], q = m[2];
	const int pn = (int)((a ^ b) >> 31), qn = (int)(c >> 31), pe = e[0] + e[1], qe = e[2];
	/* both in units 120 bits below the top of the greater one; what falls below them is only remembered */
	const int top = !p || (q && qe + 24 > pe + 48) ? qe + 24 : pe + 48, unit = top - 120;
	int below = 0;
	if (!p) {} else if (pe >= unit) p <<= pe - unit; else { const int d = unit - pe; below |= d > 47 ? p != 0 : (p & (((unsigned __int128)1 << d) - 1)) != 0; p = d > 47 ? 0 : p >> d; }
	if (!q) {} else if (qe >= unit) q <<= qe - unit; else { const int d = unit - qe; below |= d > 23 ? q != 0 : (q & (((unsigned __int128)1 << d) - 1)) != 0; q = d > 23 ? 0 : q >> d; }
	const int neg = pn == qn ? pn : p > q ? pn : qn;
	unsigned __int128 s = pn == qn ? p + q : p > q ? p - q - (unsigned)below : q - p - (unsigned)below;
	if (p == q && pn != qn) s = 0;
	if (!s) return 0;
	int up = 0; while (s >> 24) { s >>= 1; up++; } while (!(s >> 23)) { s <<= 1; up--; }
	const int ex = up + unit + 150;
	return ex <= 0 ? 0 : (uint32_t)neg << 31 | (ex > 255 ? 0x7FFFFFFFu : (uint32_t)ex << 23 | ((uint32_t)s & 0x7FFFFFu));
}
#define standin_bits(v) (((spu_uint)(v))[0])
static inline spu_float standin_vector(uint32_t b) { spu_uint r = { b }; return (spu_float)r; }
static inline spu_float spu_madd(spu_float a, spu_float b, spu_float c) { return standin_vector(standin_madd(standin_bits(a), standin_bits(b), standin_bits(c))); }
static inline spu_float spu_mul(spu_float a, spu_float b) { return standin_vector(standin_madd(standin_bits(a), standin_bits(b), 0)); }
static inline spu_int spu_convts(spu_float v, int s)   /* toward zero, limited to 32 bits */
{
	(void)s;
	const uint32_t b = standin_bits(v); const int ex = (int)(b >> 23 & 255u) - 150; const uint32_t m = (b & 0x7FFFFFu) | 0x800000u;
	spu_int r = { 0 };
	if (ex >= 8) r[0] = b >> 31 ? INT32_MIN : INT32_MAX;
	else if (ex > -24) { r[0] = (int32_t)(ex >= 0 ? m << ex : m >> -ex); if (b >> 31) r[0] = -r[0]; }
	return r;
}
static inline spu_float spu_sel(spu_float a, spu_float b, spu_uint mask)
{
	return standin_vector((standin_bits(a) & ~mask[0]) | (standin_bits(b) & mask[0]));
}
static inline int64_t standin_order(uint32_t b) { const int64_t m = b & 0x7FFFFFFFu; return m < 0x800000 ? 0 : b >> 31 ? -m : m; }
static inline spu_float standin_from_int(spu_int v)   /* toward zero */
{
	const int neg = v[0] < 0; uint32_t m = neg ? 0u - (uint32_t)v[0] : (uint32_t)v[0], cut = 0;
	while (m >> cut >> 24) cut++;
	spu_float r = { (float)(m >> cut << cut) }; if (neg) r[0] = -r[0];
	return r;
}
#define spu_convtf(v, s) ((void)(s), standin_from_int(v))
static inline spu_uint spu_cmpgt(spu_float a, spu_float b) { spu_uint r = { standin_order(standin_bits(a)) > standin_order(standin_bits(b)) ? 0xFFFFFFFFu : 0u }; return r; }
static inline spu_uint standin_u(uint32_t x) { spu_uint r = { x }; return r; }
static inline spu_int standin_i(int32_t x) { spu_int r = { x }; return r; }
static inline spu_float standin_f(float x) { spu_float r = { x }; return r; }
#define standin_make(x) _Generic((x), uint32_t: standin_u, int32_t: standin_i, float: standin_f)(x)
#define spu_promote(x, n) ((void)(n), standin_make(x))
#define spu_splats(x) standin_make(x)
#define spu_extract(v, n) ((v)[n])
#endif
