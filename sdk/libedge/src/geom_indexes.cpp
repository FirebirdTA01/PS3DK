// The compressed triangle list: a head of 8 bytes, one bit and two bits tables,
// and a table of small numbers.  Three passes, each in the memory of its input:
//   1. the numbers: each is a difference from the one eight before it;
//   2. the new indexes: from the numbers, or one more than the last such one;
//   3. the triangles: an edge of the last triangle and one new index, or three
//      new ones.
// No pass needs more bytes for what is left of its input than for what is left
// of its output, so with both at the end of the memory none overtakes its input.
#include "geom_core.h"

#include <string.h>

namespace ps3dk_geom {
namespace {

inline uint32_t half(const uint8_t *p) { return p[0] << 8 | p[1]; }

// Pass 1.  Eight numbers of BITS bits are BITS bytes.
void numbers(vu *out, const uint8_t *in, uint32_t n, uint32_t bits, uint32_t base)
{
    vu order[2], left[2];
    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t at = i * bits, b = at >> 3;
        const uint32_t second = b + 1 < 16 ? b + 1 : 0x80, third = b + 2 < 16 ? b + 2 : 0x80;
        order[i >> 2][i & 3] = b << 24 | second << 16 | third << 8 | 0x80;
        left[i >> 2][i & 3] = at & 7;
    }
    const vu right = splat_u(bits ? 32 - bits : 0), keep = splat_u(bits ? 0xffffffffu : 0);
    const vb low_halves = (vb)(vu){ 0x02030607, 0x0a0b0e0f, 0x12131617, 0x1a1b1e1f };
    const vh from = (vh)splat_u(base << 16 | base);
    vh last = (vh)splat_u(0);
    for (uint32_t i = 0; i < n; i += 8, in += bits) {
        const vb raw = load_bytes(in);
        const vu a = ((vu)bytes_or_0(raw, (vb)order[0]) << left[0] >> right) & keep;
        const vu b = ((vu)bytes_or_0(raw, (vb)order[1]) << left[1] >> right) & keep;
        last += (vh)two((vb)a, (vb)b, low_halves) - from;
        store_words(out++, (vu)last);
    }
}

// Pass 2.  N results, eight for each byte of FROM_TABLE.
void merge(vu *out, const uint8_t *table, const uint8_t *from_table, uint32_t n)
{
    const vu bit = { 0x00800040, 0x00200010, 0x00080004, 0x00020001 };
    vu place = { 0x00000001, 0x00020003, 0x00040005, 0x00060007 };
    uint32_t used = 0;      // numbers of the table
    for (uint32_t i = 0; i < n; i += 8) {
        const uint32_t flags = *from_table++;
        const vu in_order = (vu)((vh)(splat_u(flags << 16 | flags) & bit) == (vh)splat_u(0));
        // Before each element, how many come from the table.
        const vb count = (vb)(~in_order & splat_u(0x00010001));
        vu before = (vu)bytes_or_0(count, (vb)(vu){ 0x80800001, 0x02030405, 0x06070809, 0x0a0b0c0d });
        before = (vu)((vh)before + (vh)bytes_or_0((vb)before, (vb)(vu){ 0x80800001, 0x02030405, 0x06070809, 0x0a0b0c0d }));
        before = (vu)((vh)before + (vh)bytes_or_0((vb)before, (vb)(vu){ 0x80808080, 0x00010203, 0x04050607, 0x08090a0b }));
        before = (vu)((vh)before + (vh)bytes_or_0((vb)before, (vb)(vu){ 0x80808080, 0x80808080, 0x00010203, 0x04050607 }));
        const vh next = (vh)place - (vh)before - (vh)splat_u(used << 16 | used);
        const vu order = (vu)((vh)before * (vh)splat_u(0x02020202)) + splat_u(0x00010001);
        const vb old = bytes(load_bytes(table + 2 * used), (vb)order);
        store_words(out++, ((vu)next & in_order) | ((vu)old & ~in_order));
        place = (vu)((vh)place + (vh)splat_u(0x00080008));
        used += __builtin_popcount(flags);
    }
}

// Pass 3, for eight triangles: three quadwords.
inline const uint8_t *triangles(vu out[3], vu *last, const uint8_t *in, uint32_t codes)
{
    // Of the last triangle (halves 0 to 2) and the next indexes (8 to 10).
    static const vu shape[4] = {
        { 0x00010405, 0x10118080, 0x80808080, 0x80808080 },
        { 0x04050203, 0x10118080, 0x80808080, 0x80808080 },
        { 0x02030001, 0x10118080, 0x80808080, 0x80808080 },
        { 0x10111213, 0x14158080, 0x80808080, 0x80808080 },
    };
    vu t[8], now = *last;
    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t code = codes >> (14 - 2 * i) & 3;
        now = (vu)two((vb)now, load_bytes(in), (vb)shape[code]);
        in += code == 3 ? 6 : 2;
        t[i] = now;
    }
    *last = now;
    // Six bytes of each.
    const vb pair = (vb)(vu){ 0x00010203, 0x04051011, 0x12131415, 0x80808080 };
    const vu a = (vu)two((vb)t[0], (vb)t[1], pair), b = (vu)two((vb)t[2], (vb)t[3], pair);
    const vu c = (vu)two((vb)t[4], (vb)t[5], pair), d = (vu)two((vb)t[6], (vb)t[7], pair);
    out[0] = __builtin_shuffle(a, b, (vi){ 0, 1, 2, 4 });
    out[1] = __builtin_shuffle(b, c, (vi){ 1, 2, 4, 5 });
    out[2] = __builtin_shuffle(c, d, (vi){ 2, 4, 5, 6 });
    return in;
}

} // namespace

void decode_indexes(uint8_t *table, uint32_t num_indexes, uint8_t *limit)
{
    const uint32_t triangle_count = num_indexes / 3;
    if (triangle_count == 0) return;
    const uint32_t ones = half(table + 4), twos = (2 * triangle_count + 7) >> 3, bits = table[6], base = half(table + 2);
    uint32_t count = half(table);
    if (count > 3 * triangle_count) count = 3 * triangle_count;

    // The two bit tables go behind everything.
    const uint32_t numbers_size = (count * bits + 7) >> 3, in_size = 8 + ones + twos + numbers_size;
    const uint32_t end = (6 * triangle_count + 15) & -16u;                // of the list
    const uint32_t room = end + 48 > in_size ? end + 48 : (in_size + 15) & -16u;
    const uint32_t flags_size = ones + twos + 32;
    uint8_t *const work = table + room > limit ? (uint8_t *)__builtin_alloca(room) : table;
    uint8_t *const flags = table + room + flags_size > limit ? (uint8_t *)__builtin_alloca(flags_size) : table + room;
    memcpy(flags, table + 8, ones + twos);

    // New indexes: one for each triangle, or three.
    const uint8_t *const codes = flags + ones;
    uint32_t fresh = triangle_count;
    for (uint32_t i = 0; i < triangle_count; ++i) fresh += (codes[i >> 2] >> (6 - 2 * (i & 3)) & 3) == 3 ? 2 : 0;

    uint8_t *const last = work + room;
    uint8_t *const in = last - numbers_size;
    memmove(in, table + 8 + ones + twos, numbers_size);
    uint8_t *const list = last - ((2 * count + 15) & -16u);
    numbers((vu *)list, in, count, bits, base);
    uint8_t *const fresh_list = last - 16 - ((2 * fresh + 15) & -16u);
    merge((vu *)fresh_list, list, flags, fresh);

    const uint8_t *from = fresh_list;
    vu before = splat_u(0), three[3];
    uint32_t i = 0;
    uint8_t *out = table;
    for (; i + 8 <= triangle_count; i += 8, out += 48) {
        from = triangles(three, &before, from, half(codes + (i >> 2)));
        for (uint32_t k = 0; k < 3; ++k) store_words(out + 16 * k, three[k]);
    }
    if (i < triangle_count) {
        triangles(three, &before, from, half(codes + (i >> 2)));
        for (uint32_t k = 0; out + 16 * k < table + end; ++k) store_words(out + 16 * k, three[k]);
    }
}

} // namespace ps3dk_geom
