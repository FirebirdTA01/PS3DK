/* mix.c - decodes and mixes the voices of one block.  See mix.h. */
#include "mix.h"

#include <string.h>

static int32_t clip16(int32_t v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : v;
}

/* v * gain, rounded.  Both fit in 16 bits, so the product fits in 32. */
static int32_t scale(int32_t v, int32_t gain)
{
    return (v * gain + 8192) >> 14;
}

uint32_t mix_step(uint32_t rate, uint32_t ratio)
{
    const uint64_t step = ((uint64_t)rate * ratio + 24000u) / 48000u;
    return step > MIX_MAX_STEP ? 0u : (uint32_t)step;
}

static void start(struct mix_voice *v, uint32_t step)
{
    memset(v->w, 0, sizeof(v->w));
    v->hist[0] = v->hist[1] = 0;
    /* One behind w[28]: the first block is decoded at once, and its first
     * sample, w[1], is the first one heard. */
    v->position = (VAG_BLOCK_SAMPLES + 1u) << 16;
    v->step = step;
    v->state = MIX_ON;
}

static void add(struct mix_voice *v, uint32_t index, const mix_voice_order *order,
                const mix_source *source, int32_t *l, int32_t *r)
{
    const int32_t left = order->left, right = order->right;
    for (uint32_t i = 0; i < MIX_FRAMES; i++) {
        while (v->position >= VAG_BLOCK_SAMPLES << 16) {
            const uint8_t *block = v->state == MIX_ON ? source->next(index) : NULL;
            if (v->state != MIX_ON) {
                v->state = MIX_OFF;
                return;
            }
            v->w[0] = v->w[VAG_BLOCK_SAMPLES];
            if (block) {
                vag_block(block, v->hist, v->w + 1);
            } else {
                /* The last sample goes over into silence. */
                memset(v->w + 1, 0, VAG_BLOCK_SAMPLES * sizeof(v->w[0]));
                v->state = MIX_LAST;
            }
            v->position -= VAG_BLOCK_SAMPLES << 16;
        }
        const uint32_t at = v->position >> 16;
        if (v->state == MIX_LAST && at > 0) {
            v->state = MIX_OFF;
            return;
        }
        const int32_t part = (int32_t)(v->position & 0xffffu) >> 2;
        const int32_t s = (v->w[at] * (MIX_FULL - part) + v->w[at + 1u] * part + 8192) >> 14;
        l[i] += scale(s, left);
        r[i] += scale(s, right);
        v->position += v->step;
    }
}

uint32_t mix_block(mix_state *m, const mix_order *order, const mix_source *source, mix_out *out)
{
    static int32_t l[MIX_FRAMES], r[MIX_FRAMES];
    memset(l, 0, sizeof(l));
    memset(r, 0, sizeof(r));
    uint32_t voices = 0;

    for (uint32_t i = 0; i < MIX_VOICES; i++) {
        struct mix_voice *v = &m->voice[i];
        const mix_voice_order *o = &order->voice[i];
        if (o->serial != v->serial) {
            v->serial = o->serial;
            v->state = MIX_OFF;
            if (o->serial) {
                source->start(i, o);
                start(v, o->step);
            }
        }
        if (v->state != MIX_OFF) {
            add(v, i, o, source, l, r);
            voices++;
        }
    }

    /* 64 voices need 22 bits.  The clip comes before the master gain, so that
     * the product fits in 32; the float holds 16 bits without rounding. */
    const int32_t from = order->master_from, change = order->master_to - from;
    for (uint32_t i = 0; i < MIX_FRAMES; i++) {
        const int32_t master = from + ((change * (int32_t)i) >> 8);
        out->l[i] = (float)scale(clip16(l[i]), master) * (1.0f / 32768.0f);
        out->r[i] = (float)scale(clip16(r[i]), master) * (1.0f / 32768.0f);
    }
    return voices;
}
