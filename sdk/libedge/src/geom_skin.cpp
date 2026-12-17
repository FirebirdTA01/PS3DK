// Skinning: each vertex goes through the weighted sum of up to four matrices.
#include "geom_core.h"

namespace ps3dk_geom {
namespace {

constexpr vu XYZ = { 0xffffffffu, 0xffffffffu, 0xffffffffu, 0 };

inline vf with_w(vf xyz, vf w) { return pick((vi)XYZ, xyz, w); }

struct Columns { vf x, y, z; };

inline vf translation(const Columns &m)
{
    const vf xy = __builtin_shuffle(m.x, m.y, (vi){ 3, 7, 3, 7 });
    return __builtin_shuffle(xy, m.z, (vi){ 0, 1, 7, 7 });
}

inline vf turned(const Columns &m, vf v)
{
    return m.x * one_of(v, 0) + (m.y * one_of(v, 1) + m.z * one_of(v, 2));
}

inline vf cross(vf a, vf b)
{
    const vi yzx = { 1, 2, 0, 3 };
    return __builtin_shuffle(a * __builtin_shuffle(b, yzx) - __builtin_shuffle(a, yzx) * b, yzx);
}

inline vf unit(vf v)
{
    const vf square = v * v;
    const vf sum = square + (__builtin_shuffle(square, (vi){ 1, 1, 1, 1 }) + __builtin_shuffle(square, (vi){ 2, 2, 2, 2 }));
    return v * rsqrt(vmax(one_of(sum, 0), splat(1e-30f)));
}

// Four vertexes at a time: the results of one are not ready before the next
// three can start.
enum { BATCH = 4 };

inline const vf &row(const vf *matrices, uint32_t offset) { return *(const vf *)((const uint8_t *)matrices + offset); }

inline Columns one(const vf *matrices, const uint8_t *from)
{
    const vf *const m = matrices + 3 * *from;
    return { m[0], m[1], m[2] };
}

inline Columns blend(const vf *matrices, vb pairs)
{
    const vf w = to_float((vu)bytes_or_0(pairs, (vb)(vu){ 0x80808000, 0x80808002, 0x80808004, 0x80808006 })) * splat(1.0f / 255);
    const vu number = (vu)bytes_or_0(pairs, (vb)(vu){ 0x80808001, 0x80808003, 0x80808005, 0x80808007 });
    const vu at = (number << 5) + (number << 4);        // three quadwords each
    const vf *const a = &row(matrices, at[0]), *const b = &row(matrices, at[1]);
    const vf *const c = &row(matrices, at[2]), *const d = &row(matrices, at[3]);
    const vf wa = one_of(w, 0), wb = one_of(w, 1), wc = one_of(w, 2), wd = one_of(w, 3);
    return { a[0] * wa + b[0] * wb + c[0] * wc + d[0] * wd,
             a[1] * wa + b[1] * wb + c[1] * wc + d[1] * wd,
             a[2] * wa + b[2] * wb + c[2] * wc + d[2] * wd };
}

template <bool UNIT>
void run(const Skinned &to, uint32_t n, const vf *matrices, const uint8_t *from, bool single, bool cofactors)
{
    const uint32_t step = single ? 1 : 8;
    uint8_t last[8 * BATCH] __attribute__((aligned(16)));
    vf *const directions[3] = { to.normal, to.tangent, to.binormal };
    for (uint32_t i = 0; i < n; i += BATCH, from += step * BATCH) {
        if (n - i < BATCH) {
            // The rows after the last vertex are written too, with its matrix.
            for (uint32_t k = 0; k < BATCH; ++k)
                __builtin_memcpy(last + step * k, from + step * (k < n - i ? k : n - i - 1), step);
            from = last;
        }
        Columns m[BATCH];
        if (single) {
#pragma GCC unroll 4
            for (uint32_t k = 0; k < BATCH; ++k) m[k] = one(matrices, from + k);
        } else {
            const vb ab = load_bytes(from), cd = load_bytes(from + 16);
            m[0] = blend(matrices, ab);
            m[1] = blend(matrices, (vb)__builtin_shuffle((vu)ab, (vu){ 2, 3, 2, 3 }));
            m[2] = blend(matrices, cd);
            m[3] = blend(matrices, (vb)__builtin_shuffle((vu)cd, (vu){ 2, 3, 2, 3 }));
        }
        if (to.position) {
            vf *const p = to.position + i;
            vf r[BATCH];
#pragma GCC unroll 4
            for (uint32_t k = 0; k < BATCH; ++k)
                r[k] = m[k].x * one_of(p[k], 0) + (m[k].y * one_of(p[k], 1) + (m[k].z * one_of(p[k], 2) + translation(m[k])));
#pragma GCC unroll 4
            for (uint32_t k = 0; k < BATCH; ++k) p[k] = with_w(r[k], p[k]);
        }
#pragma GCC unroll 1
        for (uint32_t t = 0; t < 3; ++t) {
            if (!directions[t]) continue;
            vf *const v = directions[t] + i;
            vf x[BATCH], y[BATCH], z[BATCH], r[BATCH];
#pragma GCC unroll 4
            for (uint32_t k = 0; k < BATCH; ++k) x[k] = m[k].x, y[k] = m[k].y, z[k] = m[k].z;
            if (cofactors && t == 0) {
#pragma GCC unroll 4
                for (uint32_t k = 0; k < BATCH; ++k)
                    x[k] = cross(m[k].y, m[k].z), y[k] = cross(m[k].z, m[k].x), z[k] = cross(m[k].x, m[k].y);
            }
#pragma GCC unroll 4
            for (uint32_t k = 0; k < BATCH; ++k) r[k] = turned({ x[k], y[k], z[k] }, v[k]);
            if (UNIT) {
#pragma GCC unroll 4
                for (uint32_t k = 0; k < BATCH; ++k) r[k] = unit(r[k]);
            }
#pragma GCC unroll 4
            for (uint32_t k = 0; k < BATCH; ++k) v[k] = with_w(r[k], v[k]);
        }
    }
}

} // namespace

void prepare_matrices(vf *m, uint32_t count, uint32_t format)
{
    const uint32_t step = format == EDGE_GEOM_MATRIX_3x4_ROW_MAJOR ? 3 : 4;
    for (uint32_t i = 0; i < count; ++i) {
        const vf *const in = m + step * i;
        vf column[4] = { in[0], in[1], in[2], splat(0) };
        if (format == EDGE_GEOM_MATRIX_4x4_COLUMN_MAJOR) column[3] = in[3];
        else turn(column);
        for (uint32_t c = 0; c < 3; ++c)
            m[3 * i + c] = pick((vi)XYZ, column[c], one_of(column[3], c));
    }
}

void skin(const Skinned &to, uint32_t n, const vf *matrices, const uint8_t *from, bool single, Scaling scaling)
{
    if (scaling == Scaling::none) run<false>(to, n, matrices, from, single, false);
    else run<true>(to, n, matrices, from, single, scaling == Scaling::any);
}

void normalize(Table table, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i) table[i] = with_w(unit(table[i]), table[i]);
}

void transform(Table out, const vf *in, uint32_t n, const vf matrix[4])
{
    vf m[4] = { matrix[0], matrix[1], matrix[2], matrix[3] };
    turn(m);
    for (uint32_t i = 0; i < n; ++i) {
        const vf v = in[i];
        out[i] = m[0] * one_of(v, 0) + m[1] * one_of(v, 1) + (m[2] * one_of(v, 2) + m[3] * one_of(v, 3));
    }
}

void multiply(vf out[4], const vf a[4], const vf b[3])
{
    for (uint32_t i = 0; i < 4; ++i)
        out[i] = b[0] * one_of(a[i], 0) + b[1] * one_of(a[i], 1) + (b[2] * one_of(a[i], 2) + a[i] * (vf){ 0, 0, 0, 1 });
}

} // namespace ps3dk_geom
