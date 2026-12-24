// Compressed animations: the values between two keys.  docs/edge-animation.md
// has the format.  Four channels at a time.
#include "anim_math.h"

namespace ps3dk_anim {
namespace {

INLINE vi count_ones(vu v)
{
#ifdef __SPU__
    return (vi)spu_sumb(spu_cntb((vec_uchar16)v), spu_splats((unsigned char)0)) & (vi)splat_u(0xffff);
#else
    for (int i = 0; i < 4; ++i) v[i] = __builtin_popcount(v[i]);
    return (vi)v;
#endif
}

INLINE vi leading_zeros(vu v)
{
#ifdef __SPU__
    return (vi)spu_cntlz((vec_uint4)v);
#else
    for (int i = 0; i < 4; ++i) v[i] = v[i] ? __builtin_clz(v[i]) : 32;
    return (vi)v;
#endif
}

// N: 0 to 32.  The description of a channel that does not exist can give any
// other number: six bits count, as on the SPU, and the result is not used.
INLINE vu down(vu v, vi n)
{
#ifdef __SPU__
    return (vu)spu_rlmask((vec_uint4)v, (vec_int4)-n);
#else
    for (int i = 0; i < 4; ++i) v[i] = (n[i] & 63) > 31 ? 0 : v[i] >> (n[i] & 63);
    return v;
#endif
}
INLINE vi down(vi v, vi n)
{
#ifdef __SPU__
    return (vi)spu_rlmaska((vec_int4)v, (vec_int4)-n);
#else
    for (int i = 0; i < 4; ++i) v[i] >>= (n[i] & 63) > 31 ? 31 : n[i] & 63;
    return v;
#endif
}
// N: 0 to 31.
INLINE vu up(vu v, vi n)
{
#ifdef __SPU__
    return (vu)spu_sl((vec_uint4)v, (vec_uint4)n);
#else
    return v << (n & 31);
#endif
}

// Both below 65536.
INLINE vi product(vi a, vi b)
{
#ifdef __SPU__
    return (vi)spu_mulo((vec_ushort8)a, (vec_ushort8)b);
#else
    return a * b;
#endif
}

// The 121 bits and more that begin N bits behind P.
INLINE vu load_bits(const uint8_t *p, uint32_t n)
{
    const vb v = load_bytes(p + (n >> 3));
#ifdef __SPU__
    return (vu)spu_slqw((vec_uint4)v, n & 7);
#else
    const unsigned __int128 w = ((unsigned __int128)((uint64_t)((vu)v)[0] << 32 | ((vu)v)[1]) << 64 |
                                 ((uint64_t)((vu)v)[2] << 32 | ((vu)v)[3])) << (n & 7);
    return (vu){ (uint32_t)(w >> 96), (uint32_t)(w >> 64), (uint32_t)(w >> 32), (uint32_t)w };
#endif
}
// V without its first N bits, 0 to 127.
INLINE vu skip_bits(vu v, uint32_t n)
{
#ifdef __SPU__
    return (vu)spu_slqw(spu_slqwbytebc((vec_uint4)v, n), n & 7);
#else
    const unsigned __int128 w = ((unsigned __int128)((uint64_t)v[0] << 32 | v[1]) << 64 | ((uint64_t)v[2] << 32 | v[3])) << n;
    return (vu){ (uint32_t)(w >> 96), (uint32_t)(w >> 64), (uint32_t)(w >> 32), (uint32_t)w };
#endif
}

enum Kind { ROTATION, VECTOR, USER };     // VECTOR: translation and scale

// The quaternion with X, Y, Z and a fourth component at place WHERE that makes
// its length 1.
INLINE Q4 completed(vf x, vf y, vf z, vi where, vu sign)
{
    const vf rest = vmax(splat(1) - (x * x + y * y + z * z), splat(0));
    const vf l = (vf)((vu)(rest * rsqrt(rest)) | sign);
    const vi zero = (vi)splat_u(0), one = (vi)splat_u(1), two = (vi)splat_u(2);
    return { pick(where == zero, l, x), pick(where == zero, x, pick(where == one, l, y)),
             pick(where > one, pick(where == two, l, z), y), pick(where > two, l, z) };
}

// ---- The forms of a key.  Places count in UNITs from the start of a section:
// bytes, or bits if packed.  ----

// 15 bits for each of three components, 2 for the place of the largest one.
// The codes stand for the middle of what the encoder rounds down to them.
struct Small {
    struct Four { };
    static INLINE Four specs(const uint8_t *, uint32_t) { return {}; }
    static INLINE vi sizes(Four) { return (vi)splat_u(6); }
    static INLINE Q4 load(const uint8_t *p, vi at, Four)
    {
        vf r[4] = { (vf)load_bytes(p + at[0]), (vf)load_bytes(p + at[1]), (vf)load_bytes(p + at[2]), (vf)load_bytes(p + at[3]) };
        turn(r);
        const vu hi = (vu)r[0], lo = (vu)r[1], fifteen = splat_u(0x7fff);
        const vf k = splat(2 * 0.707106781f / 32767), middle = splat(16383 * 2 * 0.707106781f / 32767);
        const vf x = to_float((hi >> 16) & fifteen) * k - middle, y = to_float((hi >> 1) & fifteen) * k - middle;
        const vf z = to_float((((hi & splat_u(1)) << 14) | (lo >> 18)) & fifteen) * k - middle;
        return completed(x, y, z, (vi)((lo >> 16) & splat_u(3)), hi & splat_u(0x80000000u));
    }
};

struct Four_floats {
    struct Four { };
    static INLINE Four specs(const uint8_t *, uint32_t) { return {}; }
    static INLINE vi sizes(Four) { return (vi)splat_u(16); }
    static INLINE Q4 load(const uint8_t *p, vi at, Four)
    {
        vf r[4] = { (vf)load_bytes(p + at[0]), (vf)load_bytes(p + at[1]), (vf)load_bytes(p + at[2]), (vf)load_bytes(p + at[3]) };
        turn(r);
        return { r[0], r[1], r[2], r[3] };
    }
};

template <int SIZE> struct Floats {
    struct Four { };
    static INLINE Four specs(const uint8_t *, uint32_t) { return {}; }
    static INLINE vi sizes(Four) { return (vi)splat_u(SIZE); }
    static INLINE V3 load(const uint8_t *p, vi at, Four)
    {
        vf r[4] = { (vf)load_bytes(p + at[0]), (vf)load_bytes(p + at[1]), (vf)load_bytes(p + at[2]), (vf)load_bytes(p + at[3]) };
        turn(r);
        return { r[0], r[1], r[2] };
    }
};

// One component of four packed channels: SIGN, EXPONENT and MANTISSA bits, 32 in
// all at most.  Without exponent: a fraction, in two's complement.
struct Field {
    vi sign, exponent, mantissa, bits;
    INLINE Field() {}
    INLINE Field(vu spec)                   // in the ten low bits
        : sign((vi)((spec >> 9) & splat_u(1))), exponent((vi)((spec >> 5) & splat_u(15))), mantissa((vi)(spec & splat_u(31))),
          bits(sign + exponent + mantissa) {}
    // W starts with the value.
    INLINE vf value(vu w) const
    {
        const vi one = (vi)splat_u(1), all = (vi)splat_u(32), is_signed = (vi)(sign > (vi)splat_u(0));
        const vu whole = pick_u(is_signed, (vu)down((vi)w, all - bits), down(w, all - bits)) & (vu)(bits > (vi)splat_u(0));
        const vf fixed = to_float_s((vi)whole) * recip(to_float_s((vi)(up((vu)one, mantissa) - (vu)one)));
        const vi bias = (vi)splat_u(128) - (vi)down(up((vu)one, exponent), one);
        const vu rest = down(up(w, sign), all - (exponent + mantissa));
        const vu real = (up(rest, (vi)splat_u(23) - mantissa) + ((vu)bias << 23)) | (w & (vu)is_signed & splat_u(0x80000000u));
        return pick(exponent > (vi)splat_u(0), (vf)real, fixed);
    }
};

struct Fields { Field a, b, c; vi where, size; };       // B and C are empty for a user channel

// Each STEP bytes behind the one before.
__attribute__((noinline)) void read_specs(Fields &f, const uint8_t *spec, uint32_t step)
{
    const vu s = { read32(spec), read32(spec + step), read32(spec + 2 * step), read32(spec + 3 * step) }, ten = splat_u(1023);
    f.a = Field(s >> 22), f.b = Field((s >> 12) & ten), f.c = Field((s >> 2) & ten), f.where = (vi)(s & splat_u(3));
    f.size = f.a.bits + f.b.bits + f.c.bits;
}

__attribute__((noinline)) V3 load_packed(const uint8_t *p, vi at, const Fields &f)
{
    vf a[4], b[4], c[4];
#pragma GCC unroll 4
    for (int i = 0; i < 4; ++i) {
        const vu v = load_bits(p, at[i]);
        a[i] = (vf)v;
        b[i] = (vf)skip_bits(v, f.a.bits[i]);
        c[i] = (vf)skip_bits(v, f.a.bits[i] + f.b.bits[i]);
    }
    turn(a);
    turn(b);
    turn(c);
    return { f.a.value((vu)a[0]), f.b.value((vu)b[0]), f.c.value((vu)c[0]) };
}

template <Kind KIND> struct Packed {
    typedef Fields Four;
    static INLINE Fields specs(const uint8_t *spec, uint32_t step) { Fields f; read_specs(f, spec, step); return f; }
    static INLINE vi sizes(const Fields &f) { return f.size; }
    static INLINE auto load(const uint8_t *p, vi at, const Fields &f)
    {
        const V3 v = load_packed(p, at, f);
        if constexpr (KIND == ROTATION) return completed(v.x, v.y, v.z, f.where, splat_u(0));
        else return v;
    }
};

// ---- Output ----

INLINE Q4 between(Q4 a, Q4 b, vf f) { return slerp(a, b, f); }
INLINE V3 between(V3 a, V3 b, vf f) { return lerp(a, b, f); }

// Four numbers of a table, which is aligned to 8 bytes.  Those that a table has
// more than channels are of the dummy at the end.
INLINE vi numbers(const uint8_t *table)
{
#ifdef __SPU__
    const vb order = (vb)(vu){ 0x80800001, 0x80800203, 0x80800405, 0x80800607 };
    return (vi)bytes((vb)spu_rlqwbyte(*(const vec_uint4 *)table, (uint32_t)table & 8), order);
#else
    return (vi)(vu){ read16(table), read16(table + 2), read16(table + 4), read16(table + 6) };
#endif
}

// OUT: the first rotation, translation, scale or channel.
INLINE void store(void *out, const uint8_t *table, Q4 v)
{
    const vi at = product(numbers(table), (vi)splat_u(48));
    char *const to = (char *)out;
    store4({ v.x, v.y, v.z }, v.w, (vf *)(to + at[0]), (vf *)(to + at[1]), (vf *)(to + at[2]), (vf *)(to + at[3]));
}
INLINE void store(void *out, const uint8_t *table, V3 v) { store(out, table, { v.x, v.y, v.z, splat(1) }); }
INLINE void store_users(void *out, const uint8_t *table, V3 v)
{
    const vi at = numbers(table);
    float *const to = (float *)out;
#pragma GCC unroll 4
    for (int i = 0; i < 4; ++i) to[at[i]] = v.x[i];
}

// ---- Channels ----

// Channels that do not exist have the size 0, so that they are read from inside
// the section.
INLINE vi existing(vi size, uint32_t left) { return left < 4 ? size & (vi)((vu){ 0, 1, 2, 3 } < splat_u(left)) : size; }
// A + X[0], A + X[0] + X[1] and so on, each before its own.
INLINE vi running(uint32_t a, vi x) { const uint32_t b = a + x[0], c = b + x[1]; return (vi)(vu){ a, b, c, c + x[2] }; }
INLINE uint32_t last_end(vi running, vi x) { return running[3] + x[3]; }

template <class FORM, Kind KIND>
__attribute__((noinline)) void constants(void *out, const uint8_t *table, const uint8_t *data, const uint8_t *spec, uint32_t n)
{
    const auto f = FORM::specs(spec, 0);
    uint32_t place = 0;
    for (uint32_t i = 0; i < n; i += 4, table += 8) {
        const vi size = existing(FORM::sizes(f), n - i), at = running(place, size);
        const auto v = FORM::load(data, at, f);
        if constexpr (KIND == USER) store_users(out, table, v);
        else store(out, table, v);
        place = last_end(at, size);
    }
}

// The time inside the frame set, and the stream of bits: for each channel one
// bit for each frame between the first and the last, set if there is a key.
struct Time {
    const uint8_t *bits;
    uint32_t place, intra, frame;
    float fraction;
};

struct Keys {
    vi before, total;       // keys up to the frame, and all; without first and last
    vf f;                   // the place between the two keys
};

__attribute__((noinline)) Keys find_keys(Time &t, uint32_t left)
{
    const vi zero = (vi)splat_u(0), step = existing((vi)splat_u(t.intra), left);
    const vi at = running(t.place, step);
    t.place = last_end(at, step);
    vi before = zero, total = zero, low = zero, high = (vi)splat_u(t.intra + 1);
    vi open = ~zero;        // no key behind the frame so far
    for (uint32_t k = 0; k < t.intra; k += 96) {
        vf w[4] = { (vf)load_bits(t.bits, at[0] + k), (vf)load_bits(t.bits, at[1] + k), (vf)load_bits(t.bits, at[2] + k), (vf)load_bits(t.bits, at[3] + k) };
        turn(w);
#pragma GCC unroll 3
        for (uint32_t j = 0; j < 3; ++j) {
            const uint32_t start = k + 32 * j;
            if (start >= t.intra) break;
            const uint32_t here = t.intra - start, done = t.frame > start ? t.frame - start : 0;
            const uint32_t valid = here > 31 ? ~0u : ~(~0u >> here), past = done > 31 ? ~0u : ~(~0u >> done);
            const vu all = (vu)w[j] & splat_u(valid), gone = all & splat_u(past), come = all & splat_u(~past);
            const vi number = (vi)splat_u(start + 1);
            total += count_ones(all);
            before += count_ones(gone);
            // The last bit that is set, then the first one.
            low = (vi)pick_u((vi)(gone != splat_u(0)), (vu)(number + leading_zeros(gone & -gone)), (vu)low);
            const vi found = open & (vi)(come != splat_u(0));
            high = (vi)pick_u(found, (vu)(number + leading_zeros(come)), (vu)high);
            open &= ~found;
        }
    }
    const vf now = to_float_s((vi)splat_u(t.frame) - low) + splat(t.fraction);
    // A frame set without frames between, and with one frame only: 1 at most.
    return { before, total, vmin(now * recip(to_float_s(high - low)), splat(1)) };
}

// FIRST: the section with the first keys; KEYS and LAST: the places of the other
// two behind it.
template <class FORM, Kind KIND>
__attribute__((noinline)) void animated(void *out, const uint8_t *table, const uint8_t *first, uint32_t keys, uint32_t last,
              const uint8_t *spec, uint32_t n, Time &time)
{
    uint32_t place = 0, key = keys;
    for (uint32_t i = 0; i < n; i += 4, table += 8, spec += 16) {
        const auto f = FORM::specs(spec, 4);
        const vi size = existing(FORM::sizes(f), n - i), at = running(place, size);
        const Keys k = find_keys(time, n - i);
        const vi all = product(k.total, size), start = running(key, all);
        place = last_end(at, size);
        key = last_end(start, all);

        const vi behind = start + product(k.before, size);
        const vi a = (vi)pick_u((vi)(k.before == (vi)splat_u(0)), (vu)at, (vu)(behind - size));
        const vi b = (vi)pick_u((vi)(k.before == k.total), (vu)(at + (vi)splat_u(last)), (vu)behind);
        const auto v = between(FORM::load(first, a, f), FORM::load(first, b, f), k.f);
        if constexpr (KIND == USER) store_users(out, table, v);
        else store(out, table, v);
    }
}

// The animation's header.
enum {
    COUNTS = 0x16,                  // constant R T S U, animated R T S U
    FLAGS = 0x2c, CONSTANTS = 0x40, SPECS = 0x50, TABLES = 0x60,
    PACKED = 1, RAW_ROTATIONS = 0x10
};

} // namespace

void evaluate(vf *joints, float *user, const uint8_t *anim, const uint8_t *frame_set, uint32_t intra, uint32_t frame, float fraction)
{
    const uint32_t flags = read32(anim + FLAGS);
    const bool raw = flags & RAW_ROTATIONS;
    decltype(&constants<Small, ROTATION>) constant[4] = {
        raw ? constants<Four_floats, ROTATION> : constants<Small, ROTATION>,
        constants<Floats<12>, VECTOR>, constants<Floats<12>, VECTOR>, constants<Floats<4>, USER> };
    decltype(&animated<Small, ROTATION>) moving[4] = {
        raw ? animated<Four_floats, ROTATION> : animated<Small, ROTATION>,
        animated<Floats<12>, VECTOR>, animated<Floats<12>, VECTOR>, animated<Floats<4>, USER> };
    if (flags & (PACKED << 0)) constant[0] = constants<Packed<ROTATION>, ROTATION>, moving[0] = animated<Packed<ROTATION>, ROTATION>;
    if (flags & (PACKED << 1)) constant[1] = constants<Packed<VECTOR>, VECTOR>, moving[1] = animated<Packed<VECTOR>, VECTOR>;
    if (flags & (PACKED << 2)) constant[2] = constants<Packed<VECTOR>, VECTOR>, moving[2] = animated<Packed<VECTOR>, VECTOR>;
    if (flags & (PACKED << 3)) constant[3] = constants<Packed<USER>, USER>, moving[3] = animated<Packed<USER>, USER>;

    // Places of the sections, and sizes.  A frame set: the sizes, first keys, bits, keys.
    uint32_t channels = 0, to_bits = 16;
#pragma GCC unroll 1
    for (int i = 0; i < 4; ++i) {
        channels += read16(anim + COUNTS + 8 + 2 * i);
        to_bits += read16(frame_set + 2 * i);
    }
    const uint32_t to_keys = to_bits + ((channels * intra + 7) >> 3);
    uint32_t last = to_keys;        // from the first keys to the last ones
#pragma GCC unroll 1
    for (int i = 4; i < 8; ++i) last += read16(frame_set + 2 * i);

    Time time = { frame_set + to_bits, 0, intra, frame, fraction };
    const uint8_t *table = anim + TABLES, *moving_table = table, *spec = anim + SPECS + read32(anim + SPECS);
#pragma GCC unroll 1
    for (int i = 0; i < 4; ++i) moving_table += 2 * ((read16(anim + COUNTS + 2 * i) + (i ? 3 : 7)) & (i ? ~3u : ~7u));
    uint32_t first = 16, keys = to_keys;
#pragma GCC unroll 1
    for (int i = 0; i < 4; ++i) {
        const uint32_t still = read16(anim + COUNTS + 2 * i), n = read16(anim + COUNTS + 8 + 2 * i);
        const uint32_t unit = flags & (PACKED << i) ? 8 : 1;
        void *const out = i == 3 ? (void *)user : (void *)(joints + i);
        const uint8_t *const data = anim + CONSTANTS + 4 * i;
        if (still) constant[i](out, table, data + read32(data), spec, still);
        if (n) moving[i](out, moving_table, frame_set + first, unit * (keys - first), unit * last, spec + 4, n, time);
        table += 2 * ((still + (i ? 3 : 7)) & (i ? ~3u : ~7u));
        moving_table += 2 * ((n + 3) & ~3u);
        spec += 4 + 4 * n;
        first += read16(frame_set + 2 * i);
        keys += read16(frame_set + 8 + 2 * i);
    }
}

} // namespace ps3dk_anim
