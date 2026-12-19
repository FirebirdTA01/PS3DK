// Triangles that the RSX would not draw a pixel of: outside of the screen, back
// faces, without area, between the lines of samples, or behind an occluder.
// A triangle is dropped only if that is sure; the RSX does the rest.
#include "geom_core.h"

namespace ps3dk_geom {
namespace {

constexpr vu SIGNS = { 0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u };

// Indexes that come six or twelve bytes at a time, written a quadword at a time.
// Only full ones are written, so that nothing is lost that is not read yet.
class Stream {
public:
    explicit Stream(uint8_t *to)
        : at_((vu *)((uintptr_t)to & ~(uintptr_t)15)), used_((uintptr_t)to & 15),
          part_(load_words(at_) & (vu)first_bytes(used_))
    {
    }
    // The first SIZE bytes of V; the others are 0.
    void add(vu v, uint32_t size)
    {
        const vu zero = splat_u(0);
        const vu first = part_ | (vu)two((vb)zero, (vb)v, (vb)(count_up() + every(16 - used_)));
        const vu rest = (vu)two((vb)v, (vb)zero, (vb)(count_up() + every(16 - used_)));
        const uint32_t now = used_ + size;
        const uint32_t full = 0u - (now >> 4);
        vu unused;
        store_words(full ? at_ : &unused, first);
        part_ = pick_u((vi)splat_u(full), rest, first);
        at_ += now >> 4;
        used_ = now & 15;
    }
    uint8_t *finish()
    {
        if (used_ == 0) return (uint8_t *)at_;      // the next quadword can belong to someone else
        const vi mine = (vi)first_bytes(used_);
        store_words(at_, pick_u(mine, part_, load_words(at_)));
        return (uint8_t *)at_ + used_;
    }

private:
    vu *at_;
    uint32_t used_;
    vu part_;
};

struct Corners { vf row[4]; };      // of four triangles, or what turn() makes of it

// Goes through the triangles, four at a time, and keeps those for which DROP
// gives 0.  DROP gets the rows of the three corners and which triangles count.
template <class Drop>
inline uint32_t keep(uint8_t *indexes, uint32_t num_indexes, const vf *rows, int32_t bias, Drop drop)
{
    const uint32_t triangles = num_indexes / 3;
    if (triangles == 0) return 0;
    Stream out(indexes);
    const uint8_t *from = indexes;
    uint8_t last[48] __attribute__((aligned(16)));
    for (uint32_t i = 0; i < triangles; i += 4, from += 24) {
        vu valid = splat_u(0xffffffffu);
        if (triangles - i < 4) {
            for (uint32_t k = 0; k < 4; ++k)
                __builtin_memcpy(last + 6 * k, from + 6 * (k < triangles - i ? k : triangles - i - 1), 6);
            from = last;
            valid = (vu)((vu){ 0, 1, 2, 3 } < splat_u(triangles - i));
        }
        const vb ab = load_bytes(from), cd = load_bytes(from + 12);
        const vu add = splat_u((uint32_t)bias);
        const vb low = (vb)(vu){ 0x80800001, 0x80800203, 0x80800405, 0x80800607 };
        const vb high = (vb)(vu){ 0x80800809, 0x80800a0b, 0x80808080, 0x80808080 };
        const vu at0 = ((vu)bytes_or_0(ab, low) + add) << 4, at1 = ((vu)bytes_or_0(ab, high) + add) << 4;
        const vu at2 = ((vu)bytes_or_0(cd, low) + add) << 4, at3 = ((vu)bytes_or_0(cd, high) + add) << 4;
        const auto row = [rows](uint32_t offset) { return *(const vf *)((const uint8_t *)rows + (int32_t)offset); };
        Corners a = { { row(at0[0]), row(at0[3]), row(at2[0]), row(at2[3]) } };
        Corners b = { { row(at0[1]), row(at1[0]), row(at2[1]), row(at3[0]) } };
        Corners c = { { row(at0[2]), row(at1[1]), row(at2[2]), row(at3[1]) } };
        turn(a.row);
        turn(b.row);
        turn(c.row);
        const vu stay = ~drop(a, b, c, valid) & valid;
        // Both, the first, the second moved to the front, or none.
        const vu six = { 0xffffffffu, 0xffff0000u, 0, 0 };
        const vu second = { 0, 0x0000ffffu, 0xffffffffu, 0 };
        const auto pair = [&](vb two_of_them, vu first_stays, vu second_stays) {
            const vu kept = (vu)two_of_them & ((six & first_stays) | (second & second_stays));
            const vu moved = (vu)bytes_or_0((vb)kept, (vb)(vu){ 0x06070809, 0x0a0b8080, 0x80808080, 0x80808080 });
            out.add(pick_u((vi)first_stays, kept, moved), (6 & first_stays[0]) + (6 & second_stays[0]));
        };
        pair(ab, splat_u(stay[0]), splat_u(stay[1]));
        pair(cd, splat_u(stay[2]), splat_u(stay[3]));
    }
    return (uint32_t)(out.finish() - indexes) / 2;
}

} // namespace

void project(Table out, const vf *positions, uint32_t n, const vf matrix[4], const Screen &screen)
{
    vf m[4] = { matrix[0], matrix[1], matrix[2], matrix[3] };
    turn(m);
    // x, y and z of the screen times w: correct on both sides of the eye.
    for (uint32_t c = 0; c < 4; ++c)
        m[c] = pick((vi)(vu){ 0xffffffffu, 0xffffffffu, 0xffffffffu, 0 }, m[c] * screen.scale + one_of(m[c], 3) * screen.offset, m[c]);
    vf by[4][4];
    for (uint32_t r = 0; r < 4; ++r)
        for (uint32_t c = 0; c < 4; ++c) by[r][c] = one_of(m[c], r);
    const vf low_x = one_of(screen.low, 0), low_y = one_of(screen.low, 1), low_z = one_of(screen.low, 2);
    const vf high_x = one_of(screen.high, 0), high_y = one_of(screen.high, 1), high_z = one_of(screen.high, 2);
    // The lines of samples lie between the numbers of this grid.  A vertex near a
    // line gets an even number, which is never the reason to drop a triangle:
    // the RSX rounds positions to a part of a pixel.
    const vf to_grid = splat(2 * screen.samples), bias = splat(16 * screen.samples + 1);
    const vf near = splat(1 - 0.08f * screen.samples);
    // The odd number of the cell, or the even one at its side.
    const auto number = [=](vf at, vf most) {
        const vf g = vmin(vmax(at * to_grid + bias, splat(2)), most);
        const vu cell = to_uint(g) | splat_u(1);
        const vf from_middle = g - to_float(cell);
        const vi by_line = (vf)((vu)from_middle & ~SIGNS) > near;
        const vu side = ((vu)(from_middle < splat(0)) << 1) + splat_u(1);       // -1 or 1
        return cell + (side & (vu)by_line);
    };

    for (uint32_t i = 0; i < n; i += 4) {
        vf v[4] = { positions[i], positions[i + 1], positions[i + 2], positions[i + 3] };
        turn(v);
        const vf x = by[0][0] * v[0] + (by[0][1] * v[1] + (by[0][2] * v[2] + by[0][3]));
        const vf y = by[1][0] * v[0] + (by[1][1] * v[1] + (by[1][2] * v[2] + by[1][3]));
        const vf z = by[2][0] * v[0] + (by[2][1] * v[1] + (by[2][2] * v[2] + by[2][3]));
        const vf w = by[3][0] * v[0] + (by[3][1] * v[1] + (by[3][2] * v[2] + by[3][3]));
        // z, x, y below; x, y, z above: bits 31 to 26.
        const vu tests = ((vu)(z - low_z * w) & SIGNS) | ((vu)(x - low_x * w) & SIGNS) >> 1 | ((vu)(y - low_y * w) & SIGNS) >> 2
                       | ((vu)(high_x * w - x) & SIGNS) >> 3 | ((vu)(high_y * w - y) & SIGNS) >> 4 | ((vu)(high_z * w - z) & SIGNS) >> 5;
        const vf r = recip(w), at_x = x * r, at_y = y * r;
        const vu in_front = (vu)(w > splat(0)) & SIGNS;
        const vu cells = in_front | (number(at_x, splat(32766)) & splat_u(0x7fff)) << 16 | (number(at_y, splat(65534)) & splat_u(0xffff));
        vf rows[4] = { at_x, at_y, (vf)tests, (vf)cells };
        turn(rows);
#pragma GCC unroll 4
        for (uint32_t c = 0; c < 4; ++c) out[i + c] = rows[c];
    }
}

uint32_t cull(uint8_t *indexes, uint32_t num_indexes, const vf *projected, int32_t bias, int clockwise,
              EdgeGeomCullingResults *counts)
{
    const vf side = splat(clockwise < 0 ? -1.0f : 1.0f);
    const vu one_side = splat_u(clockwise ? 0xffffffffu : 0);
    vu outside = splat_u(0), no_pixel = splat_u(0), back = splat_u(0), all_dropped = splat_u(0);
    const uint32_t left = keep(indexes, num_indexes, projected, bias,
                               [&](const Corners &a, const Corners &b, const Corners &c, vu valid) {
        const vu all = (vu)a.row[3] & (vu)b.row[3] & (vu)c.row[3], any = (vu)a.row[3] | (vu)b.row[3] | (vu)c.row[3];
        // The same number in all three, and odd.
        const vu same = ~(all ^ any), odd = all & same;
        const vu x_same = (vu)((same & splat_u(0x7fff0000)) == splat_u(0x7fff0000)) & (vu)((odd & splat_u(0x10000)) == splat_u(0x10000));
        const vu y_same = (vu)((same & splat_u(0xffff)) == splat_u(0xffff)) & (vu)((odd & splat_u(1)) == splat_u(1));
        const vu in_front = (vu)((vi)all >> 31) & valid;
        const vf abx = b.row[0] - a.row[0], aby = b.row[1] - a.row[1], acx = c.row[0] - a.row[0], acy = c.row[1] - a.row[1];
        const vf area = (abx * acy - aby * acx) * side;
        const vu out = ~(vu)(((vu)a.row[2] & (vu)b.row[2] & (vu)c.row[2] & splat_u(0xfc000000u)) == splat_u(0)) & valid;
        const vu none = (x_same | y_same | (vu)(area == splat(0))) & in_front;
        const vu away = (vu)(area > splat(0)) & one_side & in_front;
        const vu drop = out | none | away;
        outside -= out;
        no_pixel -= none;
        back -= away;
        all_dropped -= drop;
        return drop;
    });
    if (counts) {
        const auto sum = [](vu v) { return (uint16_t)(v[0] + v[1] + v[2] + v[3]); };
        counts->numOutsideFrustumTriangles += sum(outside);
        counts->numNoPixelTriangles += sum(no_pixel);
        counts->numBackFacingTriangles += sum(back);
        counts->totalNumCulledTriangles += sum(all_dropped);
    }
    return left;
}

namespace {

struct Plane { vf x, y, z, w; };    // each number four times

// The plane through three points with four components: what is 0 on all three.
vf through(vf a, vf b, vf c)
{
    const auto det = [](float a0, float a1, float a2, float b0, float b1, float b2, float c0, float c1, float c2) {
        return a0 * (b1 * c2 - b2 * c1) - a1 * (b0 * c2 - b2 * c0) + a2 * (b0 * c1 - b1 * c0);
    };
    return (vf){ det(a[1], a[2], a[3], b[1], b[2], b[3], c[1], c[2], c[3]),
                -det(a[0], a[2], a[3], b[0], b[2], b[3], c[0], c[2], c[3]),
                 det(a[0], a[1], a[3], b[0], b[1], b[3], c[0], c[1], c[3]),
                -det(a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]) };
}

inline float dot(vf a, vf b)
{
    const vf p = a * b;
    return p[0] + p[1] + p[2] + p[3];
}

} // namespace

void hide(Table out, const vf *positions, uint32_t n, const vf matrix[4], const vf view[4],
          const vf (*occluders)[4], uint32_t count)
{
    // Five planes for each occluder: behind it, and inside of its four sides as
    // the eye sees them.  They are in the space of the positions, so the vertexes
    // need no transformation.
    Plane planes[8][5];
    if (count > 8) count = 8;
    for (uint32_t k = 0; k < count; ++k) {
        vf corner[4];
        for (uint32_t i = 0; i < 4; ++i) corner[i] = pick((vi)(vu){ 0xffffffffu, 0xffffffffu, 0xffffffffu, 0 }, occluders[k][i], splat(1));
        transform(corner, corner, 4, view);
        const vf middle = corner[0] + corner[1] + corner[2] + corner[3];
        const vf eye = { 0, 0, 1, 0 };      // farther: a greater z
        for (uint32_t i = 0; i < 5; ++i) {
            vf plane = i == 4 ? through(corner[0], corner[1], corner[2]) : through(corner[i], corner[(i + 1) & 3], eye);
            if (dot(plane, i == 4 ? eye : middle) < 0) plane = -plane;
            const vf local = matrix[0] * one_of(plane, 0) + matrix[1] * one_of(plane, 1)
                           + (matrix[2] * one_of(plane, 2) + matrix[3] * one_of(plane, 3));
            planes[k][i] = { one_of(local, 0), one_of(local, 1), one_of(local, 2), one_of(local, 3) };
        }
    }
    for (uint32_t i = 0; i < n; i += 4) {
        vf v[4] = { positions[i], positions[i + 1], positions[i + 2], positions[i + 3] };
        turn(v);
        vu hidden = splat_u(0);
        for (uint32_t k = 0; k < count; ++k) {
            vu outside = splat_u(0);
            for (uint32_t s = 0; s < 5; ++s) {
                const Plane &p = planes[k][s];
                // Not greater than 0.
                outside |= ~(vu)(p.x * v[0] + p.y * v[1] + (p.z * v[2] + p.w) > splat(0));
            }
            hidden |= ~outside & splat_u(1u << k);
        }
        for (uint32_t c = 0; c < 4; ++c) out[i + c] = (vf)splat_u(hidden[c]);
    }
}

uint32_t cull_hidden(uint8_t *indexes, uint32_t num_indexes, const vf *hidden, int32_t bias, EdgeGeomCullingResults *counts)
{
    const uint32_t left = keep(indexes, num_indexes, hidden, bias, [](const Corners &a, const Corners &b, const Corners &c, vu) {
        return ~(vu)(((vu)a.row[0] & (vu)b.row[0] & (vu)c.row[0]) == splat_u(0));
    });
    if (counts) {
        const uint16_t dropped = (uint16_t)(num_indexes / 3 - left / 3);
        counts->numOccludedTriangles += dropped;
        counts->totalNumCulledTriangles += dropped;
    }
    return left;
}

} // namespace ps3dk_geom
