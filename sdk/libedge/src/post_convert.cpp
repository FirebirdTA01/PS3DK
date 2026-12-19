// libedgepost: from one pixel format to another.
#include "post_core.h"

using namespace ps3dk_post;

namespace {

// Larger pixels are written from the end, so that it can be done in place.
template <class From, class To>
POST_INLINE void convert(void *output, const void *input, uint32_t count)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    const bool back = (int)To::SIZE > (int)From::SIZE;
    const int32_t in_step = back ? -4 * From::SIZE : 4 * From::SIZE, out_step = back ? -4 * To::SIZE : 4 * To::SIZE;
    uint32_t n = (count + 3) / 4;
    if (back) {
        in += (int32_t)(n - 1) * (4 * From::SIZE);
        out += (int32_t)(n - 1) * (4 * To::SIZE);
    }
#pragma GCC unroll 4
    for (; n; --n) {
        Four f = From::load(in);
        if ((int)From::ROWS != (int)To::ROWS) turn(f.v);
        To::store(out, f);
        in += in_step;
        out += out_step;
    }
}

template <int SHIFT>
POST_INLINE void one_half(void *output, const void *input, uint32_t count)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
#pragma GCC unroll 4
    for (uint32_t i = 0; i < count; i += 4) {
        store_words(out + 4 * i, (vu)from_half(load_words(in + 4 * i) >> SHIFT & splat_u(0xffff)));
    }
}

} // namespace

extern "C" {

#define CONVERT(NAME, FROM, TO) \
    void edgePost##NAME(void *output, const void *input, uint32_t count) { convert<FROM, TO>(output, input, count); }
CONVERT(Argb8ToFloats, Argb8, Float4)
CONVERT(FloatsToArgb8, Float4, Argb8)
CONVERT(FX16ToFloats, Fx16, Float4)
CONVERT(FX16ToArgb8, Fx16, Argb8)
CONVERT(FP16ToFloats, Fp16, Float4)
CONVERT(FloatsToFP16, Float4, Fp16)
CONVERT(FX16ToFP16, Fx16, Fp16)
CONVERT(LogLuvToFloats, LogLuv, Float4)
CONVERT(LogLuvToFX16, LogLuv, Fx16)
CONVERT(LogLuvToArgb, LogLuv, Argb8)
CONVERT(FloatsToLogLuv, Float4, LogLuv)
CONVERT(FX16ToLogLuv, Fx16, LogLuv)
CONVERT(FloatsToLuv, Float4, Luv)
CONVERT(FX16ToLuv, Fx16, Luv)
CONVERT(LuvToFloats, Luv, Float4)
CONVERT(LuvToFX16, Luv, Fx16)
CONVERT(LuvToArgb, Luv, Argb8)
CONVERT(FP16LuvToFloats, Fp16Luv, Float4)
CONVERT(FP16LuvToFX16, Fp16Luv, Fx16)
CONVERT(FloatsToFP16Luv, Float4, Fp16Luv)
CONVERT(FX16ToFP16Luv, Fx16, Fp16Luv)

void edgePostFP16LoToFloats(void *output, const void *input, uint32_t count) { one_half<0>(output, input, count); }
void edgePostFP16HiToFloats(void *output, const void *input, uint32_t count) { one_half<16>(output, input, count); }

void edgePostExtractDepth(void *output, const void *input, uint32_t count, float near, float far)
{
    // z = near * far / (far - d * (far - near)), then from near .. far to 0 .. 1.
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    const vf f = splat(far), range = splat((far - near) * (1.0f / 16777215)), up = splat(near * (1.0f / 16777215));
#pragma GCC unroll 4
    for (uint32_t i = 0; i < count; i += 4) {
        const vf d = to_float(load_words(in + 4 * i) >> 8);
        store_words(out + 4 * i, (vu)(d * up * recip(f - d * range)));
    }
}

void edgePostFloatToGrayscale(void *output, const void *input, uint32_t count)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
#pragma GCC unroll 4
    for (uint32_t i = 0; i < count; i += 4) {
        const vu v = Argb8::one((vf)load_words(in + 4 * i));
        store_words(out + 4 * i, v << 16 | v << 8 | v);
    }
}

void edgePostMakeMaskFromFloats(void *output, void *input, uint32_t count)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    for (uint32_t i = 0; i < count; i += 16) Argb8::store(out + i, Float4::load(in + 4 * i));
}

} // extern "C"
