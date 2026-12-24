// The pixel formats of libedgepost, for the SPU and the host test.
#ifndef PS3DK_EDGE_POST_CORE_H
#define PS3DK_EDGE_POST_CORE_H

#include <stddef.h>

#include "vec.h"

#ifdef __SPU__
# include <edge/post/edgepost_spu.h>
# include <edge/post/edgepost_rsxtile.h>
typedef qword      Order;
typedef vec_float4 Floats;
typedef vec_uint4  Words;
#else
typedef signed char Order __attribute__((vector_size(16)));
typedef vf Floats;
typedef vu Words;
#endif

#define POST_INLINE inline __attribute__((always_inline))

namespace ps3dk_post {

constexpr vf LUMA = { 0, 0.2126f, 0.7152f, 0.0722f };

// Products of numbers below 65536.
static POST_INLINE vu times(vu a, vu b)
{
#ifdef __SPU__
    return (vu)spu_mulo((vec_ushort8)a, (vec_ushort8)b);
#else
    return a * b;
#endif
}

static POST_INLINE vu least_u(vu a, vu top) { return pick_u((vi)(a > top), top, a); }
static POST_INLINE vf between(vf v, float low, float high) { return vmin(vmax(v, splat(low)), splat(high)); }
static POST_INLINE vu quad(const uint8_t *p, uint32_t i) { return load_words(p + 16 * i); }
static POST_INLINE void put(uint8_t *p, uint32_t i, vu v) { store_words(p + 16 * i, v); }

// 0xffffffff is 1.0.
static POST_INLINE vf from_fixed(vu v)
{
#ifdef __SPU__
    return (vf)spu_convtf((vec_uint4)v, 32);
#else
    return __builtin_convertvector(v, vf) * splat(0x1p-32f);
#endif
}
static POST_INLINE vu to_fixed(vf v)
{
#ifdef __SPU__
    return (vu)spu_convtu((vec_float4)v, 32);
#else
    vu r;
    for (int i = 0; i < 4; ++i) r[i] = v[i] <= 0 ? 0 : v[i] >= 1 ? 0xffffffffu : (uint32_t)(v[i] * 0x1p32f);
    return r;
#endif
}

// Halfwords of two vectors to words, and back: the low half of each word.
constexpr vu LOW_HALVES = { 0x02030607, 0x0a0b0e0f, 0x12131617, 0x1a1b1e1f };
constexpr vu FIRST_HALVES = { 0x80800001, 0x80800203, 0x80800405, 0x80800607 };
constexpr vu LAST_HALVES = { 0x80800809, 0x80800a0b, 0x80800c0d, 0x80800e0f };
static POST_INLINE vu halves(vu a, vu b) { return (vu)two((vb)a, (vb)b, (vb)LOW_HALVES); }
static POST_INLINE vu first_halves(vu v) { return (vu)bytes_or_0((vb)v, (vb)FIRST_HALVES); }
static POST_INLINE vu last_halves(vu v) { return (vu)bytes_or_0((vb)v, (vb)LAST_HALVES); }

// The low bytes of sixteen words.
static POST_INLINE vu low_bytes(vu a, vu b, vu c, vu d)
{
    const vb order = (vb)(vu){ 0x0105090d, 0x1115191d, 0x03070b0f, 0x13171b1f };
    const vu x = a << 16 | b, y = c << 16 | d;      // each word: 0, a, 0, b
    const vb p = two((vb)x, (vb)y, order);          // all of a, all of c, all of b, all of d
    return (vu)bytes(p, (vb)(vu){ 0x00010203, 0x08090a0b, 0x04050607, 0x0c0d0e0f });
}
static POST_INLINE vu byte_words(vu v, uint32_t k)  // words of the bytes 4k to 4k + 3
{
    return (vu)bytes_or_0((vb)v, (vb)((vu){ 0x80808000, 0x80808001, 0x80808002, 0x80808003 } + splat_u(4 * k)));
}

// Half floats in the low halves of words.  Too large: the largest; below 2^-14: 0.
static POST_INLINE vu to_half(vf v)
{
    const vu b = (vu)v, size = b & splat_u(0x7fffffff);
    const vu h = least_u((size >> 13) - splat_u(112 << 10), splat_u(0x7bff));
    return pick_u((vi)(size < splat_u(113u << 23)), splat_u(0), h) | (b >> 16 & splat_u(0x8000));
}
static POST_INLINE vf from_half(vu h)
{
    const vu size = h & splat_u(0x7fff);
    const vf small = to_float(size) * splat(0x1p-24f);
    const vu v = pick_u((vi)(size < splat_u(0x400)), (vu)small, (size << 13) + splat_u(112u << 23));
    return (vf)(v | (h & splat_u(0x8000)) << 16);
}

// V is above 0.
static POST_INLINE vf log_2(vf v)
{
    const vu b = (vu)v;
    const vf power = to_float_s((vi)(b >> 23) - (vi)splat_u(127));
    const vf x = (vf)((b & splat_u(0x7fffff)) | splat_u(0x3f800000));
    vf y = splat(-0.0251234868f);
    y = y * x + splat(0.270040481f);
    y = y * x + splat(-1.24797552f);
    y = y * x + splat(3.24949567f);
    y = y * x + splat(-5.30174485f);
    y = y * x + splat(6.08991866f);
    y = y * x + splat(-3.03460884f);
    return power + y;
}
// V is above -126 and below 127.
static POST_INLINE vf exp_2(vf v)
{
    const vu whole = to_uint(v + splat(127));
    const vf x = v + splat(127) - to_float(whole);
    vf y = splat(0.00189510797f);
    y = y * x + splat(0.00894621981f);
    y = y * x + splat(0.0558632705f);
    y = y * x + splat(0.240140778f);
    y = y * x + splat(0.693154618f);
    y = y * x + splat(0.999999896f);
    return (vf)((vu)y + (whole << 23) - splat_u(127u << 23));
}

// Four pixels.  As rows: V[i] is pixel i (a, r, g, b); turned: V[0] is the alphas.
struct Four { vf v[4]; };

struct Argb8 {
    enum { SIZE = 4, ROWS = 1 };
    static POST_INLINE Four load(const uint8_t *p)
    {
        const vu q = load_words(p);
        const vf s = splat(1.0f / 255);
        return { { to_float(byte_words(q, 0)) * s, to_float(byte_words(q, 1)) * s, to_float(byte_words(q, 2)) * s, to_float(byte_words(q, 3)) * s } };
    }
    static POST_INLINE vu one(vf v) { return to_uint(between(v, 0, 1) * splat(255)); }
    static POST_INLINE void store(uint8_t *p, const Four &f) { store_words(p, low_bytes(one(f.v[0]), one(f.v[1]), one(f.v[2]), one(f.v[3]))); }
};

struct Float4 {
    enum { SIZE = 16, ROWS = 1 };
    static POST_INLINE Four load(const uint8_t *p) { return { { (vf)quad(p, 0), (vf)quad(p, 1), (vf)quad(p, 2), (vf)quad(p, 3) } }; }
    static POST_INLINE void store(uint8_t *p, const Four &f)
    {
        put(p, 3, (vu)f.v[3]);
        put(p, 2, (vu)f.v[2]);
        put(p, 1, (vu)f.v[1]);
        put(p, 0, (vu)f.v[0]);
    }
};

struct Fx16 {
    enum { SIZE = 8, ROWS = 1 };
    static POST_INLINE Four load(const uint8_t *p)
    {
        const vu a = quad(p, 0), b = quad(p, 1);
        const vf s = splat(1.0f / 2048);
        return { { to_float(first_halves(a)) * s, to_float(last_halves(a)) * s, to_float(first_halves(b)) * s, to_float(last_halves(b)) * s } };
    }
    static POST_INLINE vu one(vf v) { return to_uint(vmin(vmax(v, splat(0)) * splat(2048), splat(65535))); }
    static POST_INLINE void store(uint8_t *p, const Four &f)
    {
        put(p, 0, halves(one(f.v[0]), one(f.v[1])));
        put(p, 1, halves(one(f.v[2]), one(f.v[3])));
    }
};

struct Fp16 {
    enum { SIZE = 8, ROWS = 1 };
    static POST_INLINE Four load(const uint8_t *p)
    {
        const vu a = quad(p, 0), b = quad(p, 1);
        return { { from_half(first_halves(a)), from_half(last_halves(a)), from_half(first_halves(b)), from_half(last_halves(b)) } };
    }
    static POST_INLINE void store(uint8_t *p, const Four &f)
    {
        put(p, 0, halves(to_half(f.v[0]), to_half(f.v[1])));
        put(p, 1, halves(to_half(f.v[2]), to_half(f.v[3])));
    }
};

// Luminance and chroma.  The matrix and its inverse are those of the LogLuv
// encoding for shaders that is in general use.
struct Chroma { vu x, y; vf luminance; };
static POST_INLINE Chroma to_chroma(const Four &f)
{
    const vf r = f.v[1], g = f.v[2], b = f.v[3];
    const vf x = r * splat(.2209f) + g * splat(.1138f) + b * splat(.0102f);
    const vf y = r * splat(.3390f) + g * splat(.6780f) + b * splat(.1130f);
    const vf z = r * splat(.4184f) + g * splat(.7319f) + b * splat(.2969f);
    const vf scale = recip(vmax(z, splat(1e-6f))) * splat(255);
    return { to_uint(between(x * scale, 0, 255)), to_uint(between(y * scale, 0, 255)), vmax(y, splat(0)) };
}
static POST_INLINE Four from_chroma(vu cx, vu cy, vf y)
{
    const vf over = y * recip(vmax(to_float(cy), splat(1)));
    const vf x = to_float(cx) * over, z = splat(255) * over;
    return { { splat(0),
               x * splat(6.00136757f) + y * splat(-1.33202861f) + z * splat(.300764843f),
               x * splat(-2.70027384f) + y * splat(3.10288763f) + z * splat(-1.08819194f),
               x * splat(-1.79953896f) + y * splat(-5.77200120f) + z * splat(5.62683746f) } };
}

struct Luv {            // x, y, luminance
    enum { SIZE = 4, ROWS = 0 };
    static POST_INLINE Four load(const uint8_t *p)
    {
        const vu q = load_words(p);
        return from_chroma(q >> 24, q >> 16 & splat_u(255), to_float(q & splat_u(0xffff)) * splat(1.0f / 2048));
    }
    static POST_INLINE void store(uint8_t *p, const Four &f)
    {
        const Chroma c = to_chroma(f);
        store_words(p, c.x << 24 | c.y << 16 | Fx16::one(c.luminance));
    }
};

struct Fp16Luv {        // high byte of the luminance, x, y, low byte
    enum { SIZE = 4, ROWS = 0 };
    static POST_INLINE Four load(const uint8_t *p)
    {
        const vu q = load_words(p);
        return from_chroma(q >> 16 & splat_u(255), q >> 8 & splat_u(255), from_half((q >> 16 & splat_u(0xff00)) | (q & splat_u(255))));
    }
    static POST_INLINE void store(uint8_t *p, const Four &f)
    {
        const Chroma c = to_chroma(f);
        const vu h = to_half(c.luminance);
        store_words(p, (h & splat_u(0xff00)) << 16 | c.x << 16 | c.y << 8 | (h & splat_u(255)));
    }
};

struct LogLuv {         // low byte of the logarithm, x, y, high byte
    enum { SIZE = 4, ROWS = 0 };
    static POST_INLINE Four load(const uint8_t *p)
    {
        const vu q = load_words(p);
        const vf e = to_float((q << 8 & splat_u(0xff00)) | q >> 24);
        return from_chroma(q >> 16 & splat_u(255), q >> 8 & splat_u(255), exp_2(e * splat(1.0f / 512) - splat(63.5f)));
    }
    static POST_INLINE void store(uint8_t *p, const Four &f)
    {
        const Chroma c = to_chroma(f);
        const vu e = to_uint(between(log_2(vmax(c.luminance, splat(1e-6f))) * splat(512) + splat(127 * 256), 0, 65535));
        store_words(p, (e & splat_u(255)) << 24 | c.x << 16 | c.y << 8 | e >> 8);
    }
};

} // namespace ps3dk_post

#endif
