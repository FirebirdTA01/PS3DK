/* Raw deflate encoder (RFC 1951) for one segment of at most 64 KB that lies
   completely in memory.  Plain C, so that the host test can check it.

   Matches are found through hash chains over three bytes.  Every BLOCK
   symbols one block is written in the shortest of the three forms: stored,
   fixed codes, or its own codes.  Working memory is static and about 82 KB,
   which fits into an SPU task beside an input and an output buffer.  */

#include <stdint.h>
#include <string.h>

#include "edgezlib_core.h"

enum {
    WINDOW = 32768, HASH_BITS = 11, MIN_MATCH = 3, MAX_MATCH = 258,
    BLOCK = 4096, LITS = 286, DISTS = 30, CLENS = 19, NONE = 0xffff
};

static uint16_t head[1 << HASH_BITS];   /* newest position of a hash */
static uint16_t prev[WINDOW];           /* position before it, same hash */
/* The symbols of a block: the literal and 0, or the length less 3 and the
   distance.  */
static uint8_t symbol[BLOCK];
static uint16_t distance[BLOCK];
static uint32_t lit_freq[LITS], dist_freq[DISTS], clen_freq[CLENS];
static uint16_t lit_code[LITS + 2], dist_code[DISTS + 2], clen_code[CLENS];
static uint8_t lit_len[LITS + 2], dist_len[DISTS + 2], clen_len[CLENS];

static const uint8_t clen_order[CLENS] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

/* How hard a level searches: chain entries looked at, a length that ends the
   search, and the length below which the next position is tried too.  */
static const struct { uint16_t chain, nice; uint8_t lazy; } effort[10] = {
    { 0, 0, 0 }, { 4, 16, 0 }, { 8, 32, 0 }, { 24, 64, 0 },
    { 16, 32, 8 }, { 32, 64, 16 }, { 64, 128, 32 }, { 128, 258, 64 },
    { 512, 258, 128 }, { 2048, 258, 255 } };

typedef struct {
    uint8_t *p, *end;
    uint64_t bits;
    unsigned n;
    int full;
} writer;

static void put(writer *w, unsigned value, unsigned count)
{
    w->bits |= (uint64_t)value << w->n;
    w->n += count;
    while (w->n >= 8) {
        if (w->p < w->end)
            *w->p++ = (uint8_t)w->bits;
        else
            w->full = 1;
        w->bits >>= 8;
        w->n -= 8;
    }
}

/* The symbol, the number of extra bits and their value.  */
static unsigned length_symbol(unsigned len, unsigned *extra, unsigned *value)
{
    unsigned l = len - 3, b;

    *extra = *value = 0;
    if (len == MAX_MATCH)
        return 285;
    if (l < 8)
        return 257 + l;
    b = 31 - (unsigned)__builtin_clz(l);
    *extra = b - 2;
    *value = l & ((1u << (b - 2)) - 1);
    return 257 + ((b - 1) << 2) + ((l >> (b - 2)) & 3);
}

static unsigned distance_symbol(unsigned dist, unsigned *extra, unsigned *value)
{
    unsigned d = dist - 1, b;

    *extra = *value = 0;
    if (d < 4)
        return d;
    b = 31 - (unsigned)__builtin_clz(d);
    *extra = b - 1;
    *value = d & ((1u << (b - 1)) - 1);
    return (b << 1) + ((d >> (b - 1)) & 1);
}

static void assign_codes(const uint8_t *len, uint16_t *codes, unsigned n)
{
    unsigned count[16] = { 0 }, next[16], i, l, code = 0;

    for (i = 0; i < n; i++)
        count[len[i]]++;
    count[0] = 0;
    next[0] = 0;
    for (l = 1; l < 16; l++)
        next[l] = code = (code + count[l - 1]) << 1;
    for (i = 0; i < n; i++) {
        unsigned c, rev = 0;
        if (!len[i])
            continue;
        c = next[len[i]]++;
        for (l = 0; l < len[i]; l++, c >>= 1)
            rev = rev << 1 | (c & 1);
        codes[i] = (uint16_t)rev;
    }
}

/* Code lengths of at most LIMIT bits for the given frequencies.  At least two
   symbols get a code, so the code is always complete.  */
static void make_lengths(uint32_t *freq, unsigned n, unsigned limit, uint8_t *len)
{
    uint16_t order[LITS], parent[2 * LITS];
    uint32_t weight[2 * LITS];
    unsigned used = 0, i, j, gap, leaf, node, next, count[33] = { 0 };

    for (i = 0; i < n; i++) {
        len[i] = 0;
        if (freq[i])
            used++;
    }
    for (i = 0; used < 2; i++)
        if (!freq[i]) {
            freq[i] = 1;
            used++;
        }
    for (i = j = 0; i < n; i++)
        if (freq[i])
            order[j++] = (uint16_t)i;
    for (gap = used / 2; gap; gap /= 2)
        for (i = gap; i < used; i++) {
            uint16_t s = order[i];
            for (j = i; j >= gap && freq[order[j - gap]] > freq[s]; j -= gap)
                order[j] = order[j - gap];
            order[j] = s;
        }

    /* Two queues: the sorted leaves, and the joined nodes, whose weights come
       out in rising order.  */
    for (i = 0; i < used; i++)
        weight[i] = freq[order[i]];
    leaf = 0;
    node = next = used;
    while (next < 2 * used - 1) {
        uint32_t sum = 0;
        for (i = 0; i < 2; i++) {
            unsigned pick;
            if (leaf < used && (node >= next || weight[leaf] <= weight[node]))
                pick = leaf++;
            else
                pick = node++;
            sum += weight[pick];
            parent[pick] = (uint16_t)next;
        }
        weight[next++] = sum;
    }
    weight[next - 1] = 0;                       /* from here on: the depth */
    for (i = next - 1; i-- > 0;) {
        weight[i] = weight[parent[i]] + 1;
        if (i < used)
            count[weight[i] < limit ? weight[i] : limit]++;
    }

    /* Codes cut to LIMIT bits take too much room: lengthen the longest shorter
       one until the sum is right again.  */
    {
        uint32_t room = 0;
        for (i = 1; i <= limit; i++)
            room += count[i] << (limit - i);
        while (room > (1u << limit)) {
            for (i = limit - 1; !count[i]; i--)
                ;
            count[i]--;
            count[i + 1] += 2;
            count[limit]--;
            room--;
        }
    }
    for (i = limit, j = 0; i; i--)
        while (count[i]) {
            len[order[j++]] = (uint8_t)i;
            count[i]--;
        }
}

static void fixed_lengths(void)
{
    memset(lit_len, 8, 144);
    memset(lit_len + 144, 9, 112);
    memset(lit_len + 256, 7, 24);
    memset(lit_len + 280, 8, 8);
    memset(dist_len, 5, 32);
}

/* The size in bits of the symbols of a block with the present lengths.  */
static uint32_t symbol_bits(void)
{
    uint32_t sum = 0;
    unsigned i;

    for (i = 0; i < LITS; i++)
        sum += lit_freq[i] * (lit_len[i] + (i >= 265 && i < 285 ? (i - 261) >> 2 : 0));
    for (i = 0; i < DISTS; i++)
        sum += dist_freq[i] * (dist_len[i] + (i >= 4 ? (i >> 1) - 1 : 0));
    return sum;
}

/* Run lengths of the code lengths: symbol, or symbol | value << 8.  */
static unsigned pack_lengths(const uint8_t *len, unsigned n, uint16_t *out)
{
    unsigned i = 0, k = 0;

    while (i < n) {
        unsigned v = len[i], run = 1;
        while (i + run < n && len[i + run] == v)
            run++;
        i += run;
        if (v) {
            out[k++] = (uint16_t)v;
            run--;
        }
        while (run >= 3) {
            unsigned now;
            if (v) {
                now = run < 6 ? run : 6;
                out[k++] = (uint16_t)(16 | (now - 3) << 8);
            } else if (run < 11) {
                now = run;
                out[k++] = (uint16_t)(17 | (now - 3) << 8);
            } else {
                now = run < 138 ? run : 138;
                out[k++] = (uint16_t)(18 | (now - 11) << 8);
            }
            run -= now;
        }
        while (run--)
            out[k++] = (uint16_t)v;
    }
    return k;
}

static void write_stored(writer *w, const uint8_t *src, uint32_t size, int last)
{
    do {
        uint32_t now = size < 65535 ? size : 65535;
        put(w, last && now == size, 3);
        if (w->n)
            put(w, 0, 8 - w->n);
        put(w, now, 16);
        put(w, now ^ 0xffff, 16);
        if ((uint32_t)(w->end - w->p) < now) {
            w->full = 1;
            return;
        }
        memcpy(w->p, src, now);
        w->p += now;
        src += now;
        size -= now;
    } while (size);
}

static void write_block(writer *w, unsigned nsym, const uint8_t *src,
                        uint32_t size, int last)
{
    static uint8_t all[LITS + DISTS];
    static uint16_t packed[LITS + DISTS];
    unsigned nlit, ndist, nclen, npacked, i;
    uint32_t own, fixed, stored;

    lit_freq[256] = 1;
    fixed_lengths();
    fixed = 3 + symbol_bits();
    make_lengths(lit_freq, LITS, 15, lit_len);
    make_lengths(dist_freq, DISTS, 15, dist_len);
    for (nlit = LITS; nlit > 257 && !lit_len[nlit - 1]; nlit--)
        ;
    for (ndist = DISTS; ndist > 1 && !dist_len[ndist - 1]; ndist--)
        ;
    memcpy(all, lit_len, nlit);
    memcpy(all + nlit, dist_len, ndist);
    npacked = pack_lengths(all, nlit + ndist, packed);
    memset(clen_freq, 0, sizeof clen_freq);
    for (i = 0; i < npacked; i++)
        clen_freq[packed[i] & 255]++;
    make_lengths(clen_freq, CLENS, 7, clen_len);
    for (nclen = CLENS; nclen > 4 && !clen_len[clen_order[nclen - 1]]; nclen--)
        ;
    own = 3 + 14 + 3 * nclen + symbol_bits();
    for (i = 0; i < npacked; i++) {
        unsigned s = packed[i] & 255;
        own += clen_len[s] + (s == 16 ? 2 : s == 17 ? 3 : s == 18 ? 7 : 0);
    }
    /* Three header bits, up to seven to the next byte, two 16-bit sizes; a
       second header if the block is longer than one stored block can be.  */
    stored = 8 * size + 42 * (size > 65535 ? 2 : 1);

    if (stored <= own && stored <= fixed) {
        write_stored(w, src, size, last);
        return;
    }
    if (fixed <= own) {
        fixed_lengths();
        put(w, (unsigned)last | 1 << 1, 3);
    } else {
        put(w, (unsigned)last | 2 << 1, 3);
        put(w, nlit - 257, 5);
        put(w, ndist - 1, 5);
        put(w, nclen - 4, 4);
        for (i = 0; i < nclen; i++)
            put(w, clen_len[clen_order[i]], 3);
        assign_codes(clen_len, clen_code, CLENS);
        for (i = 0; i < npacked; i++) {
            unsigned s = packed[i] & 255;
            put(w, clen_code[s], clen_len[s]);
            if (s >= 16)
                put(w, packed[i] >> 8, s == 16 ? 2 : s == 17 ? 3 : 7);
        }
    }
    assign_codes(lit_len, lit_code, LITS + (fixed <= own ? 2 : 0));
    assign_codes(dist_len, dist_code, DISTS + (fixed <= own ? 2 : 0));
    for (i = 0; i < nsym; i++) {
        unsigned sym = symbol[i], extra, value;
        if (!distance[i]) {
            put(w, lit_code[sym], lit_len[sym]);
            continue;
        }
        sym = length_symbol(sym + 3, &extra, &value);
        put(w, lit_code[sym] | value << lit_len[sym], lit_len[sym] + extra);
        sym = distance_symbol(distance[i], &extra, &value);
        put(w, dist_code[sym] | value << dist_len[sym], dist_len[sym] + extra);
    }
    put(w, lit_code[256], lit_len[256]);
}

static inline unsigned hash3(const uint8_t *p)
{
    uint32_t v = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    return (v * 2654435761u) >> (32 - HASH_BITS);
}

static inline void insert(const uint8_t *src, uint32_t pos, uint32_t size)
{
    unsigned h;
    if (pos + MIN_MATCH > size)
        return;
    h = hash3(src + pos);
    prev[pos & (WINDOW - 1)] = head[h];
    head[h] = (uint16_t)pos;
}

/* The longest match at POS that is longer than BEST; 0 if there is none.
   POS itself is not in the chains yet.  */
static unsigned find(const uint8_t *src, uint32_t pos, uint32_t size,
                     unsigned best, unsigned chain, unsigned nice, unsigned *dist)
{
    unsigned max = size - pos < MAX_MATCH ? size - pos : MAX_MATCH, found = 0;
    const uint8_t *here = src + pos;
    uint32_t at, newer = pos;

    if (max < MIN_MATCH || best >= max)
        return 0;
    if (nice > max)
        nice = max;
    if (best < MIN_MATCH - 1)
        best = MIN_MATCH - 1;
    for (at = head[hash3(here)]; chain && at != NONE; chain--) {
        const uint8_t *there = src + at;
        /* A slot that was used again holds a newer position.  */
        if (at >= newer || pos - at > WINDOW)
            break;
        if (there[best] == here[best] && there[0] == here[0]) {
            unsigned l = 1;
            while (l < max && there[l] == here[l])
                l++;
            /* Three bytes from far away cost more than three literals.  */
            if (l > best && (l > 3 || pos - at <= 4096)) {
                best = found = l;
                *dist = pos - at;
                if (l >= nice)
                    break;
            }
        }
        newer = at;
        at = prev[at & (WINDOW - 1)];
    }
    return found;
}

int ps3dk_deflate_raw(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                      uint32_t src_size, uint32_t level, uint32_t *written)
{
    writer w = { dst, dst + dst_size, 0, 0, 0 };
    uint32_t pos = 0, block = 0;

    *written = 0;
    if (src_size > 65536)
        return -1;
    if (level > 9)
        level = 9;
    if (level == 0)
        write_stored(&w, src, src_size, 1);
    else {
        const unsigned chain = effort[level].chain, nice = effort[level].nice;
        const unsigned lazy = effort[level].lazy;
        unsigned len = 0, dist = 0;

        memset(head, 0xff, sizeof head);
        do {
            unsigned n = 0;
            block = pos;
            memset(lit_freq, 0, sizeof lit_freq);
            memset(dist_freq, 0, sizeof dist_freq);
            while (n < BLOCK && pos < src_size) {
                unsigned extra, value, next_len, next_dist = 0;

                if (!len)
                    len = find(src, pos, src_size, 0, chain, nice, &dist);
                insert(src, pos, src_size);
                next_len = len && len < lazy
                    ? find(src, pos + 1, src_size, len, chain, nice, &next_dist) : 0;
                if (!len || next_len) {
                    lit_freq[src[pos]]++;
                    distance[n] = 0;
                    symbol[n++] = src[pos++];
                    len = next_len;
                    dist = next_dist;
                    continue;
                }
                lit_freq[length_symbol(len, &extra, &value)]++;
                dist_freq[distance_symbol(dist, &extra, &value)]++;
                distance[n] = (uint16_t)dist;
                symbol[n++] = (uint8_t)(len - 3);
                while (--len)
                    insert(src, ++pos, src_size);
                pos++;
            }
            write_block(&w, n, src + block, pos - block, pos == src_size);
        } while (pos < src_size && !w.full);
    }
    if (w.n)
        put(&w, 0, 8 - w.n);
    if (w.full)
        return -1;
    *written = (uint32_t)(w.p - dst);
    return 0;
}
