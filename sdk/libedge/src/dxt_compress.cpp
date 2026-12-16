// DXT1, DXT3 and DXT5 encoder for blocks in local store.
//
// The colours of a block are sixteen points; a DXT colour block is four points
// on a line.  The first line is the main axis of the colours, its ends come from
// the outermost colours.  Then each pixel takes its nearest point and the ends
// that fit this choice best follow by least squares, twice.  The best of the
// three tries is kept, judged with the colours that the decoder makes.
#include <edge/dxt/edgedxt.h>

#include "vec.h"

namespace {

struct Pixels {
    vf a[4], r[4], g[4], b[4];          // one vector for each row
    vf weight[4];                       // 0 for pixels that do not count
    bool holes;                         // some weight is 0
};

struct Colour { float r, g, b; };

struct Block {
    uint32_t c0, c1;                    // 5:6:5
    uint32_t index;                     // two bits for each pixel, first pixel lowest
    float error;
};

inline void load(Pixels &p, const uint8_t *in, uint32_t stride)
{
    const vu byte = splat_u(255);
    for (int i = 0; i < 4; ++i) {
        const vu v = load_words(in + i * stride);
        p.a[i] = to_float(v >> 24);
        p.r[i] = to_float((v >> 16) & byte);
        p.g[i] = to_float((v >> 8) & byte);
        p.b[i] = to_float(v & byte);
        p.weight[i] = splat(1.0f);
    }
    p.holes = false;
}

inline float clamp(float x, float most) { return x < 0.0f ? 0.0f : x > most ? most : x; }

inline uint32_t to_565(const Colour &c)
{
    const uint32_t r = uint32_t(clamp(c.r, 255.0f) * (31.0f / 255.0f) + 0.5f);
    const uint32_t g = uint32_t(clamp(c.g, 255.0f) * (63.0f / 255.0f) + 0.5f);
    const uint32_t b = uint32_t(clamp(c.b, 255.0f) * (31.0f / 255.0f) + 0.5f);
    return r << 11 | g << 5 | b;
}

inline Colour from_565(uint32_t c)
{
    const uint32_t r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    return { float(r << 3 | r >> 2), float(g << 2 | g >> 4), float(b << 3 | b >> 2) };
}

// The values that give X best as two thirds of the first and one third of the
// second, for blocks of one colour.
struct Pair { uint8_t first, second; };
template <int Bits> struct Single {
    Pair of[256];
    constexpr Single() : of()
    {
        for (int x = 0; x < 256; ++x) {
            int best = 1 << 30;
            for (int i = 0; i < 1 << Bits; ++i) {
                const int u = Bits == 5 ? i << 3 | i >> 2 : i << 2 | i >> 4;
                // The best second value is next to 3 x - 2 u.
                const int ideal = 3 * x - 2 * u, top = (1 << Bits) - 1;
                const int about = ideal <= 0 ? 0 : ideal >= 255 ? top : ideal * top / 255;
                for (int k = about > 0 ? about - 1 : 0; k <= about + 1 && k <= top; ++k) {
                    const int v = Bits == 5 ? k << 3 | k >> 2 : k << 2 | k >> 4;
                    const int off = 2 * u + v - 3 * x, apart = u > v ? u - v : v - u;
                    // Of equal ones the closest pair: less depends on the rounding.
                    const int cost = (off < 0 ? -off : off) * 256 + apart;
                    if (cost < best) {
                        best = cost;
                        of[x] = { uint8_t(i), uint8_t(k) };
                    }
                }
            }
        }
    }
};
constexpr Single<5> kFive;
constexpr Single<6> kSix;

// Four points between the ends (three if the block has holes); the nearest one
// for each pixel and the error of the whole block.
inline void choose(Block &out, vu level[4], const Pixels &p, uint32_t c0, uint32_t c1)
{
    const Colour e0 = from_565(c0), e1 = from_565(c1);
    const int last = p.holes ? 2 : 3;
    vf pr[4], pg[4], pb[4], error = splat(0.0f);

    for (int k = 0; k <= last; ++k) {
        const float w = p.holes ? 0.5f * float(k) : (1.0f / 3.0f) * float(k);
        pr[k] = splat(e0.r + (e1.r - e0.r) * w);
        pg[k] = splat(e0.g + (e1.g - e0.g) * w);
        pb[k] = splat(e0.b + (e1.b - e0.b) * w);
    }
    for (int i = 0; i < 4; ++i) {
        vf best = splat(1e30f);
        vu at = splat_u(0);
        for (int k = 0; k <= last; ++k) {
            const vf r = p.r[i] - pr[k], g = p.g[i] - pg[k], b = p.b[i] - pb[k];
            const vf d = r * r + g * g + b * b;
            const vi closer = d < best;
            best = pick(closer, d, best);
            at = pick_u(closer, splat_u(uint32_t(k)), at);
        }
        error += best * p.weight[i];
        level[i] = at;
    }
    out.c0 = c0;
    out.c1 = c1;
    out.error = sums(error, error, error, error)[0];
}

// The two ends that fit the choice in LEVEL best.  False if all pixels chose
// the same point.
inline bool refine(Colour &e0, Colour &e1, const Pixels &p, const vu level[4])
{
    const vf step = splat(p.holes ? 0.5f : 1.0f / 3.0f), one = splat(1.0f);
    const vf zero = splat(0.0f);
    vf aa = zero, ab = zero, bb = zero, ar = zero, ag = zero, ab_ = zero, br = zero, bg = zero, bb_ = zero;

    for (int i = 0; i < 4; ++i) {
        const vf t = to_float(level[i]) * step;
        const vf u = (one - t) * p.weight[i], v = t * p.weight[i];
        aa += u * u;
        ab += u * v;
        bb += v * v;
        ar += u * p.r[i];
        ag += u * p.g[i];
        ab_ += u * p.b[i];
        br += v * p.r[i];
        bg += v * p.g[i];
        bb_ += v * p.b[i];
    }
    const vf m = sums(aa, ab, bb, zero), x = sums(ar, ag, ab_, zero), y = sums(br, bg, bb_, zero);
    const float det = m[0] * m[2] - m[1] * m[1];
    if (det < 0.01f)
        return false;
    const float f = 1.0f / det;
    const vf s = (x * splat(m[2]) - y * splat(m[1])) * splat(f);
    const vf t = (y * splat(m[0]) - x * splat(m[1])) * splat(f);
    e0 = { s[0], s[1], s[2] };
    e1 = { t[0], t[1], t[2] };
    return true;
}

// Levels 0 to LAST from c0 to c1 become the indices of the format.  FLIP: c0 and
// c1 trade places.
inline uint32_t pack(const vu level[4], const Pixels &p, bool flip)
{
    uint32_t bits = 0;

    for (int i = 0; i < 4; ++i) {
        vu k = level[i], code;
        if (p.holes) {
            if (flip) k = splat_u(2) - k;
            code = pick_u(k == splat_u(0), splat_u(0), pick_u(k == splat_u(2), splat_u(1), splat_u(2)));
            code = pick_u(p.weight[i] == splat(0.0f), splat_u(3), code);
        } else {
            if (flip) k = splat_u(3) - k;
            // 0 1 2 3 -> 0 2 3 1
            code = pick_u(k == splat_u(0), k, pick_u(k == splat_u(3), splat_u(1), k + splat_u(1)));
        }
        code <<= (vu){ 0, 2, 4, 6 };
        code |= __builtin_shuffle(code, (vi){ 2, 3, 0, 1 });
        code |= __builtin_shuffle(code, (vi){ 1, 0, 3, 2 });
        bits |= code[0] << (8 * i);
    }
    return bits;
}

inline Block colours(const Pixels &p)
{
    const vf zero = splat(0.0f);
    vf n = zero, sr = zero, sg = zero, sb = zero;
    vf low_r = splat(255.0f), high_r = zero, low_g = low_r, high_g = zero, low_b = low_r, high_b = zero;

    for (int i = 0; i < 4; ++i) {
        const vf w = p.weight[i];
        const vi on = w > zero;
        n += w;
        sr += w * p.r[i];
        sg += w * p.g[i];
        sb += w * p.b[i];
        low_r = vmin(low_r, pick(on, p.r[i], low_r));
        high_r = vmax(high_r, pick(on, p.r[i], high_r));
        low_g = vmin(low_g, pick(on, p.g[i], low_g));
        high_g = vmax(high_g, pick(on, p.g[i], high_g));
        low_b = vmin(low_b, pick(on, p.b[i], low_b));
        high_b = vmax(high_b, pick(on, p.b[i], high_b));
    }
    const vf total = sums(n, sr, sg, sb);
    if (total[0] == 0.0f)
        return { 0, 0, 0xffffffffu, 0.0f };          // nothing but holes

    const Colour low = { least(low_r), least(low_g), least(low_b) };
    if (low.r == most(high_r) && low.g == most(high_g) && low.b == most(high_b) && !p.holes) {
        const Pair r = kFive.of[uint32_t(low.r)], g = kSix.of[uint32_t(low.g)], b = kFive.of[uint32_t(low.b)];
        const uint32_t c0 = uint32_t(r.first) << 11 | uint32_t(g.first) << 5 | b.first;
        const uint32_t c1 = uint32_t(r.second) << 11 | uint32_t(g.second) << 5 | b.second;
        if (c0 == c1) return { c0, c1, 0, 0.0f };
        if (c0 > c1) return { c0, c1, 0xaaaaaaaau, 0.0f };
        return { c1, c0, 0xffffffffu, 0.0f };
    }

    // The covariance matrix, and its main axis by the power method.
    const float count = 1.0f / total[0];
    const Colour mean = { total[1] * count, total[2] * count, total[3] * count };
    const vf mr = splat(mean.r), mg = splat(mean.g), mb = splat(mean.b);
    vf rr = zero, rg = zero, rb = zero, gg = zero, gb = zero, bb = zero;
    for (int i = 0; i < 4; ++i) {
        const vf r = (p.r[i] - mr) * p.weight[i], g = (p.g[i] - mg) * p.weight[i], b = (p.b[i] - mb) * p.weight[i];
        rr += r * r;
        rg += r * g;
        rb += r * b;
        gg += g * g;
        gb += g * b;
        bb += b * b;
    }
    vf col_r = sums(rr, rg, rb, zero), col_g = sums(rg, gg, gb, zero), col_b = sums(rb, gb, bb, zero);
    // No element above 1, so that the powers stay in the range of a float.
    const float trace = col_r[0] + col_g[1] + col_b[2];
    const vf scale = splat(trace > 0.0f ? 1.0f / trace : 0.0f);
    col_r *= scale;
    col_g *= scale;
    col_b *= scale;
    vf axis = col_r[0] >= col_g[1] && col_r[0] >= col_b[2] ? col_r : col_g[1] >= col_b[2] ? col_g : col_b;
    for (int i = 0; i < 3; ++i)
        axis = col_r * splat(axis[0]) + col_g * splat(axis[1]) + col_b * splat(axis[2]);

    Colour e0 = mean, e1 = mean;
    const vf square = axis * axis;
    const float length = square[0] + square[1] + square[2];
    if (length > 0.0f) {
        const vf x = splat(axis[0]), y = splat(axis[1]), z = splat(axis[2]);
        vf near = splat(1e37f), far = splat(-1e37f);
        for (int i = 0; i < 4; ++i) {
            const vi on = p.weight[i] > zero;
            const vf t = (p.r[i] - mr) * x + (p.g[i] - mg) * y + (p.b[i] - mb) * z;
            near = vmin(near, pick(on, t, near));
            far = vmax(far, pick(on, t, far));
        }
        const float f = 1.0f / length, s = least(near) * f, t = most(far) * f;
        e0 = { mean.r + axis[0] * t, mean.g + axis[1] * t, mean.b + axis[2] * t };
        e1 = { mean.r + axis[0] * s, mean.g + axis[1] * s, mean.b + axis[2] * s };
    }

    Block best;
    vu level[4];
    choose(best, level, p, to_565(e0), to_565(e1));
    vu now[4] = { level[0], level[1], level[2], level[3] };
    for (int round = 0; round < 2 && best.error > 0.0f && refine(e0, e1, p, now); ++round) {
        Block next;
        choose(next, now, p, to_565(e0), to_565(e1));
        if (next.error >= best.error)
            break;
        best = next;
        for (int i = 0; i < 4; ++i) level[i] = now[i];
    }

    // The order of the two colours says how many points the block has.
    const bool flip = p.holes ? best.c0 > best.c1 : best.c0 < best.c1;
    if (best.c0 == best.c1 && !p.holes)
        best.index = 0;
    else
        best.index = pack(level, p, flip);
    if (flip) {
        const uint32_t c = best.c0;
        best.c0 = best.c1;
        best.c1 = c;
    }
    return best;
}

inline uint32_t swap16(uint32_t x) { return (x & 0xff) << 8 | x >> 8; }

inline void put(uint32_t *words, uint32_t first, uint32_t second)
{
#ifdef __SPU__
    words[0] = first;
    words[1] = second;
#else
    words[0] = __builtin_bswap32(first);
    words[1] = __builtin_bswap32(second);
#endif
}

inline void put_colours(uint32_t *words, const Block &b)
{
    put(words, swap16(b.c0) << 16 | swap16(b.c1), little(b.index));
}

// DXT3: four bits for each pixel.
inline void put_alpha4(uint32_t *words, const Pixels &p)
{
    uint32_t half[2] = { 0, 0 };
    for (int i = 0; i < 4; ++i) {
        vu v = to_uint(p.a[i] * splat(15.0f / 255.0f) + splat(0.5f)) << (vu){ 0, 4, 8, 12 };
        v |= __builtin_shuffle(v, (vi){ 2, 3, 0, 1 });
        v |= __builtin_shuffle(v, (vi){ 1, 0, 3, 2 });
        half[i >> 1] |= v[0] << (16 * (i & 1));
    }
    put(words, little(half[0]), little(half[1]));
}

// DXT5: STEPS + 1 values from LOW to HIGH; with SMALL also 0 and 255.
struct Ramp {
    vu level[4];
    float error;
};

inline Ramp ramp(const Pixels &p, float low, float high, float steps, bool small)
{
    const vf base = splat(low), size = splat((high - low) / steps);
    const vf scale = splat(high > low ? steps / (high - low) : 0.0f), half = splat(0.5f);
    vf error = splat(0.0f);
    Ramp out;

    for (int i = 0; i < 4; ++i) {
        const vf a = p.a[i];
        const vf from = vmax(a - base, splat(0.0f));
        vu k = to_uint(vmin(from * scale + half, splat(steps)));
        vf d = a - (base + to_float(k) * size);
        d *= d;
        if (small) {
            const vf off = splat(255.0f) - a;
            const vi black = a * a < d;
            k = pick_u(black, splat_u(6), k);
            d = pick(black, a * a, d);
            const vi white = off * off < d;
            k = pick_u(white, splat_u(7), k);
            d = pick(white, off * off, d);
        }
        out.level[i] = k;
        error += d;
    }
    out.error = sums(error, error, error, error)[0];
    return out;
}

inline void put_alpha8(uint32_t *words, const Pixels &p)
{
    const vf zero = splat(0.0f), full = splat(255.0f);
    vf low = full, high = zero, inner_low = full, inner_high = zero;

    for (int i = 0; i < 4; ++i) {
        const vf a = p.a[i];
        low = vmin(low, a);
        high = vmax(high, a);
        inner_low = vmin(inner_low, pick(a > zero, a, full));
        inner_high = vmax(inner_high, pick(a < full, a, zero));
    }
    const float a1 = least(low), a0 = most(high);
    uint32_t first = uint32_t(a0), second = uint32_t(a1);
    uint64_t bits = 0;
    if (first != second) {
        Ramp best = ramp(p, a1, a0, 7.0f, false);
        bool small = false;
        const float in1 = least(inner_low), in0 = most(inner_high);
        if (best.error > 0.0f && (a1 == 0.0f || a0 == 255.0f)) {
            // Only 0 and 255: any ramp will do.
            const float from = in1 <= in0 ? in1 : 0.0f, to = in1 <= in0 ? in0 : 0.0f;
            const Ramp other = ramp(p, from, to, 5.0f, true);
            if (other.error < best.error) {
                best = other;
                small = true;
                first = uint32_t(from);
                second = uint32_t(to);
            }
        }
        for (int i = 3; i >= 0; --i) {
            vu k = best.level[i], code;
            if (small)          // 0 ... 5 -> 0 2 3 4 5 1
                code = pick_u((k == splat_u(0)) | (k > splat_u(5)), k, pick_u(k == splat_u(5), splat_u(1), k + splat_u(1)));
            else                // 0 (lowest) ... 7 -> 1 7 6 5 4 3 2 0
                code = pick_u(k == splat_u(0), splat_u(1), pick_u(k == splat_u(7), splat_u(0), splat_u(8) - k));
            code <<= (vu){ 0, 3, 6, 9 };
            code |= __builtin_shuffle(code, (vi){ 2, 3, 0, 1 });
            code |= __builtin_shuffle(code, (vi){ 1, 0, 3, 2 });
            bits = bits << 12 | code[0];
        }
    }
    bits = bits << 16 | second << 8 | first;
    put(words, little(uint32_t(bits)), little(uint32_t(bits >> 32)));
}

template <class Encode>
inline void each(void *out, uint32_t size, const void *in, uint32_t stride, uint32_t count, Encode encode)
{
    const uint8_t *from = reinterpret_cast<const uint8_t *>(uintptr_t(in) & ~uintptr_t(15));
    uint8_t *to = reinterpret_cast<uint8_t *>(uintptr_t(out) & ~uintptr_t(size - 1));

    stride &= ~15u;
    for (; count; --count, from += 16, to += size) {
        Pixels p;
        load(p, from, stride);
        encode(reinterpret_cast<uint32_t *>(to), p);
    }
}

}   // namespace

void edgeDxtCompress1(void *outputBlocks, const void *inputPixels, uint32_t rowStride, uint32_t blockCount)
{
    each(outputBlocks, 8, inputPixels, rowStride, blockCount,
         [](uint32_t *to, const Pixels &p) { put_colours(to, colours(p)); });
}

void edgeDxtCompress1a(void *outputBlocks, const void *inputPixels, uint32_t rowStride, uint32_t blockCount,
                       uint32_t alphaTestValue)
{
    const vf limit = splat(alphaTestValue > 255 ? 255.0f : float(alphaTestValue));
    each(outputBlocks, 8, inputPixels, rowStride, blockCount, [limit](uint32_t *to, Pixels &p) {
        vi holes = {};
        for (int i = 0; i < 4; ++i) {
            const vi hole = p.a[i] <= limit;
            p.weight[i] = pick(hole, splat(0.0f), splat(1.0f));
            holes |= hole;
        }
        p.holes = (holes[0] | holes[1] | holes[2] | holes[3]) != 0;
        put_colours(to, colours(p));
    });
}

void edgeDxtCompress3(void *outputBlocks, const void *inputPixels, uint32_t rowStride, uint32_t blockCount)
{
    each(outputBlocks, 16, inputPixels, rowStride, blockCount, [](uint32_t *to, const Pixels &p) {
        put_alpha4(to, p);
        put_colours(to + 2, colours(p));
    });
}

void edgeDxtCompress5(void *outputBlocks, const void *inputPixels, uint32_t rowStride, uint32_t blockCount)
{
    each(outputBlocks, 16, inputPixels, rowStride, blockCount, [](uint32_t *to, const Pixels &p) {
        put_alpha8(to, p);
        put_colours(to + 2, colours(p));
    });
}
