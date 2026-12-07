/* com.c -- self-contained VAG/ADPCM software synthesizer core for libsnd3.
 *
 * Implements the 16 _cellSnd3Com* internal backend entry points:
 *   - 4-bit PSX/VAG ADPCM block decoding (16 bytes -> 28 PCM samples, 5
 *     prediction filters, loop-start / loop-end / end flags)
 *   - Fixed-point phase resampling (0x1000 == 1.0x)
 *   - 4-phase ADSR envelope generator (0..0x7fff)
 *   - 16-bit LFSR noise source
 *   - 2-channel and 4-channel panning
 *   - Optional stereo/quad feedback delay line for global wet effect return
 *
 * Outputs floating-point PCM directly into caller-supplied buffers with zero
 * audio-device dependencies.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <cell/snd3.h>

#define COM_OUTPUT_RATE     48000u
#define COM_ENV_MAX         0x7fffu
#define COM_GAIN_SCALE      (1.0f / 16383.0f)
#define COM_PCM_SCALE       (1.0f / 32768.0f)
#define COM_EFFECT_SCALE    (1.0f / 32767.0f)
#define COM_DELAY_MAX       4096u

enum {
    ENV_OFF     = 0,
    ENV_ATTACK  = 1,
    ENV_DECAY   = 2,
    ENV_SUSTAIN = 3,
    ENV_RELEASE = 4
};

/* Standard 5 PSX VAG ADPCM prediction filter pairs (numerator / 64). */
static const int32_t k_vag_f0[5] = { 0, 60, 115,  98, 122 };
static const int32_t k_vag_f1[5] = { 0,  0, -52, -55, -60 };

typedef struct ComVoice {
    const uint8_t *vag_data;
    uint32_t       vag_size;
    uint32_t       sample_rate;
    uint32_t       block_offset;
    uint32_t       loop_offset;
    int            have_loop;
    int32_t        hist1;
    int32_t        hist2;
    int16_t        decoded[28];
    uint32_t       phase;         /* 20.12 fixed point inside decoded[28] */
    int            block_valid;

    uint16_t       pitch;         /* 0x1000 == 1.0x */
    uint16_t       vol_fl;
    uint16_t       vol_fr;
    uint16_t       vol_rl;
    uint16_t       vol_rr;

    uint32_t       adsr1;
    uint32_t       adsr2;
    uint32_t       env_phase;
    int32_t        env_level;     /* 0 .. 0x7fff */
    int32_t        attack_step;
    int32_t        decay_step;
    int32_t        sustain_level;
    int32_t        release_step;

    uint32_t       noise_enable;
    uint32_t       noise_clock;
    uint32_t       noise_accum;
    uint16_t       noise_lfsr;
    int16_t        noise_sample;

    uint32_t       end_flag;      /* 0 = active, 1 = ended/idle */
    int            active;
} ComVoice;

typedef struct ComEffect {
    uint32_t type;
    uint32_t delay_samples;
    float    feedback;
    float    vol_fl;
    float    vol_fr;
    float    vol_rl;
    float    vol_rr;
    uint32_t write_pos;
    float    ring_l[COM_DELAY_MAX];
    float    ring_r[COM_DELAY_MAX];
} ComEffect;

typedef struct ComState {
    int       initialized;
    uint32_t  max_voice;
    uint32_t  samples_per_tick;
    uint32_t  mem_mode;
    ComVoice  voices[PS3DK_SND3_MAX_VOICES];
    ComEffect effect;
} ComState;

static ComState g_com;

static int32_t clamp_i16(int32_t x)
{
    if (x > 32767)
        return 32767;
    if (x < -32768)
        return -32768;
    return x;
}

static float clamp_f32(float x)
{
    if (x > 1.0f)
        return 1.0f;
    if (x < -1.0f)
        return -1.0f;
    return x;
}

/* Convert a 4-bit..7-bit rate parameter (smaller = faster) into a per-sample
 * envelope delta so every setting progresses smoothly within human timescales. */
static int32_t rate_to_step(uint32_t rate, uint32_t max_rate, int32_t min_step)
{
    uint32_t inv;
    int32_t step;

    if (rate > max_rate)
        rate = max_rate;
    inv = max_rate - rate;
    step = (int32_t)((COM_ENV_MAX * (inv + 1u)) / ((max_rate + 1u) * 32u));
    if (step < min_step)
        step = min_step;
    return step;
}

static void configure_adsr(ComVoice *v, uint32_t adsr1, uint32_t adsr2)
{
    v->adsr1 = adsr1;
    v->adsr2 = adsr2;
    if (adsr1 == 0 && adsr2 == 0) {
        /* Musical default: ~4 ms attack, full sustain, ~12 ms release. */
        v->attack_step   = 256;
        v->decay_step    = 64;
        v->sustain_level = (int32_t)COM_ENV_MAX;
        v->release_step  = 128;
        return;
    }

    uint32_t ar = (adsr1 >> 8) & 0x7fu;
    uint32_t dr = (adsr1 >> 4) & 0x0fu;
    uint32_t sl =  adsr1       & 0x0fu;
    uint32_t rr =  adsr2       & 0x1fu;

    v->attack_step   = rate_to_step(ar, 127u, 16);
    v->decay_step    = rate_to_step(dr, 15u, 8);
    v->sustain_level = (int32_t)(((sl + 1u) * COM_ENV_MAX) / 16u);
    v->release_step  = rate_to_step(rr, 31u, 8);
}

/* Decode the next 16-byte PSX/VAG ADPCM block into v->decoded[28].
 * Returns 1 if a block was decoded, 0 if playback reached the end. */
static int decode_next_vag_block(ComVoice *v)
{
    const uint8_t *blk;
    uint8_t header, flags;
    uint32_t shift, filter, i;

    if (!v->vag_data || v->vag_size < 16u) {
        v->end_flag = 1u;
        v->active   = 0;
        return 0;
    }

    if (v->block_offset + 16u > v->vag_size) {
        if (v->have_loop && v->loop_offset + 16u <= v->vag_size) {
            v->block_offset = v->loop_offset;
        } else {
            v->end_flag = 1u;
            v->active   = 0;
            return 0;
        }
    }

    blk    = v->vag_data + v->block_offset;
    header = blk[0];
    flags  = blk[1];
    shift  = header & 0x0fu;
    filter = (header >> 4) & 0x07u;
    if (shift > 12u)
        shift = 12u;
    if (filter >= 5u)
        filter = 0u;

    if (flags & 0x04u) {
        v->loop_offset = v->block_offset;
        v->have_loop   = 1;
    }

    for (i = 0; i < 14u; ++i) {
        uint8_t byte = blk[2u + i];
        int32_t nibs[2];
        uint32_t k;

        nibs[0] = (int32_t)(int16_t)((uint16_t)(byte & 0x0fu) << 12) >> shift;
        nibs[1] = (int32_t)(int16_t)((uint16_t)(byte & 0xf0u) << 8)  >> shift;

        for (k = 0; k < 2u; ++k) {
            int32_t pred = (v->hist1 * k_vag_f0[filter]
                          + v->hist2 * k_vag_f1[filter] + 32) >> 6;
            int32_t s = clamp_i16(nibs[k] + pred);

            v->decoded[i * 2u + k] = (int16_t)s;
            v->hist2 = v->hist1;
            v->hist1 = s;
        }
    }

    v->block_offset += 16u;
    v->block_valid   = 1;

    if (flags & 0x01u) {
        if (flags & 0x02u) {
            v->block_offset = v->have_loop ? v->loop_offset : 0u;
        } else {
            /* Let this final block play out, then stop on the next fetch. */
            v->block_offset = v->vag_size;
            v->have_loop    = 0;
        }
    }
    return 1;
}

static int16_t step_noise(ComVoice *v)
{
    uint32_t step = (v->noise_clock + 1u) * 64u;

    v->noise_accum += step;
    while (v->noise_accum >= 256u) {
        uint16_t lsb = v->noise_lfsr & 1u;

        v->noise_accum -= 256u;
        v->noise_lfsr >>= 1;
        if (lsb)
            v->noise_lfsr ^= 0xb400u;
        if (v->noise_lfsr == 0)
            v->noise_lfsr = 0xace1u;
        v->noise_sample = (int16_t)v->noise_lfsr;
    }
    return v->noise_sample;
}

static int32_t step_envelope(ComVoice *v)
{
    switch (v->env_phase) {
    case ENV_ATTACK:
        v->env_level += v->attack_step;
        if (v->env_level >= (int32_t)COM_ENV_MAX) {
            v->env_level = (int32_t)COM_ENV_MAX;
            v->env_phase = ENV_DECAY;
        }
        break;
    case ENV_DECAY:
        v->env_level -= v->decay_step;
        if (v->env_level <= v->sustain_level) {
            v->env_level = v->sustain_level;
            v->env_phase = ENV_SUSTAIN;
        }
        break;
    case ENV_SUSTAIN:
        break;
    case ENV_RELEASE:
        v->env_level -= v->release_step;
        if (v->env_level <= 0) {
            v->env_level = 0;
            v->env_phase = ENV_OFF;
            v->active    = 0;
            v->end_flag  = 1u;
        }
        break;
    default:
        v->env_level = 0;
        v->active    = 0;
        v->end_flag  = 1u;
        break;
    }
    return v->env_level;
}

static int valid_voice(uint32_t voice)
{
    return g_com.initialized && voice < g_com.max_voice;
}

int32_t _cellSnd3ComInit(uint32_t max_voice, uint32_t samples_flags)
{
    uint32_t samples = samples_flags & 0xffffu;
    uint32_t i;

    if (g_com.initialized)
        return CELL_SND3_ERROR_ALREADY;
    if (max_voice == 0 || max_voice > PS3DK_SND3_MAX_VOICES
        || samples != PS3DK_SND3_SAMPLES_PER_TICK)
        return CELL_SND3_ERROR_PARAM;

    memset(&g_com, 0, sizeof(g_com));
    g_com.initialized      = 1;
    g_com.max_voice        = max_voice;
    g_com.samples_per_tick = samples;
    g_com.mem_mode         = samples_flags & 0xffff0000u;

    for (i = 0; i < max_voice; ++i) {
        g_com.voices[i].pitch       = 0x1000u;
        g_com.voices[i].sample_rate = COM_OUTPUT_RATE;
        g_com.voices[i].noise_lfsr  = (uint16_t)(0xace1u ^ (uint16_t)(i * 131u));
        g_com.voices[i].end_flag    = 1u;
        configure_adsr(&g_com.voices[i], 0u, 0u);
    }
    return CELL_OK;
}

int32_t _cellSnd3ComExit(void)
{
    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    memset(&g_com, 0, sizeof(g_com));
    return CELL_OK;
}

int32_t _cellSnd3ComSetVoice(uint32_t voice, const void *vag_data,
                             uint32_t vag_size, uint32_t sample_rate)
{
    ComVoice *v;

    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_com.max_voice)
        return CELL_SND3_ERROR_VOICENUM;
    if (vag_size > 0 && !vag_data)
        return CELL_SND3_ERROR_PARAM;

    v               = &g_com.voices[voice];
    v->vag_data     = (const uint8_t *)vag_data;
    v->vag_size     = vag_size;
    v->sample_rate  = sample_rate ? sample_rate : COM_OUTPUT_RATE;
    v->block_offset = 0;
    v->loop_offset  = 0;
    v->have_loop    = 0;
    v->hist1        = 0;
    v->hist2        = 0;
    v->phase        = 0;
    v->block_valid  = 0;
    return CELL_OK;
}

int32_t _cellSnd3ComSetADSR(uint32_t voice, uint32_t adsr1, uint32_t adsr2)
{
    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_com.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    configure_adsr(&g_com.voices[voice], adsr1, adsr2);
    return CELL_OK;
}

int32_t _cellSnd3ComSetPitch(uint32_t voice, uint16_t pitch)
{
    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_com.max_voice)
        return CELL_SND3_ERROR_VOICENUM;
    if (pitch > 0x3fffu)
        pitch = 0x3fffu;

    g_com.voices[voice].pitch = pitch;
    return CELL_OK;
}

int32_t _cellSnd3ComSetVolume(uint32_t voice, uint16_t vol_l, uint16_t vol_r)
{
    ComVoice *v;

    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_com.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    v         = &g_com.voices[voice];
    v->vol_fl = vol_l > 0x3fffu ? 0x3fffu : vol_l;
    v->vol_fr = vol_r > 0x3fffu ? 0x3fffu : vol_r;
    v->vol_rl = 0;
    v->vol_rr = 0;
    return CELL_OK;
}

int32_t _cellSnd3ComSetVolumeEx(uint32_t voice, uint16_t vol_fl, uint16_t vol_fr,
                                uint16_t vol_rl, uint16_t vol_rr)
{
    ComVoice *v;

    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_com.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    v         = &g_com.voices[voice];
    v->vol_fl = vol_fl > 0x3fffu ? 0x3fffu : vol_fl;
    v->vol_fr = vol_fr > 0x3fffu ? 0x3fffu : vol_fr;
    v->vol_rl = vol_rl > 0x3fffu ? 0x3fffu : vol_rl;
    v->vol_rr = vol_rr > 0x3fffu ? 0x3fffu : vol_rr;
    return CELL_OK;
}

int32_t _cellSnd3ComSetKeyOn(uint32_t voice)
{
    ComVoice *v;

    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_com.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    v               = &g_com.voices[voice];
    v->block_offset = 0;
    v->loop_offset  = 0;
    v->have_loop    = 0;
    v->hist1        = 0;
    v->hist2        = 0;
    v->phase        = 0;
    v->block_valid  = 0;
    v->env_phase    = ENV_ATTACK;
    v->env_level    = 0;
    v->end_flag     = 0u;
    v->active       = 1;
    return CELL_OK;
}

int32_t _cellSnd3ComSetKeyOff(uint32_t voice)
{
    ComVoice *v;

    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_com.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    v = &g_com.voices[voice];
    if (v->active && v->env_phase != ENV_OFF)
        v->env_phase = ENV_RELEASE;
    return CELL_OK;
}

int32_t _cellSnd3ComSetNoise(uint32_t voice, uint32_t enable, uint32_t clock)
{
    ComVoice *v;

    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_com.max_voice)
        return CELL_SND3_ERROR_VOICENUM;
    if (clock > 63u)
        return CELL_SND3_ERROR_PARAM;

    v               = &g_com.voices[voice];
    v->noise_enable = enable ? 1u : 0u;
    v->noise_clock  = clock;
    return CELL_OK;
}

int32_t _cellSnd3ComGetEnvelope(uint32_t voice, uint16_t *env)
{
    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!env)
        return CELL_SND3_ERROR_PARAM;
    if (!valid_voice(voice))
        return CELL_SND3_ERROR_VOICENUM;

    *env = (uint16_t)g_com.voices[voice].env_level;
    return CELL_OK;
}

int32_t _cellSnd3ComGetEndFlag(uint32_t voice, uint32_t *end_flag)
{
    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!end_flag)
        return CELL_SND3_ERROR_PARAM;
    if (!valid_voice(voice))
        return CELL_SND3_ERROR_VOICENUM;

    *end_flag = g_com.voices[voice].end_flag;
    return CELL_OK;
}

int32_t _cellSnd3ComSetEffectType(uint32_t effect_type, uint32_t delay,
                                  uint32_t feedback)
{
    uint32_t tap;

    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (effect_type > PS3DK_SND3_EFFECT_MAX || delay > 127u || feedback > 127u)
        return CELL_SND3_ERROR_PARAM;

    g_com.effect.type = effect_type;
    if (effect_type == PS3DK_SND3_EFFECT_OFF) {
        g_com.effect.delay_samples = 0;
        g_com.effect.feedback      = 0.0f;
        memset(g_com.effect.ring_l, 0, sizeof(g_com.effect.ring_l));
        memset(g_com.effect.ring_r, 0, sizeof(g_com.effect.ring_r));
        return CELL_OK;
    }

    tap = (delay + 1u) * 16u + effect_type * 32u;
    if (tap >= COM_DELAY_MAX)
        tap = COM_DELAY_MAX - 1u;
    g_com.effect.delay_samples = tap;
    g_com.effect.feedback      = ((float)feedback / 127.0f) * 0.75f;
    return CELL_OK;
}

int32_t _cellSnd3ComSetEffectVolume(int16_t vol_l, int16_t vol_r)
{
    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;

    g_com.effect.vol_fl = (float)vol_l * COM_EFFECT_SCALE;
    g_com.effect.vol_fr = (float)vol_r * COM_EFFECT_SCALE;
    g_com.effect.vol_rl = 0.0f;
    g_com.effect.vol_rr = 0.0f;
    return CELL_OK;
}

int32_t _cellSnd3ComSetEffectVolumeEx(int16_t vol_fl, int16_t vol_fr,
                                      int16_t vol_rl, int16_t vol_rr)
{
    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;

    g_com.effect.vol_fl = (float)vol_fl * COM_EFFECT_SCALE;
    g_com.effect.vol_fr = (float)vol_fr * COM_EFFECT_SCALE;
    g_com.effect.vol_rl = (float)vol_rl * COM_EFFECT_SCALE;
    g_com.effect.vol_rr = (float)vol_rr * COM_EFFECT_SCALE;
    return CELL_OK;
}

int32_t _cellSnd3ComSynth(float *out_l, float *out_r,
                          float *out_rl, float *out_rr, uint32_t samples)
{
    uint32_t i, vi;
    int quad = (out_rl != NULL && out_rr != NULL);

    if (!g_com.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!out_l || !out_r || samples == 0 || samples > g_com.samples_per_tick)
        return CELL_SND3_ERROR_PARAM;
    if ((out_rl == NULL) != (out_rr == NULL))
        return CELL_SND3_ERROR_PARAM;

    for (i = 0; i < samples; ++i) {
        out_l[i] = 0.0f;
        out_r[i] = 0.0f;
        if (quad) {
            out_rl[i] = 0.0f;
            out_rr[i] = 0.0f;
        }
    }

    for (vi = 0; vi < g_com.max_voice; ++vi) {
        ComVoice *v = &g_com.voices[vi];
        uint32_t phase_step;
        float gfl, gfr, grl, grr;

        if (!v->active)
            continue;

        phase_step = (uint32_t)(((uint64_t)v->pitch * v->sample_rate) / COM_OUTPUT_RATE);
        if (phase_step == 0 && v->pitch != 0)
            phase_step = 1u;

        gfl = (float)v->vol_fl * COM_GAIN_SCALE;
        gfr = (float)v->vol_fr * COM_GAIN_SCALE;
        grl = (float)v->vol_rl * COM_GAIN_SCALE;
        grr = (float)v->vol_rr * COM_GAIN_SCALE;

        for (i = 0; i < samples && v->active; ++i) {
            int16_t raw;
            int32_t env;
            float s;

            if (v->noise_enable) {
                raw = step_noise(v);
            } else {
                uint32_t idx;

                if (!v->block_valid) {
                    if (!decode_next_vag_block(v))
                        break;
                }
                idx = v->phase >> 12;
                while (idx >= 28u) {
                    v->phase -= 28u << 12;
                    if (!decode_next_vag_block(v))
                        break;
                    idx = v->phase >> 12;
                }
                if (!v->active)
                    break;
                raw = v->decoded[idx];
                v->phase += phase_step;
            }

            env = step_envelope(v);
            s   = ((float)raw * COM_PCM_SCALE) * ((float)env / (float)COM_ENV_MAX);

            out_l[i] += s * gfl;
            out_r[i] += s * gfr;
            if (quad) {
                out_rl[i] += s * grl;
                out_rr[i] += s * grr;
            }
        }
    }

    if (g_com.effect.type != PS3DK_SND3_EFFECT_OFF && g_com.effect.delay_samples > 0) {
        ComEffect *fx = &g_com.effect;

        for (i = 0; i < samples; ++i) {
            uint32_t rpos = (fx->write_pos + COM_DELAY_MAX - fx->delay_samples)
                            % COM_DELAY_MAX;
            float dl = fx->ring_l[rpos];
            float dr = fx->ring_r[rpos];
            float in_l = out_l[i];
            float in_r = out_r[i];

            fx->ring_l[fx->write_pos] = clamp_f32(in_l + dl * fx->feedback);
            fx->ring_r[fx->write_pos] = clamp_f32(in_r + dr * fx->feedback);
            fx->write_pos = (fx->write_pos + 1u) % COM_DELAY_MAX;

            out_l[i] = clamp_f32(in_l + dl * fx->vol_fl);
            out_r[i] = clamp_f32(in_r + dr * fx->vol_fr);
            if (quad) {
                out_rl[i] = clamp_f32(out_rl[i] + dl * fx->vol_rl);
                out_rr[i] = clamp_f32(out_rr[i] + dr * fx->vol_rr);
            }
        }
    } else {
        for (i = 0; i < samples; ++i) {
            out_l[i] = clamp_f32(out_l[i]);
            out_r[i] = clamp_f32(out_r[i]);
            if (quad) {
                out_rl[i] = clamp_f32(out_rl[i]);
                out_rr[i] = clamp_f32(out_rr[i]);
            }
        }
    }

    return CELL_OK;
}
