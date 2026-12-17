// Blending of joints and user channels, with a weight for each.
#include "anim_math.h"

namespace ps3dk_anim {

const uint8_t ALL_ONE[4] __attribute__((aligned(16))) = { 255, 255, 255, 255 };

namespace {

// A missing array is one group of ones, read again and again.
struct Weights {
    const uint8_t *p;
    uint32_t step;
    INLINE explicit Weights(const uint8_t *from) : p(from ? from : ALL_ONE), step(from ? 4 : 0) {}
    INLINE vf next() { const vf w = load_weights(p); p += step; return w; }
};

struct Flags {
    const uint8_t *p;
    INLINE vu next()
    {
        if (!p) return splat_u(0);
        uint32_t four;
        __builtin_memcpy(&four, p, 4);
        p += 4;
#ifndef __SPU__
        four = __builtin_bswap32(four);
#endif
        return (vu)bytes_or_0((vb)splat_u(four), (vb)(vu){ 0x80808000, 0x80808001, 0x80808002, 0x80808003 });
    }
};
enum { CLAMP01 = 1, MINMAX = 2 };

INLINE vf clamped(vf v, vu flags)
{
    return pick((vi)((flags & splat_u(CLAMP01)) != splat_u(0)), vmin(vmax(v, splat(0)), splat(1)), v);
}

INLINE Joints sum(const Joints &a, const Joints &b) { return { a.q * b.q, a.t + b.t, a.s * b.s }; }
INLINE Joints difference(const Joints &a, const Joints &b) { return { a.q * conj(b.q), a.t - b.t, a.s * recip(b.s) }; }

template <Relative MODE>
void relative(vf *out, uint8_t *out_weights, const vf *a, Weights wa, const vf *b, Weights wb, float alpha, uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 4, out += 12, a += 12, b += 12) {
        const Joints l = load(a), r = load(b);
        const vf lw = wa.next(), rw = wb.next(), zero = splat(0);
        Joints j;
        vf w;
        if (MODE == Relative::delta) {
            const Joints both = sum(l, r);
            const vf f = splat(alpha) * rw;
            j = { slerp(l.q, both.q, f), lerp(l.t, both.t, f), lerp(l.s, both.s, f) };
            w = lw;
        } else if (MODE == Relative::add) {
            j = pick(lw == zero, r, pick(rw == zero, l, sum(l, r)));
            w = lw + rw;
        } else {
            j = difference(l, r);
            w = pick((lw == zero) | (rw == zero), zero, lw + rw);
        }
        store(j, out);
        store_weights(out_weights + i, w);
    }
}

} // namespace

void blend(vf *out, uint8_t *out_weights, const vf *a, const uint8_t *a_weights,
           const vf *b, const uint8_t *b_weights, float alpha, uint32_t n)
{
    Weights wa(a_weights), wb(b_weights);
    for (uint32_t i = 0; i < n; i += 4, out += 12, a += 12, b += 12) {
        const Joints l = load(a), r = load(b);
        const Shares s = shares(wa.next(), wb.next(), splat(alpha));
        store({ slerp(l.q, r.q, s.f), lerp(l.t, r.t, s.f), lerp(l.s, r.s, s.f) }, out);
        store_weights(out_weights + i, s.weight);
    }
}

void blend_relative(vf *out, uint8_t *out_weights, const vf *a, const uint8_t *a_weights,
                    const vf *b, const uint8_t *b_weights, float alpha, Relative mode, uint32_t n)
{
    const Weights wa(a_weights), wb(b_weights);
    if (mode == Relative::delta) relative<Relative::delta>(out, out_weights, a, wa, b, wb, alpha, n);
    else if (mode == Relative::add) relative<Relative::add>(out, out_weights, a, wa, b, wb, alpha, n);
    else relative<Relative::subtract>(out, out_weights, a, wa, b, wb, alpha, n);
}

void blend_user(vf *out, uint8_t *out_weights, const vf *a, const uint8_t *a_weights,
                const vf *b, const uint8_t *b_weights, const uint8_t *flags, float alpha, uint32_t n)
{
    Weights wa(a_weights), wb(b_weights);
    Flags fl = { flags };
    for (uint32_t i = 0; i < n; i += 4) {
        const vf l = *a++, r = *b++;
        const Shares s = shares(wa.next(), wb.next(), splat(alpha));
        *out++ = clamped(lerp(l, r, s.f), fl.next());
        store_weights(out_weights + i, s.weight);
    }
}

void blend_user_relative(vf *out, uint8_t *out_weights, const vf *a, const uint8_t *a_weights,
                         const vf *b, const uint8_t *b_weights, const uint8_t *flags, float alpha, Relative mode, uint32_t n)
{
    Weights wa(a_weights), wb(b_weights);
    Flags fl = { flags };
    for (uint32_t i = 0; i < n; i += 4) {
        const vf l = *a++, r = *b++, lw = wa.next(), rw = wb.next(), zero = splat(0);
        const vu flag = fl.next();
        const vi fuzzy = (vi)((flag & splat_u(MINMAX)) != splat_u(0));
        vf v, w;
        if (mode == Relative::delta) {
            v = l + r * (splat(alpha) * rw);
            w = lw;
        } else if (mode == Relative::add) {
            v = pick(lw == zero, r, pick(rw == zero, l, pick(fuzzy, vmax(l, r), l + r)));
            w = lw + rw;
        } else {
            v = pick(fuzzy, vmin(l, r), l - r);
            w = pick((lw == zero) | (rw == zero), zero, lw + rw);
        }
        *out++ = clamped(v, flag);
        store_weights(out_weights + i, w);
    }
}

} // namespace ps3dk_anim
