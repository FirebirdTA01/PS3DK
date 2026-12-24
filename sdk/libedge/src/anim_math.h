/* Four quaternions, vectors or 3x3 matrices at a time: one vector holds the same
   component of four joints.  */
#ifndef PS3DK_EDGE_ANIM_MATH_H
#define PS3DK_EDGE_ANIM_MATH_H

#include "anim_core.h"

#define INLINE inline __attribute__((always_inline))

namespace ps3dk_anim {

using ::pick;
using ::recip;

struct V3 { vf x, y, z; };
struct Q4 { vf x, y, z, w; };
struct Joints { Q4 q; V3 t, s; };
struct M33 { V3 x, y, z; };                 /* columns */
struct M34 { M33 m; V3 t; };

INLINE V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
INLINE V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
INLINE V3 operator*(V3 a, V3 b) { return { a.x * b.x, a.y * b.y, a.z * b.z }; }
INLINE V3 operator*(V3 a, vf b) { return { a.x * b, a.y * b, a.z * b }; }
INLINE vf dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
INLINE V3 cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
INLINE V3 recip(V3 a) { return { recip(a.x), recip(a.y), recip(a.z) }; }
INLINE V3 pick(vi m, V3 a, V3 b) { return { pick(m, a.x, b.x), pick(m, a.y, b.y), pick(m, a.z, b.z) }; }
INLINE Q4 pick(vi m, Q4 a, Q4 b) { return { pick(m, a.x, b.x), pick(m, a.y, b.y), pick(m, a.z, b.z), pick(m, a.w, b.w) }; }
INLINE Joints pick(vi m, const Joints &a, const Joints &b) { return { pick(m, a.q, b.q), pick(m, a.t, b.t), pick(m, a.s, b.s) }; }
/* Equal values stay equal.  At F = 1 the first can be undefined, and then large.  */
INLINE vf lerp(vf a, vf b, vf f) { return pick(f == splat(1), b, a + (b - a) * f); }
INLINE V3 lerp(V3 a, V3 b, vf f) { return pick(f == splat(1), b, a + (b - a) * f); }

INLINE Q4 conj(Q4 q) { const vf n = splat(0); return { n - q.x, n - q.y, n - q.z, q.w }; }
INLINE Q4 operator*(Q4 a, Q4 b)
{
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y + a.y * b.w + a.z * b.x - a.x * b.z,
             a.w * b.z + a.z * b.w + a.x * b.y - a.y * b.x, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}

INLINE V3 rotate(Q4 q, V3 v)
{
    const V3 u = { q.x, q.y, q.z }, c = cross(u, v), twice = c + c;
    return v + twice * q.w + cross(u, twice);
}

/* For unit quaternions, along the shorter way.  With A = acos(X):
   sin(F A) / sin(A) = F * P(X) * S(F^2 A^2) / sqrt(1 + X), where
   P(X) = acos(X) / sqrt(1 - X) and S(Y) = sin(sqrt(Y)) / sqrt(Y).
   Nothing in it is special at small angles.  */
INLINE vf slerp_weight(vf f, vf p, vf square)
{
    const vf y = f * f * square;
    vf s = splat(2.60516628e-06f);
    s = s * y + splat(-0.000198090464f);
    s = s * y + splat(0.00833305062f);
    s = s * y + splat(-0.16666658f);
    return f * p * (s * y + splat(1));
}

INLINE Q4 slerp(Q4 a, Q4 b, vf f)
{
    const vf one = splat(1), zero = splat(0), d = a.x * b.x + a.y * b.y + (a.z * b.z + a.w * b.w);
    const vu sign = (vu)d & splat_u(0x80000000u);
    const vf x = vmin((vf)((vu)d ^ sign), one);
    vf p = splat(0.00225136825f);
    p = p * x + splat(-0.0110123861f);
    p = p * x + splat(0.0267493312f);
    p = p * x + splat(-0.0487244023f);
    p = p * x + splat(0.0887373288f);
    p = p * x + splat(-0.214583696f);
    p = p * x + splat(1.57079615f);
    const vf square = (one - x) * p * p, q = p * rsqrt(one + x);
    /* Exact at both ends: the other joint can be undefined there.  */
    const vi first = f == zero, last = f == one;
    const vf wa = pick(first, one, pick(last, zero, slerp_weight(one - f, q, square)));
    const vf wb = pick(first, zero, pick(last, one, (vf)((vu)slerp_weight(f, q, square) ^ sign)));
    return { a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb };
}

INLINE M33 to_matrix(Q4 q)
{
    const vf one = splat(1), x2 = q.x + q.x, y2 = q.y + q.y, z2 = q.z + q.z;
    const vf xx = q.x * x2, xy = q.x * y2, xz = q.x * z2, yy = q.y * y2, yz = q.y * z2, zz = q.z * z2;
    const vf wx = q.w * x2, wy = q.w * y2, wz = q.w * z2;
    return { { one - (yy + zz), xy + wz, xz - wy }, { xy - wz, one - (xx + zz), yz + wx }, { xz + wy, yz - wx, one - (xx + yy) } };
}

/* M is a rotation.  Starts from the largest of the four components.  */
INLINE Q4 to_quat(const M33 &m)
{
    const vf one = splat(1), xx = m.x.x, yy = m.y.y, zz = m.z.z;
    const vf a = m.y.z - m.z.y, b = m.z.x - m.x.z, c = m.x.y - m.y.x;      /* 4wx 4wy 4wz */
    const vf d = m.x.y + m.y.x, e = m.z.x + m.x.z, f = m.y.z + m.z.y;      /* 4xy 4xz 4yz */
    const vi w_most = xx + yy + zz > splat(0), x_most = (xx > yy) & (xx > zz), y_most = yy > zz;
    const Q4 from_w = { a, b, c, one + xx + yy + zz }, from_x = { one + xx - yy - zz, d, e, a };
    const Q4 from_y = { d, one - xx + yy - zz, f, b }, from_z = { e, f, one - xx - yy + zz, c };
    const Q4 q = pick(w_most, from_w, pick(x_most, from_x, pick(y_most, from_y, from_z)));
    const vf largest = pick(w_most, q.w, pick(x_most, q.x, pick(y_most, q.y, q.z))), k = rsqrt(largest) * splat(0.5f);
    return { q.x * k, q.y * k, q.z * k, q.w * k };
}

INLINE V3 operator*(const M33 &m, V3 v) { return m.x * v.x + m.y * v.y + m.z * v.z; }
INLINE M33 operator*(const M33 &a, const M33 &b) { return { a * b.x, a * b.y, a * b.z }; }

INLINE M34 affine(const Joints &j)
{
    const M33 r = to_matrix(j.q);
    return { { r.x * j.s.x, r.y * j.s.y, r.z * j.s.z }, j.t };
}

INLINE Joints joints_of(const M34 &a)
{
    const V3 square = { dot(a.m.x, a.m.x), dot(a.m.y, a.m.y), dot(a.m.z, a.m.z) };
    const V3 inverse = { rsqrt(square.x), rsqrt(square.y), rsqrt(square.z) };
    return { to_quat({ a.m.x * inverse.x, a.m.y * inverse.y, a.m.z * inverse.z }), a.t, square * inverse };
}

/* Memory.  */

INLINE void load4(V3 &v, const vf *a, const vf *b, const vf *c, const vf *d)
{
    vf r[4] = { *a, *b, *c, *d };
    turn(r);
    v = { r[0], r[1], r[2] };
}
INLINE void load4(Q4 &v, const vf *a, const vf *b, const vf *c, const vf *d)
{
    vf r[4] = { *a, *b, *c, *d };
    turn(r);
    v = { r[0], r[1], r[2], r[3] };
}
INLINE void store4(V3 v, vf w, vf *a, vf *b, vf *c, vf *d)
{
    vf r[4] = { v.x, v.y, v.z, w };
    turn(r);
    *a = r[0], *b = r[1], *c = r[2], *d = r[3];
}

INLINE Joints load(const vf *const p[4])
{
    Joints j;
    load4(j.q, p[0], p[1], p[2], p[3]);
    load4(j.t, p[0] + 1, p[1] + 1, p[2] + 1, p[3] + 1);
    load4(j.s, p[0] + 2, p[1] + 2, p[2] + 2, p[3] + 2);
    return j;
}
INLINE void store(const Joints &j, vf *const p[4])
{
    store4({ j.q.x, j.q.y, j.q.z }, j.q.w, p[0], p[1], p[2], p[3]);
    store4(j.t, splat(1), p[0] + 1, p[1] + 1, p[2] + 1, p[3] + 1);
    store4(j.s, splat(1), p[0] + 2, p[1] + 2, p[2] + 2, p[3] + 2);
}
INLINE Joints load(const vf *p) { const vf *const q[4] = { p, p + 3, p + 6, p + 9 }; return load(q); }
INLINE void store(const Joints &j, vf *p) { vf *const q[4] = { p, p + 3, p + 6, p + 9 }; store(j, q); }

INLINE uint32_t quadwords(Matrix form) { return form == Matrix::rows3 ? 3 : 4; }

INLINE M34 load_matrices(const vf *const p[4], Matrix form)
{
    M34 a;
    if (form == Matrix::rows3) {
        Q4 x, y, z;
        load4(x, p[0], p[1], p[2], p[3]);
        load4(y, p[0] + 1, p[1] + 1, p[2] + 1, p[3] + 1);
        load4(z, p[0] + 2, p[1] + 2, p[2] + 2, p[3] + 2);
        a = { { { x.x, y.x, z.x }, { x.y, y.y, z.y }, { x.z, y.z, z.z } }, { x.w, y.w, z.w } };
    } else {
        load4(a.m.x, p[0], p[1], p[2], p[3]);
        load4(a.m.y, p[0] + 1, p[1] + 1, p[2] + 1, p[3] + 1);
        load4(a.m.z, p[0] + 2, p[1] + 2, p[2] + 2, p[3] + 2);
        load4(a.t, p[0] + 3, p[1] + 3, p[2] + 3, p[3] + 3);
    }
    return a;
}
INLINE void store_matrices(const M34 &a, vf *const p[4], Matrix form)
{
    if (form == Matrix::rows3) {
        store4({ a.m.x.x, a.m.y.x, a.m.z.x }, a.t.x, p[0], p[1], p[2], p[3]);
        store4({ a.m.x.y, a.m.y.y, a.m.z.y }, a.t.y, p[0] + 1, p[1] + 1, p[2] + 1, p[3] + 1);
        store4({ a.m.x.z, a.m.y.z, a.m.z.z }, a.t.z, p[0] + 2, p[1] + 2, p[2] + 2, p[3] + 2);
    } else {
        store4(a.m.x, splat(0), p[0], p[1], p[2], p[3]);
        store4(a.m.y, splat(0), p[0] + 1, p[1] + 1, p[2] + 1, p[3] + 1);
        store4(a.m.z, splat(0), p[0] + 2, p[1] + 2, p[2] + 2, p[3] + 2);
        store4(a.t, splat(1), p[0] + 3, p[1] + 3, p[2] + 3, p[3] + 3);
    }
}

/* Four bytes as 0 to 1, and back.  */
extern const uint8_t ALL_ONE[4];
INLINE vf load_weights(const uint8_t *p)
{
    uint32_t four;
    __builtin_memcpy(&four, p, 4);
#ifndef __SPU__
    four = __builtin_bswap32(four);
#endif
    return to_float((vu)bytes_or_0((vb)splat_u(four), (vb)(vu){ 0x80808000, 0x80808001, 0x80808002, 0x80808003 })) * splat(1.0f / 255);
}
INLINE void store_weights(uint8_t *p, vf w)
{
    const vu v = to_uint(vmin(w, splat(1)) * splat(255) + splat(0.5f));
    uint32_t four = ((vu)bytes((vb)v, (vb)splat_u(0x03070b0f)))[0];
#ifndef __SPU__
    four = __builtin_bswap32(four);
#endif
    __builtin_memcpy(p, &four, 4);
}

/* Numbers of the file: the most significant byte first.  */
INLINE uint32_t read16(const uint8_t *p)
{
    uint16_t x;
    __builtin_memcpy(&x, __builtin_assume_aligned(p, 2), 2);
#ifdef __SPU__
    return x;
#else
    return __builtin_bswap16(x);
#endif
}
INLINE uint32_t read32(const uint8_t *p)
{
    uint32_t x;
    __builtin_memcpy(&x, __builtin_assume_aligned(p, 4), 4);
#ifdef __SPU__
    return x;
#else
    return __builtin_bswap32(x);
#endif
}

/* Weights of a partial animation: the share of RIGHT, and the new weight.  */
struct Shares { vf f, weight; };
INLINE Shares shares(vf left, vf right, vf alpha)
{
    const vi more = right > left;
    const vf ratio = pick(more, left, right) * recip(pick(more, right, left));
    const vf f = pick(more, alpha * ratio + (splat(1) - ratio), alpha * ratio);
    return { f, left + (right - left) * f };
}

} // namespace ps3dk_anim

#endif
