// Vertex attributes: between the formats of the RSX and of the tools and four
// floats.  Each loop does one attribute of all vertexes, four at a time.
#include "geom_core.h"

namespace ps3dk_geom {
namespace {

constexpr vf ONE_W = { 0, 0, 0, 1 };
constexpr uint32_t STEP = 4;

inline vu *quadword(uint8_t *at) { return (vu *)((uintptr_t)at & ~(uintptr_t)15); }

// Writes the first SIZE bytes of N rows.  No two of them may share a quadword.
template <uint32_t N>
inline void store(uint8_t *p, uint32_t stride, const vb *v, vb mask, uint32_t size)
{
    const vb zero = (vb)splat_u(0);
    vu *a[N], *b[N], first[N], second[N];
#pragma GCC unroll 4
    for (uint32_t k = 0; k < N; ++k) {
        uint8_t *const at = p + k * stride;
        const vb move = (vb)(count_up() + every(16 - ((uintptr_t)at & 15)));
        a[k] = quadword(at);
        b[k] = quadword(at + size - 1);
        first[k] = pick_u((vi)two(zero, mask, move), (vu)two(zero, v[k], move), load_words(a[k]));
        second[k] = pick_u((vi)two(mask, zero, move), (vu)two(v[k], zero, move), load_words(b[k]));
    }
    // The first part last: if the row ends in the same quadword, SECOND is what was there.
#pragma GCC unroll 4
    for (uint32_t k = 0; k < N; ++k) {
        store_words(b[k], second[k]);
        store_words(a[k], first[k]);
    }
}

// Four words that are filled one by one.
struct Words {
    uint32_t w[4] __attribute__((aligned(16)));

    explicit Words(uint32_t x) : w{ x, x, x, x } {}
    vu v() const { return *(const vu *)w; }
};

// For each component its SIZE bytes at AT in a word; 0x80 makes a byte 0.
inline vb spread(uint32_t size, uint32_t at, uint32_t components)
{
    Words order(0x80808080u);
    for (uint32_t c = 0; c < components && c < 4; ++c) {
        uint32_t w = 0x80808080u;
        for (uint32_t i = 0; i < size; ++i) {
            const uint32_t shift = 24 - 8 * (at + i);
            w = (w & ~(255u << shift)) | (c * size + i) << shift;
        }
        order.w[c] = w;
    }
    return (vb)order.v();
}

// The other way: the last SIZE bytes of each word, one after the other.
inline vb gather(uint32_t size, uint32_t components)
{
    Words order(0x80808080u);
    for (uint32_t to = 0; to < size * components && to < 16; ++to) {
        const uint32_t shift = 24 - 8 * (to & 3), from = to / size * 4 + 4 - size + to % size;
        order.w[to >> 2] = (order.w[to >> 2] & ~(255u << shift)) | from << shift;
    }
    return (vb)order.v();
}

template <class Convert>
inline void each(Table out, const uint8_t *in, uint32_t stride, uint32_t n, Convert convert)
{
    for (uint32_t i = 0; i < n; i += STEP) {
        const vb a = load_bytes(in), b = load_bytes(in + stride), c = load_bytes(in + 2 * stride), d = load_bytes(in + 3 * stride);
        in += STEP * stride;
        out[i] = convert(a);
        out[i + 1] = convert(b);
        out[i + 2] = convert(c);
        out[i + 3] = convert(d);
    }
}

// Puts N rows of SIZE bytes into the vertexes.
__attribute__((noinline)) void place(uint8_t *out, uint32_t stride, const vb *rows, uint32_t n, uint32_t size)
{
    const vb mask = first_bytes(size);
    const uint32_t skew = (uintptr_t)out & 15;
    uint32_t i = 0;
    if (stride % 16 == 0 && skew + size <= 16) {        // at the same place in one quadword each
        const vb move = (vb)(count_up() + every(16 - skew)), zero = (vb)splat_u(0);
        const vi mine = (vi)two(zero, mask, move);
        for (; i + STEP <= n; i += STEP, out += STEP * stride) {
            vu *const a = quadword(out), *const b = quadword(out + stride);
            vu *const c = quadword(out + 2 * stride), *const d = quadword(out + 3 * stride);
            const vu new_a = pick_u(mine, (vu)two(zero, rows[i], move), load_words(a));
            const vu new_b = pick_u(mine, (vu)two(zero, rows[i + 1], move), load_words(b));
            const vu new_c = pick_u(mine, (vu)two(zero, rows[i + 2], move), load_words(c));
            const vu new_d = pick_u(mine, (vu)two(zero, rows[i + 3], move), load_words(d));
            store_words(a, new_a);
            store_words(b, new_b);
            store_words(c, new_c);
            store_words(d, new_d);
        }
    } else if (stride >= size + 15) {
        for (; i + STEP <= n; i += STEP, out += STEP * stride) store<STEP>(out, stride, rows + i, mask, size);
    }
    for (; i < n; ++i, out += stride) store<1>(out, stride, rows + i, mask, size);
}

template <class Convert>
inline void each_out(uint8_t *out, uint32_t stride, uint32_t n, uint32_t size, const vf *in, Convert convert)
{
    vb rows[32];
    for (uint32_t i = 0; i < n; i += 32) {
        const uint32_t count = n - i < 32 ? n - i : 32;
        for (uint32_t k = 0; k < count; k += STEP) {
            const vf *const v = in + i + k;
            const vb a = convert(v[0]), b = convert(v[1]), c = convert(v[2]), d = convert(v[3]);
            rows[k] = a;
            rows[k + 1] = b;
            rows[k + 2] = c;
            rows[k + 3] = d;
        }
        place(out + i * stride, stride, rows, count, size);
    }
}

inline vf half_to_float(vu h)
{
    const vu magnitude = (h & splat_u(0x7fff)) << splat_u(13), sign = (h & splat_u(0x8000)) << splat_u(16);
    const vf small = to_float(h & splat_u(0x7fff)) * splat(1.0f / 16777216.0f);
    const vi is_small = (vi)magnitude < (vi)splat_u(1u << 23);
    return (vf)((vu)pick(is_small, small, (vf)(magnitude + splat_u(112u << 23))) | sign);
}

// To the nearest; 65504 at most.
inline vu float_to_half(vf v)
{
    const vu all = (vu)v, sign = (all >> splat_u(16)) & splat_u(0x8000), magnitude = all & splat_u(0x7fffffff);
    const vu normal = (magnitude + splat_u(0x1000) - splat_u(112u << 23)) >> splat_u(13);
    const vi is_small = (vi)magnitude < (vi)splat_u(113u << 23), is_big = (vi)magnitude > (vi)splat_u(0x477fe000);
    const vu small = to_uint((vf)pick_u(is_small, magnitude, splat_u(0)) * splat(16777216.0f) + splat(0.5f));
    return pick_u(is_big, splat_u(0x7bff), pick_u(is_small, small, normal)) | sign;
}

inline vi nearest(vf v)
{
    return to_int(v + (vf)(((vu)v & splat_u(0x80000000u)) | (vu)splat(0.5f)));
}

inline vf clamp(vf v, vf low, vf high) { return vmin(vmax(v, low), high); }

// FIXED_POINT.  Each component lies in five bytes at most.
void unpack_fixed(Table out, const uint8_t *in, uint32_t stride, uint32_t n, uint32_t components,
                  const EdgeGeomAttributeFixedBlock *fixed, const int32_t *offsets)
{
    const uint8_t *const bits = (const uint8_t *)fixed;
    Words firsts(0x80808080u), fifths(0x80808080u), lefts(0), rights(0), keeps(0), offs(0), scales(0);
    uint32_t at = 0;
    for (uint32_t c = 0; c < components && c < 4; ++c) {
        const uint32_t size = bits[2 * c] + bits[2 * c + 1], byte = at >> 3;
        if (size == 0 || size > 32) { at += size; continue; }
        // Bytes after the sixteenth are not needed; they count as 0.
        firsts.w[c] = 0;
        for (uint32_t i = 0; i < 4; ++i) firsts.w[c] |= (byte + i < 16 ? byte + i : 0x80) << (24 - 8 * i);
        fifths.w[c] = 0x80808000u | (byte + 4 < 16 ? byte + 4 : 0x80);
        lefts.w[c] = at & 7;
        rights.w[c] = 32 - size;
        keeps.w[c] = 0xffffffffu;
        offs.w[c] = offsets ? (uint32_t)offsets[c] : 0;
        scales.w[c] = (127u - bits[2 * c + 1]) << 23;       // 2 to the power of minus the bits
        at += size;
    }
    const vu first = firsts.v(), fifth = fifths.v(), left = lefts.v(), right = rights.v(), keep = keeps.v();
    const vi offset = (vi)offs.v();
    const vf scale = (vf)scales.v();
    const vf missing = components < 4 ? ONE_W : splat(0);
    const vu down = splat_u(8) - left;
    each(out, in, stride, n, [=](vb raw) {
        const vu head = (vu)bytes_or_0(raw, (vb)first) << left, tail = (vu)bytes_or_0(raw, (vb)fifth) >> down;
        const vi value = (vi)(((head | tail) >> right) & keep) + offset;
        return to_float_s(value) * scale + missing;
    });
}

// UNIT_VECTOR: the two smaller components in 10 bits, the place of the largest
// one, and the signs of w and of the largest one.
void unpack_unit(Table out, const uint8_t *in, uint32_t stride, uint32_t n)
{
    // Of (A, B, largest, w) to x, y, z, w.
    static const vu place[4] = {
        { 0x08090a0b, 0x00010203, 0x04050607, 0x0c0d0e0f },
        { 0x00010203, 0x08090a0b, 0x04050607, 0x0c0d0e0f },
        { 0x00010203, 0x04050607, 0x08090a0b, 0x0c0d0e0f },
        { 0x00010203, 0x04050607, 0x08090a0b, 0x0c0d0e0f },
    };
    const vf step = splat(0.70710678118654752f / 512.0f), low = splat(-0.70710678118654752f * (1 - 0.5f / 512));
    const vb top = (vb)(vu){ 0x00010280, 0x80808080, 0x80808080, 0x80808080 };
    for (uint32_t i = 0; i < n; i += STEP) {
        const vu q0 = (vu)bytes_or_0(load_bytes(in), top), q1 = (vu)bytes_or_0(load_bytes(in + stride), top);
        const vu q2 = (vu)bytes_or_0(load_bytes(in + 2 * stride), top), q3 = (vu)bytes_or_0(load_bytes(in + 3 * stride), top);
        in += STEP * stride;
        const vu q = __builtin_shuffle(__builtin_shuffle(q0, q1, (vi){ 0, 4, 0, 4 }),
                                       __builtin_shuffle(q2, q3, (vi){ 0, 4, 0, 4 }), (vi){ 0, 1, 4, 5 });
        const vf a = to_float(q >> splat_u(22)) * step + low;
        const vf b = to_float((q >> splat_u(12)) & splat_u(1023)) * step + low;
        // Bit 8 of the word: the largest is not negative; bit 9: w is 1.
        const vu minus = (~q << splat_u(23)) & splat_u(0x80000000u), minus_w = (~q << splat_u(22)) & splat_u(0x80000000u);
        const vf square = vmax(splat(1.0f) - a * a - b * b, splat(1e-12f));
        const vf largest = (vf)((vu)root(square) | minus), w = (vf)((vu)splat(1.0f) | minus_w);
        const vu shape = (q >> splat_u(10)) & splat_u(3);

        const vf ab0 = __builtin_shuffle(a, b, (vi){ 0, 4, 1, 5 }), ab2 = __builtin_shuffle(a, b, (vi){ 2, 6, 3, 7 });
        const vf lw0 = __builtin_shuffle(largest, w, (vi){ 0, 4, 1, 5 });
        const vf lw2 = __builtin_shuffle(largest, w, (vi){ 2, 6, 3, 7 });
        out[i]     = (vf)bytes((vb)__builtin_shuffle(ab0, lw0, (vi){ 0, 1, 4, 5 }), (vb)place[shape[0]]);
        out[i + 1] = (vf)bytes((vb)__builtin_shuffle(ab0, lw0, (vi){ 2, 3, 6, 7 }), (vb)place[shape[1]]);
        out[i + 2] = (vf)bytes((vb)__builtin_shuffle(ab2, lw2, (vi){ 0, 1, 4, 5 }), (vb)place[shape[2]]);
        out[i + 3] = (vf)bytes((vb)__builtin_shuffle(ab2, lw2, (vi){ 2, 3, 6, 7 }), (vb)place[shape[3]]);
    }
}

} // namespace

void fill(Table out, uint32_t n, vf value)
{
    for (uint32_t i = 0; i < n; ++i) out[i] = value;
}

void unpack(Table out, const uint8_t *in, uint32_t stride, uint32_t n, uint32_t format, uint32_t components,
            const EdgeGeomAttributeFixedBlock *fixed, const int32_t *offsets)
{
    const vf missing = components < 4 ? ONE_W : splat(0);
    switch (format) {
    case EDGE_GEOM_ATTRIBUTE_FORMAT_I16N:
    case EDGE_GEOM_ATTRIBUTE_FORMAT_I16: {
        // The value is in the high half of the word.
        const vb order = spread(2, 0, components);
        const vf scale = splat(format == EDGE_GEOM_ATTRIBUTE_FORMAT_I16 ? 1.0f / 65536 : 1.0f / 65536 / 32767);
        each(out, in, stride, n, [=](vb v) { return to_float_s((vi)bytes_or_0(v, order)) * scale + missing; });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_F32: {
        const vb order = spread(4, 0, components);
        each(out, in, stride, n, [=](vb v) { return (vf)((vu)bytes_or_0(v, order) | (vu)missing); });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_F16: {
        const vb order = spread(2, 2, components);
        each(out, in, stride, n, [=](vb v) {
            return (vf)((vu)half_to_float((vu)bytes_or_0(v, order)) | (vu)missing);
        });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_U8N:
    case EDGE_GEOM_ATTRIBUTE_FORMAT_U8: {
        const vb order = spread(1, 3, components);
        const vf scale = splat(format == EDGE_GEOM_ATTRIBUTE_FORMAT_U8 ? 1.0f : 1.0f / 255);
        each(out, in, stride, n, [=](vb v) { return to_float((vu)bytes_or_0(v, order)) * scale + missing; });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N: {
        const vb order = (vb)(vu){ 0x00010203, 0x00010203, 0x00010203, 0x80808080 };
        const vf scale = { 1.0f / 1023 / (1 << 21), 1.0f / 1023 / (1 << 21), 1.0f / 511 / (1 << 22), 0 };
        each(out, in, stride, n, [=](vb v) {
            const vu top = ((vu)bytes_or_0(v, order) << (vu){ 21, 10, 0, 0 })
                           & (vu){ 0xffe00000u, 0xffe00000u, 0xffc00000u, 0 };
            return to_float_s((vi)top) * scale + ONE_W;
        });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_FIXED_POINT:
        unpack_fixed(out, in, stride, n, components, fixed, offsets);
        break;
    case EDGE_GEOM_ATTRIBUTE_FORMAT_UNIT_VECTOR:
        unpack_unit(out, in, stride, n);
        break;
    default:
        break;
    }
}

void pack(uint8_t *out, uint32_t stride, uint32_t n, uint32_t format, uint32_t components, const vf *in)
{
    switch (format) {
    case EDGE_GEOM_ATTRIBUTE_FORMAT_I16N: {
        const vb order = gather(2, components);
        each_out(out, stride, n, 2 * components, in, [=](vf v) {
            return bytes_or_0((vb)nearest(clamp(v, splat(-1), splat(1)) * splat(32767)), order);
        });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_I16: {
        const vb order = gather(2, components);
        each_out(out, stride, n, 2 * components, in, [=](vf v) {
            return bytes_or_0((vb)nearest(clamp(v, splat(-32768), splat(32767))), order);
        });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_F32:
        each_out(out, stride, n, 4 * components, in, [](vf v) { return (vb)v; });
        break;
    case EDGE_GEOM_ATTRIBUTE_FORMAT_F16: {
        const vb order = gather(2, components);
        each_out(out, stride, n, 2 * components, in, [=](vf v) { return bytes_or_0((vb)float_to_half(v), order); });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_U8N:
    case EDGE_GEOM_ATTRIBUTE_FORMAT_U8: {
        const vb order = gather(1, components);
        const vf scale = splat(format == EDGE_GEOM_ATTRIBUTE_FORMAT_U8 ? 1.0f : 255.0f);
        each_out(out, stride, n, components, in, [=](vf v) {
            return bytes_or_0((vb)to_uint(clamp(v * scale, splat(0), splat(255)) + splat(0.5f)), order);
        });
        break;
    }
    case EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N:
        each_out(out, stride, n, 4, in, [](vf v) {
            const vi i = nearest(clamp(v, splat(-1), splat(1)) * (vf){ 1023, 1023, 511, 0 });
            const vu w = ((vu)i & (vu){ 2047, 2047, 1023, 0 }) << (vu){ 0, 11, 22, 0 };
            return (vb)(w | __builtin_shuffle(w, (vi){ 1, 1, 1, 1 }) | __builtin_shuffle(w, (vi){ 2, 2, 2, 2 }));
        });
        break;
    default:
        break;
    }
}

namespace {

// The built-in formats, as the bytes of a description.
struct alignas(16) Description { uint8_t bytes[48]; };

#define HEAD_(attributes, stride, blocks) attributes, stride, blocks, 0, 0, 0, 0, 0
#define F32_POSITION_ 0, EDGE_GEOM_ATTRIBUTE_FORMAT_F32, 3, EDGE_GEOM_ATTRIBUTE_ID_POSITION, 12, 0, 0, 0
#define FIXED_POSITION_(at) 0, EDGE_GEOM_ATTRIBUTE_FORMAT_FIXED_POINT, 3, EDGE_GEOM_ATTRIBUTE_ID_POSITION, 6, 0, at, 0
// Three components, 4 bits before and 12 after the point.
#define FIXED_4_12_ 4, 12, 4, 12, 4, 12, 0, 0
#define X11_(offset, id, slot) offset, EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N, 1, EDGE_GEOM_ATTRIBUTE_ID_##id, 4, slot, 0, 0
#define UNIT_(offset, id, slot) offset, EDGE_GEOM_ATTRIBUTE_FORMAT_UNIT_VECTOR, 4, EDGE_GEOM_ATTRIBUTE_ID_##id, 3, slot, 0, 0
#define I16N_(offset, id, slot) offset, EDGE_GEOM_ATTRIBUTE_FORMAT_I16N, 4, EDGE_GEOM_ATTRIBUTE_ID_##id, 8, slot, 0, 0

// 0 to 3 are the same for the SPU and the RSX.
const Description formats[] = {
    {{ HEAD_(1, 12, 1), F32_POSITION_ }},
    {{ HEAD_(3, 20, 3), F32_POSITION_, X11_(12, NORMAL, 2), X11_(16, TANGENT, 14) }},
    {{ HEAD_(3, 24, 3), F32_POSITION_, X11_(12, NORMAL, 2), I16N_(16, TANGENT, 14) }},
    {{ HEAD_(4, 24, 4), F32_POSITION_, X11_(12, NORMAL, 2), X11_(16, TANGENT, 14), X11_(20, BINORMAL, 15) }},
    {{ HEAD_(3, 12, 4), FIXED_POSITION_(24), UNIT_(6, NORMAL, 2), UNIT_(9, TANGENT, 14), FIXED_4_12_ }},
    {{ HEAD_(4, 15, 5), FIXED_POSITION_(32), UNIT_(6, NORMAL, 2), UNIT_(9, TANGENT, 14), UNIT_(12, BINORMAL, 15),
       FIXED_4_12_ }},
    {{ HEAD_(0, 0, 0) }},
};

} // namespace

const EdgeGeomVertexStreamDescription *spu_format(uint32_t id)
{
    return id <= EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY ? (const EdgeGeomVertexStreamDescription *)&formats[id] : nullptr;
}

const EdgeGeomVertexStreamDescription *rsx_format(uint32_t id)
{
    return id < EDGE_GEOM_RSX_VERTEX_FORMAT_EMPTY ? (const EdgeGeomVertexStreamDescription *)&formats[id]
         : id == EDGE_GEOM_RSX_VERTEX_FORMAT_EMPTY ? spu_format(EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY) : nullptr;
}

} // namespace ps3dk_geom
