// Local and world space, matrices, dual quaternions, mirroring.
#include "anim_math.h"

namespace ps3dk_anim {
namespace {

// Four pairs: the joint's number is in the upper half of each element.
INLINE vu load_pairs(const uint16_t *p)
{
#ifdef __SPU__
    return *(const vu *)p;
#else
    const vu v = *(const vu *)p;
    return (v << 16) | (v >> 16);
#endif
}

enum { ROOT = 0x4000, COMPENSATE = 0x8000 };

struct Group {
    vu joint, parent;       // numbers
    vi from_root, compensate;
    bool any;               // of the last

    INLINE explicit Group(const uint16_t *linkage)
    {
        const vu v = load_pairs(linkage);
        joint = v >> 16;
        parent = v & splat_u(0x7fff);
        from_root = (vi)(parent >= splat_u(ROOT));
        compensate = (vi)((v & splat_u(COMPENSATE)) != splat_u(0)) & ~from_root;
        const vu bits = (vu)compensate, half = bits | __builtin_shuffle(bits, (vi){ 2, 3, 0, 1 });
        any = (half | __builtin_shuffle(half, (vi){ 1, 0, 3, 2 }))[0] != 0;
    }
};

template <class T> INLINE void at(T *(&p)[4], T *base, vu number, uint32_t size)
{
#pragma GCC unroll 4
    for (int i = 0; i < 4; ++i) p[i] = base + number[i] * size;
}
// Of the parents: in OUT, or the root.
INLINE void at_parents(const vf *(&p)[4], const vf *out, const vf *root, const Group &g, uint32_t size)
{
#pragma GCC unroll 4
    for (int i = 0; i < 4; ++i) p[i] = g.from_root[i] ? root : out + g.parent[i] * size;
}

// The scale of the parents in their own space, 1 without compensation.
INLINE V3 parent_scale(const vf *joints, const vf *root, const Group &g)
{
    const vf *p[4];
    at_parents(p, joints, root, g, 3);
    V3 s;
    load4(s, p[0] + 2, p[1] + 2, p[2] + 2, p[3] + 2);
    const vf one = splat(1);
    return pick(g.compensate, s, { one, one, one });
}

template <Matrix FORM>
void world_matrices(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count)
{
    vf first[4 * 4];                // the root, four times
    const vf *const r[4] = { root, root, root, root };
    vf *const f[4] = { first, first + 4, first + 8, first + 12 };
    store_matrices(affine(load(r)), f, FORM);
    for (uint32_t i = 0; i < count; i += 4) {
        const Group g(linkage + 2 * i);
        const vf *p[4], *from[4];
        vf *to[4];
        at(from, in, g.joint, 3);
        Joints j = load(from);
        if (__builtin_expect(g.any, 0)) j.s = j.s * recip(parent_scale(in, root, g));
        at_parents(p, out, first, g, quadwords(FORM));
        const M34 up = load_matrices(p, FORM), own = affine(j);
        at(to, out, g.joint, quadwords(FORM));
        store_matrices({ up.m * own.m, up.t + up.m * own.t }, to, FORM);
    }
}

template <Matrix FORM>
void local_from_matrices(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count)
{
    vf first[4 * 4];
    const vf *const r[4] = { root, root, root, root };
    vf *const f[4] = { first, first + 4, first + 8, first + 12 };
    store_matrices(affine(load(r)), f, FORM);
    for (uint32_t i = 0; i < count; i += 4) {
        const Group g(linkage + 2 * i);
        const vf *p[4], *from[4];
        vf *to[4];
        at(from, in, g.joint, quadwords(FORM));
        at_parents(p, in, first, g, quadwords(FORM));
        const M34 own = load_matrices(from, FORM), up = load_matrices(p, FORM);
        // Rows of the inverse.
        const V3 a = cross(up.m.y, up.m.z), b = cross(up.m.z, up.m.x), c = cross(up.m.x, up.m.y);
        const vf k = recip(dot(up.m.x, a));
        const auto back = [&](V3 v) __attribute__((always_inline)) { return V3{ dot(a, v) * k, dot(b, v) * k, dot(c, v) * k }; };
        Joints j = joints_of({ { back(own.m.x), back(own.m.y), back(own.m.z) }, back(own.t - up.t) });
        if (__builtin_expect(g.any, 0)) j.s = j.s * parent_scale(out, root, g);
        at(to, out, g.joint, 3);
        store(j, to);
    }
}

} // namespace

void to_world(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count)
{
    for (uint32_t i = 0; i < count; i += 4) {
        const Group g(linkage + 2 * i);
        const vf *p[4], *from[4];
        vf *to[4];
        at(from, in, g.joint, 3);
        Joints j = load(from);
        if (__builtin_expect(g.any, 0)) j.s = j.s * recip(parent_scale(in, root, g));
        at_parents(p, out, root, g, 3);
        const Joints up = load(p);
        at(to, out, g.joint, 3);
        store({ up.q * j.q, up.t + rotate(up.q, up.s * j.t), up.s * j.s }, to);
    }
}

void to_local(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count)
{
    for (uint32_t i = 0; i < count; i += 4) {
        const Group g(linkage + 2 * i);
        const vf *p[4], *from[4];
        vf *to[4];
        at(from, in, g.joint, 3);
        at_parents(p, in, root, g, 3);
        const Joints j = load(from), up = load(p);
        const Q4 back = conj(up.q);
        const V3 k = recip(up.s);
        V3 s = j.s * k;
        if (__builtin_expect(g.any, 0)) s = s * parent_scale(out, root, g);
        at(to, out, g.joint, 3);
        store({ back * j.q, rotate(back, j.t - up.t) * k, s }, to);
    }
}

void to_world_matrices(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count, Matrix form)
{
    if (form == Matrix::rows3) world_matrices<Matrix::rows3>(out, in, root, linkage, count);
    else world_matrices<Matrix::columns4>(out, in, root, linkage, count);
}

void matrices_to_local(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count, Matrix form)
{
    if (form == Matrix::rows3) local_from_matrices<Matrix::rows3>(out, in, root, linkage, count);
    else local_from_matrices<Matrix::columns4>(out, in, root, linkage, count);
}

void to_matrices(vf *out, const vf *in, uint32_t n, Matrix form)
{
    const uint32_t size = quadwords(form);
    for (uint32_t i = 0; i < n; i += 4, in += 12, out += 4 * size) {
        vf *const p[4] = { out, out + size, out + 2 * size, out + 3 * size };
        store_matrices(affine(load(in)), p, form);
    }
}

void from_matrices(vf *out, const vf *in, uint32_t n, Matrix form)
{
    const uint32_t size = quadwords(form);
    for (uint32_t i = 0; i < n; i += 4, in += 4 * size, out += 12) {
        const vf *const p[4] = { in, in + size, in + 2 * size, in + 3 * size };
        store(joints_of(load_matrices(p, form)), out);
    }
}

void multiply_rows3(vf *out, const vf *a, const vf *b, uint32_t n)
{
    const vf w = { 0, 0, 0, 1 };
    for (uint32_t i = 0; i < n; ++i, out += 3, a += 3, b += 3) {
        const vf b0 = b[0], b1 = b[1], b2 = b[2];
        vf r[3];
#pragma GCC unroll 3
        for (int k = 0; k < 3; ++k) r[k] = b0 * one_of(a[k], 0) + b1 * one_of(a[k], 1) + (b2 * one_of(a[k], 2) + a[k] * w);
        out[0] = r[0], out[1] = r[1], out[2] = r[2];
    }
}

// The dual part is half of the translation times the rotation.
void to_dual_quats(vf *out, const vf *in, uint32_t n)
{
    const vf half = splat(0.5f);
    for (uint32_t i = 0; i < n; i += 4, in += 12, out += 12) {
        const Joints j = load(in);
        const V3 t = j.t * half;
        const Q4 d = Q4{ t.x, t.y, t.z, splat(0) } * j.q;
        store4({ j.q.x, j.q.y, j.q.z }, j.q.w, out, out + 3, out + 6, out + 9);
        store4({ d.x, d.y, d.z }, d.w, out + 1, out + 4, out + 7, out + 10);
        store4(j.s, splat(1), out + 2, out + 5, out + 8, out + 11);
    }
}

void from_dual_quats(vf *out, const vf *in, uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 4, in += 12, out += 12) {
        Q4 q, d;
        V3 s;
        load4(q, in, in + 3, in + 6, in + 9);
        load4(d, in + 1, in + 4, in + 7, in + 10);
        load4(s, in + 2, in + 5, in + 8, in + 11);
        const Q4 t = d * conj(q);
        store({ q, { t.x + t.x, t.y + t.y, t.z + t.z }, s }, out);
    }
}

namespace {

// FIELDS: four bits for each element, the sign and the number of the source.
INLINE vf chosen(vf v, vu fields)
{
    const vu order = (fields & splat_u(3)) * splat_u(0x04040404) + splat_u(0x00010203);
    return (vf)((vu)bytes((vb)v, (vb)order) ^ ((fields & splat_u(8)) << 28));
}

INLINE void mirrored(vf *to, vf q, vf t, vf s, uint32_t spec)
{
    const vu rotation = splat_u(spec) >> (vu){ 28, 20, 12, 4 }, translation = splat_u(spec) >> (vu){ 24, 16, 8, 0 };
    to[0] = chosen(q, rotation);
    to[1] = pick((vi){ -1, -1, -1, 0 }, chosen(t, translation), t);
    to[2] = s;
}

} // namespace

void mirror(vf *joints, uint8_t *weights, const MirrorPair *pairs, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t ia = pairs[i].a, ib = pairs[i].b, spec = pairs[i].spec;
        vf *const a = joints + 3 * ia, *const b = joints + 3 * ib;
        const vf aq = a[0], at = a[1], as = a[2], bq = b[0], bt = b[1], bs = b[2];
        mirrored(a, bq, bt, bs, spec);
        mirrored(b, aq, at, as, spec);
        if (weights) {
            const uint8_t w = weights[ia];
            weights[ia] = weights[ib];
            weights[ib] = w;
        }
    }
}

} // namespace ps3dk_anim
