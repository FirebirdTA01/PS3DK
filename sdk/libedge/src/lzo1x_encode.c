/* LZO1X encoder for segments of at most 64 KB: greedy, one candidate for each
   hash.  Working memory is static, 32 KB.  */
#include <string.h>

#include "lz_core.h"

enum { HASH_BITS = 14, MAX_DISTANCE = 0xbfff, TAIL = 4 };

static uint16_t last[1 << HASH_BITS];    /* newest position of a hash */

typedef struct {
    uint8_t *begin, *p, *end;
    int full;
} writer;

static inline void put(writer *w, unsigned b)
{
    if (w->p < w->end)
        *w->p++ = (uint8_t)b;
    else
        w->full = 1;
}

/* LENGTH in the instruction OP if it fits, or after it.  */
static void put_length(writer *w, unsigned op, uint32_t length, uint32_t base, uint32_t most)
{
    if (length <= most) {
        put(w, op | (length - base));
        return;
    }
    put(w, op);
    for (length -= most; length > 255; length -= 255)
        put(w, 0);
    put(w, length);
}

static void put_literals(writer *w, const uint8_t *from, uint32_t n)
{
    if (n == 0 || w->full)
        return;
    if (w->p == w->begin && n <= 238)
        put(w, 17 + n);
    else if (n < 4)
        w->p[-2] |= (uint8_t)n;          /* in the match before */
    else
        put_length(w, 0, n, 3, 18);
    if (n > (uint32_t)(w->end - w->p)) {
        w->full = 1;
        return;
    }
    memcpy(w->p, from, n);
    w->p += n;
}

static void put_match(writer *w, uint32_t length, uint32_t distance)
{
    if (length <= 8 && distance <= 2048) {
        distance--;
        put(w, (length - 1) << 5 | (distance & 7) << 2);
        put(w, distance >> 3);
        return;
    }
    if (distance <= 16384) {
        distance--;
        put_length(w, 32, length, 2, 33);
    } else {
        distance -= 16384;
        put_length(w, 16 | (distance >> 11 & 8), length, 2, 9);
    }
    put(w, (distance & 63) << 2);
    put(w, distance >> 6 & 255);
}

static inline uint32_t word(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline unsigned hash(uint32_t v)
{
    return (v * 0x9e3779b1u) >> (32 - HASH_BITS);
}

uint32_t ps3dk_lzo1x_encode(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                            uint32_t src_size)
{
    writer w = { dst, dst, dst + dst_size, 0 };
    uint32_t pos = 0, from = 0;

    if (src_size > 0x10000)
        return 0;
    memset(last, 0, sizeof last);
    while (pos + TAIL <= src_size && !w.full) {
        const uint32_t v = word(src + pos);
        const unsigned h = hash(v);
        const uint32_t at = last[h], distance = pos - at;
        uint32_t length;

        last[h] = (uint16_t)pos;
        if (at >= pos || distance > MAX_DISTANCE || word(src + at) != v) {
            /* Look less often where nothing has matched for long.  */
            pos += 1 + ((pos - from) >> 6);
            continue;
        }
        length = 4;
        while (pos + length < src_size && src[at + length] == src[pos + length])
            length++;
        {
            /* Bytes before the match that match too.  */
            uint32_t back = 0;
            while (pos - back > from && at - back > 0 && src[at - back - 1] == src[pos - back - 1])
                back++;
            put_literals(&w, src + from, pos - back - from);
            put_match(&w, length + back, distance);
        }
        from = pos + length;
        if (from + TAIL <= src_size) {
            last[hash(word(src + pos + 1))] = (uint16_t)(pos + 1);
            last[hash(word(src + from - 2))] = (uint16_t)(from - 2);
        }
        pos = from;
    }
    put_literals(&w, src + from, src_size - from);
    put(&w, 17);
    put(&w, 0);
    put(&w, 0);
    return w.full ? 0 : (uint32_t)(w.p - dst);
}
