/* Copies inside a decoder's buffers, sixteen bytes at a time.  A byte or a
   short memcpy costs an SPU about as much as a whole quadword.

   Both functions may write up to 15 bytes too many, but never at or after
   out_end; the decoder overwrites those bytes next.  */
#ifndef PS3DK_EDGE_COPY_H
#define PS3DK_EDGE_COPY_H

#include <stdint.h>
#include <string.h>

#ifdef __SPU__
# include <spu_intrinsics.h>
typedef vec_uchar16 block;

/* Both touch only quadwords that hold some of the sixteen bytes: a neighbour may
   be the target of a transfer that is still running.  P + 15 is in the second
   one, or in the first again if P is aligned.  */
static inline block block_load(const uint8_t *p)
{
    const int skew = (int)((uintptr_t)p & 15);

    return (block)spu_or(spu_slqwbyte((vec_uchar16)si_lqd(si_from_ptr(p), 0), skew),
                         spu_rlmaskqwbyte((vec_uchar16)si_lqd(si_from_ptr(p + 15), 0), skew - 16));
}

static inline void block_store(uint8_t *p, block b)
{
    const qword first = si_from_ptr(p), second = si_from_ptr(p + 15);
    const int skew = (int)((uintptr_t)p & 15);
    const vec_uchar16 tail = spu_rlmaskqwbyte(spu_splats((unsigned char)0xff), -skew);
    const vec_uchar16 turned = spu_rlqwbyte(b, -skew);
    const vec_uchar16 head = spu_sel((vec_uchar16)si_lqd(first, 0), turned, tail);

    /* The second one first: if P is aligned, both are the same quadword, and
       the block itself must be what stays there.  */
    si_stqd((qword)spu_sel(turned, (vec_uchar16)si_lqd(second, 0), tail), second, 0);
    si_stqd((qword)head, first, 0);
}

static inline block block_pick(block b, const uint8_t *order)
{
    return spu_shuffle(b, b, *(const vec_uchar16 *)order);
}

/* The first four bytes as one number, the first one highest.  */
static inline uint32_t block_word(block b)
{
    return spu_extract((vec_uint4)b, 0);
}

/* Without the first N bytes.  */
static inline block block_skip(block b, uint32_t n)
{
    return spu_slqwbyte(b, n);
}
#else
typedef struct { uint8_t byte[16]; } block;

static inline block block_load(const uint8_t *p)
{
    block b;
    memcpy(&b, p, 16);
    return b;
}

static inline void block_store(uint8_t *p, block b)
{
    memcpy(p, &b, 16);
}

static inline block block_pick(block b, const uint8_t *order)
{
    block r;
    unsigned i;
    for (i = 0; i < 16; i++)
        r.byte[i] = b.byte[order[i]];
    return r;
}

static inline uint32_t block_word(block b)
{
    return (uint32_t)b.byte[0] << 24 | (uint32_t)b.byte[1] << 16 | (uint32_t)b.byte[2] << 8 | b.byte[3];
}

static inline block block_skip(block b, uint32_t n)
{
    block r;
    unsigned i;
    for (i = 0; i < 16; i++)
        r.byte[i] = i + n < 16 ? b.byte[i + n] : 0;
    return r;
}
#endif

/* Row d: the d bytes before the output, repeated.  */
static const uint8_t copy_order[16][16] __attribute__((aligned(16))) = {
    {  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0 },
    {  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0 },
    {  0,  1,  0,  1,  0,  1,  0,  1,  0,  1,  0,  1,  0,  1,  0,  1 },
    {  0,  1,  2,  0,  1,  2,  0,  1,  2,  0,  1,  2,  0,  1,  2,  0 },
    {  0,  1,  2,  3,  0,  1,  2,  3,  0,  1,  2,  3,  0,  1,  2,  3 },
    {  0,  1,  2,  3,  4,  0,  1,  2,  3,  4,  0,  1,  2,  3,  4,  0 },
    {  0,  1,  2,  3,  4,  5,  0,  1,  2,  3,  4,  5,  0,  1,  2,  3 },
    {  0,  1,  2,  3,  4,  5,  6,  0,  1,  2,  3,  4,  5,  6,  0,  1 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  0,  1,  2,  3,  4,  5,  6,  7 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  0,  1,  2,  3,  4,  5,  6 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  0,  1,  2,  3,  4,  5 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10,  0,  1,  2,  3,  4 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11,  0,  1,  2,  3 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12,  0,  1,  2 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13,  0,  1 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14,  0 }
};
/* How much of such a block is whole repetitions.  */
static const uint8_t copy_step[16] = {
    0, 16, 16, 15, 16, 15, 12, 14, 16, 9, 10, 11, 12, 13, 14, 15
};

/* LEN bytes of earlier output, from DIST bytes back (1 or more); the two may
   overlap.  The caller has checked both against the output, which must have
   room for LEN + 15 bytes.  */
static inline uint8_t *copy_match_fast(uint8_t *out, uint32_t dist, uint32_t len)
{
    uint8_t *const stop = out + len;

    if (__builtin_expect(dist >= 16, 1)) {
        do {
            block_store(out, block_load(out - dist));
            out += 16;
        } while (__builtin_expect(out < stop, 0));
    } else {
        const block b = block_pick(block_load(out - dist), copy_order[dist]);
        do {
            block_store(out, b);
            out += copy_step[dist];
        } while (out < stop);
    }
    return stop;
}

/* The same with less room.  */
static inline uint8_t *copy_match(uint8_t *out, const uint8_t *out_end, uint32_t dist, uint32_t len)
{
    if (__builtin_expect((uint32_t)(out_end - out) < len + 15, 0)) {
        uint8_t *const stop = out + len;
        for (; out < stop; out++)
            *out = out[-(int32_t)dist];
        return stop;
    }
    return copy_match_fast(out, dist, len);
}

/* LEN bytes of the input, which ends at END.  */
static inline uint8_t *copy_input(uint8_t *out, const uint8_t *out_end,
                                  const uint8_t *in, const uint8_t *end, uint32_t len)
{
    uint8_t *const stop = out + len;

    if (__builtin_expect((uint32_t)(out_end - out) < len + 15 || (uint32_t)(end - in) < len + 15, 0)) {
        memcpy(out, in, len);
        return stop;
    }
    do {
        block_store(out, block_load(in));
        out += 16;
        in += 16;
    } while (out < stop);
    return stop;
}

#endif
