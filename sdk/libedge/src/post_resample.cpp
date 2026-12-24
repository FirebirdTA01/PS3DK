// libedgepost: half and double size, and the Gauss filters.
#include "post_core.h"

using namespace ps3dk_post;

namespace {

constexpr vu EVEN_WORDS = { 0x00010203, 0x08090a0b, 0x10111213, 0x18191a1b };
constexpr vu ODD_WORDS = { 0x04050607, 0x0c0d0e0f, 0x14151617, 0x1c1d1e1f };
constexpr vu FIRST_PAIRS = { 0x00010203, 0x04050607, 0x10111213, 0x14151617 };
constexpr vu LAST_PAIRS = { 0x08090a0b, 0x0c0d0e0f, 0x18191a1b, 0x1c1d1e1f };
constexpr vu MIX_FIRST = { 0x00010203, 0x10111213, 0x04050607, 0x14151617 };
constexpr vu MIX_LAST = { 0x08090a0b, 0x18191a1b, 0x0c0d0e0f, 0x1c1d1e1f };

POST_INLINE vu of_two(vu a, vu b, vu order) { return (vu)two((vb)a, (vb)b, (vb)order); }

// The mean of bytes, up; of halfwords, down.
POST_INLINE vu mean_8(vu a, vu b)
{
#ifdef __SPU__
    return (vu)spu_avg((vec_uchar16)a, (vec_uchar16)b);
#else
    return (a | b) - ((a ^ b) >> 1 & splat_u(0x7f7f7f7f));
#endif
}
POST_INLINE vu mean_16(vu a, vu b) { return (a & b) + ((a ^ b) >> 1 & splat_u(0x7fff7fff)); }

// Rows to one of half the width.  F takes first the two rows, then neighbours.
template <class F>
POST_INLINE void down(void *output, const void *input, uint32_t stride, uint32_t quads, vu even, vu odd, F f)
{
    const uint8_t *a = (const uint8_t *)input, *b = a + stride;
    uint8_t *out = (uint8_t *)output;
#pragma GCC unroll 4
    for (uint32_t i = 0; i < quads; ++i) {
        const vu x = f(quad(a, 2 * i), quad(b, 2 * i)), y = f(quad(a, 2 * i + 1), quad(b, 2 * i + 1));
        put(out, i, f(of_two(x, y, even), of_two(x, y, odd)));
    }
}

template <class F>
POST_INLINE void down_floats(void *output, const void *input, uint32_t stride, uint32_t count, F f)
{
    down(output, input, stride, (count + 3) / 4, EVEN_WORDS, ODD_WORDS, [=](vu x, vu y) { return (vu)f((vf)x, (vf)y); });
}

// The weights are 9, 3, 3 and 1 of 16.
struct Up8 {
    enum { SIZE = 4 };
    struct Sum { vu even, odd; };       // two bytes of each word, as halfwords
    static POST_INLINE Sum column(vu c, vu n)
    {
        const vu m = splat_u(0x00ff00ff), e = c >> 8 & m, o = c & m;
        return { e + e + e + (n >> 8 & m), o + o + o + (n & m) };
    }
    static POST_INLINE vu join(const Sum &c, const Sum &n)
    {
        const vu e = c.even + c.even + c.even + n.even, o = c.odd + c.odd + c.odd + n.odd;
        return (e << 4 & splat_u(0xff00ff00)) | (o >> 4 & splat_u(0x00ff00ff));
    }
};
struct Up16 {
    enum { SIZE = 8 };
    struct Sum { vu even, odd; };
    static POST_INLINE Sum column(vu c, vu n)
    {
        const vu m = splat_u(0xffff), e = c >> 16, o = c & m;
        return { e + e + e + (n >> 16), o + o + o + (n & m) };
    }
    static POST_INLINE vu join(const Sum &c, const Sum &n)
    {
        const vu e = c.even + c.even + c.even + n.even, o = c.odd + c.odd + c.odd + n.odd;
        return (e << 12 & splat_u(0xffff0000)) | o >> 4;
    }
};
struct UpFloat {
    enum { SIZE = 4 };
    typedef vf Sum;
    static POST_INLINE Sum column(vu c, vu n) { return (vf)c * splat(3) + (vf)n; }
    static POST_INLINE vu join(Sum c, Sum n) { return (vu)((c * splat(3) + n) * splat(1.0f / 16)); }
};

template <class Kind>
POST_INLINE void up(void *output, const void *input, uint32_t istride, uint32_t ostride, uint32_t count)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    const vu first = Kind::SIZE == 4 ? MIX_FIRST : FIRST_PAIRS, last = Kind::SIZE == 4 ? MIX_LAST : LAST_PAIRS;
    const int32_t size = Kind::SIZE;
    for (uint32_t i = 0; i < count * Kind::SIZE / 32; ++i, in += 16, out += 32) {
        const vu c = load_words(in), l = (vu)load_bytes(in - size), r = (vu)load_bytes(in + size);
#pragma GCC unroll 2
        for (uint32_t row = 0; row < 2; ++row) {
            const uint8_t *next = row ? in + istride : in - istride;
            const typename Kind::Sum mid = Kind::column(c, load_words(next));
            const vu x = Kind::join(mid, Kind::column(l, (vu)load_bytes(next - size)));
            const vu y = Kind::join(mid, Kind::column(r, (vu)load_bytes(next + size)));
            put(out + row * ostride, 0, of_two(x, y, first));
            put(out + row * ostride, 1, of_two(x, y, last));
        }
    }
}

// Two pixels with the same weight at a time.  Weights of bytes: 32768 is 1.0.
struct Weights8 {
    vu w[4];
    explicit POST_INLINE Weights8(vf v)
    {
        const vu f = to_uint(between(v, 0, 1) * splat(32768) + splat(0.5f));
#pragma GCC unroll 4
        for (int i = 0; i < 4; ++i) w[i] = (vu)one_of((vf)f, i);
    }
    POST_INLINE vu operator()(const vu p[7]) const
    {
        const vu m = splat_u(255);
        vu r = splat_u(0);
#pragma GCC unroll 4
        for (int shift = 0; shift < 32; shift += 8) {
            const auto at = [&](int i) { return p[i] >> shift & m; };
            const vu s = times(at(3), w[0]) + times(at(2) + at(4), w[1]) + times(at(1) + at(5), w[2]) + times(at(0) + at(6), w[3]);
            // Cut off; the 128 is for weights that were rounded down.
            r |= least_u((s + splat_u(128)) >> 15, m) << shift;
        }
        return r;
    }
};
struct WeightsF {
    vf w[4];
    explicit POST_INLINE WeightsF(vf v) : w{ one_of(v, 0), one_of(v, 1), one_of(v, 2), one_of(v, 3) } {}
    POST_INLINE vu operator()(const vu p[7]) const
    {
        const auto at = [&](int i) { return (vf)p[i]; };
        return (vu)(at(3) * w[0] + (at(2) + at(4)) * w[1] + (at(1) + at(5)) * w[2] + (at(0) + at(6)) * w[3]);
    }
};

template <class W>
POST_INLINE void across(void *output, const void *input, uint32_t count, vf weights)
{
    const W w(weights);
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    vu a = load_words(in - 16), b = load_words(in);
    for (uint32_t i = 0; i < (count + 3) / 4; ++i) {
        const vu c = quad(in, i + 1);
        const vu p[7] = { of_two(a, b, count_up() + every(4)), of_two(a, b, count_up() + every(8)), of_two(a, b, count_up() + every(12)), b,
                          of_two(b, c, count_up() + every(4)), of_two(b, c, count_up() + every(8)), of_two(b, c, count_up() + every(12)) };
        put(out, i, w(p));
        a = b;
        b = c;
    }
}

template <class W>
POST_INLINE void along(void *output, const void *input, int32_t stride, uint32_t count, vf weights)
{
    const W w(weights);
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
#pragma GCC unroll 2
    for (uint32_t i = 0; i < (count + 3) / 4; ++i, in += 16) {
        const vu p[7] = { load_words(in - 3 * stride), load_words(in - 2 * stride), load_words(in - stride), load_words(in),
                          load_words(in + stride), load_words(in + 2 * stride), load_words(in + 3 * stride) };
        put(out, i, w(p));
    }
}

} // namespace

extern "C" {

void edgePostDownsample8(void *output, const void *input, uint32_t stride, uint32_t count)
{
    down(output, input, stride, (count + 3) / 4, EVEN_WORDS, ODD_WORDS, mean_8);
}
void edgePostDownsample16(void *output, const void *input, uint32_t stride, uint32_t count)
{
    down(output, input, stride, (count + 1) / 2, FIRST_PAIRS, LAST_PAIRS, mean_16);
}
void edgePostDownsampleF(void *output, const void *input, uint32_t stride, uint32_t count)
{
    down_floats(output, input, stride, count, [](vf x, vf y) { return (x + y) * splat(0.5f); });
}
void edgePostDownsampleFloatMin(void *output, const void *input, uint32_t stride, uint32_t count)
{
    down_floats(output, input, stride, count, [](vf x, vf y) { return vmin(x, y); });
}
void edgePostDownsampleFloatMax(void *output, const void *input, uint32_t stride, uint32_t count)
{
    down_floats(output, input, stride, count, [](vf x, vf y) { return vmax(x, y); });
}
void edgePostNearestDownsample(void *output, const void *input, uint32_t count)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
#pragma GCC unroll 4
    for (uint32_t i = 0; i < (count + 3) / 4; ++i) put(out, i, of_two(quad(in, 2 * i), quad(in, 2 * i + 1), EVEN_WORDS));
}

void edgePostUpsample8(void *output, const void *input, uint32_t istride, uint32_t ostride, uint32_t count)
{
    up<Up8>(output, input, istride, ostride, count);
}
void edgePostUpsample16(void *output, const void *input, uint32_t istride, uint32_t ostride, uint32_t count)
{
    up<Up16>(output, input, istride, ostride, count);
}
void edgePostUpsampleF(void *output, const void *input, uint32_t istride, uint32_t ostride, uint32_t count)
{
    up<UpFloat>(output, input, istride, ostride, count);
}

void edgePostGauss7x1_8(void *output, const void *input, uint32_t count, Floats weights) { across<Weights8>(output, input, count, (vf)weights); }
void edgePostGauss7x1F(void *output, const void *input, uint32_t count, Floats weights) { across<WeightsF>(output, input, count, (vf)weights); }
void edgePostGauss1x7_8(void *output, const void *input, uint32_t stride, uint32_t count, Floats weights)
{
    along<Weights8>(output, input, (int32_t)stride, count, (vf)weights);
}
void edgePostGauss1x7F(void *output, const void *input, uint32_t stride, uint32_t count, Floats weights)
{
    along<WeightsF>(output, input, (int32_t)stride, count, (vf)weights);
}

} // extern "C"
