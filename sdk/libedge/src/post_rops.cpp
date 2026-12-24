// libedgepost: two pictures to one, masks, and the bright parts of a picture.
#include "post_core.h"

using namespace ps3dk_post;

namespace {

// For each of the 16 bytes X, Y of two vectors: F, in words.
template <class F>
POST_INLINE vu each_byte(vu x, vu y, F f)
{
    const vu m = splat_u(255);
    return f(x >> 24, y >> 24) << 24 | f(x >> 16 & m, y >> 16 & m) << 16 | f(x >> 8 & m, y >> 8 & m) << 8 | f(x & m, y & m);
}

template <class F>
POST_INLINE vu each_half(vu x, vu y, F f)
{
    const vu m = splat_u(0xffff);
    return f(x >> 16, y >> 16) << 16 | f(x & m, y & m);
}

// X * Y / 255, to the nearest; X and Y up to 255.
POST_INLINE vu product(vu x, vu y)
{
    const vu p = times(x, y) + splat_u(128);
    return (p + (p >> 8)) >> 8;
}

// QUADS vectors of two inputs.
template <class F>
POST_INLINE void pairs(void *output, const void *input0, const void *input1, uint32_t quads, F f)
{
    const uint8_t *a = (const uint8_t *)input0, *b = (const uint8_t *)input1;
    uint8_t *out = (uint8_t *)output;
#pragma GCC unroll 4
    for (uint32_t i = 0; i < quads; ++i) put(out, i, f(quad(a, i), quad(b, i)));
}

// The first halfword of each pixel of 8 bytes, in all places of it.
constexpr vu ALPHA_16 = { 0x00010001, 0x00010001, 0x08090809, 0x08090809 };

template <class Format>
POST_INLINE void capture(void *output, const void *input, uint32_t count, vf exposure, vf least, vf over)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    for (uint32_t i = 0; i < count; i += 4) {
        Four f = Format::load(in + i * Format::SIZE);
        turn(f.v);
        const vf r = f.v[1] * exposure, g = f.v[2] * exposure, b = f.v[3] * exposure;
        const vf l = vmax(r * splat(LUMA[1]) + g * splat(LUMA[2]) + b * splat(LUMA[3]), least);
        const vf scale = between((l - least) * over, 0, 1) * recip(vmax(l, splat(1e-6f)));
        Four o = { { splat(0), r * scale, g * scale, b * scale } };
        turn(o.v);
        Format::store(out + i * Format::SIZE, o);
    }
}

} // namespace

extern "C" {

void edgePostModulate8(void *output, const void *input0, Order shuffle0, const void *input1, Order shuffle1, uint32_t count)
{
    pairs(output, input0, input1, (count + 3) / 4, [=](vu x, vu y) {
        return each_byte((vu)bytes_or_0((vb)x, (vb)shuffle0), (vu)bytes_or_0((vb)y, (vb)shuffle1), product);
    });
}

void edgePostModulateFX16(void *output, const void *input0, Order shuffle0, const void *input1, Order shuffle1, uint32_t count)
{
    pairs(output, input0, input1, (count + 1) / 2, [=](vu x, vu y) {
        return each_half((vu)bytes_or_0((vb)x, (vb)shuffle0), (vu)bytes_or_0((vb)y, (vb)shuffle1),
                         [](vu a, vu b) { return least_u(times(a, b) >> 11, splat_u(0xffff)); });
    });
}

void edgePostConstantModulate8(void *output, const void *input0, Order shuffle0, Order constant, uint32_t count)
{
    // The four words to the bytes of a pixel.
    const vu c = least_u((vu)constant, splat_u(255)), all = low_bytes(c, c, c, c);
    pairs(output, input0, input0, (count + 3) / 4, [=](vu x, vu) {
        return each_byte((vu)bytes_or_0((vb)x, (vb)shuffle0), all, product);
    });
}

void edgePostAddSat8(void *output, const void *input0, const void *input1, Words multiplier, uint32_t count)
{
    const vu m = least_u((vu)multiplier + splat_u(1), splat_u(0xffff));
    const vu top = splat_u(255);
    const uint8_t *a = (const uint8_t *)input0, *b = (const uint8_t *)input1;
    uint8_t *out = (uint8_t *)output;
#pragma GCC unroll 4
    for (uint32_t i = 0; i < (count + 3) / 4; ++i) {
        put(out, i, each_byte(quad(a, i), quad(b, i), [=](vu x, vu y) { return least_u(x + (times(y, m) >> 8), top); }));
    }
}

void edgePostAddSatFX16(void *output, const void *input0, const void *input1, Words multiplier, uint32_t count)
{
    const vu m = least_u((vu)multiplier + splat_u(1), splat_u(0xffff));
    pairs(output, input0, input1, (count + 1) / 2, [=](vu x, vu y) {
        return each_half(x, y, [=](vu p, vu q) { return least_u(p + (times(q, m) >> 11), splat_u(0xffff)); });
    });
}

void edgePostBlend8(void *output, const void *input0, const void *input1, uint32_t count)
{
    pairs(output, input0, input1, (count + 3) / 4, [](vu x, vu y) {
        const vu rest = splat_u(256) - (y >> 24), m = splat_u(255);
        const auto f = [=](vu p, vu q) { return least_u((times(p, rest) >> 8) + q, m); };
        return each_byte(x, y, f);
    });
}

void edgePostBlendFX16(void *output, const void *input0, const void *input1, uint32_t count)
{
    pairs(output, input0, input1, (count + 1) / 2, [](vu x, vu y) {
        const vu alpha = (vu)bytes((vb)y, (vb)ALPHA_16) >> 16;
        const vu rest = splat_u(2048) - least_u(alpha, splat_u(2048));
        return each_half(x, y, [=](vu p, vu q) { return least_u((times(p, rest) >> 11) + q, splat_u(0xffff)); });
    });
}

void edgePostPremultiplyFX16(void *output, const void *input0, uint32_t count)
{
    pairs(output, input0, input0, (count + 1) / 2, [](vu x, vu) {
        const vu alpha = (vu)bytes((vb)x, (vb)ALPHA_16) >> 16;
        const vu v = each_half(x, x, [=](vu p, vu) { return least_u(times(p, alpha) >> 11, splat_u(0xffff)); });
        return pick_u((vi){ -65536, 0, -65536, 0 }, x, v);
    });
}

void edgePostCombine(void *output, const void *input0, const void *input1, Order shuffleMask, uint32_t count)
{
    pairs(output, input0, input1, (count + 3) / 4, [=](vu x, vu y) { return (vu)two((vb)x, (vb)y, (vb)shuffleMask); });
}

void edgePostMemCopy(void *output, const void *input, uint32_t count)
{
    pairs(output, input, input, (count + 15) / 16, [](vu x, vu) { return x; });
}

void edgePostApplyMaskFX16(void *output, const void *input, const void *mask, uint32_t count)
{
    const uint8_t *in = (const uint8_t *)input, *from = (const uint8_t *)mask;
    uint8_t *out = (uint8_t *)output;
#pragma GCC unroll 8
    for (uint32_t i = 0; i < (count + 1) / 2; ++i) {
        // The mask of two pixels, for both halfwords of each word.
        const vu m = (vu)bytes_or_0((vb)quad(from, i / 8), (vb)((vu){ 0x80808000, 0x80808000, 0x80808001, 0x80808001 } + splat_u(2 * i & 15)));
        put(out, i, each_half(quad(in, i), m, [=](vu p, vu) {
            // / 255: right, or one less than it should be.
            const vu x = times(p, m), q = (x + (x >> 8) + (x >> 16)) >> 8;
            return q - (vu)(x - ((q << 8) - q) > splat_u(254));
        }));
    }
}

void edgePostBloomCapture8(void *output, const void *input, uint32_t count, Floats exposureLevel, Floats minLuminance, Floats luminanceRangeRcp)
{
    capture<Argb8>(output, input, count, (vf)exposureLevel, (vf)minLuminance, (vf)luminanceRangeRcp);
}

void edgePostBloomCaptureFX16(void *output, const void *input, uint32_t count, Floats exposureLevel, Floats minLuminance, Floats luminanceRangeRcp)
{
    capture<Fx16>(output, input, count, (vf)exposureLevel, (vf)minLuminance, (vf)luminanceRangeRcp);
}

void edgePostTonemapFX16(void *output, void *input, uint32_t count, float avgLuminance, float middleGray, float white)
{
    // Reinhard's curve: s * (1 + s / white^2) / (1 + s) for the scaled luminance s.
    const vf scale = splat(middleGray / (avgLuminance > 1e-6f ? avgLuminance : 1e-6f)), over = splat(1 / (white * white));
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    for (uint32_t i = 0; i < count; i += 4) {
        Four f = Fx16::load(in + 8 * i);
        turn(f.v);
        const vf s = (f.v[1] * splat(LUMA[1]) + f.v[2] * splat(LUMA[2]) + f.v[3] * splat(LUMA[3])) * scale;
        const vf m = scale * (splat(1) + s * over) * recip(splat(1) + s);
        f.v[0] = splat(0);
#pragma GCC unroll 3
        for (int c = 1; c < 4; ++c) {
            const vf x = f.v[c] * m;
            f.v[c] = pick(x > splat(1e-6f), exp_2(log_2(between(x, 1e-6f, 1)) * splat(1 / 2.2f)), splat(0));
        }
        turn(f.v);
        Argb8::store(out + 4 * i, f);
    }
}

void edgePostAvgLuminanceFX16(const void *input, uint32_t count, Floats *avgLuminancePtr, Floats *maxLuminancePtr)
{
    const uint8_t *in = (const uint8_t *)input;
    vf sum = splat(0), top = splat(0);
    for (uint32_t i = 0; i < count; i += 4) {
        Four f = Fx16::load(in + 8 * i);
        const vf l = sums(f.v[0] * LUMA, f.v[1] * LUMA, f.v[2] * LUMA, f.v[3] * LUMA);
        sum += l;
        top = vmax(top, l);
    }
    *avgLuminancePtr = (Floats)splat(count ? (sum[0] + sum[1] + sum[2] + sum[3]) / (float)count : 0);
    *maxLuminancePtr = (Floats)splat(most(top));
}

} // extern "C"
