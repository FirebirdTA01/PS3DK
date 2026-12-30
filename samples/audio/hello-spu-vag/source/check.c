/* check.c - what the sample proves before it plays.  See check.h. */
#include "check.h"

#include <string.h>

#include "mixer.h"

#define WAV_HEADER_BYTES 44u        /* as vagconv writes it: the samples follow at once */
#define TIMED_BLOCKS     64u

static const char no_answer[] = "the SPU does not answer";
const char check_stopped[] = "stopped";
int (*check_stop)(void);

static uint32_t little32(const uint8_t *p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

/* An order without voices. */
static mix_order *empty_order(uint32_t number)
{
    mix_order *o = mixer_order(number);
    memset(o->voice, 0, sizeof(o->voice));
    o->master_from = o->master_to = MIX_FULL;
    return o;
}

static void set_voice(mix_voice_order *v, const vag_sound *s, uint32_t step, int16_t gain, uint32_t serial)
{
    v->blocks = MIX_EA(s->blocks);
    v->count = s->count;
    v->loop_start = s->loop_start;
    v->looped = s->looped != 0;
    v->step = step;
    v->left = v->right = gain;
    v->serial = serial;
}

static const char *stopped(void)
{
    if (check_stop && check_stop())
        return check_stopped;
    return NULL;
}

/* Sends the order that is filled in and waits for it.  Returns NULL, or why
 * there is no sound. */
static const char *run(uint32_t *number, const mix_out **out, mix_answer *answer)
{
    int waited;
    const char *why = stopped();
    if (why)
        return why;
    ++*number;
    *out = mixer_send(*number) == 0 ? mixer_take(*number, answer, &waited) : NULL;
    return *out ? NULL : no_answer;
}

/* The voices of a check end before the next one begins: a serial it uses is new. */
static const char *silence(uint32_t *number)
{
    const mix_out *out;
    mix_answer answer;
    empty_order(*number + 1u);
    return run(number, &out, &answer);
}

const char *check_sound(uint32_t *number, const vag_sound *sound, const void *wav, size_t size, uint32_t *compared)
{
    const uint8_t *want = wav;
    const uint32_t samples = sound->count * VAG_BLOCK_SAMPLES;
    if (size < WAV_HEADER_BYTES || memcmp(want, "RIFF", 4) != 0 || memcmp(want + 36, "data", 4) != 0)
        return "the reference is not a WAV file of vagconv";
    if (little32(want + 40) != (uint64_t)samples * 2u || size - WAV_HEADER_BYTES != (uint64_t)samples * 2u)
        return "the reference has another length";
    want += WAV_HEADER_BYTES;

    for (uint32_t done = 0; done < samples; done += MIX_FRAMES) {
        mix_answer answer;
        set_voice(&empty_order(*number + 1u)->voice[0], sound, MIX_ONE, MIX_FULL, 1);
        const mix_out *out;
        const char *why = run(number, &out, &answer);
        if (why)
            return why;
        for (uint32_t i = 0; i < MIX_FRAMES && done + i < samples; i++, want += 2) {
            const float sample = (float)(int16_t)(want[0] | want[1] << 8) / 32768.0f;
            if (out->l[i] != sample || out->r[i] != sample)
                return "a sample differs from vagconv decode";
            ++*compared;
        }
    }
    return silence(number);
}

const char *check_scene(uint32_t *number, const vag_sound sound[SOUNDS], uint32_t blocks)
{
    static scene s;
    static mix_state state;
    static mix_out here;
    scene_start(&s, sound);
    memset(&state, 0, sizeof(state));
    /* Begin where all voices sound; the notes under way start there. */
    while (s.block < SCENE_FULL)
        scene_next(&s, mixer_order(*number + 1u));

    for (uint32_t i = 0; i < blocks; i++) {
        mix_answer answer;
        int waited;
        const char *why = stopped();
        if (why)
            return why;
        mix_order *order = mixer_order(++*number);
        scene_next(&s, order);
        if (mixer_send(*number) != 0)
            return no_answer;
        /* Both read the same order. */
        mix_block(&state, order, &mix_from_memory, &here);
        const mix_out *out = mixer_take(*number, &answer, &waited);
        if (!out)
            return no_answer;
        if (memcmp(out, &here, sizeof(here)) != 0)
            return "the SPU and the PPU mix different samples";
    }
    return silence(number);
}

const char *check_voices(uint32_t *number, const vag_sound sound[SOUNDS], uint32_t voices, check_time *t)
{
    memset(t, 0, sizeof(*t));
    for (uint32_t block = 0; block <= TIMED_BLOCKS; block++) {
        mix_answer answer;
        mix_order *order = empty_order(*number + 1u);
        for (uint32_t v = 0; v < voices; v++)
            set_voice(&order->voice[v], &sound[v % SOUNDS], mix_step(sound[v % SOUNDS].rate, MIX_ONE),
                      (int16_t)(MIX_FULL / MIX_VOICES), 1);
        const mix_out *out;
        const char *why = run(number, &out, &answer);
        if (why)
            return why;
        if (block == 0) {
            t->start = answer.ticks;
            t->voices = answer.voices;
            continue;
        }
        t->average += answer.ticks;
        t->dma += answer.dma_ticks;
        if (answer.ticks > t->most)
            t->most = answer.ticks;
        if (answer.voices < t->voices)
            t->voices = answer.voices;
    }
    t->average /= TIMED_BLOCKS;
    t->dma /= TIMED_BLOCKS;
    return silence(number);
}
