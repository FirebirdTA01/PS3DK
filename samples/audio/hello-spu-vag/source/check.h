/* check.h - what the sample proves before it plays.  A program of your own
 * does not need it.
 *
 * `number` is the last order that was sent; every function sends more and
 * takes all of them back.
 *
 * Before each order they ask check_stop, when it is set, whether to go on.  If
 * not they return check_stopped, which is no failure.
 */
#ifndef CHECK_H
#define CHECK_H

#include <stddef.h>
#include <stdint.h>

#include "mix.h"
#include "scene.h"

extern int (*check_stop)(void);
extern const char check_stopped[];

/* One voice at full gain on the SPU against the WAV that `vagconv decode`
 * wrote: one pass, every sample.  Returns NULL, or what is wrong. */
const char *check_sound(uint32_t *number, const vag_sound *sound, const void *wav, size_t size,
                        uint32_t *compared);

/* `blocks` blocks of the scene with all its voices, mixed by the SPU and by
 * the PPU: every bit.  Returns NULL, or what is wrong. */
const char *check_scene(uint32_t *number, const vag_sound sound[SOUNDS], uint32_t blocks);

typedef struct check_time {
    uint32_t voices;                /* that were really mixed */
    uint32_t average, most, start;  /* time base ticks of one block; start: the one that begins all voices */
    uint32_t dma;                   /* the part of the average spent waiting for transfers */
} check_time;

/* How long the SPU needs for one block with `voices` voices. */
const char *check_voices(uint32_t *number, const vag_sound sound[SOUNDS], uint32_t voices, check_time *t);

#endif /* CHECK_H */
