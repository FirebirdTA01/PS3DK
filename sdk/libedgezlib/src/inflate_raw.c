/* Raw deflate decoder (RFC 1951) for one segment that lies completely in
   memory.  Plain C, so that the host test can check it against zlib.

   Codes are looked up in one table indexed by the next PRIMARY bits; longer
   codes continue in a second table.  Every read of the input and every write
   of the output is bounded, so damaged data gives an error, never an access
   outside the two buffers.  */

#include <stdint.h>
#include <string.h>

#include "edgezlib_core.h"

enum { LIT_BITS = 10, DIST_BITS = 8, MAX_CODE = 15 };

/* Table sizes: the primary part and the most that second-level tables can
   take for 288 and 32 symbols of at most 15 bits (each second-level table is
   at most twice as large as the codes it holds need).  */
enum { LIT_SIZE = 1024 + 576, DIST_SIZE = 256 + 256 };

/* An entry: bits 0-4 bits to drop, 5-7 kind, 8-12 extra bits, 16-31 value.  */
enum { K_BAD = 0, K_LIT = 1, K_BASE = 2, K_END = 3, K_SUB = 4 };
#define ENTRY(bits, kind, extra, value) \
    ((uint32_t)(bits) | (uint32_t)(kind) << 5 | (uint32_t)(extra) << 8 \
     | (uint32_t)(value) << 16)
#define E_BITS(e)  ((e) & 31)
#define E_KIND(e)  (((e) >> 5) & 7)
#define E_EXTRA(e) (((e) >> 8) & 31)
#define E_VALUE(e) ((e) >> 16)

static const uint16_t len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
    67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
    4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385,
    513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
static const uint8_t clen_order[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

enum { T_CLEN, T_LIT, T_DIST };

static uint32_t lit_table[LIT_SIZE];
static uint32_t dist_table[DIST_SIZE];

static uint32_t symbol_entry(int type, unsigned sym, unsigned bits)
{
    if (type == T_CLEN)
        return ENTRY(bits, K_LIT, 0, sym);
    if (type == T_LIT) {
        if (sym < 256)
            return ENTRY(bits, K_LIT, 0, sym);
        if (sym == 256)
            return ENTRY(bits, K_END, 0, 0);
        if (sym < 286)
            return ENTRY(bits, K_BASE, len_extra[sym - 257], len_base[sym - 257]);
        return ENTRY(bits, K_BAD, 0, 0);
    }
    if (sym < 30)
        return ENTRY(bits, K_BASE, dist_extra[sym], dist_base[sym]);
    return ENTRY(bits, K_BAD, 0, 0);
}

/* Build the table of one code.  Returns 0, or -1 if the lengths are not a
   complete code (one single code of one bit, or no code at all, is allowed
   where RFC 1951 allows it: for distances, and as zlib does for literals).  */
static int build(uint32_t *table, unsigned size, unsigned primary, int type,
                 const uint8_t *lens, unsigned n)
{
    uint16_t count[MAX_CODE + 1], next[MAX_CODE + 1];
    unsigned i, l, code = 0, used = 1u << primary, longest = 0, total = 0;
    int left = 1;

    memset(count, 0, sizeof count);
    for (i = 0; i < n; i++)
        count[lens[i]]++;
    count[0] = 0;
    for (l = 1; l <= MAX_CODE; l++) {
        left = (left << 1) - count[l];
        if (left < 0)
            return -1;
        code = (code + count[l - 1]) << 1;
        next[l] = (uint16_t)code;
        total += count[l];
        if (count[l])
            longest = l;
    }
    if (left > 0 && (type == T_CLEN || longest > 1))
        return -1;
    for (i = 0; i < used; i++)
        table[i] = ENTRY(1, K_BAD, 0, 0);
    if (total == 0)
        return 0;

    /* Codes in the order of their value, so that the codes of one
       second-level table follow each other.  */
    for (l = 1; l <= longest; l++) {
        unsigned c = next[l];
        if (!count[l])
            continue;
        for (i = 0; i < n; i++) {
            unsigned rev = 0, k, t;
            if (lens[i] != l)
                continue;
            for (k = 0, t = c; k < l; k++, t >>= 1)
                rev = rev << 1 | (t & 1);
            c++;
            if (l <= primary) {
                uint32_t e = symbol_entry(type, i, l);
                for (k = rev; k < (1u << primary); k += 1u << l)
                    table[k] = e;
            } else {
                unsigned low = rev & ((1u << primary) - 1), sub;
                uint32_t e = table[low];
                if (E_KIND(e) != K_SUB) {
                    /* Width of the second-level table: until the codes that
                       start with these bits are complete.  */
                    int room = 1 << (l - primary);
                    unsigned w = l;
                    unsigned have = count[l] - (c - 1 - next[l]);
                    while (w < longest && (int)have < room) {
                        room = (room - (int)have) << 1;
                        have = count[++w];
                    }
                    sub = w - primary;
                    if (used + (1u << sub) > size)
                        return -1;
                    for (k = 0; k < (1u << sub); k++)
                        table[used + k] = ENTRY(1, K_BAD, 0, 0);
                    e = table[low] = ENTRY(primary, K_SUB, sub, used);
                    used += 1u << sub;
                }
                sub = E_EXTRA(e);
                for (k = rev >> primary; k < (1u << sub); k += 1u << (l - primary))
                    table[E_VALUE(e) + k] = symbol_entry(type, i, l - primary);
            }
        }
    }
    return 0;
}

/* The bit reader.  Past the end of the input it supplies zero bits and counts
   them; a block that needed one of them is an error.  */
typedef struct {
    const uint8_t *p, *end;
    uint64_t bits;
    unsigned n;       /* valid bits */
    unsigned past;    /* zero bytes supplied after the end */
} reader;

static inline void refill(reader *r)
{
    while (r->n <= 56) {
        if (r->p < r->end)
            r->bits |= (uint64_t)*r->p++ << r->n;
        else
            r->past++;
        r->n += 8;
    }
}

static inline unsigned take(reader *r, unsigned n)
{
    unsigned v = (unsigned)r->bits & ((1u << n) - 1);
    r->bits >>= n;
    r->n -= n;
    return v;
}

static inline int overrun(const reader *r)
{
    return r->past * 8 > r->n;
}

static int read_codes(reader *r)
{
    uint8_t lens[320];
    unsigned nlit, ndist, nclen, i = 0;

    refill(r);
    nlit = take(r, 5) + 257;
    ndist = take(r, 5) + 1;
    nclen = take(r, 4) + 4;
    if (nlit > 286 || ndist > 30)
        return -1;
    memset(lens, 0, 19);
    for (i = 0; i < nclen; i++) {
        if (r->n < 8)
            refill(r);
        lens[clen_order[i]] = (uint8_t)take(r, 3);
    }
    if (build(lit_table, LIT_SIZE, 7, T_CLEN, lens, 19))
        return -1;
    for (i = 0; i < nlit + ndist;) {
        uint32_t e;
        unsigned sym, rep, val = 0;
        refill(r);
        e = lit_table[r->bits & 127];
        if (E_KIND(e) != K_LIT)
            return -1;
        take(r, E_BITS(e));
        sym = E_VALUE(e);
        if (sym < 16) {
            lens[i++] = (uint8_t)sym;
            continue;
        }
        if (sym == 16) {
            if (i == 0)
                return -1;
            val = lens[i - 1];
            rep = 3 + take(r, 2);
        } else if (sym == 17)
            rep = 3 + take(r, 3);
        else
            rep = 11 + take(r, 7);
        if (i + rep > nlit + ndist)
            return -1;
        while (rep--)
            lens[i++] = (uint8_t)val;
    }
    if (overrun(r) || lens[256] == 0)
        return -1;
    if (build(dist_table, DIST_SIZE, DIST_BITS, T_DIST, lens + nlit, ndist))
        return -1;
    return build(lit_table, LIT_SIZE, LIT_BITS, T_LIT, lens, nlit);
}

static int fixed_codes(void)
{
    uint8_t lens[288];

    memset(lens, 8, 144);
    memset(lens + 144, 9, 112);
    memset(lens + 256, 7, 24);
    memset(lens + 280, 8, 8);
    if (build(lit_table, LIT_SIZE, LIT_BITS, T_LIT, lens, 288))
        return -1;
    memset(lens, 5, 32);
    return build(dist_table, DIST_SIZE, DIST_BITS, T_DIST, lens, 32);
}

int ps3dk_inflate_raw(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                      uint32_t src_size, uint32_t *written)
{
    reader r = { src, src + src_size, 0, 0, 0 };
    uint8_t *out = dst, *const out_end = dst + dst_size;
    unsigned last;

    *written = 0;
    do {
        unsigned type;
        refill(&r);
        last = take(&r, 1);
        type = take(&r, 2);
        if (type == 0) {
            unsigned len, nlen;
            take(&r, r.n & 7);
            refill(&r);
            len = take(&r, 16);
            nlen = take(&r, 16);
            if (overrun(&r) || len != (nlen ^ 0xffff))
                return PS3DK_INFLATE_DATA;
            /* Whole bytes that are still in the bit buffer go back.  */
            r.p -= r.n / 8 - r.past;
            r.bits = 0;
            r.n = r.past = 0;
            if ((uint32_t)(r.end - r.p) < len)
                return PS3DK_INFLATE_DATA;
            if ((uint32_t)(out_end - out) < len)
                return PS3DK_INFLATE_SIZE;
            memcpy(out, r.p, len);
            out += len;
            r.p += len;
            *written = (uint32_t)(out - dst);
            continue;
        }
        if (type == 3 || (type == 1 ? fixed_codes() : read_codes(&r)))
            return PS3DK_INFLATE_DATA;
        for (;;) {
            uint32_t e;
            unsigned len, dist;
            const uint8_t *from;

            refill(&r);
            e = lit_table[r.bits & ((1u << LIT_BITS) - 1)];
        again:
            if (E_KIND(e) == K_SUB) {
                take(&r, E_BITS(e));
                e = lit_table[E_VALUE(e) + (r.bits & ((1u << E_EXTRA(e)) - 1))];
            }
            take(&r, E_BITS(e));
            if (E_KIND(e) == K_LIT) {
                if (out == out_end)
                    return overrun(&r) ? PS3DK_INFLATE_DATA : PS3DK_INFLATE_SIZE;
                *out++ = (uint8_t)E_VALUE(e);
                /* At most 15 bits are gone, so a second code, its extra bits
                   and a distance (48 bits) still fit; a third may not.  */
                if (r.n < 48)
                    refill(&r);
                if (overrun(&r))
                    return PS3DK_INFLATE_DATA;
                e = lit_table[r.bits & ((1u << LIT_BITS) - 1)];
                goto again;
            }
            if (E_KIND(e) != K_BASE) {
                if (E_KIND(e) != K_END || overrun(&r))
                    return PS3DK_INFLATE_DATA;
                break;
            }
            len = E_VALUE(e) + take(&r, E_EXTRA(e));
            e = dist_table[r.bits & ((1u << DIST_BITS) - 1)];
            if (E_KIND(e) == K_SUB) {
                take(&r, E_BITS(e));
                e = dist_table[E_VALUE(e) + (r.bits & ((1u << E_EXTRA(e)) - 1))];
            }
            take(&r, E_BITS(e));
            if (E_KIND(e) != K_BASE)
                return PS3DK_INFLATE_DATA;
            dist = E_VALUE(e) + take(&r, E_EXTRA(e));
            if (overrun(&r) || dist > (uint32_t)(out - dst))
                return PS3DK_INFLATE_DATA;
            if (len > (uint32_t)(out_end - out))
                return PS3DK_INFLATE_SIZE;
            from = out - dist;
            if (dist >= len) {
                memcpy(out, from, len);
                out += len;
            } else
                do
                    *out++ = *from++;
                while (--len);
        }
        *written = (uint32_t)(out - dst);
    } while (!last);
    return 0;
}
