/* mix.h - decodes and mixes up to 64 VAG voices, 256 samples at a time.
 *
 * The same source runs on the PPU and on the SPU.  Everything is done in whole
 * numbers up to the last step, so both give the same bits.
 */
#ifndef MIX_H
#define MIX_H

#include <stdint.h>

#include "vag.h"

#define MIX_VOICES  64u
#define MIX_FRAMES  256u            /* one block of the audio port */
#define MIX_FULL    16384           /* gain 1 */
#define MIX_ONE     65536u          /* step 1: the sound has the rate of the port */
#define MIX_MAX_STEP (2u * MIX_ONE) /* 96000 Hz */

/* How a program names main memory to the SPU.  The test on the PC has its own. */
#ifndef MIX_EA
#define MIX_EA(pointer)  ((uint64_t)(uintptr_t)(pointer))
#define MIX_POINTER(ea)  ((const uint8_t *)(uintptr_t)(ea))
#endif

/* One voice in an order. */
typedef struct mix_voice_order {
    uint64_t blocks;                /* vag_sound.blocks, on a 16-byte boundary */
    uint32_t count, loop_start;
    uint32_t step;                  /* input samples per output sample, 16.16 */
    int16_t  left, right;           /* gains, 0 to MIX_FULL; may change in every block */
    uint32_t looped;
    uint32_t serial;                /* 0: silent.  A new number starts the sound */
} mix_voice_order;

/* What to do for one block of sound. */
typedef struct mix_order {
    uint64_t out, answer;           /* where the sound and the answer go */
    uint32_t number;                /* 1, 2, 3 ... */
    int32_t  master_from, master_to;/* a ramp over the block, 0 to MIX_FULL */
    uint32_t unused[25];
    mix_voice_order voice[MIX_VOICES];
} __attribute__((aligned(128))) mix_order;

typedef struct mix_out {
    float l[MIX_FRAMES], r[MIX_FRAMES];
} __attribute__((aligned(128))) mix_out;

typedef struct mix_answer {
    uint32_t number;                /* of the order that is done */
    uint32_t ticks;                 /* time base ticks from the order to the sound in main memory */
    uint32_t dma_ticks;             /* the part of them spent waiting for transfers */
    uint32_t refills;               /* buffers filled */
    uint32_t voices;                /* voices mixed */
    uint32_t unused[27];
} __attribute__((aligned(128))) mix_answer;

_Static_assert(sizeof(mix_voice_order) == 32, "the PPU and the SPU see the same voice");
_Static_assert(sizeof(mix_order) == 128 + 32 * MIX_VOICES, "the PPU and the SPU see the same order");
_Static_assert(sizeof(mix_out) == 2048 && sizeof(mix_answer) == 128, "whole lines");

/* Where the VAG blocks of a voice come from: main memory on the PPU, buffers
 * in local store on the SPU. */
typedef struct mix_source {
    void (*start)(uint32_t voice, const mix_voice_order *order);
    const uint8_t *(*next)(uint32_t voice);     /* the next block, NULL behind the end */
} mix_source;

/* Reads the blocks where they are: for the PPU. */
extern const mix_source mix_from_memory;

/* Everything that stays from one block to the next.  All zero: silence. */
typedef struct mix_state {
    struct mix_voice {
        /* w[0] is the sample before the decoded block, w[1] to w[28] are the block. */
        int16_t  w[1u + VAG_BLOCK_SAMPLES];
        int32_t  hist[2];
        uint32_t position;          /* in w, 16.16 */
        uint32_t step;
        uint32_t serial;
        enum { MIX_OFF, MIX_ON, MIX_LAST } state;   /* LAST: only w[0] is left */
    } voice[MIX_VOICES];
} mix_state;

/* The step of a sound of `rate` that is played `ratio` (16.16) times as fast, or
 * 0 when it would be above MIX_MAX_STEP.  A voice must not get a step of 0. */
uint32_t mix_step(uint32_t rate, uint32_t ratio);

/* Mixes one block.  Returns the number of voices in it. */
uint32_t mix_block(mix_state *m, const mix_order *order, const mix_source *source, mix_out *out);

#endif /* MIX_H */
