/* vag.c - decodes a VAG file (SPU ADPCM, one channel) block by block. */
#include "vag.h"

#include <string.h>

/* The flags in the second byte of a block. */
#define FLAG_END         1u     /* the last block */
#define FLAG_REPEAT      2u     /* at the last block: go on at the loop start */
#define FLAG_LOOP_START  4u

/* What each filter takes of the last two samples, in 1/64. */
static const int32_t filters[5][2] = {
    { 0, 0 }, { 60, 0 }, { 115, -52 }, { 98, -55 }, { 122, -60 }
};

static uint32_t big32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

const char *vag_open(vag_sound *s, const void *file, size_t size)
{
    const uint8_t *data = file;
    memset(s, 0, sizeof(*s));
    if (size < VAG_HEADER_BYTES)
        return "the file is shorter than its header";
    if (memcmp(data, "VAGp", 4) != 0)
        return "not a VAG file";

    /* The size field counts the blocks behind the header. */
    const uint32_t field = big32(data + 0x0c);
    if (field == 0 || field % VAG_BLOCK_BYTES != 0 || field > size - VAG_HEADER_BYTES)
        return "the size field does not fit the file";
    s->rate = big32(data + 0x10);
    if (s->rate == 0)
        return "the sample rate is 0";

    /* The first block holds 16 zeros and is no sound. */
    s->blocks = data + VAG_HEADER_BYTES + VAG_BLOCK_BYTES;
    const uint32_t blocks = field / VAG_BLOCK_BYTES - 1u;
    if (blocks == 0)
        return "the file holds no sound";

    int have_start = 0;
    for (uint32_t i = 0; i < blocks; i++) {
        const uint8_t *b = s->blocks + (size_t)i * VAG_BLOCK_BYTES;
        if ((b[0] >> 4) > 4u)
            return "a block names a filter that does not exist";
        if ((b[0] & 15u) > 12u)
            return "a block names a shift that does not exist";
        if (b[1] & FLAG_LOOP_START) {
            have_start = 1;
            s->loop_start = i;
        }
        if (b[1] & FLAG_END) {
            s->count = i + 1u;
            s->looped = (b[1] & FLAG_REPEAT) != 0;
            return s->looped && !have_start ? "the loop has an end but no loop start" : NULL;
        }
    }
    return "no end flag in the sound";
}

void vag_block(const uint8_t *b, int32_t hist[2], int16_t out[VAG_BLOCK_SAMPLES])
{
    const int32_t *filter = filters[b[0] >> 4];
    const int32_t step = 1 << (12u - (b[0] & 15u));

    for (uint32_t i = 0; i < VAG_BLOCK_SAMPLES; i++) {
        /* 4 bits per sample, -8 to 7, the low half of a byte first. */
        int32_t n = i & 1u ? b[2u + i / 2u] >> 4 : b[2u + i / 2u] & 15;
        if (n > 7)
            n -= 16;
        int32_t v = n * step + ((hist[0] * filter[0] + hist[1] * filter[1] + 32) >> 6);
        if (v > 32767)
            v = 32767;
        if (v < -32768)
            v = -32768;
        out[i] = (int16_t)v;
        hist[1] = hist[0];
        hist[0] = v;
    }
}

int vag_next(vag_sound *s, int16_t out[VAG_BLOCK_SAMPLES])
{
    if (s->next == s->count) {
        if (!s->looped)
            return 0;
        /* The history stays: the first block of the loop goes on from the last. */
        s->next = s->loop_start;
    }
    vag_block(s->blocks + (size_t)s->next++ * VAG_BLOCK_BYTES, s->hist, out);
    return 1;
}
