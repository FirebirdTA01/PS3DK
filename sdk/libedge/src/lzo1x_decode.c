/* LZO1X decoder for one segment that lies completely in memory, written from
   the public description of the byte stream.  */
#include "copy.h"
#include "lz_core.h"

/* A length that does not fit its field: 255 for each zero byte, and the first
   other byte.  0 if the input ends.  */
static uint32_t long_length(const uint8_t **p, const uint8_t *end)
{
    uint32_t n = 0;

    while (*p < end) {
        const unsigned b = *(*p)++;
        if (b)
            return n + b;
        n += 255;
    }
    return 0;
}

int ps3dk_lzo1x_decode(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                       uint32_t src_size, uint32_t *written)
{
    const uint8_t *p = src, *const end = src + src_size;
    uint8_t *out = dst, *const out_end = dst + dst_size;
    /* Literals that the last instruction copied; 4 stands for a longer run.  */
    unsigned state = 0;
    uint32_t literals = 0;

    *written = 0;
    if (p < end && *p > 17) {
        literals = *p++ - 17u;
        state = literals < 4 ? literals : 4;
        goto copy_literals;
    }
    for (;;) {
        unsigned op;
        uint32_t len, dist;

        /* The two common instructions, as long as there is room on both sides
           for the longest: a match of 33 bytes and whole blocks.  An SPU has
           no branch prediction, so both are decoded and one is chosen.  */
        while (__builtin_expect(end - p >= 16 && out_end - out >= 64, 1)) {
            const block in = block_load(p);
            const uint32_t w = block_word(in), low = ((w >> 16) & 255) | (w & 0xff00);
            const uint32_t is_short = 0u - (w >> 30 != 0);      /* 64 and above */
            uint32_t used;

            if (__builtin_expect(w < 33u << 24, 0))
                break;
            len = (((w >> 29) + 1) & is_short) | (((w >> 24 & 31) + 2) & ~is_short);
            dist = (((w >> 13 & 0x7f8) + (w >> 26 & 7)) & is_short) | (low >> 2 & ~is_short);
            dist++;
            literals = ((w >> 24) & is_short & 3) | (low & ~is_short & 3);
            used = 3 + is_short;
            if (__builtin_expect(dist > (uint32_t)(out - dst), 0))
                return PS3DK_LZ_DATA;
            out = copy_match_fast(out, dist, len);
            block_store(out, block_skip(in, used));
            out += literals;
            p += used + literals;
            state = literals;
        }
        if (p == end)
            return PS3DK_LZ_DATA;
        op = *p++;
        if (op < 16 && state == 0) {
            literals = op ? op + 3 : long_length(&p, end) + 18;
            if (literals == 18 && op == 0)
                return PS3DK_LZ_DATA;
            state = 4;
            goto copy_literals;
        }
        if (op < 16 || op >= 64) {
            /* Two bytes: the rest of the distance follows.  */
            if (p == end)
                return PS3DK_LZ_DATA;
            if (op >= 64) {
                len = (op >> 5) + 1;
                dist = ((uint32_t)*p++ << 3) + ((op >> 2) & 7) + 1;
            } else {
                len = state == 4 ? 3 : 2;
                dist = ((uint32_t)*p++ << 2) + (op >> 2) + (state == 4 ? 2049 : 1);
            }
            literals = op & 3;
        } else {
            const unsigned field = op & (op >= 32 ? 31 : 7);
            unsigned low;

            len = field ? field + 2 : long_length(&p, end) + (op >= 32 ? 33 : 9);
            if (end - p < 2)
                return PS3DK_LZ_DATA;
            low = p[0] | (unsigned)p[1] << 8;
            p += 2;
            literals = low & 3;
            dist = (low >> 2) + 1;
            if (op < 32) {
                dist += 16383 + ((op & 8u) << 11);
                if (dist == 16384) {
                    *written = (uint32_t)(out - dst);
                    return p == end && len == 3 ? 0 : PS3DK_LZ_DATA;
                }
            }
        }
        if (dist > (uint32_t)(out - dst))
            return PS3DK_LZ_DATA;
        if (len > (uint32_t)(out_end - out))
            return PS3DK_LZ_SIZE;
        out = copy_match(out, out_end, dist, len);
        state = literals;
    copy_literals:
        if (literals > (uint32_t)(end - p))
            return PS3DK_LZ_DATA;
        if (literals > (uint32_t)(out_end - out))
            return PS3DK_LZ_SIZE;
        if (literals) {
            out = copy_input(out, out_end, p, end, literals);
            p += literals;
        }
    }
}
