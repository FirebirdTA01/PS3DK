/* Vectors of sixteen bytes for SPU and host (the host test runs the same code).
   Elements are in the order of the PS3: element 0 is at the lowest address, and
   its first byte is the most significant one.  */
#ifndef PS3DK_EDGE_VEC_H
#define PS3DK_EDGE_VEC_H

#include <stdint.h>

typedef float    vf __attribute__((vector_size(16)));
typedef int32_t  vi __attribute__((vector_size(16)));
typedef uint32_t vu __attribute__((vector_size(16)));
typedef uint16_t vh __attribute__((vector_size(16)));   /* elements 0 and 1 can be the other way round */
typedef uint8_t  vb __attribute__((vector_size(16)));

static inline vf splat(float x) { return (vf){ x, x, x, x }; }
static inline vu splat_u(uint32_t x) { return (vu){ x, x, x, x }; }

/* M is all ones or all zeros in each bit that counts.  GCC makes three
   instructions of the plain form.  */
#ifdef __SPU__
# include <spu_intrinsics.h>
static inline vu pick_u(vi m, vu yes, vu no) { return (vu)spu_sel((vec_uint4)no, (vec_uint4)yes, (vec_uint4)m); }
#else
static inline vu pick_u(vi m, vu yes, vu no) { return (yes & (vu)m) | (no & ~(vu)m); }
#endif
/* Byte numbers, and the same number in every byte.  */
static inline vu count_up(void) { return (vu){ 0x00010203, 0x04050607, 0x08090a0b, 0x0c0d0e0f }; }
static inline vu every(uint32_t n) { return splat_u(n * 0x01010101u); }
/* Ones in the first N bytes, 16 at most.  */
static inline vb first_bytes(uint32_t n) { return (vb)((vb)count_up() < (vb)every(n)); }
static inline vf pick(vi m, vf yes, vf no) { return (vf)pick_u(m, (vu)yes, (vu)no); }
static inline vf vmin(vf a, vf b) { return pick(a < b, a, b); }
static inline vf vmax(vf a, vf b) { return pick(a > b, a, b); }

#ifdef __SPU__
static inline vu load_words(const void *p) { return *(const vu *)p; }
static inline void store_words(void *p, vu v) { *(vu *)p = v; }
static inline vf to_float(vu v) { return (vf)spu_convtf((vec_uint4)v, 0); }
static inline vf to_float_s(vi v) { return (vf)spu_convtf((vec_int4)v, 0); }
/* Towards zero; V is not negative.  */
static inline vu to_uint(vf v) { return (vu)spu_convtu((vec_float4)v, 0); }
static inline vi to_int(vf v) { return (vi)spu_convts((vec_float4)v, 0); }
static inline vf rough_rsqrt(vf v) { return (vf)spu_rsqrte((vec_float4)v); }
static inline vf rough_recip(vf v) { return (vf)spu_re((vec_float4)v); }
static inline vb bytes(vb v, vb order) { return (vb)spu_shuffle((vec_uchar16)v, (vec_uchar16)v, (vec_uchar16)order); }
/* The textures' words have their lowest byte first.  */
static inline uint32_t little(uint32_t x)
{
    const vb order = { 3, 2, 1, 0, 3, 2, 1, 0, 3, 2, 1, 0, 3, 2, 1, 0 };
    return ((vu)bytes((vb)splat_u(x), order))[0];
}
#else
static inline vu swap_words(vu v)
{
    return (vu)__builtin_shuffle((vb)v, (vb){ 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12 });
}
static inline vu load_words(const void *p) { return swap_words(*(const vu *)p); }
static inline void store_words(void *p, vu v) { *(vu *)p = swap_words(v); }
static inline vf to_float(vu v) { return __builtin_convertvector((vi)v, vf); }
static inline vu to_uint(vf v) { return (vu)__builtin_convertvector(v, vi); }
/* ORDER and V count bytes as the PS3 does.  */
static inline vb bytes(vb v, vb order)
{
    return (vb)swap_words((vu)__builtin_shuffle((vb)swap_words((vu)v), (vb)swap_words((vu)order)));
}
static inline uint32_t little(uint32_t x) { return __builtin_bswap32(x); }
static inline vf to_float_s(vi v) { return __builtin_convertvector(v, vf); }
static inline vi to_int(vf v) { return __builtin_convertvector(v, vi); }
static inline vf rough_rsqrt(vf v)
{
    for (int i = 0; i < 4; ++i) v[i] = v[i] > 0 ? 1.0f / __builtin_sqrtf(v[i]) : 0;
    return v;
}
static inline vf rough_recip(vf v)
{
    for (int i = 0; i < 4; ++i) v[i] = v[i] != 0 ? 1.0f / v[i] : 0;
    return v;
}
#endif

/* As bytes(), and 0 where ORDER is 0x80.  */
static inline vb bytes_or_0(vb v, vb order)
{
#ifdef __SPU__
    return bytes(v, order);
#else
    return bytes(v, order) & (vb)(order < 0x80);
#endif
}

/* Bytes 0 to 15 of A, 16 to 31 of B, and 0 where ORDER is 0x80.  */
static inline vb two(vb a, vb b, vb order)
{
#ifdef __SPU__
    return (vb)spu_shuffle((vec_uchar16)a, (vec_uchar16)b, (vec_uchar16)order);
#else
    const vb x = (vb)swap_words((vu)a), y = (vb)swap_words((vu)b), o = (vb)swap_words((vu)order);
    return (vb)swap_words((vu)(__builtin_shuffle(x, y, o) & (vb)(o < 0x80)));
#endif
}

/* The sixteen bytes at P.  Reads only the quadwords that hold them.  */
static inline vb load_bytes(const uint8_t *p)
{
#ifdef __SPU__
    const vec_uchar16 a = *(const vec_uchar16 *)p, b = *(const vec_uchar16 *)(p + 15);
    const vec_ushort8 from = spu_splats((unsigned short)(((uint32_t)p & 15) * 0x0101));
    const vec_ushort8 iota = { 0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f };
    return (vb)spu_shuffle(a, b, (vec_uchar16)spu_add(iota, from));
#else
    vu v;
    __builtin_memcpy(&v, p, 16);
    return (vb)swap_words(v);
#endif
}

/* Estimate and one step more.  The root of 0 is 0.  */
static inline vf rsqrt(vf v)
{
    const vf y = rough_rsqrt(v), h = v * y;
    return y + y * splat(0.5f) * (splat(1.0f) - h * y);
}
static inline vf root(vf v) { return v * rsqrt(v); }
static inline vf recip(vf v)
{
    const vf y = rough_recip(v);
    return y + y * (splat(1.0f) - v * y);
}

static inline vf one_of(vf v, int i) { return splat(v[i]); }

/* Rows to columns.  */
static inline void turn(vf v[4])
{
    const vf ac = __builtin_shuffle(v[0], v[2], (vi){ 0, 4, 1, 5 }), ac2 = __builtin_shuffle(v[0], v[2], (vi){ 2, 6, 3, 7 });
    const vf bd = __builtin_shuffle(v[1], v[3], (vi){ 0, 4, 1, 5 }), bd2 = __builtin_shuffle(v[1], v[3], (vi){ 2, 6, 3, 7 });
    v[0] = __builtin_shuffle(ac, bd, (vi){ 0, 4, 1, 5 });
    v[1] = __builtin_shuffle(ac, bd, (vi){ 2, 6, 3, 7 });
    v[2] = __builtin_shuffle(ac2, bd2, (vi){ 0, 4, 1, 5 });
    v[3] = __builtin_shuffle(ac2, bd2, (vi){ 2, 6, 3, 7 });
}

/* The sums over each of four vectors.  */
static inline vf sums(vf a, vf b, vf c, vf d)
{
    const vf ab = __builtin_shuffle(a, b, (vi){ 0, 4, 1, 5 }) + __builtin_shuffle(a, b, (vi){ 2, 6, 3, 7 });
    const vf cd = __builtin_shuffle(c, d, (vi){ 0, 4, 1, 5 }) + __builtin_shuffle(c, d, (vi){ 2, 6, 3, 7 });
    return __builtin_shuffle(ab, cd, (vi){ 0, 1, 4, 5 }) + __builtin_shuffle(ab, cd, (vi){ 2, 3, 6, 7 });
}

static inline float least(vf v)
{
    v = vmin(v, __builtin_shuffle(v, (vi){ 2, 3, 0, 1 }));
    return vmin(v, __builtin_shuffle(v, (vi){ 1, 0, 3, 2 }))[0];
}

static inline float most(vf v)
{
    v = vmax(v, __builtin_shuffle(v, (vi){ 2, 3, 0, 1 }));
    return vmax(v, __builtin_shuffle(v, (vi){ 1, 0, 3, 2 }))[0];
}

#endif
