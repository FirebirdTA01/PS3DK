/* scene.h - the music of the sample: which voice plays what, block by block. */
#ifndef SCENE_H
#define SCENE_H

#include "mix.h"

enum { SOUND_PAD, SOUND_PLUCK, SOUND_BASS, SOUNDS };

#define SCENE_STEP    24u                       /* blocks of a sixteenth note: 128 ms */
#define SCENE_CHORD   (16u * SCENE_STEP)
#define SCENE_FULL    (4u * SCENE_CHORD)        /* from here on all 64 voices sound */
#define SCENE_FADE    (8u * SCENE_CHORD)        /* here the end begins */
#define SCENE_BLOCKS  (9u * SCENE_CHORD)        /* 18 s */

typedef struct scene {
    const vag_sound *sound;                     /* SOUNDS of them */
    uint32_t block;                             /* the one that scene_next fills */
    uint32_t serial;
    uint32_t begin[MIX_VOICES], end[MIX_VOICES];/* blocks between which a voice sounds */
    int32_t  gain[MIX_VOICES];
    int32_t  master;
    uint32_t widest[SOUNDS];                    /* the highest speed of each sound, 16.16 */
    uint32_t fade_left;                         /* blocks, 0: no fade */
    mix_voice_order voice[MIX_VOICES];
} scene;

/* Goes through all notes of the scene.  Returns the first sound whose rate makes
 * a voice faster than the mixer allows, or -1. */
int scene_too_fast(const vag_sound sound[SOUNDS]);

void scene_start(scene *s, const vag_sound sound[SOUNDS]);

/* Writes the voices and the master gain of the next block. */
void scene_next(scene *s, mix_order *order);

/* Fades to silence within `blocks` blocks, from the loudness of now.  A fade
 * under way only gets shorter. */
void scene_fade(scene *s, uint32_t blocks);

#endif /* SCENE_H */
