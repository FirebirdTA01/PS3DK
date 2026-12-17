/* Vectors of sixteen bytes for SPU and host (the host test runs the same code).
   Elements are in the order of the PS3: element 0 is at the lowest address, and
   its first byte is the most significant one.  */
#ifndef PS3DK_EDGE_VEC_H
#define PS3DK_EDGE_VEC_H

#include <stdint.h>

typedef float    vf __attribute__((vector_size(16)));
typedef int32_t  vi __attribute__((vector_size(16)));
typedef uint32_t vu __attribute__((vector_size(16)));
typedef uint8_t  vb __attribute__((vector_size(16)));

static inline vf splat(float x) { return (vf){ x, x, x, x }; }
static inline vu splat_u(uint32_t x) { return (vu){ x, x, x, x }; }

/* M is all ones or all zeros in each element.  */
static inline vf pick(vi m, vf yes, vf no) { return (vf)(((vi)yes & m) | ((vi)no & ~m)); }
static inline vu pick_u(vi m, vu yes, vu no) { return (yes & (vu)m) | (no & ~(vu)m); }
static inline vf vmin(vf a, vf b) { return pick(a < b, a, b); }
static inline vf vmax(vf a, vf b) { return pick(a > b, a, b); }

#ifdef __SPU__
# include <spu_intrinsics.h>
static inline vu load_words(const void *p) { return *(const vu *)p; }
static inline void store_words(void *p, vu v) { *(vu *)p = v; }
static inline vf to_float(vu v) { return (vf)spu_convtf((vec_uint4)v, 0); }
/* Towards zero; V is not negative.  */
static inline vu to_uint(vf v) { return (vu)spu_convtu((vec_float4)v, 0); }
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
#endif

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
