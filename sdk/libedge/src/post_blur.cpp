// libedgepost: depth of field, motion blur, lens reflections, dark corners, and
// the tile order of the RSX.
#include "post_core.h"

using namespace ps3dk_post;

namespace {

// Rows to a pixel each, four at a time.
template <class To, class Pixel>
POST_INLINE void row_of(void *output, uint32_t count, Pixel pixel)
{
    uint8_t *out = (uint8_t *)output;
    for (uint32_t x = 0; x < count; x += 4, out += 4 * To::SIZE) {
        Four f;
        for (uint32_t k = 0; k < 4; ++k) f.v[k] = pixel(x + k);
        To::store(out, f);
    }
}

POST_INLINE vf at(const uint8_t *p, int32_t offset) { return (vf)load_words(p + offset); }
constexpr vi ALPHA = { -1, 0, 0, 0 };

// ROW: bytes to the next row.
POST_INLINE vi steps(vf x, vf y, int32_t row)
{
    const vi ix = to_int(x), iy = to_int(y);
#ifdef __SPU__
    return (vi)spu_mulo((vec_short8)iy, spu_splats((short)row)) + (ix << 4);
#else
    return iy * row + (ix << 4);
#endif
}

template <class To>
POST_INLINE void dof(void *output, const void *input, uint32_t stride, uint32_t count, const Floats *taps, uint32_t n)
{
    const uint8_t *in = (const uint8_t *)input;
    row_of<To>(output, count, [=](uint32_t i) {
        const uint8_t *p = in + 16 * i;
        const vf own = at(p, 0), fuzz = from_fixed((vu)one_of(own, 0));
        // A little more, so that a whole number times 1.0 stays what it is.
        const vf size = fuzz * splat(1.0001f);
        vf sum = pick(ALPHA, splat(1), own);            // alpha: the sum of the weights
        uint32_t k = 0;
        for (; k + 4 <= n; k += 4) {
            vf t[4] = { (vf)taps[k], (vf)taps[k + 1], (vf)taps[k + 2], (vf)taps[k + 3] };
            turn(t);
            const vi to = steps(t[0] * size, t[1] * size, (int32_t)stride);
#pragma GCC unroll 4
            for (int j = 0; j < 4; ++j) {
                const vf v = at(p, to[j]), w = from_fixed((vu)one_of(v, 0));
                sum += pick(ALPHA, splat(1), v) * w;
            }
        }
        for (; k < n; ++k) {
            const vf t = (vf)taps[k] * size;
            const vf v = at(p, steps(one_of(t, 0), one_of(t, 1), (int32_t)stride)[0]), w = from_fixed((vu)one_of(v, 0));
            sum += pick(ALPHA, splat(1), v) * w;
        }
        return pick(ALPHA, fuzz, sum * recip(one_of(sum, 0)));
    });
}

template <class To>
POST_INLINE void motion_blur(void *output, const void *input, const void *motion, uint32_t stride, uint32_t count)
{
    const uint8_t *in = (const uint8_t *)input, *vectors = (const uint8_t *)motion;
    row_of<To>(output, count, [=](uint32_t i) {
        const uint8_t *p = in + 16 * i;
        const vf own = at(p, 0);
        // 0 .. 255 is -1 .. 1.
        const vf m = splat((float)vectors[4 * i]) * (vf){ 1, 0, 0, 0 } + splat((float)vectors[4 * i + 1]) * (vf){ 0, 1, 0, 0 };
        const vf v = m * splat(2.0f / 255) - (vf){ 1, 1, 0, 0 };
        const vf x = one_of(v, 0), y = one_of(v, 1), length = root(x * x + y * y);
        // A little more than 1, 2 ..: the product of whole numbers must not end below.
        const vf k = { 2.0002f, 4.0004f, 6.0006f, 8.0008f }, l = { 10.001f, 12.0012f, 0, 0 };
        const vi near = steps(x * k, y * k, (int32_t)stride), far = steps(x * l, y * l, (int32_t)stride);
        vf sum = own * splat(3);
#pragma GCC unroll 4
        for (int j = 0; j < 4; ++j) sum += at(p, near[j]) + at(p, -near[j]);
#pragma GCC unroll 2
        for (int j = 0; j < 2; ++j) sum += at(p, far[j]) + at(p, -far[j]);
        return pick(ALPHA, vmax(length, own), sum * splat(1.0f / 15));
    });
}

template <class Format>
POST_INLINE void vignette(void *output, const void *input, uint32_t width, uint32_t height)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    const float sx = 2.0f / (float)width, sy = 2.0f / (float)height;
    for (uint32_t y = 0; y < height; ++y) {
        const float v = (float)y * sy - 1;
        const vf vv = splat(v * v);
        for (uint32_t x = 0; x < width; x += 4, in += 4 * Format::SIZE, out += 4 * Format::SIZE) {
            const vf u = (splat((float)x) + (vf){ 0, 1, 2, 3 }) * splat(sx) - splat(1);
            const vf r = u * u + vv, light = vmax(splat(1) - r * r, splat(0));
            Four f = Format::load(in);
#pragma GCC unroll 4
            for (int k = 0; k < 4; ++k) f.v[k] *= one_of(light, k);
            Format::store(out, f);
        }
    }
}

// Pixels of the input of the reflections; the numbers stay as they are stored.
struct From8 {
    enum { SIZE = 4 };
    static POST_INLINE vf load(const uint8_t *p)        // 4-byte aligned, so one quadword has it
    {
#ifdef __SPU__
        return to_float(byte_words((vu)si_rotqby(si_lqd(si_from_ptr(p), 0), si_from_ptr(p)), 0));
#else
        return (vf){ (float)p[0], (float)p[1], (float)p[2], (float)p[3] };
#endif
    }
    static POST_INLINE void store(uint8_t *p, const Four &f)
    {
        const auto one = [](vf v) { return to_uint(between(v, 0, 255)); };
        store_words(p, low_bytes(one(f.v[0]), one(f.v[1]), one(f.v[2]), one(f.v[3])));
    }
};
struct From16 {
    enum { SIZE = 8 };
    static POST_INLINE vf load(const uint8_t *p)
    {
#ifdef __SPU__
        return to_float(first_halves((vu)si_rotqby(si_lqd(si_from_ptr(p), 0), si_from_ptr(p))));
#else
        const auto half = [=](int i) { return (float)(p[2 * i] << 8 | p[2 * i + 1]); };
        return (vf){ half(0), half(1), half(2), half(3) };
#endif
    }
    static POST_INLINE void store(uint8_t *p, const Four &f)
    {
        const vf s = splat(1.0f / 2048);
        Four o = { { f.v[0] * s, f.v[1] * s, f.v[2] * s, f.v[3] * s } };
        turn(o.v);
        Luv::store(p, o);
    }
};

// The sum of eight copies.  Places between pixels take the one nearer to the middle.
template <class Format>
POST_INLINE void reflections(void *output, const void *input, uint32_t width, uint32_t height, const Floats *tints, const Floats *scales)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    const uint32_t middle = width / 2;
    const vf left = splat(-(float)middle), right = splat((float)(width - 1 - middle)), across = splat(2.0f / (float)width);
    vf size[8], tint[8];
    for (int k = 0; k < 8; ++k) {
        size[k] = one_of((vf)scales[k], 0) * across;
        tint[k] = (vf)tints[k];
    }
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *rows[8];
        for (int k = 0; k < 8; ++k) {
            const vf v = (splat((float)y) - splat((float)height * 0.5f)) * splat(2.0f / (float)height) * one_of((vf)scales[k], 1);
            const int32_t row = (int32_t)(height / 2) + to_int(v * splat(1.00001f))[0];
            const int32_t last = (int32_t)height - 1;
            rows[k] = in + ((uint32_t)(row < 0 ? 0 : row > last ? last : row) * width + middle) * Format::SIZE;
        }
        for (uint32_t x = 0; x < width; x += 4, out += 16) {
            const vf u = (splat((float)x - (float)middle) + (vf){ 0, 1, 2, 3 }) * splat(1.00001f);
            Four sum = { { splat(0), splat(0), splat(0), splat(0) } };
#pragma GCC unroll 8
            for (int k = 0; k < 8; ++k) {
                const vi from = to_int(vmin(vmax(u * size[k], left), right)) * (int)Format::SIZE;
#pragma GCC unroll 4
                for (int j = 0; j < 4; ++j) sum.v[j] += Format::load(rows[k] + from[j]) * tint[k];
            }
            Format::store(out, sum);
        }
    }
}

// Eight pixels of a row stay together.  Each bit of their number in the picture
// changes these bits of their number in tiled memory.
POST_INLINE uint32_t tiled(uint32_t unit)
{
    constexpr uint16_t BITS[10] = { 0x008, 0x014, 0x020, 0x210, 0x001, 0x002, 0x004, 0x060, 0x090, 0x100 };
    uint32_t to = 0;
#pragma GCC unroll 10
    for (int b = 0; b < 10; ++b) to ^= BITS[b] & -(unit >> b & 1);
    return to;
}

} // namespace

extern "C" {

// Evenly over a circle.
extern const Floats g_edgePostDefaultDof16Taps[], g_edgePostDefaultDof36Taps[];
const Floats g_edgePostDefaultDof16Taps[] = {
    { 1.391f, 0.198f }, { -1.557f, 1.713f }, { 0.349f, -2.685f }, { 2.180f, 2.917f },
    { -3.728f, -0.478f }, { 3.719f, -2.106f }, { -1.115f, 4.706f }, { -2.215f, -4.251f },
    { 5.110f, 2.029f }, { -5.120f, 2.352f }, { 2.611f, -5.175f }, { 1.955f, 6.123f },
    { -5.504f, -3.047f }, { 6.667f, -1.246f }, { -3.913f, 5.902f }, { -0.830f, -6.950f },
};
const Floats g_edgePostDefaultDof36Taps[] = {
    { 0.869f, -0.103f }, { -1.034f, 0.874f }, { 0.197f, -1.964f }, { 1.378f, 1.651f },
    { -2.435f, -0.540f }, { 2.371f, -1.591f }, { -0.749f, 2.806f }, { -1.458f, -2.975f },
    { 3.269f, 1.078f }, { -3.333f, 1.286f }, { 1.656f, -3.571f }, { 1.233f, 3.720f },
    { -3.581f, -2.198f }, { 4.274f, -1.036f }, { -2.554f, 3.578f }, { -0.565f, -4.717f },
    { 3.703f, 2.990f }, { -4.906f, 0.101f }, { 3.636f, -3.688f }, { -0.208f, 5.109f },
    { -3.394f, -4.211f }, { 5.463f, 0.627f }, { -4.568f, 3.098f }, { 1.291f, -5.692f },
    { 2.941f, 4.971f }, { -5.651f, -1.917f }, { 5.555f, -2.655f }, { -2.359f, 5.613f },
    { -2.102f, -6.039f }, { 5.714f, 2.882f }, { -6.277f, 1.560f }, { 3.620f, -5.681f },
    { 1.174f, 6.536f }, { -5.374f, -4.291f }, { 6.950f, -0.676f }, { -4.748f, 5.065f },
};

void edgePostDof(void *output, const void *input, uint32_t stride, uint32_t count, const Floats *tapOffsetTable)
{
    dof<Argb8>(output, input, stride, count, tapOffsetTable, 16);
}
void edgePostDof_FX16(void *output, const void *input, uint32_t stride, uint32_t count, const Floats *tapOffsetTable)
{
    dof<Fx16>(output, input, stride, count, tapOffsetTable, 16);
}
void edgePostDofVsc(void *output, const void *input, uint32_t stride, uint32_t count, const Floats *tapOffsetTable, unsigned numSamples)
{
    dof<Argb8>(output, input, stride, count, tapOffsetTable, numSamples);
}
void edgePostDofVsc_FX16(void *output, const void *input, uint32_t stride, uint32_t count, const Floats *tapOffsetTable, unsigned numSamples)
{
    dof<Fx16>(output, input, stride, count, tapOffsetTable, numSamples);
}

void edgePostInitializeDofInputBuffer(void *output, const void *colors, const void *fuzziness, uint32_t count)
{
    uint8_t *out = (uint8_t *)output;
    const uint8_t *in = (const uint8_t *)colors, *fuzzy = (const uint8_t *)fuzziness;
    for (uint32_t n = (count + 3) / 4; n--;) {          // from the end: the pixels get larger
        const vu w = quad(fuzzy, n);
        Four f = Argb8::load(in + 16 * n);
#pragma GCC unroll 4
        for (int k = 0; k < 4; ++k) f.v[k] = pick(ALPHA, one_of((vf)w, k), f.v[k]);
        Float4::store(out + 64 * n, f);
    }
}
void edgePostInitializeDofInputBufferF4(void *output, const void *colors, const void *fuzziness, uint32_t count)
{
    uint8_t *out = (uint8_t *)output;
    const uint8_t *in = (const uint8_t *)colors, *fuzzy = (const uint8_t *)fuzziness;
    for (uint32_t n = 0; n < (count + 3) / 4; ++n) {
        const vu w = quad(fuzzy, n);
        Four f = Float4::load(in + 64 * n);
#pragma GCC unroll 4
        for (int k = 0; k < 4; ++k) f.v[k] = pick(ALPHA, one_of((vf)w, k), f.v[k]);
        Float4::store(out + 64 * n, f);
    }
}

void edgePostExtractNearFuzziness(void *output, const void *input, uint32_t count, float nearFuzzy, float nearSharp, float maxFuzziness)
{
    const uint8_t *in = (const uint8_t *)input;
    uint8_t *out = (uint8_t *)output;
    const vf sharp = splat(nearSharp), over = splat(nearSharp > nearFuzzy ? 1 / (nearSharp - nearFuzzy) : 0);
    const vf top = splat(maxFuzziness < 1 ? maxFuzziness : 1);
#pragma GCC unroll 4
    for (uint32_t i = 0; i < (count + 3) / 4; ++i) put(out, i, (vu)vmin(vmax((sharp - (vf)quad(in, i)) * over, splat(0)), top));
}
void edgePostExtractFarFuzziness(void *output, const void *input, const void *nearFuzziness, uint32_t count,
                                 float farSharp, float farFuzzy, float maxFuzziness, float)
{
    const uint8_t *in = (const uint8_t *)input, *near = (const uint8_t *)nearFuzziness;
    uint8_t *out = (uint8_t *)output;
    const vf sharp = splat(farSharp), over = splat(farFuzzy > farSharp ? 1 / (farFuzzy - farSharp) : 0);
    const vf top = splat(maxFuzziness < 1 ? maxFuzziness : 1);
#pragma GCC unroll 4
    for (uint32_t i = 0; i < (count + 3) / 4; ++i) {
        put(out, i, to_fixed(vmin(vmax(((vf)quad(in, i) - sharp) * over, splat(0)) + (vf)quad(near, i), top)));
    }
}

void edgePostMotionblur(void *output, const void *input, const void *motion, uint32_t stride, uint32_t count)
{
    motion_blur<Argb8>(output, input, motion, stride, count);
}
void edgePostMotionblur_FX16(void *output, const void *input, const void *motion, uint32_t stride, uint32_t count)
{
    motion_blur<Fx16>(output, input, motion, stride, count);
}

void edgePostVignette(void *output, void *input, uint32_t width, uint32_t height) { vignette<Argb8>(output, input, width, height); }
void edgePostVignetteFX16(void *output, void *input, uint32_t width, uint32_t height) { vignette<Fx16>(output, input, width, height); }

void edgePostIlr(void *output, void *input, uint32_t width, uint32_t height, const Floats *tints, const Floats *scales)
{
    reflections<From8>(output, input, width, height, tints, scales);
}
void edgePostIlr_hdr(void *output, void *input, uint32_t width, uint32_t height, const Floats *tints, const Floats *scales)
{
    reflections<From16>(output, input, width, height, tints, scales);
}

void edgePostDetileFBTile(void *output, const void *input)
{
    for (uint32_t i = 0; i < 1024; ++i) {
        const uint32_t from = 2 * tiled(i);
        put((uint8_t *)output, 2 * i, quad((const uint8_t *)input, from));
        put((uint8_t *)output, 2 * i + 1, quad((const uint8_t *)input, from + 1));
    }
}
void edgePostTileFBTile(void *output, const void *input)
{
    for (uint32_t i = 0; i < 1024; ++i) {
        const uint32_t to = 2 * tiled(i);
        put((uint8_t *)output, to, quad((const uint8_t *)input, 2 * i));
        put((uint8_t *)output, to + 1, quad((const uint8_t *)input, 2 * i + 1));
    }
}

} // extern "C"
