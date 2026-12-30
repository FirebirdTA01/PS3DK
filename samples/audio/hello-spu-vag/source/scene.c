/* scene.c - the music of the sample.  See scene.h.
 *
 *   voices  0 to 31   the chord: 4 notes, 4 voices each, in two groups that
 *                     relieve each other
 *   voices 32 to 55   plucked notes, three at a time
 *   voices 56 to 63   the bass, two at a time
 *
 * The first two chords are one voice alone.  Then come bass, chords and more
 * and more plucked notes.
 */
#include "scene.h"

#include <string.h>

#define PADS        0u
#define PLUCKS      32u
#define BASSES      56u
#define PLUCK_LIFE  (8u * SCENE_STEP)       /* 24 voices, 3 per step */
#define BASS_LIFE   (32u * SCENE_STEP)      /* 8 voices, 2 per half chord */
#define RELEASE     8u                      /* blocks: a note is not cut off */

/* Semitones above the C of the sounds. */
static const uint8_t chords[4][4] = {
    {  0, 7, 16, 19 }, { 9, 12, 16, 21 }, { 5, 12, 17, 21 }, { 7, 14, 17, 23 } };
static const uint8_t roots[4] = { 12, 9, 5, 7 };
static const uint8_t arpeggio[8] = { 0, 2, 1, 3, 2, 1, 3, 2 };

/* The speed for a note `semitones` above the recorded one, `off` 65536ths beside it. */
static uint32_t ratio(uint32_t semitones, int32_t off)
{
    static const uint32_t octave[12] = {
        65536, 69433, 73562, 77936, 82570, 87480, 92682, 98193, 104032, 110218, 116772, 123715 };
    const uint64_t r = (uint64_t)octave[semitones % 12u] << (semitones / 12u);
    return (uint32_t)(r * (uint32_t)(65536 + off) >> 16);
}

/* An octave lower: even the highest note then lasts longer than PLUCK_LIFE. */
static uint32_t plucked(uint32_t semitones, int32_t off)
{
    return ratio(semitones, off) / 2u;
}

/* pan: 0 left to 16 right. */
static void note(scene *s, uint32_t v, uint32_t sound, uint32_t speed, int32_t gain, int32_t pan, uint32_t life)
{
    const vag_sound *from = &s->sound[sound];
    mix_voice_order *o = &s->voice[v];
    o->blocks = MIX_EA(from->blocks);
    o->count = from->count;
    o->loop_start = from->loop_start;
    o->looped = from->looped != 0;
    o->step = mix_step(from->rate, speed);
    if (speed > s->widest[sound])
        s->widest[sound] = speed;
    o->left = (int16_t)(16 - pan);          /* the shares; scene_next makes gains of them */
    o->right = (int16_t)pan;
    o->serial = ++s->serial;
    s->gain[v] = gain;
    s->begin[v] = s->block;
    s->end[v] = s->block + life;
}

static void notes_of_step(scene *s, uint32_t step)
{
    const uint32_t chord = step / 16u, in_chord = step % 16u;
    const uint8_t *tones = chords[chord % 4u];

    if (chord < 2u) {
        if (in_chord % 4u == 0)
            note(s, PLUCKS, SOUND_PLUCK, plucked(tones[arpeggio[in_chord / 4u]], 0), 5000, 8, 4u * SCENE_STEP);
        return;
    }
    if (in_chord % 8u == 0) {
        const uint32_t v = BASSES + step / 8u % 4u * 2u;
        note(s, v, SOUND_BASS, ratio(roots[chord % 4u], 60), 3600, 7, BASS_LIFE);
        note(s, v + 1u, SOUND_BASS, ratio(roots[chord % 4u], -60), 3600, 9, BASS_LIFE);
    }
    if (in_chord == 0) {
        for (uint32_t i = 0; i < 16u; i++) {
            static const int16_t off[4] = { -240, -80, 80, 240 };
            static const uint8_t pan[4] = { 2, 12, 4, 14 };
            note(s, PADS + chord % 2u * 16u + i, SOUND_PAD, ratio(tones[i / 4u] % 12u, off[i % 4u]), 620,
                 pan[i % 4u], 2u * SCENE_CHORD);
        }
    }
    if (chord >= 3u || in_chord % 2u == 0) {
        const uint32_t v = PLUCKS + step % 8u * 3u, tone = tones[arpeggio[step % 8u]];
        note(s, v, SOUND_PLUCK, plucked(tone, 0), 2600, 4, PLUCK_LIFE);
        note(s, v + 1u, SOUND_PLUCK, plucked(tone, 160), 2600, 12, PLUCK_LIFE);
        note(s, v + 2u, SOUND_PLUCK, plucked(tone % 12u + 12u, 0), 900, 8, PLUCK_LIFE);
    }
}

/* The loudness of voice v in this block: how the note rises and falls. */
static int32_t envelope(const scene *s, uint32_t v)
{
    const int32_t age = (int32_t)(s->block - s->begin[v]);
    const int32_t left = (int32_t)(s->end[v] - s->block);
    const int32_t life = age + left;
    int32_t gain = s->gain[v];
    if (v < PLUCKS) {
        const int32_t rise = 96;
        gain = gain * (age < rise ? age : rise) / rise;
        if (left < life / 2)
            gain = gain * left / (life / 2);
    } else if (v >= BASSES) {
        gain = gain * left / life * left / life;
        if (age < 2)
            gain = gain * (age + 1) / 3;
    }
    if (left < (int32_t)RELEASE)
        gain = gain * left / (int32_t)RELEASE;
    return gain;
}

void scene_start(scene *s, const vag_sound sound[SOUNDS])
{
    memset(s, 0, sizeof(*s));
    s->sound = sound;
    s->master = MIX_FULL;
}

int scene_too_fast(const vag_sound sound[SOUNDS])
{
    static scene s;
    scene_start(&s, sound);
    for (uint32_t i = 0; i < SOUNDS; i++)
        s.widest[i] = MIX_ONE;              /* check.c plays every sound at this speed */
    for (uint32_t step = 0; step < SCENE_BLOCKS / SCENE_STEP; step++)
        notes_of_step(&s, step);
    for (int i = 0; i < SOUNDS; i++)
        if (mix_step(sound[i].rate, s.widest[i]) == 0)
            return i;
    return -1;
}

void scene_fade(scene *s, uint32_t blocks)
{
    if (s->fade_left == 0 || s->fade_left > blocks)
        s->fade_left = blocks;
}

void scene_next(scene *s, mix_order *order)
{
    if (s->block < SCENE_BLOCKS && s->block % SCENE_STEP == 0)
        notes_of_step(s, s->block / SCENE_STEP);
    if (s->block == SCENE_FADE)
        scene_fade(s, SCENE_BLOCKS - SCENE_FADE);

    for (uint32_t v = 0; v < MIX_VOICES; v++) {
        mix_voice_order *to = &order->voice[v];
        if (s->voice[v].serial && s->block >= s->end[v])
            s->voice[v].serial = 0;
        *to = s->voice[v];
        if (to->serial) {
            const int32_t gain = envelope(s, v);
            to->left = (int16_t)(gain * to->left / 16);
            to->right = (int16_t)(gain * to->right / 16);
        }
    }

    order->master_from = s->master;
    if (s->fade_left) {
        /* Once at 0 it stays there. */
        s->master = (int32_t)((uint32_t)s->master * (s->fade_left - 1u) / s->fade_left);
        if (s->fade_left > 1u)
            s->fade_left--;
    }
    order->master_to = s->master;
    s->block++;
}
