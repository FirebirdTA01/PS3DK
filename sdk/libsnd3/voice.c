/* voice.c -- voice allocation, state machine, and live controls (libsnd3).
 *
 * Implements the 34 Batch 2 voice-management entry points over our PPU
 * software synthesizer backend (com.c), HD3 parser (sdhd3.c), and pitch /
 * velocity utilities (util.c).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <cell/snd3.h>
#include "snd3_priv.h"

typedef struct Snd3VoiceSlot {
    uint32_t status;         /* PS3DK_SND3_VOICESTATUS_* */
    uint32_t priority;       /* 0..127 */
    uint32_t group;          /* 0 = none, 1..127 = mutual-exclusion group */
    uint32_t key_on_id;
    uint32_t smf_id;
    uint32_t midi_ch;
    uint32_t note;

    uint16_t base_pitch;     /* 0..0x3fff before pitch bend */
    uint16_t cur_pitch;      /* 0..0x3fff after pitch bend */
    uint32_t bend_lower;     /* 0..24 semitones */
    uint32_t bend_upper;     /* 0..24 semitones */
    int32_t  bend_value;     /* 0..16383, center 8192 */

    uint16_t tone_volume;    /* 0..4096 */
    uint8_t  velocity;       /* 0..127 */
    uint8_t  pan;            /* 0..127 (64 center) */
    uint8_t  pan_ex;         /* 0..127 (64 center) */
    uint8_t  use_pan_ex;     /* 1 once 4ch panEx has been applied */

    uint32_t sustain_hold;   /* 0 or 1 */
    uint16_t env_level;      /* cached 0..0x7fff from backend */
    uint32_t end_flag;       /* cached 0 or 1 from backend */
    uint8_t  backend_active; /* 1 when backend voice is currently sounding */
} Snd3VoiceSlot;

typedef struct Snd3VoiceMgr {
    int           initialized;
    uint32_t      max_voice;
    Snd3VoiceSlot slots[PS3DK_SND3_MAX_VOICES];
} Snd3VoiceMgr;

static Snd3VoiceMgr g_vm;

/* Stealing candidate order from first choice to last. */
static const uint32_t k_steal_order[] = {
    PS3DK_SND3_VOICESTATUS_IDLE,
    PS3DK_SND3_VOICESTATUS_RELEASE,
    PS3DK_SND3_VOICESTATUS_NOTEOFF,
    PS3DK_SND3_VOICESTATUS_SUSTAIN,
    PS3DK_SND3_VOICESTATUS_BUSY,
    PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN,
    PS3DK_SND3_VOICESTATUS_NOTEONSUSTAIN,
    PS3DK_SND3_VOICESTATUS_NOTEON,
    PS3DK_SND3_VOICESTATUS_CONTINUE
};

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24)
         | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)
         |  (uint32_t)p[3];
}

static int32_t read_be_i32(const uint8_t *p)
{
    return (int32_t)read_be32(p);
}

static int is_active_status(uint32_t st)
{
    return st != PS3DK_SND3_VOICESTATUS_RESERVED
        && st != PS3DK_SND3_VOICESTATUS_IDLE;
}

static uint8_t clamp_u7(int32_t v)
{
    if (v < 0)
        return 0u;
    if (v > 127)
        return 127u;
    return (uint8_t)v;
}

static int32_t push_voice_volume_slot(uint32_t voice, const Snd3VoiceSlot *v)
{
    uint32_t vel_gain = _cellSnd3GetExpVel(v->velocity);
    uint32_t base_gain = (vel_gain * (uint32_t)v->tone_volume) >> 12;
    uint32_t left_w, right_w, front_w, rear_w;
    uint16_t fl, fr, rl, rr;

    if (base_gain > 0x3fffu)
        base_gain = 0x3fffu;

    /* Linear pan law: pan 0 -> L=127,R=0; pan 64 -> L=63,R=64; pan 127 -> L=0,R=127. */
    left_w  = 127u - (uint32_t)v->pan;
    right_w = (uint32_t)v->pan;

    if (!v->use_pan_ex) {
        fl = (uint16_t)((base_gain * left_w) / 127u);
        fr = (uint16_t)((base_gain * right_w) / 127u);
        return _cellSnd3ComSetVolume(voice, fl, fr);
    }

    front_w = 127u - (uint32_t)v->pan_ex;
    rear_w  = (uint32_t)v->pan_ex;
    fl = (uint16_t)((base_gain * left_w  * front_w) / (127u * 127u));
    fr = (uint16_t)((base_gain * right_w * front_w) / (127u * 127u));
    rl = (uint16_t)((base_gain * left_w  * rear_w)  / (127u * 127u));
    rr = (uint16_t)((base_gain * right_w * rear_w)  / (127u * 127u));
    return _cellSnd3ComSetVolumeEx(voice, fl, fr, rl, rr);
}

static int32_t check_managed_voice(uint32_t voice)
{
    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;
    if (g_vm.slots[voice].status == PS3DK_SND3_VOICESTATUS_RESERVED)
        return CELL_SND3_ERROR_RESERVEDVOICE;
    return CELL_OK;
}

static int32_t check_backend_ready(void)
{
    uint32_t probe_ef = 0u;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    return _cellSnd3ComGetEndFlag(g_vm.max_voice - 1u, &probe_ef);
}

static int32_t backend_voice_sounding(uint32_t voice, int *sounding_out)
{
    uint32_t ef = 1u;
    int32_t rc = _cellSnd3ComGetEndFlag(voice, &ef);

    if (rc != CELL_OK)
        return rc;
    *sounding_out = (ef == 0u) ? 1 : 0;
    return CELL_OK;
}

int32_t _cellSnd3VoiceInit(uint32_t max_voice)
{
    uint32_t i;

    if (max_voice == 0 || max_voice > PS3DK_SND3_MAX_VOICES)
        return CELL_SND3_ERROR_PARAM;

    memset(&g_vm, 0, sizeof(g_vm));
    g_vm.initialized = 1;
    g_vm.max_voice   = max_voice;
    for (i = 0; i < max_voice; ++i) {
        int sounding = 0;

        g_vm.slots[i].base_pitch  = 0x1000u;
        g_vm.slots[i].cur_pitch   = 0x1000u;
        g_vm.slots[i].bend_value  = 8192;
        g_vm.slots[i].tone_volume = 4096u;
        g_vm.slots[i].velocity    = 127u;
        g_vm.slots[i].pan         = 64u;
        g_vm.slots[i].pan_ex      = 64u;
        if (backend_voice_sounding(i, &sounding) == CELL_OK && sounding) {
            g_vm.slots[i].status         = PS3DK_SND3_VOICESTATUS_BUSY;
            g_vm.slots[i].backend_active = 1u;
            g_vm.slots[i].end_flag       = 0u;
        } else {
            g_vm.slots[i].status         = PS3DK_SND3_VOICESTATUS_IDLE;
            g_vm.slots[i].backend_active = 0u;
            g_vm.slots[i].end_flag       = 1u;
        }
    }
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetReservedVoice(uint32_t voice, uint32_t reserve)
{
    Snd3VoiceSlot *v;
    int sounding = 0;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    v = &g_vm.slots[voice];
    if (reserve != 0u) {
        v->status = PS3DK_SND3_VOICESTATUS_RESERVED;
        v->group  = 0u;
        if (backend_voice_sounding(voice, &sounding) == CELL_OK) {
            v->backend_active = sounding ? 1u : 0u;
            v->end_flag       = sounding ? 0u : 1u;
        }
    } else if (v->status == PS3DK_SND3_VOICESTATUS_RESERVED) {
        if (backend_voice_sounding(voice, &sounding) == CELL_OK && sounding) {
            v->status         = PS3DK_SND3_VOICESTATUS_BUSY;
            v->backend_active = 1u;
            v->end_flag       = 0u;
        } else {
            v->status         = PS3DK_SND3_VOICESTATUS_IDLE;
            v->backend_active = 0u;
            v->end_flag       = 1u;
        }
    }
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetReserveMode(uint32_t voice, uint32_t reserve_mode)
{
    if (reserve_mode > 1u)
        return CELL_SND3_ERROR_PARAM;
    return _cellSnd3VoiceSetReservedVoice(voice, reserve_mode);
}

static void silence_group(uint32_t group)
{
    uint32_t i;

    if (group == 0u)
        return;
    for (i = 0; i < g_vm.max_voice; ++i) {
        Snd3VoiceSlot *v = &g_vm.slots[i];

        if (is_active_status(v->status) && v->group == group)
            (void)_cellSnd3VoiceKeyoff(i);
    }
}

int32_t _cellSnd3VoiceAllocVoice(uint32_t priority, uint32_t group,
                                 uint32_t *voice_out)
{
    uint32_t s, i;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!voice_out || priority > 127u || group > 127u)
        return CELL_SND3_ERROR_PARAM;

    if (group != 0u)
        silence_group(group);

    for (s = 0; s < sizeof(k_steal_order) / sizeof(k_steal_order[0]); ++s) {
        uint32_t want = k_steal_order[s];
        uint32_t best = PS3DK_SND3_MAX_VOICES;
        uint16_t best_env = 0xffffu;

        for (i = 0; i < g_vm.max_voice; ++i) {
            const Snd3VoiceSlot *v = &g_vm.slots[i];

            if (v->status != want)
                continue;
            if (want != PS3DK_SND3_VOICESTATUS_IDLE && v->priority > priority)
                continue;
            if (best == PS3DK_SND3_MAX_VOICES || v->env_level < best_env) {
                best     = i;
                best_env = v->env_level;
            }
        }
        if (best < g_vm.max_voice) {
            *voice_out = best;
            return CELL_OK;
        }
    }
    return CELL_SND3_ERROR_VOICENUM;
}

int32_t _cellSnd3VoiceGetNoteOnCommon(const void *hd3, size_t hd3_size,
                                      const void *bd3, size_t bd3_size,
                                      uint32_t tone_index, uint32_t note,
                                      const CellSnd3KeyOnParam *param,
                                      Ps3dkSnd3VoiceNoteCommon *out)
{
    Ps3dkSnd3VoiceNoteCommon tmp;
    const CellHd3ToneParamCtx *tone = NULL;
    const uint8_t *tbytes;
    uint32_t vag_idx, note_low, note_high, center_note, prio, grp;
    uint32_t bend_lo, bend_hi, pan_raw, pan_ex_raw, fx_sw;
    int32_t tone_vol, center_detune, detune;
    uint16_t base_pitch = 0x1000u, final_pitch = 0x1000u;
    int32_t rc;

    if (!hd3 || !out || note > 127u)
        return CELL_SND3_ERROR_PARAM;

    rc = _cellSnd3Sdhd3GetToneParam(hd3, hd3_size, tone_index, &tone);
    if (rc != CELL_OK)
        return rc;

    tbytes        = (const uint8_t *)tone;
    vag_idx       = read_be32(tbytes + 0);
    prio          = read_be32(tbytes + 4);
    grp           = read_be32(tbytes + 8);
    note_low      = read_be32(tbytes + 16);
    note_high     = read_be32(tbytes + 20);
    tone_vol      = read_be_i32(tbytes + 32);
    pan_raw       = read_be32(tbytes + 36);
    fx_sw         = read_be32(tbytes + 40);
    center_note   = read_be32(tbytes + 48);
    center_detune = read_be_i32(tbytes + 52);
    detune        = read_be_i32(tbytes + 56);
    bend_lo       = read_be32(tbytes + 64);
    bend_hi       = read_be32(tbytes + 68);
    pan_ex_raw    = read_be32(tbytes + 96);

    if (note < note_low || note > note_high)
        return CELL_SND3_ERROR_PARAM;

    memset(&tmp, 0, sizeof(tmp));
    if (vag_idx == TONE_NOISE) {
        tmp.is_noise    = 1u;
        tmp.sample_rate = 48000u;
    } else {
        const CellHd3VagParamCtx *vag = NULL;
        const uint8_t *vbytes;
        uint32_t voff, vfs, vsize;

        if (!bd3)
            return CELL_SND3_ERROR_PARAM;
        rc = _cellSnd3Sdhd3GetVagParam(hd3, hd3_size, vag_idx, &vag);
        if (rc != CELL_OK)
            return rc;
        vbytes = (const uint8_t *)vag;
        voff   = read_be32(vbytes + 0);
        vfs    = read_be32(vbytes + 4);
        vsize  = read_be32(vbytes + 8);
        if ((uint64_t)voff > (uint64_t)bd3_size
            || (uint64_t)vsize > (uint64_t)bd3_size - (uint64_t)voff)
            return CELL_SND3_ERROR_FORMAT;
        tmp.vag_data    = (const uint8_t *)bd3 + voff;
        tmp.vag_size    = vsize;
        tmp.sample_rate = vfs ? vfs : 48000u;
    }

    /* Convert detune in cents (clamped to -99..99) to 128-fine-units-per-semitone. */
    {
        int32_t c_cents = center_detune < -99 ? -99 : (center_detune > 99 ? 99 : center_detune);
        int32_t d_cents = detune < -99 ? -99 : (detune > 99 ? 99 : detune);
        int32_t c_fine  = (c_cents * 128) / 100;
        int32_t n_fine  = (d_cents * 128) / 100;
        uint16_t cn = center_note <= 127u ? (uint16_t)center_note : 60u;
        uint16_t cf = c_fine < 0 ? 0u : (c_fine > 127 ? 127u : (uint16_t)c_fine);

        if (c_fine < 0)
            n_fine -= c_fine;
        rc = _cellSnd3N2pNote2Pitch(cn, cf, (uint16_t)note, (int16_t)n_fine,
                                    &base_pitch);
        if (rc != CELL_OK)
            base_pitch = 0x1000u;
    }

    final_pitch = base_pitch;
    if (param && param->addPitch != 0)
        (void)_cellSnd3CalcAddPitch(base_pitch, param->addPitch, &final_pitch);

    if (tone_vol < 0)
        tone_vol = 0;
    if (tone_vol > 4096)
        tone_vol = 4096;
    if (pan_raw > 127u)
        pan_raw = 127u;
    if (pan_ex_raw > 127u)
        pan_ex_raw = 127u;
    if (bend_lo > 24u)
        bend_lo = 24u;
    if (bend_hi > 24u)
        bend_hi = 24u;

    tmp.priority      = prio > 127u ? 127u : prio;
    tmp.group         = grp > 127u ? 127u : grp;
    tmp.adsr1         = read_be32(tbytes + 80);
    tmp.adsr2         = read_be32(tbytes + 84);
    tmp.bend_lower    = bend_lo;
    tmp.bend_upper    = bend_hi;
    tmp.pitch         = final_pitch;
    tmp.tone_volume   = (uint16_t)tone_vol;
    tmp.velocity      = param ? clamp_u7((int32_t)param->vel) : 127u;
    tmp.pan           = param ? clamp_u7((int32_t)pan_raw + (int32_t)param->pan - 64)
                              : (uint8_t)pan_raw;
    tmp.pan_ex        = param ? clamp_u7((int32_t)pan_ex_raw + (int32_t)param->panEx - 64)
                              : (uint8_t)pan_ex_raw;
    tmp.effect_switch = fx_sw ? 1u : 0u;
    *out = tmp;
    return CELL_OK;
}

int32_t _cellSnd3VoiceNoteOnByTone(uint32_t voice,
                                   const void *hd3, size_t hd3_size,
                                   const void *bd3, size_t bd3_size,
                                   uint32_t tone_index, uint32_t note,
                                   uint32_t key_on_id,
                                   const CellSnd3KeyOnParam *param)
{
    Ps3dkSnd3VoiceNoteCommon common;
    Snd3VoiceSlot next;
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;

    rc = _cellSnd3VoiceGetNoteOnCommon(hd3, hd3_size, bd3, bd3_size,
                                       tone_index, note, param, &common);
    if (rc != CELL_OK)
        return rc;

    next = g_vm.slots[voice];
    if (next.status == PS3DK_SND3_VOICESTATUS_IDLE)
        next.status = PS3DK_SND3_VOICESTATUS_NOTEON;
    else
        next.status = PS3DK_SND3_VOICESTATUS_CONTINUE;

    next.priority    = common.priority;
    next.group       = common.group;
    next.key_on_id   = key_on_id;
    next.smf_id      = 0u;
    next.midi_ch     = 0u;
    next.note        = note;
    next.base_pitch  = common.pitch;
    next.cur_pitch   = common.pitch;
    next.bend_lower  = common.bend_lower;
    next.bend_upper  = common.bend_upper;
    next.bend_value  = 8192;
    next.tone_volume = common.tone_volume;
    next.velocity    = common.velocity;
    next.pan         = common.pan;
    next.pan_ex      = common.pan_ex;
    next.use_pan_ex  = 0u;
    next.end_flag    = 0u;

    /* Configure the backend before committing voice state or silencing the
     * group so backend failures (e.g. uninitialized/exited backend or voice
     * count mismatch) never leave phantom active voices behind. */
    if (common.is_noise) {
        rc = _cellSnd3ComSetNoise(voice, 1u, 16u);
    } else {
        rc = _cellSnd3ComSetNoise(voice, 0u, 0u);
        if (rc == CELL_OK)
            rc = _cellSnd3ComSetVoice(voice, common.vag_data, common.vag_size,
                                      common.sample_rate);
    }
    if (rc == CELL_OK)
        rc = _cellSnd3ComSetADSR(voice, common.adsr1, common.adsr2);
    if (rc == CELL_OK)
        rc = _cellSnd3ComSetPitch(voice, common.pitch);
    if (rc == CELL_OK)
        rc = push_voice_volume_slot(voice, &next);
    if (rc != CELL_OK)
        return rc;

    /* Enforce mutual-exclusion group before activating this voice. */
    if (common.group != 0u)
        silence_group(common.group);

    g_vm.slots[voice] = next;
    return CELL_OK;
}

int32_t _cellSnd3VoiceKeyOnByTone(uint32_t voice,
                                  const void *hd3, size_t hd3_size,
                                  const void *bd3, size_t bd3_size,
                                  uint32_t tone_index, uint32_t key_on_id,
                                  const CellSnd3KeyOnParam *param)
{
    const CellHd3ToneParamCtx *tone = NULL;
    uint32_t center_note;
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;
    rc = _cellSnd3Sdhd3GetToneParam(hd3, hd3_size, tone_index, &tone);
    if (rc != CELL_OK)
        return rc;

    center_note = read_be32((const uint8_t *)tone + 48);
    if (center_note > 127u)
        center_note = 60u;
    return _cellSnd3VoiceNoteOnByTone(voice, hd3, hd3_size, bd3, bd3_size,
                                      tone_index, center_note,
                                      key_on_id, param);
}

int32_t _cellSnd3VoiceNoteOn(const void *hd3, size_t hd3_size,
                             const void *bd3, size_t bd3_size,
                             uint32_t program, uint32_t note,
                             uint32_t key_on_id, uint32_t smf_id,
                             uint32_t midi_ch,
                             const CellSnd3KeyOnParam *param,
                             uint32_t *voice_out)
{
    const CellHd3ProgramParamCtx *pg = NULL;
    const uint8_t *pbytes;
    uint32_t count, i, first_voice = PS3DK_SND3_MAX_VOICES, triggered = 0u;
    int32_t rc, last_err = CELL_OK;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!hd3 || note > 127u || midi_ch >= 16u)
        return CELL_SND3_ERROR_PARAM;

    /* Detect uninitialized/exited backend or manager/backend voice-count
     * mismatch before any voice allocation or slot mutation. */
    rc = check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    rc = _cellSnd3Sdhd3GetProgramParam(hd3, hd3_size, program, &pg);
    if (rc != CELL_OK)
        return rc;

    pbytes = (const uint8_t *)pg;
    count  = read_be32(pbytes + 0);
    for (i = 0; i < count; ++i) {
        uint32_t tone_idx = read_be32(pbytes + 16u + i * 4u);
        Ps3dkSnd3VoiceNoteCommon common;
        uint32_t voice = 0;

        if (_cellSnd3VoiceGetNoteOnCommon(hd3, hd3_size, bd3, bd3_size,
                                          tone_idx, note, param, &common)
            != CELL_OK)
            continue;
        rc = _cellSnd3VoiceAllocVoice(common.priority, common.group, &voice);
        if (rc != CELL_OK) {
            last_err = rc;
            continue;
        }
        rc = _cellSnd3VoiceNoteOnByTone(voice, hd3, hd3_size, bd3, bd3_size,
                                        tone_idx, note, key_on_id, param);
        if (rc != CELL_OK) {
            /* Never turn a backend error on a later tone into overall success;
             * leave *voice_out untouched. */
            return rc;
        }

        g_vm.slots[voice].smf_id  = smf_id;
        g_vm.slots[voice].midi_ch = midi_ch;
        if (triggered == 0u)
            first_voice = voice;
        ++triggered;
    }

    if (triggered == 0u)
        return last_err != CELL_OK ? last_err : CELL_SND3_ERROR_VOICENUM;
    if (voice_out)
        *voice_out = first_voice;
    return CELL_OK;
}

int32_t _cellSnd3VoiceKeyoff(uint32_t voice)
{
    Snd3VoiceSlot *v;
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;

    v = &g_vm.slots[voice];
    switch (v->status) {
    case PS3DK_SND3_VOICESTATUS_NOTEON:
    case PS3DK_SND3_VOICESTATUS_CONTINUE:
        v->status = v->sustain_hold ? PS3DK_SND3_VOICESTATUS_NOTEONSUSTAIN
                                    : PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN;
        break;
    case PS3DK_SND3_VOICESTATUS_NOTEONSUSTAIN:
        if (!v->sustain_hold)
            v->status = PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN;
        break;
    case PS3DK_SND3_VOICESTATUS_BUSY:
        v->status = v->sustain_hold ? PS3DK_SND3_VOICESTATUS_SUSTAIN
                                    : PS3DK_SND3_VOICESTATUS_NOTEOFF;
        break;
    case PS3DK_SND3_VOICESTATUS_SUSTAIN:
        if (!v->sustain_hold)
            v->status = PS3DK_SND3_VOICESTATUS_NOTEOFF;
        break;
    default:
        break;
    }
    return CELL_OK;
}

int32_t _cellSnd3VoiceNoteOff(uint32_t smf_id, uint32_t midi_ch, uint32_t note)
{
    uint32_t i;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (midi_ch >= 16u || note > 127u)
        return CELL_SND3_ERROR_PARAM;

    for (i = 0; i < g_vm.max_voice; ++i) {
        const Snd3VoiceSlot *v = &g_vm.slots[i];

        if (is_active_status(v->status) && v->smf_id == smf_id
            && v->midi_ch == midi_ch && v->note == note)
            (void)_cellSnd3VoiceKeyoff(i);
    }
    return CELL_OK;
}

int32_t _cellSnd3VoiceAllKeyOff(void)
{
    uint32_t i;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;

    for (i = 0; i < g_vm.max_voice; ++i) {
        if (is_active_status(g_vm.slots[i].status)) {
            g_vm.slots[i].sustain_hold = 0u;
            (void)_cellSnd3VoiceKeyoff(i);
        }
    }
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetPitch(uint32_t voice, uint16_t pitch)
{
    int32_t rc;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;
    if (pitch > 0x3fffu)
        pitch = 0x3fffu;

    rc = _cellSnd3ComSetPitch(voice, pitch);
    if (rc != CELL_OK)
        return rc;
    g_vm.slots[voice].base_pitch = pitch;
    g_vm.slots[voice].cur_pitch  = pitch;
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetVoicePitch(uint32_t voice, uint16_t pitch)
{
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;
    return _cellSnd3VoiceSetPitch(voice, pitch);
}

int32_t _cellSnd3VoiceSetPitchBend(uint32_t voice, int32_t bend)
{
    Snd3VoiceSlot *v;
    int32_t rc = check_managed_voice(voice);
    int32_t centered, range_semi, fine_delta;
    uint16_t note_ref = 60u, fine_ref = 0u, new_pitch = 0u;

    if (rc != CELL_OK)
        return rc;
    if (bend < 0 || bend > 16383)
        return CELL_SND3_ERROR_PARAM;

    v = &g_vm.slots[voice];
    centered = bend - 8192;
    range_semi = centered >= 0 ? (int32_t)(v->bend_upper ? v->bend_upper : 2u)
                               : (int32_t)(v->bend_lower ? v->bend_lower : 2u);
    if (range_semi > 24)
        range_semi = 24;
    fine_delta = (int32_t)(((int64_t)centered * (int64_t)range_semi * 128) / 8192);

    /* Compute bent pitch relative to base_pitch using our note/pitch tables. */
    if (_cellSnd3N2pPitch2Note(60u, 0u, v->base_pitch ? v->base_pitch : 0x1000u,
                               &note_ref, &fine_ref) == CELL_OK) {
        int32_t total_fine = (int32_t)fine_ref + fine_delta;
        int32_t n = (int32_t)note_ref;

        while (total_fine >= 128) {
            total_fine -= 128;
            ++n;
        }
        while (total_fine < 0) {
            total_fine += 128;
            --n;
        }
        if (n < 0) {
            n = 0;
            total_fine = 0;
        }
        if (n > 127) {
            n = 127;
            total_fine = 127;
        }
        if (_cellSnd3N2pNote2Pitch(60u, 0u, (uint16_t)n, (int16_t)total_fine,
                                   &new_pitch) == CELL_OK) {
            rc = _cellSnd3ComSetPitch(voice, new_pitch);
            if (rc != CELL_OK)
                return rc;
            v->bend_value = bend;
            v->cur_pitch  = new_pitch;
            return CELL_OK;
        }
    }
    v->bend_value = bend;
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetVelocity(uint32_t voice, uint8_t vel)
{
    Snd3VoiceSlot next;
    int32_t rc;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    next = g_vm.slots[voice];
    next.velocity = vel > 127u ? 127u : vel;
    rc = push_voice_volume_slot(voice, &next);
    if (rc != CELL_OK)
        return rc;
    g_vm.slots[voice] = next;
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetVoiceVelocity(uint32_t voice, uint8_t vel)
{
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;
    return _cellSnd3VoiceSetVelocity(voice, vel);
}

int32_t _cellSnd3VoiceSetPan(uint32_t voice, uint8_t pan)
{
    Snd3VoiceSlot next;
    int32_t rc;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    next = g_vm.slots[voice];
    next.pan = pan > 127u ? 127u : pan;
    rc = push_voice_volume_slot(voice, &next);
    if (rc != CELL_OK)
        return rc;
    g_vm.slots[voice] = next;
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetPanpot(uint32_t voice, uint8_t pan)
{
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;
    return _cellSnd3VoiceSetPan(voice, pan);
}

int32_t _cellSnd3VoiceSetPanEx(uint32_t voice, uint8_t pan_ex)
{
    Snd3VoiceSlot next;
    int32_t rc;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    next = g_vm.slots[voice];
    next.pan_ex     = pan_ex > 127u ? 127u : pan_ex;
    next.use_pan_ex = 1u;
    rc = push_voice_volume_slot(voice, &next);
    if (rc != CELL_OK)
        return rc;
    g_vm.slots[voice] = next;
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetPanpotEx(uint32_t voice, uint8_t pan_ex)
{
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;
    return _cellSnd3VoiceSetPanEx(voice, pan_ex);
}

int32_t _cellSnd3VoiceSetSustain(uint32_t voice, uint32_t hold)
{
    Snd3VoiceSlot *v;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;
    if (hold > 1u)
        return CELL_SND3_ERROR_PARAM;

    v = &g_vm.slots[voice];
    v->sustain_hold = hold;
    if (hold == 0u) {
        if (v->status == PS3DK_SND3_VOICESTATUS_SUSTAIN)
            v->status = PS3DK_SND3_VOICESTATUS_NOTEOFF;
        else if (v->status == PS3DK_SND3_VOICESTATUS_NOTEONSUSTAIN)
            v->status = PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN;
    }
    return CELL_OK;
}

int32_t _cellSnd3VoiceSetSustainHold(uint32_t voice, uint32_t hold)
{
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;
    return _cellSnd3VoiceSetSustain(voice, hold);
}

int32_t _cellSnd3VoiceRefresh(void)
{
    uint32_t i;
    int32_t rc, first_err = CELL_OK;

    /* Verify backend is initialized and covers every managed voice. */
    rc = check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < g_vm.max_voice; ++i) {
        Snd3VoiceSlot *v = &g_vm.slots[i];

        switch (v->status) {
        case PS3DK_SND3_VOICESTATUS_NOTEON:
        case PS3DK_SND3_VOICESTATUS_CONTINUE:
            rc = _cellSnd3ComSetKeyOn(i);
            if (rc != CELL_OK) {
                if (first_err == CELL_OK)
                    first_err = rc;
                break;
            }
            v->status         = PS3DK_SND3_VOICESTATUS_BUSY;
            v->backend_active = 1u;
            v->end_flag       = 0u;
            break;
        case PS3DK_SND3_VOICESTATUS_NOTEONSUSTAIN:
            rc = _cellSnd3ComSetKeyOn(i);
            if (rc != CELL_OK) {
                if (first_err == CELL_OK)
                    first_err = rc;
                break;
            }
            v->status         = PS3DK_SND3_VOICESTATUS_SUSTAIN;
            v->backend_active = 1u;
            v->end_flag       = 0u;
            break;
        case PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN:
        {
            int sounding = 0;

            rc = backend_voice_sounding(i, &sounding);
            if (rc != CELL_OK) {
                if (first_err == CELL_OK)
                    first_err = rc;
                break;
            }
            if (sounding || v->backend_active) {
                /* Cancelled retrigger of a voice currently sounding in the
                 * backend: key-off the live backend voice into RELEASE. */
                rc = _cellSnd3ComSetKeyOff(i);
                if (rc != CELL_OK) {
                    if (first_err == CELL_OK)
                        first_err = rc;
                    break;
                }
                v->status         = PS3DK_SND3_VOICESTATUS_RELEASE;
                v->backend_active = 1u;
            } else {
                /* Cancelled first note before ever starting in the backend. */
                v->status         = PS3DK_SND3_VOICESTATUS_IDLE;
                v->group          = 0u;
                v->env_level      = 0u;
                v->end_flag       = 1u;
                v->backend_active = 0u;
            }
            break;
        }
        case PS3DK_SND3_VOICESTATUS_NOTEOFF:
            rc = _cellSnd3ComSetKeyOff(i);
            if (rc != CELL_OK) {
                if (first_err == CELL_OK)
                    first_err = rc;
                break;
            }
            v->status = PS3DK_SND3_VOICESTATUS_RELEASE;
            break;
        default:
            break;
        }
    }
    return first_err;
}

int32_t _cellSnd3VoiceRefreshEnv(void)
{
    uint32_t i;
    int32_t rc, first_err = CELL_OK;

    rc = check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < g_vm.max_voice; ++i) {
        Snd3VoiceSlot *v = &g_vm.slots[i];
        uint16_t env = 0u;
        uint32_t ef  = 0u;
        int32_t rc_env, rc_ef;

        if (v->status == PS3DK_SND3_VOICESTATUS_RESERVED)
            continue;
        rc_env = _cellSnd3ComGetEnvelope(i, &env);
        if (rc_env == CELL_OK)
            v->env_level = env;
        else if (first_err == CELL_OK)
            first_err = rc_env;

        rc_ef = _cellSnd3ComGetEndFlag(i, &ef);
        if (rc_ef != CELL_OK) {
            if (first_err == CELL_OK)
                first_err = rc_ef;
            continue;
        }
        v->end_flag = ef;
        if (ef != 0u) {
            v->backend_active = 0u;
            if (v->status == PS3DK_SND3_VOICESTATUS_BUSY
                || v->status == PS3DK_SND3_VOICESTATUS_RELEASE
                || v->status == PS3DK_SND3_VOICESTATUS_SUSTAIN) {
                v->status = PS3DK_SND3_VOICESTATUS_IDLE;
                v->group  = 0u;
            }
        }
    }
    return first_err;
}

int32_t _cellSnd3VoiceGetStatus(uint32_t voice, uint32_t *status_out)
{
    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!status_out)
        return CELL_SND3_ERROR_PARAM;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    *status_out = g_vm.slots[voice].status;
    return CELL_OK;
}

int32_t _cellSnd3VoiceGetVoiceStatus(uint32_t voice)
{
    uint32_t st = 0u;
    int32_t rc = _cellSnd3VoiceGetStatus(voice, &st);

    if (rc != CELL_OK)
        return rc;
    return (int32_t)st;
}

int32_t _cellSnd3VoiceGetEnvelope(uint32_t voice, uint16_t *env_out)
{
    uint16_t env = 0u;
    int32_t rc;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!env_out)
        return CELL_SND3_ERROR_PARAM;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    rc = _cellSnd3ComGetEnvelope(voice, &env);
    if (rc != CELL_OK)
        return rc;
    g_vm.slots[voice].env_level = env;
    *env_out = env;
    return CELL_OK;
}

int32_t _cellSnd3VoiceGetEndFlag(uint32_t voice, uint32_t *end_flag_out)
{
    uint32_t ef = 0u;
    int32_t rc;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!end_flag_out)
        return CELL_SND3_ERROR_PARAM;
    if (voice >= g_vm.max_voice)
        return CELL_SND3_ERROR_VOICENUM;

    rc = _cellSnd3ComGetEndFlag(voice, &ef);
    if (rc != CELL_OK)
        return rc;
    g_vm.slots[voice].end_flag = ef;
    *end_flag_out = ef;
    return CELL_OK;
}

int32_t cellSnd3VoiceGetEndFlag(uint32_t voice)
{
    uint32_t ef = 0u;
    int32_t rc = _cellSnd3VoiceGetEndFlag(voice, &ef);

    if (rc != CELL_OK)
        return rc;
    return (int32_t)ef;
}

int32_t _cellSnd3VoiceGetVoiceByID(uint32_t key_on_id, uint32_t *voices_out,
                                   uint32_t max_out, uint32_t *count_out)
{
    uint32_t i, n = 0u;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!count_out || (max_out > 0u && !voices_out))
        return CELL_SND3_ERROR_PARAM;

    for (i = 0; i < g_vm.max_voice; ++i) {
        if (is_active_status(g_vm.slots[i].status)
            && g_vm.slots[i].key_on_id == key_on_id) {
            if (n < max_out)
                voices_out[n] = i;
            ++n;
        }
    }
    *count_out = n;
    return CELL_OK;
}

int32_t _cellSnd3VoiceGetVoiceByGroup(uint32_t group, uint32_t *voices_out,
                                      uint32_t max_out, uint32_t *count_out)
{
    uint32_t i, n = 0u;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!count_out || group == 0u || group > 127u
        || (max_out > 0u && !voices_out))
        return CELL_SND3_ERROR_PARAM;

    for (i = 0; i < g_vm.max_voice; ++i) {
        if (is_active_status(g_vm.slots[i].status)
            && g_vm.slots[i].group == group) {
            if (n < max_out)
                voices_out[n] = i;
            ++n;
        }
    }
    *count_out = n;
    return CELL_OK;
}

int32_t _cellSnd3VoiceGetVoiceByMidi(uint32_t midi_ch, uint32_t note,
                                     uint32_t *voices_out, uint32_t max_out,
                                     uint32_t *count_out)
{
    uint32_t i, n = 0u;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!count_out || midi_ch >= 16u || note > 127u
        || (max_out > 0u && !voices_out))
        return CELL_SND3_ERROR_PARAM;

    for (i = 0; i < g_vm.max_voice; ++i) {
        if (is_active_status(g_vm.slots[i].status)
            && g_vm.slots[i].midi_ch == midi_ch
            && g_vm.slots[i].note == note) {
            if (n < max_out)
                voices_out[n] = i;
            ++n;
        }
    }
    *count_out = n;
    return CELL_OK;
}

int32_t _cellSnd3VoiceGetVoiceByChannel(uint32_t midi_ch, uint32_t *voices_out,
                                        uint32_t max_out, uint32_t *count_out)
{
    uint32_t i, n = 0u;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!count_out || midi_ch >= 16u || (max_out > 0u && !voices_out))
        return CELL_SND3_ERROR_PARAM;

    for (i = 0; i < g_vm.max_voice; ++i) {
        if (is_active_status(g_vm.slots[i].status)
            && g_vm.slots[i].midi_ch == midi_ch) {
            if (n < max_out)
                voices_out[n] = i;
            ++n;
        }
    }
    *count_out = n;
    return CELL_OK;
}

int32_t ps3dk_snd3_voice_set_channel(uint32_t voice, uint32_t smf_id,
                                     uint32_t midi_ch)
{
    int32_t rc = check_managed_voice(voice);

    if (rc != CELL_OK)
        return rc;
    if (midi_ch >= 16u)
        return CELL_SND3_ERROR_PARAM;

    g_vm.slots[voice].smf_id  = smf_id;
    g_vm.slots[voice].midi_ch = midi_ch;
    return CELL_OK;
}

int32_t _cellSnd3VoiceGetVoiceByChannel2(uint32_t smf_id, uint32_t midi_ch,
                                         uint32_t *voices_out, uint32_t max_out,
                                         uint32_t *count_out)
{
    uint32_t i, n = 0u;

    if (!g_vm.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!count_out || midi_ch >= 16u || (max_out > 0u && !voices_out))
        return CELL_SND3_ERROR_PARAM;

    for (i = 0; i < g_vm.max_voice; ++i) {
        if (is_active_status(g_vm.slots[i].status)
            && g_vm.slots[i].smf_id == smf_id
            && g_vm.slots[i].midi_ch == midi_ch) {
            if (n < max_out)
                voices_out[n] = i;
            ++n;
        }
    }
    *count_out = n;
    return CELL_OK;
}
