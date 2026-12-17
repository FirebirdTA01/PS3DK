/* Raw LZMA decoder for one segment that lies completely in memory, written
   from the public description of the format.  The output itself is the
   dictionary.  */
#include <string.h>

#include "copy.h"
#include "lz_core.h"

enum { STATES = 12, POS_STATES = 16, MAX_LC_LP = 4, HALF = 1024 };

typedef uint16_t prob;       /* of a zero bit, in 1/2048 */

typedef struct {
    prob wide, wider;        /* 0: low; 1, 0: middle; 1, 1: high */
    prob low[POS_STATES][8], middle[POS_STATES][8], high[256];
} length_model;

static struct {
    prob is_match[STATES][POS_STATES];
    prob is_rep[STATES], is_rep_not_0[STATES], is_rep_not_1[STATES], is_rep_3[STATES];
    prob is_rep_0_long[STATES][POS_STATES];
    prob slot[4][64];        /* upper part of a distance, by match length */
    prob middle[115];        /* lower bits of distances below 128 */
    prob align[16];          /* lowest four bits of larger ones */
    length_model match_length, rep_length;
    prob literal[0x300 << MAX_LC_LP];
} model;

typedef struct {
    const uint8_t *p, *end;
    uint32_t range, code;
    unsigned past;           /* bytes asked for after the end */
} coder;

static inline void normalize(coder *c)
{
    if (c->range < (1u << 24)) {
        c->range <<= 8;
        c->code <<= 8;
        if (c->p < c->end)
            c->code |= *c->p++;
        else
            c->past++;
    }
}

static inline unsigned bit(coder *c, prob *p)
{
    const uint32_t v = *p;
    uint32_t bound;

    normalize(c);
    bound = (c->range >> 11) * v;
    if (c->code < bound) {
        c->range = bound;
        *p = (prob)(v + ((2048 - v) >> 5));
        return 0;
    }
    c->range -= bound;
    c->code -= bound;
    *p = (prob)(v - (v >> 5));
    return 1;
}

/* BITS bits, highest first, each with the model its predecessors select.  */
static inline unsigned tree(coder *c, prob *p, unsigned bits)
{
    unsigned m = 1, k;

    for (k = 0; k < bits; k++)
        m = m << 1 | bit(c, &p[m]);
    return m - (1u << bits);
}

/* The same, lowest bit first; P[1] is the first model.  */
static inline unsigned reverse_tree(coder *c, prob *p, unsigned bits)
{
    unsigned m = 1, k, v = 0;

    for (k = 0; k < bits; k++) {
        unsigned b = bit(c, &p[m]);
        m = m << 1 | b;
        v |= b << k;
    }
    return v;
}

static uint32_t direct(coder *c, unsigned bits)
{
    uint32_t v = 0;

    while (bits--) {
        normalize(c);
        c->range >>= 1;
        v <<= 1;
        if (c->code >= c->range) {
            c->code -= c->range;
            v |= 1;
        }
    }
    return v;
}

/* A match length less 2.  */
static unsigned length(coder *c, length_model *l, unsigned pos_state)
{
    if (!bit(c, &l->wide))
        return tree(c, l->low[pos_state], 3);
    if (!bit(c, &l->wider))
        return 8 + tree(c, l->middle[pos_state], 3);
    return 16 + tree(c, l->high, 8);
}

/* A distance less 1.  */
static uint32_t distance(coder *c, unsigned len)
{
    const unsigned slot = tree(c, model.slot[len < 3 ? len : 3], 6);
    unsigned bits;
    uint32_t d;

    if (slot < 4)
        return slot;
    bits = (slot >> 1) - 1;
    d = (uint32_t)(2 | (slot & 1)) << bits;
    if (slot < 14)
        return d + reverse_tree(c, model.middle + d - slot, bits);
    d += direct(c, bits - 4) << 4;
    return d + reverse_tree(c, model.align, 4);
}

int ps3dk_lzma_decode(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                      uint32_t src_size, unsigned properties, uint32_t *written)
{
    uint8_t *out = dst, *const out_end = dst + dst_size;
    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
    unsigned lc, lp, pb, state = 0, i;
    prob *all = (prob *)&model;
    coder c;

    *written = 0;
    if (properties >= 9 * 5 * 5 || src_size < 5 || src[0] != 0)
        return PS3DK_LZ_DATA;
    lc = properties % 9;
    lp = properties / 9 % 5;
    pb = properties / 45;
    if (lc + lp > MAX_LC_LP)
        return PS3DK_LZ_DATA;

    for (i = 0; i < (sizeof model - sizeof model.literal) / sizeof(prob) + (0x300u << (lc + lp)); i++)
        all[i] = HALF;
    c.p = src + 5;
    c.end = src + src_size;
    c.range = 0xffffffffu;
    c.code = (uint32_t)src[1] << 24 | (uint32_t)src[2] << 16 | (uint32_t)src[3] << 8 | src[4];
    c.past = 0;

    for (;;) {
        const uint32_t pos = (uint32_t)(out - dst);
        const unsigned ps = pos & ((1u << pb) - 1);
        unsigned len;

        *written = pos;
        if (c.past)
            return PS3DK_LZ_DATA;
        if (out == out_end) {
            /* The end, if nothing is left; else the end marker must follow.  */
            normalize(&c);
            if (c.code == 0 && c.p == c.end)
                return c.past ? PS3DK_LZ_DATA : 0;
        }
        if (!bit(&c, &model.is_match[state][ps])) {
            const unsigned before = pos ? out[-1] : 0;
            prob *lit = model.literal + 0x300 * (((pos & ((1u << lp) - 1)) << lc) + (before >> (8 - lc)));
            unsigned symbol = 1;

            if (out == out_end)
                return PS3DK_LZ_SIZE;
            if (state >= 7) {
                /* After a match: the byte at its distance is probably not
                   the next one, and helps until a bit differs.  */
                unsigned other = out[-(int32_t)rep0 - 1];
                do {
                    const unsigned expected = (other >> 7) & 1;
                    const unsigned b = bit(&c, &lit[((1 + expected) << 8) + symbol]);
                    other <<= 1;
                    symbol = symbol << 1 | b;
                    if (b != expected)
                        break;
                } while (symbol < 0x100);
            }
            while (symbol < 0x100)
                symbol = symbol << 1 | bit(&c, &lit[symbol]);
            *out++ = (uint8_t)symbol;
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        if (bit(&c, &model.is_rep[state])) {
            if (!bit(&c, &model.is_rep_not_0[state])) {
                if (!bit(&c, &model.is_rep_0_long[state][ps])) {
                    if (rep0 >= pos)
                        return PS3DK_LZ_DATA;
                    if (out == out_end)
                        return PS3DK_LZ_SIZE;
                    *out = out[-(int32_t)rep0 - 1];
                    out++;
                    state = state < 7 ? 9 : 11;
                    continue;
                }
            } else {
                uint32_t d = rep1;
                if (bit(&c, &model.is_rep_not_1[state])) {
                    d = rep2;
                    if (bit(&c, &model.is_rep_3[state])) {
                        d = rep3;
                        rep3 = rep2;
                    }
                    rep2 = rep1;
                }
                rep1 = rep0;
                rep0 = d;
            }
            len = length(&c, &model.rep_length, ps);
            state = state < 7 ? 8 : 11;
        } else {
            rep3 = rep2;
            rep2 = rep1;
            rep1 = rep0;
            len = length(&c, &model.match_length, ps);
            rep0 = distance(&c, len);
            state = state < 7 ? 7 : 10;
            if (rep0 == 0xffffffffu) {
                normalize(&c);
                return c.past || c.code != 0 || len != 0 || c.p != c.end ? PS3DK_LZ_DATA : 0;
            }
        }
        if (rep0 >= pos || c.past)
            return PS3DK_LZ_DATA;
        len += 2;
        if (len > (uint32_t)(out_end - out))
            return PS3DK_LZ_SIZE;
        out = copy_match(out, out_end, rep0 + 1, len);
    }
}
