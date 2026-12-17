// libedgepost: morphological antialiasing, the work on rows of pixels.
//
// After A. Reshetov, "Morphological Antialiasing" (2009).  An edge between two rows
// is a run of pixels.  Where a run ends, the outline goes on up or down.  The real
// outline is taken as a straight line from the middle of that step to the middle of
// the run; each pixel gets as much of its neighbour as the line cuts off.
//
// A run with a step at one end only is often a straight edge that meets another
// outline.  It counts as no longer than ONE_END pixels, or that edge would get a
// grey line along half its length.
#include "mlaa_core.h"

#define MLAA_INLINE inline __attribute__((always_inline))

namespace ps3dk_mlaa {

namespace {

constexpr uint32_t COLORS = 0x00ffffff, ONE_END = 16;

#ifdef __SPU__
MLAA_INLINE vu min_bytes(vu a, vu b)
{
    const vec_uchar16 x = (vec_uchar16)a, y = (vec_uchar16)b;
    return (vu)spu_sel(x, y, spu_cmpgt(x, y));
}
MLAA_INLINE vu max_bytes(vu a, vu b)
{
    const vec_uchar16 x = (vec_uchar16)a, y = (vec_uchar16)b;
    return (vu)spu_sel(y, x, spu_cmpgt(x, y));
}
MLAA_INLINE vu different(vu a, vu b, vu limit)          // not 0 in words with a byte above LIMIT
{
    return (vu)spu_cmpgt(spu_absd((vec_uchar16)a, (vec_uchar16)b), (vec_uchar16)limit);
}
MLAA_INLINE uint32_t four_bits(vu v) { return spu_extract(spu_gather(spu_cmpgt((vec_uint4)v, 0)), 0); }
MLAA_INLINE uint32_t zeros(uint32_t v) { return spu_extract(spu_cntlz(spu_promote(v, 0)), 0); }
MLAA_INLINE vu product(vu a, vu b) { return (vu)spu_mulo((vec_ushort8)a, (vec_ushort8)b); }
#else
MLAA_INLINE vu min_bytes(vu a, vu b) { const vb x = (vb)a, y = (vb)b, m = (vb)(x < y); return (vu)((x & m) | (y & ~m)); }
MLAA_INLINE vu max_bytes(vu a, vu b) { const vb x = (vb)a, y = (vb)b, m = (vb)(x > y); return (vu)((x & m) | (y & ~m)); }
MLAA_INLINE vu different(vu a, vu b, vu limit)
{
    const vb d = (vb)max_bytes(a, b) - (vb)min_bytes(a, b);
    return (vu)(d > (vb)limit);
}
MLAA_INLINE uint32_t four_bits(vu v) { return (v[0] != 0) << 3 | (v[1] != 0) << 2 | (v[2] != 0) << 1 | (v[3] != 0); }
MLAA_INLINE uint32_t zeros(uint32_t v) { return v ? __builtin_clz(v) : 32; }
MLAA_INLINE vu product(vu a, vu b) { return a * b; }
#endif

MLAA_INLINE vu at(const vu *row, uint32_t i) { return load_words(row + i); }

// Pixels 1 to 4 of eight.
MLAA_INLINE vu next_pixels(vu a, vu b) { return (vu)two((vb)a, (vb)b, (vb)(count_up() + every(4))); }

// Pixels are words in the order of the PS3.
#ifdef __SPU__
MLAA_INLINE uint32_t load_pixel(const uint32_t *p) { return *p; }
MLAA_INLINE void store_pixel(uint32_t *p, uint32_t v) { *p = v; }
#else
MLAA_INLINE uint32_t load_pixel(const uint32_t *p) { return __builtin_bswap32(*p); }
MLAA_INLINE void store_pixel(uint32_t *p, uint32_t v) { *p = __builtin_bswap32(v); }
#endif

MLAA_INLINE uint32_t bit(const uint32_t *bits, uint32_t x) { return bits[x / 32] >> (31 - x % 32) & 1; }

// The first pixel from X on, below LAST, whose bit is VALUE; LAST if there is none.
MLAA_INLINE uint32_t find(const uint32_t *bits, uint32_t x, uint32_t last, uint32_t value)
{
    const uint32_t turn = value ? 0 : ~0u;
    while (x < last) {
        const uint32_t rest = (bits[x / 32] ^ turn) << x % 32;
        if (rest) {
            x += zeros(rest);
            return x < last ? x : last;
        }
        x = (x | 31) + 1;
    }
    return last;
}

// WEIGHT / 65536 of NEIGHBOUR in PIXEL; a stays.
MLAA_INLINE uint32_t mix(uint32_t pixel, uint32_t neighbour, uint32_t weight)
{
#ifdef __SPU__
    const vec_uchar16 spread = { 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
    const vec_uint4 p = spu_promote(pixel, 0), n = spu_promote(neighbour, 0);
    const vec_short8 a = (vec_short8)spu_shuffle(p, p, spread), b = (vec_short8)spu_shuffle(n, n, spread);
    const vec_short8 d = spu_sub(b, a), w = spu_splats((short)weight);      // at most half
    // In 16.16: pixel + 1/2 + difference * weight.
    const vec_int4 half = spu_splats(0x8000);
    const vec_int4 even = spu_add(spu_mule(d, w), half), odd = spu_add(spu_mulo(d, w), half);
    const vec_int4 ea = (vec_int4)spu_and((vec_uint4)a, 0xffff0000u), oa = (vec_int4)spu_sl((vec_uint4)a, 16);
    const vec_uint4 e = (vec_uint4)spu_add(even, ea), o = (vec_uint4)spu_add(odd, oa);
    const vec_uchar16 order = { 1, 17, 5, 21, 1, 17, 5, 21, 1, 17, 5, 21, 1, 17, 5, 21 };
    const uint32_t v = spu_extract((vec_uint4)spu_shuffle(e, o, order), 0);
#else
    uint32_t v = 0;
    for (int s = 0; s < 32; s += 8) {
        const int32_t a = pixel >> s & 255, b = neighbour >> s & 255;
        v |= (uint32_t)((a * 65536 + 32768 + (b - a) * (int32_t)weight) >> 16) << s;
    }
#endif
    return (v & COLORS) | (pixel & ~COLORS);
}

} // namespace

void thresholds(vu *out, const vu *row, uint32_t n, uint32_t base, uint32_t scale)
{
    const vu low = splat_u(base), factor = splat_u(scale), ones = splat_u(255);
#pragma GCC unroll 4
    for (uint32_t i = 0; i < n / 4; ++i) {
        const vu p = at(row, i);
        const vu top = max_bytes(max_bytes(p, p >> 8), p >> 16) & ones;
        const vu t = max_bytes(product(top, factor) >> 8, low);
        store_words(out + i, t << 16 | t << 8 | t | ones << 24);
    }
}

void edges_between(uint32_t *bits, const vu *a, const vu *a_threshold, const vu *b, const vu *b_threshold, uint32_t n)
{
    for (uint32_t w = 0; w < n / 32; ++w, a += 8, b += 8, a_threshold += 8, b_threshold += 8) {
        uint32_t all = 0;
#pragma GCC unroll 8
        for (uint32_t i = 0; i < 8; ++i) {
            all = all << 4 | four_bits(different(at(a, i), at(b, i), min_bytes(at(a_threshold, i), at(b_threshold, i))));
        }
        bits[w] = all;
    }
}

void edges_along(uint32_t *bits, const vu *row, const vu *threshold, uint32_t n, uint32_t last)
{
    vu p = at(row, 0), t = at(threshold, 0);
    for (uint32_t w = 0; w < n / 32; ++w, row += 8, threshold += 8) {
        uint32_t all = 0;
#pragma GCC unroll 8
        for (uint32_t i = 0; i < 8; ++i) {
            const bool end = 32 * w + 4 * i + 4 >= n;       // nothing behind it
            const vu q = end ? p : at(row, i + 1), u = end ? t : at(threshold, i + 1);
            all = all << 4 | four_bits(different(p, next_pixels(p, q), min_bytes(t, next_pixels(t, u))));
            p = q;
            t = u;
        }
        bits[w] = all;
    }
    // No edge from LAST - 1 on.
    const uint32_t x = last ? last - 1 : 0;
    for (uint32_t w = x / 32; w < n / 32; ++w) bits[w] &= w == x / 32 && x % 32 ? ~0u << (32 - x % 32) : 0;
}

void blend(uint32_t *upper_out, uint32_t *lower_out, const uint32_t *upper, const uint32_t *lower, const uint32_t *edges,
           const uint32_t *upper_steps, const uint32_t *lower_steps, uint32_t last, uint32_t flags)
{
    const uint32_t shortest = flags & SKIP_SHORT ? 2 : 1;
    for (uint32_t x = find(edges, 0, last, 1); x < last;) {
        const uint32_t start = x, end = find(edges, x, last, 0);
        uint32_t length = end - start;
        x = find(edges, end, last, 1);
        if (length < shortest) continue;
        // Which way the outline goes on at each end.  Both or none: not a step.
        uint32_t goes_up[2] = { 0, 0 }, step[2] = { 0, 0 };
        if (start) {
            goes_up[0] = bit(upper_steps, start - 1);
            step[0] = goes_up[0] ^ bit(lower_steps, start - 1);
        }
        if (end < last) {
            goes_up[1] = bit(upper_steps, end - 1);
            step[1] = goes_up[1] ^ bit(lower_steps, end - 1);
        }
        if (step[0] != step[1] && length > ONE_END) length = ONE_END;
        uint32_t one = 0;           // 65536 / length
#pragma GCC unroll 1
        for (uint32_t side = 0; side < 2; ++side) {
            const uint32_t up = goes_up[side];
            if (!step[side] || !(flags & (up ? WRITE_UPPER : WRITE_LOWER))) continue;
            uint32_t *out = up ? upper_out : lower_out;
            const uint32_t *from = up ? lower : upper;
            if (!one) one = (uint32_t)(65536.0f / (float)length + 0.5f);
            int32_t weight = (int32_t)(32768 - one / 2);
            const int32_t way = side ? -1 : 1;
            uint32_t pixel = side ? end - 1 : start;
#pragma GCC unroll 1
            for (uint32_t i = 0; i < length / 2; ++i, pixel += way, weight -= (int32_t)one) {
                store_pixel(out + pixel, mix(load_pixel(out + pixel), load_pixel(from + pixel), (uint32_t)weight));
            }
            // The line ends in the middle of this one: a triangle.
            if (length & 1) store_pixel(out + pixel, mix(load_pixel(out + pixel), load_pixel(from + pixel), one / 8));
        }
    }
}

void turn_block(vu *out, const vu *in, uint32_t size)
{
    const uint32_t row = size / 4;
    for (uint32_t y = 0; y < size; y += 4) {
#pragma GCC unroll 4
        for (uint32_t x = 0; x < row; ++x) {
            const vu *const p = in + y * row + x;
            vf v[4] = { (vf)at(p, 0), (vf)at(p, row), (vf)at(p, 2 * row), (vf)at(p, 3 * row) };
            turn(v);
            vu *const q = out + 4 * x * row + y / 4;
#pragma GCC unroll 4
            for (int i = 0; i < 4; ++i) store_words(q + i * row, (vu)v[i]);
        }
    }
}

} // namespace ps3dk_mlaa
