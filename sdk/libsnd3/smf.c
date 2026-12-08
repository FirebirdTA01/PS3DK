/* smf.c -- Standard MIDI File (Format 0 & 1) sequencer core engine.
 *
 * Implements Batch 4 (26 symbols: 25 internal _cellSnd3Smf* core sequencer
 * functions plus undocumented cellSnd3SMFSetPlayPitch) on top of our voice
 * manager (voice.c), HD3 bank manager (core.c), and PPU software synthesizer
 * (com.c).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <cell/snd3.h>
#include "snd3_priv.h"

#define SMF_DEFAULT_TEMPO_US    500000u /* 120 BPM */
#define SMF_MIN_TEMPO_US        1u
#define SMF_MAX_TEMPO_US        0x00ffffffu
#define SMF_OFFSET_CLAMP        0x01000000LL
#define SMF_MAX_EVENTS_PER_TICK 4096u
#define SMF_MAX_LOOPS_PER_TICK  4u
#define SMF_TAG_BASE            0x534d0000u
#define SMF_KEYON_BASE          0x534d0000u

typedef struct SmfTrackState {
    size_t   start;
    size_t   end;
    size_t   pos;
    uint32_t wait_ticks;
    uint8_t  running_status;
    uint8_t  ended;
} SmfTrackState;

typedef struct SmfSlot {
    int            in_use;
    uint64_t       generation;
    uint32_t       smf_tag;
    const uint8_t *data;
    size_t         size;
    uint32_t       hd3_id;
    uint64_t       hd3_gen;
    uint16_t       format;
    uint16_t       num_tracks;
    uint16_t       tpqn;
    uint32_t       status;
    uint32_t       play_mode;
    uint32_t       play_count;
    uint32_t       loops_remaining;
    uint32_t       base_tempo_us;
    int64_t        tempo_offset;
    uint64_t       carry_units; /* fractional time in 1 / (3 * tpqn) us */
    int32_t        play_pitch;
    uint8_t        play_vel;
    uint8_t        play_pan;
    uint8_t        play_pan_ex;
    uint16_t       mute_mask;   /* bit ch == 1 => channel muted */
    uint8_t        ch_program[16];
    uint8_t        ch_vol[16];
    uint8_t        ch_expr[16];
    uint8_t        ch_pan[16];
    uint8_t        ch_sustain[16];
    int32_t        ch_bend[16];
    SmfTrackState  tracks[PS3DK_SND3_SMF_MAX_TRACKS];
} SmfSlot;

typedef struct SmfManager {
    int      initialized;
    SmfSlot  slots[PS3DK_SND3_MAX_SMFS];
    uint8_t  voice_note_vel[PS3DK_SND3_MAX_VOICES];
    uint16_t voice_base_pitch[PS3DK_SND3_MAX_VOICES];
    uint8_t  voice_tone_pan[PS3DK_SND3_MAX_VOICES];
    uint8_t  voice_tone_pan_ex[PS3DK_SND3_MAX_VOICES];
} SmfManager;

static SmfManager g_smf;

/* Bound-slot generations.  Outside g_smf on purpose: _cellSnd3SmfInit and
 * the core's reset clear g_smf while the core request queue may still hold
 * commands tagged with older generations, so the counter must never restart
 * or a replacement bound into the same slot would match a stale command. */
static uint64_t g_smf_next_gen;

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static uint8_t clamp_u7_i32(int32_t v)
{
    if (v < 0)
        return 0u;
    if (v > 127)
        return 127u;
    return (uint8_t)v;
}

static uint16_t clamp_pitch_i64(int64_t p)
{
    if (p < 1)
        return 1u;
    if (p > 0x3fff)
        return 0x3fffu;
    return (uint16_t)p;
}

static uint32_t effective_tempo_us(const SmfSlot *s)
{
    int64_t t = (int64_t)s->base_tempo_us + s->tempo_offset;

    if (t < (int64_t)SMF_MIN_TEMPO_US)
        return SMF_MIN_TEMPO_US;
    if (t > (int64_t)SMF_MAX_TEMPO_US)
        return SMF_MAX_TEMPO_US;
    return (uint32_t)t;
}

static uint32_t smf_channel_keyon_id(uint32_t smf_id, uint32_t midi_ch)
{
    return SMF_KEYON_BASE | ((smf_id & 0x7fu) << 4) | (midi_ch & 0x0fu);
}

static uint8_t compute_eff_vel(uint8_t note_vel, uint8_t ch_vol,
                               uint8_t ch_expr, uint8_t play_vel)
{
    uint32_t num = (uint32_t)note_vel * (uint32_t)ch_vol
                 * (uint32_t)ch_expr  * (uint32_t)play_vel;
    uint32_t den = 127u * 127u * 127u;
    uint32_t out = num / den;

    if (out > 127u)
        out = 127u;
    return (uint8_t)out;
}

static int32_t check_smf_slot(uint32_t smf_id, SmfSlot **out)
{
    if (!g_smf.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (smf_id >= PS3DK_SND3_MAX_SMFS || !g_smf.slots[smf_id].in_use)
        return CELL_SND3_ERROR_SMFID;
    *out = &g_smf.slots[smf_id];
    return CELL_OK;
}

static int is_hard_backend_error(int32_t rc)
{
    return rc == CELL_SND3_ERROR_NOTINIT
        || rc == CELL_SND3_ERROR_VOICENUM
        || rc == CELL_SND3_ERROR_SYNTH;
}

static int32_t read_vlq(const uint8_t *data, size_t end, size_t *pos,
                        uint32_t *val_out)
{
    uint32_t v = 0u;
    uint32_t i;

    for (i = 0; i < 4u; ++i) {
        uint8_t b;
        if (*pos >= end)
            return CELL_SND3_ERROR_SMF;
        b = data[(*pos)++];
        v = (v << 7) | (uint32_t)(b & 0x7fu);
        if ((b & 0x80u) == 0u) {
            *val_out = v;
            return CELL_OK;
        }
    }
    return CELL_SND3_ERROR_SMF;
}

static int32_t read_tone_base_pan(const void *hd3, size_t hd3_size,
                                  uint32_t tone_index,
                                  uint8_t *pan_out, uint8_t *pan_ex_out)
{
    const CellHd3ToneParamCtx *tone = NULL;
    const uint8_t *tb;
    uint32_t raw_pan, raw_pan_ex;
    int32_t rc = _cellSnd3Sdhd3GetToneParam(hd3, hd3_size, tone_index, &tone);

    if (rc != CELL_OK)
        return rc;
    tb = (const uint8_t *)tone;
    raw_pan    = read_be32(tb + 36);
    raw_pan_ex = read_be32(tb + 96);
    *pan_out    = raw_pan > 127u ? 127u : (uint8_t)raw_pan;
    *pan_ex_out = raw_pan_ex > 127u ? 127u : (uint8_t)raw_pan_ex;
    return CELL_OK;
}

/* Forcibly clear sustain hold and key off all active voices owned by one
 * (smf_id, ch) pair.  Returns first hard backend error if any. */
static int32_t release_smf_channel_voices(const SmfSlot *s, uint32_t ch)
{
    uint32_t voices[PS3DK_SND3_MAX_VOICES];
    uint32_t cnt = 0u, i;
    int32_t rc, first_err = CELL_OK;

    rc = _cellSnd3VoiceGetVoiceByChannel2(s->smf_tag, ch, voices,
                                          PS3DK_SND3_MAX_VOICES, &cnt);
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < cnt; ++i) {
        rc = _cellSnd3VoiceSetSustainHold(voices[i], PS3DK_SND3_OFF);
        if (rc != CELL_OK && first_err == CELL_OK)
            first_err = rc;
        rc = _cellSnd3VoiceKeyoff(voices[i]);
        if (rc != CELL_OK && first_err == CELL_OK)
            first_err = rc;
    }
    return first_err;
}

static int32_t release_smf_all_voices(const SmfSlot *s)
{
    uint32_t ch;
    int32_t first_err = CELL_OK;

    for (ch = 0; ch < 16u; ++ch) {
        int32_t rc = release_smf_channel_voices(s, ch);
        if (rc != CELL_OK && first_err == CELL_OK)
            first_err = rc;
    }
    return first_err;
}

static void reset_channels(SmfSlot *s)
{
    uint32_t ch;

    for (ch = 0; ch < 16u; ++ch) {
        s->ch_program[ch] = 0u;
        s->ch_vol[ch]     = 127u;
        s->ch_expr[ch]    = 127u;
        s->ch_pan[ch]     = 64u;
        s->ch_sustain[ch] = PS3DK_SND3_OFF;
        s->ch_bend[ch]    = 8192;
    }
}

static int32_t rewind_tracks(SmfSlot *s)
{
    uint32_t t;

    s->base_tempo_us = SMF_DEFAULT_TEMPO_US;
    s->carry_units   = 0u;
    reset_channels(s);

    for (t = 0; t < s->num_tracks; ++t) {
        SmfTrackState *tr = &s->tracks[t];
        tr->pos            = tr->start;
        tr->running_status = 0u;
        tr->wait_ticks     = 0u;
        tr->ended          = 0u;
        if (tr->pos >= tr->end) {
            tr->ended = 1u;
        } else {
            int32_t rc = read_vlq(s->data, tr->end, &tr->pos, &tr->wait_ticks);
            if (rc != CELL_OK)
                return rc;
        }
    }
    return CELL_OK;
}

static int32_t parse_smf_container(const uint8_t *data, size_t size,
                                   SmfSlot *dst)
{
    uint32_t hdr_len, fmt, ntrk, div, found_tracks = 0u;
    uint64_t off;

    if (size < 14u)
        return CELL_SND3_ERROR_SMF;
    if (data[0] != 'M' || data[1] != 'T' || data[2] != 'h' || data[3] != 'd')
        return CELL_SND3_ERROR_SMF;

    hdr_len = read_be32(data + 4);
    if (hdr_len < 6u || (uint64_t)hdr_len > (uint64_t)size - 8ULL)
        return CELL_SND3_ERROR_SMF;

    fmt  = read_be16(data + 8);
    ntrk = read_be16(data + 10);
    div  = read_be16(data + 12);

    if (fmt > 1u)
        return CELL_SND3_ERROR_SMF;
    if (ntrk == 0u || ntrk > PS3DK_SND3_SMF_MAX_TRACKS)
        return CELL_SND3_ERROR_SMF;
    if (fmt == 0u && ntrk != 1u)
        return CELL_SND3_ERROR_SMF;
    /* Only positive ticks-per-quarter-note division is supported (no SMPTE). */
    if ((div & 0x8000u) != 0u || div == 0u)
        return CELL_SND3_ERROR_SMF;

    off = 8ULL + (uint64_t)hdr_len;
    while (found_tracks < ntrk) {
        uint32_t clen;
        int is_mtrk;

        if (off > (uint64_t)size || (uint64_t)size - off < 8ULL)
            return CELL_SND3_ERROR_SMF;
        is_mtrk = (data[off] == 'M' && data[off + 1] == 'T'
                   && data[off + 2] == 'r' && data[off + 3] == 'k');
        clen = read_be32(data + off + 4);
        off += 8ULL;
        if ((uint64_t)clen > (uint64_t)size - off)
            return CELL_SND3_ERROR_SMF;

        if (is_mtrk) {
            dst->tracks[found_tracks].start = (size_t)off;
            dst->tracks[found_tracks].end   = (size_t)(off + (uint64_t)clen);
            ++found_tracks;
        }
        off += (uint64_t)clen;
    }

    dst->data       = data;
    dst->size       = size;
    dst->format     = (uint16_t)fmt;
    dst->num_tracks = (uint16_t)ntrk;
    dst->tpqn       = (uint16_t)div;
    return CELL_OK;
}

/* Live-update helpers for active voices owned by one SMF slot. */

static int32_t update_channel_voices_vel(const SmfSlot *s, uint32_t ch,
                                         uint8_t new_play_vel,
                                         uint8_t new_ch_vol,
                                         uint8_t new_ch_expr)
{
    uint32_t voices[PS3DK_SND3_MAX_VOICES];
    uint32_t cnt = 0u, i;
    int32_t rc;

    rc = _cellSnd3VoiceGetVoiceByChannel2(s->smf_tag, ch, voices,
                                          PS3DK_SND3_MAX_VOICES, &cnt);
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < cnt; ++i) {
        uint32_t v = voices[i];
        uint8_t eff = compute_eff_vel(g_smf.voice_note_vel[v],
                                      new_ch_vol, new_ch_expr, new_play_vel);
        rc = _cellSnd3VoiceSetVoiceVelocity(v, eff);
        if (rc != CELL_OK)
            return rc;
    }
    return CELL_OK;
}

static int32_t update_channel_voices_pan(const SmfSlot *s, uint32_t ch,
                                         uint8_t new_play_pan,
                                         uint8_t new_ch_pan)
{
    uint32_t voices[PS3DK_SND3_MAX_VOICES];
    uint32_t cnt = 0u, i;
    int32_t rc;

    rc = _cellSnd3VoiceGetVoiceByChannel2(s->smf_tag, ch, voices,
                                          PS3DK_SND3_MAX_VOICES, &cnt);
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < cnt; ++i) {
        uint32_t v = voices[i];
        uint8_t eff = clamp_u7_i32((int32_t)g_smf.voice_tone_pan[v]
                                   + ((int32_t)new_ch_pan - 64)
                                   + ((int32_t)new_play_pan - 64));
        rc = _cellSnd3VoiceSetPanpot(v, eff);
        if (rc != CELL_OK)
            return rc;
    }
    return CELL_OK;
}

static int32_t update_channel_voices_pan_ex(const SmfSlot *s, uint32_t ch,
                                            uint8_t new_play_pan_ex)
{
    uint32_t voices[PS3DK_SND3_MAX_VOICES];
    uint32_t cnt = 0u, i;
    int32_t rc;

    rc = _cellSnd3VoiceGetVoiceByChannel2(s->smf_tag, ch, voices,
                                          PS3DK_SND3_MAX_VOICES, &cnt);
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < cnt; ++i) {
        uint32_t v = voices[i];
        uint8_t eff = clamp_u7_i32((int32_t)g_smf.voice_tone_pan_ex[v]
                                   + ((int32_t)new_play_pan_ex - 64));
        rc = _cellSnd3VoiceSetPanpotEx(v, eff);
        if (rc != CELL_OK)
            return rc;
    }
    return CELL_OK;
}

static int32_t update_channel_voices_pitch(const SmfSlot *s, uint32_t ch,
                                           int32_t new_play_pitch)
{
    uint32_t voices[PS3DK_SND3_MAX_VOICES];
    uint32_t cnt = 0u, i;
    int32_t rc;

    rc = _cellSnd3VoiceGetVoiceByChannel2(s->smf_tag, ch, voices,
                                          PS3DK_SND3_MAX_VOICES, &cnt);
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < cnt; ++i) {
        uint32_t v = voices[i];
        uint16_t target = clamp_pitch_i64((int64_t)g_smf.voice_base_pitch[v]
                                          + (int64_t)new_play_pitch);
        rc = _cellSnd3VoiceSetVoicePitch(v, target);
        if (rc != CELL_OK)
            return rc;
        if (s->ch_bend[ch] != 8192) {
            rc = _cellSnd3VoiceSetPitchBend(v, s->ch_bend[ch]);
            if (rc != CELL_OK)
                return rc;
        }
    }
    return CELL_OK;
}

/* Trigger one MIDI Note On directly per covering tone so layered programs
 * capture exact per-voice pitch, pan, panEx, note velocity, and sustain hold. */
static int32_t smf_dispatch_note_on(SmfSlot *s, uint32_t smf_id,
                                    const void *hd3, size_t hd3_size,
                                    const void *bd3, size_t bd3_size,
                                    uint32_t ch, uint32_t note, uint8_t note_vel)
{
    const CellHd3ProgramParamCtx *pg = NULL;
    const uint8_t *pb;
    uint32_t tc, k, key_on_id;
    uint8_t eff_vel;
    int32_t rc;

    if ((s->mute_mask & (1u << ch)) != 0u)
        return CELL_OK;

    rc = _cellSnd3Sdhd3GetProgramParam(hd3, hd3_size, s->ch_program[ch], &pg);
    if (rc != CELL_OK)
        return CELL_OK; /* unused program in bank: skip note without erroring song */

    key_on_id = smf_channel_keyon_id(smf_id, ch);
    eff_vel   = compute_eff_vel(note_vel, s->ch_vol[ch], s->ch_expr[ch],
                                s->play_vel);
    pb = (const uint8_t *)pg;
    tc = read_be32(pb + 0);

    for (k = 0; k < tc; ++k) {
        uint32_t ti = read_be32(pb + 16u + k * 4u);
        Ps3dkSnd3VoiceNoteCommon common;
        CellSnd3KeyOnParam kp;
        uint32_t voice = 0u;
        uint8_t tp = 64u, tpe = 64u, eff_pan, eff_pan_ex;
        uint16_t base_pitch, target_pitch;

        memset(&kp, 0, sizeof(kp));
        kp.vel      = eff_vel;
        kp.pan      = 64u;
        kp.panEx    = 64u;
        kp.addPitch = 0;

        if (_cellSnd3VoiceGetNoteOnCommon(hd3, hd3_size, bd3, bd3_size,
                                          ti, note, &kp, &common) != CELL_OK)
            continue;

        rc = _cellSnd3VoiceAllocVoice(common.priority, common.group, &voice);
        if (rc == CELL_SND3_ERROR_VOICENUM)
            continue; /* polyphony exhausted: skip this tone */
        if (rc != CELL_OK)
            return rc;

        rc = _cellSnd3VoiceNoteOnByTone(voice, hd3, hd3_size, bd3, bd3_size,
                                        ti, note, key_on_id, &kp);
        if (rc != CELL_OK)
            return rc;

        rc = ps3dk_snd3_voice_set_channel(voice, s->smf_tag, ch);
        if (rc != CELL_OK)
            return rc;

        rc = _cellSnd3VoiceSetSustainHold(voice, s->ch_sustain[ch]);
        if (rc != CELL_OK)
            return rc;

        (void)read_tone_base_pan(hd3, hd3_size, ti, &tp, &tpe);
        base_pitch = common.pitch;

        g_smf.voice_note_vel[voice]    = note_vel;
        g_smf.voice_base_pitch[voice]  = base_pitch;
        g_smf.voice_tone_pan[voice]    = tp;
        g_smf.voice_tone_pan_ex[voice] = tpe;

        eff_pan = clamp_u7_i32((int32_t)tp
                               + ((int32_t)s->ch_pan[ch] - 64)
                               + ((int32_t)s->play_pan - 64));
        rc = _cellSnd3VoiceSetPanpot(voice, eff_pan);
        if (rc != CELL_OK)
            return rc;

        if (s->play_mode == PS3DK_SND3_OUTPUT_4CH
            || ps3dk_snd3_core_get_output_mode() == PS3DK_SND3_OUTPUT_4CH) {
            eff_pan_ex = clamp_u7_i32((int32_t)tpe
                                      + ((int32_t)s->play_pan_ex - 64));
            rc = _cellSnd3VoiceSetPanpotEx(voice, eff_pan_ex);
            if (rc != CELL_OK)
                return rc;
        }

        if (s->play_pitch != 0) {
            target_pitch = clamp_pitch_i64((int64_t)base_pitch
                                           + (int64_t)s->play_pitch);
            rc = _cellSnd3VoiceSetVoicePitch(voice, target_pitch);
            if (rc != CELL_OK)
                return rc;
        }
        if (s->ch_bend[ch] != 8192) {
            rc = _cellSnd3VoiceSetPitchBend(voice, s->ch_bend[ch]);
            if (rc != CELL_OK)
                return rc;
        }
    }
    return CELL_OK;
}

static int32_t dispatch_track_event(SmfSlot *s, uint32_t smf_id,
                                    SmfTrackState *tr,
                                    const void *hd3, size_t hd3_size,
                                    const void *bd3, size_t bd3_size)
{
    uint8_t status, d1, d2;
    int32_t rc = CELL_OK;

    if (tr->pos >= tr->end) {
        tr->ended = 1u;
        return CELL_OK;
    }

    status = s->data[tr->pos];
    if ((status & 0x80u) != 0u) {
        ++tr->pos;
        if (status < 0xf0u)
            tr->running_status = status;
        else if (status == 0xf0u || status == 0xf7u)
            tr->running_status = 0u;
    } else {
        if (tr->running_status == 0u)
            return CELL_SND3_ERROR_SMF;
        status = tr->running_status;
    }

    if (status == 0xffu) {
        uint8_t meta_type;
        uint32_t mlen = 0u;

        if (tr->pos >= tr->end)
            return CELL_SND3_ERROR_SMF;
        meta_type = s->data[tr->pos++];
        rc = read_vlq(s->data, tr->end, &tr->pos, &mlen);
        if (rc != CELL_OK)
            return rc;
        if ((uint64_t)mlen > (uint64_t)(tr->end - tr->pos))
            return CELL_SND3_ERROR_SMF;

        if (meta_type == 0x2fu) {
            tr->pos   = tr->end;
            tr->ended = 1u;
            return CELL_OK;
        }
        if (meta_type == 0x51u && mlen == 3u) {
            uint32_t us = ((uint32_t)s->data[tr->pos] << 16)
                        | ((uint32_t)s->data[tr->pos + 1] << 8)
                        |  (uint32_t)s->data[tr->pos + 2];
            if (us >= SMF_MIN_TEMPO_US)
                s->base_tempo_us = us;
        }
        tr->pos += (size_t)mlen;
    } else if (status == 0xf0u || status == 0xf7u) {
        uint32_t slen = 0u;

        rc = read_vlq(s->data, tr->end, &tr->pos, &slen);
        if (rc != CELL_OK)
            return rc;
        if ((uint64_t)slen > (uint64_t)(tr->end - tr->pos))
            return CELL_SND3_ERROR_SMF;
        tr->pos += (size_t)slen;
    } else if (status >= 0x80u && status <= 0xefu) {
        uint32_t type = status & 0xf0u;
        uint32_t ch   = status & 0x0fu;

        if (type == 0xc0u || type == 0xd0u) {
            if (tr->pos >= tr->end)
                return CELL_SND3_ERROR_SMF;
            d1 = s->data[tr->pos++];
            if (type == 0xc0u)
                s->ch_program[ch] = (uint8_t)(d1 & 0x7fu);
        } else {
            if (tr->end - tr->pos < 2u)
                return CELL_SND3_ERROR_SMF;
            d1 = s->data[tr->pos++];
            d2 = s->data[tr->pos++];

            switch (type) {
            case 0x80u: /* Note Off */
                rc = _cellSnd3VoiceNoteOff(s->smf_tag, ch, d1 & 0x7fu);
                if (rc != CELL_OK && is_hard_backend_error(rc))
                    return rc;
                break;
            case 0x90u: /* Note On (vel == 0 => Note Off) */
                if ((d2 & 0x7fu) == 0u) {
                    rc = _cellSnd3VoiceNoteOff(s->smf_tag, ch, d1 & 0x7fu);
                    if (rc != CELL_OK && is_hard_backend_error(rc))
                        return rc;
                } else {
                    rc = smf_dispatch_note_on(s, smf_id, hd3, hd3_size,
                                              bd3, bd3_size, ch,
                                              d1 & 0x7fu, (uint8_t)(d2 & 0x7fu));
                    if (rc != CELL_OK)
                        return rc;
                }
                break;
            case 0xa0u: /* Poly Aftertouch: ignored */
                break;
            case 0xb0u: /* Control Change */
            {
                uint8_t cc  = (uint8_t)(d1 & 0x7fu);
                uint8_t val = (uint8_t)(d2 & 0x7fu);

                if (cc == 7u) { /* Channel Volume */
                    rc = update_channel_voices_vel(s, ch, s->play_vel,
                                                   val, s->ch_expr[ch]);
                    if (rc != CELL_OK)
                        return rc;
                    s->ch_vol[ch] = val;
                } else if (cc == 10u) { /* Channel Pan */
                    rc = update_channel_voices_pan(s, ch, s->play_pan, val);
                    if (rc != CELL_OK)
                        return rc;
                    s->ch_pan[ch] = val;
                } else if (cc == 11u) { /* Expression */
                    rc = update_channel_voices_vel(s, ch, s->play_vel,
                                                   s->ch_vol[ch], val);
                    if (rc != CELL_OK)
                        return rc;
                    s->ch_expr[ch] = val;
                } else if (cc == 64u) { /* Sustain Pedal */
                    uint32_t hold = (val >= 64u) ? PS3DK_SND3_ON : PS3DK_SND3_OFF;
                    uint32_t voices[PS3DK_SND3_MAX_VOICES];
                    uint32_t cnt = 0u, i;

                    rc = _cellSnd3VoiceGetVoiceByChannel2(s->smf_tag, ch, voices,
                                                          PS3DK_SND3_MAX_VOICES, &cnt);
                    if (rc != CELL_OK)
                        return rc;
                    for (i = 0; i < cnt; ++i) {
                        rc = _cellSnd3VoiceSetSustainHold(voices[i], hold);
                        if (rc != CELL_OK)
                            return rc;
                    }
                    s->ch_sustain[ch] = (uint8_t)hold;
                } else if (cc == 120u || cc == 123u) { /* All Sound / Notes Off */
                    rc = release_smf_channel_voices(s, ch);
                    if (rc != CELL_OK)
                        return rc;
                } else if (cc == 121u) { /* Reset All Controllers */
                    uint32_t voices[PS3DK_SND3_MAX_VOICES];
                    uint32_t cnt = 0u, i;

                    rc = update_channel_voices_vel(s, ch, s->play_vel,
                                                   s->ch_vol[ch], 127u);
                    if (rc != CELL_OK)
                        return rc;
                    rc = _cellSnd3VoiceGetVoiceByChannel2(s->smf_tag, ch, voices,
                                                          PS3DK_SND3_MAX_VOICES, &cnt);
                    if (rc != CELL_OK)
                        return rc;
                    for (i = 0; i < cnt; ++i) {
                        rc = _cellSnd3VoiceSetSustainHold(voices[i], PS3DK_SND3_OFF);
                        if (rc != CELL_OK)
                            return rc;
                        rc = _cellSnd3VoiceSetPitchBend(voices[i], 8192);
                        if (rc != CELL_OK)
                            return rc;
                    }
                    s->ch_expr[ch]    = 127u;
                    s->ch_sustain[ch] = PS3DK_SND3_OFF;
                    s->ch_bend[ch]    = 8192;
                }
                break;
            }
            case 0xe0u: /* Pitch Bend */
            {
                int32_t bend = (int32_t)((d1 & 0x7fu) | ((d2 & 0x7fu) << 7));
                uint32_t voices[PS3DK_SND3_MAX_VOICES];
                uint32_t cnt = 0u, i;

                rc = _cellSnd3VoiceGetVoiceByChannel2(s->smf_tag, ch, voices,
                                                      PS3DK_SND3_MAX_VOICES, &cnt);
                if (rc != CELL_OK)
                    return rc;
                for (i = 0; i < cnt; ++i) {
                    rc = _cellSnd3VoiceSetPitchBend(voices[i], bend);
                    if (rc != CELL_OK)
                        return rc;
                }
                s->ch_bend[ch] = bend;
                break;
            }
            default:
                break;
            }
        }
    } else {
        /* Unrecognized system-common / realtime status byte inside SMF track. */
        return CELL_SND3_ERROR_SMF;
    }

    if (!tr->ended) {
        if (tr->pos >= tr->end) {
            tr->ended = 1u;
        } else {
            rc = read_vlq(s->data, tr->end, &tr->pos, &tr->wait_ticks);
            if (rc != CELL_OK)
                return rc;
        }
    }
    return CELL_OK;
}

/* ---- Private library-internal hooks (snd3_priv.h) ----------------------- */

void ps3dk_snd3_smf_reset(void)
{
    memset(&g_smf, 0, sizeof(g_smf));
}

int32_t ps3dk_snd3_smf_tick_all(void)
{
    uint32_t i;

    if (!g_smf.initialized)
        return CELL_OK;

    for (i = 0; i < PS3DK_SND3_MAX_SMFS; ++i) {
        if (g_smf.slots[i].in_use
            && g_smf.slots[i].status == PS3DK_SND3_PLAYSTATUS_PLAY) {
            int32_t rc = _cellSnd3SmfAtick(i);
            if (rc != CELL_OK)
                return rc;
        }
    }
    return CELL_OK;
}

int32_t ps3dk_snd3_smf_get_info(uint32_t smf_id, uint64_t *gen_out,
                                uint32_t *hd3_id_out, uint64_t *hd3_gen_out)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (gen_out)
        *gen_out = s->generation;
    if (hd3_id_out)
        *hd3_id_out = s->hd3_id;
    if (hd3_gen_out)
        *hd3_gen_out = s->hd3_gen;
    return CELL_OK;
}

int32_t ps3dk_snd3_smf_check_gen(uint32_t smf_id, uint64_t expected_gen)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (s->generation != expected_gen)
        return CELL_SND3_ERROR_SMFID;
    return CELL_OK;
}

/* ---- Batch 4 SMF Core Engine (26 symbols) ------------------------------- */

int32_t _cellSnd3SmfInit(void)
{
    uint32_t i;

    if (g_smf.initialized) {
        for (i = 0; i < PS3DK_SND3_MAX_SMFS; ++i) {
            if (g_smf.slots[i].in_use)
                (void)release_smf_all_voices(&g_smf.slots[i]);
        }
    }

    memset(&g_smf, 0, sizeof(g_smf));
    g_smf.initialized = 1;
    for (i = 0; i < PS3DK_SND3_MAX_VOICES; ++i) {
        g_smf.voice_note_vel[i]    = 127u;
        g_smf.voice_base_pitch[i]  = 0x1000u;
        g_smf.voice_tone_pan[i]    = 64u;
        g_smf.voice_tone_pan_ex[i] = 64u;
    }
    return CELL_OK;
}

int32_t _cellSnd3SmfBindSmf(const void *smf, size_t smf_size, uint32_t hd3_id)
{
    SmfSlot candidate;
    uint64_t gen = 0u;
    uint32_t i;
    int32_t rc;

    if (!g_smf.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!smf)
        return CELL_SND3_ERROR_PARAM;

    rc = ps3dk_snd3_core_get_bank(hd3_id, NULL, NULL, NULL, NULL, &gen);
    if (rc != CELL_OK)
        return rc;

    memset(&candidate, 0, sizeof(candidate));
    rc = parse_smf_container((const uint8_t *)smf, smf_size, &candidate);
    if (rc != CELL_OK)
        return rc;

    rc = rewind_tracks(&candidate);
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < PS3DK_SND3_MAX_SMFS; ++i) {
        if (!g_smf.slots[i].in_use) {
            candidate.in_use        = 1;
            candidate.generation    = ++g_smf_next_gen;
            candidate.smf_tag       = SMF_TAG_BASE | i;
            candidate.hd3_id        = hd3_id;
            candidate.hd3_gen       = gen;
            candidate.status        = PS3DK_SND3_PLAYSTATUS_READY;
            candidate.play_mode     = PS3DK_SND3_OUTPUT_2CH;
            candidate.play_vel      = 127u;
            candidate.play_pan      = 64u;
            candidate.play_pan_ex   = 64u;
            candidate.play_pitch    = 0;
            candidate.tempo_offset  = 0;
            candidate.mute_mask     = 0u;
            g_smf.slots[i]          = candidate;
            return (int32_t)i;
        }
    }
    return CELL_SND3_ERROR_SMFFULL;
}

int32_t _cellSnd3SmfUnbindSmf(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);
    int32_t rel_rc;

    if (rc != CELL_OK)
        return rc;

    rel_rc = release_smf_all_voices(s);
    memset(s, 0, sizeof(*s));
    return is_hard_backend_error(rel_rc) ? rel_rc : CELL_OK;
}

int32_t _cellSnd3SmfSetHdId(uint32_t smf_id, uint32_t hd3_id)
{
    SmfSlot *s = NULL;
    uint64_t gen = 0u;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;
    rc = ps3dk_snd3_core_get_bank(hd3_id, NULL, NULL, NULL, NULL, &gen);
    if (rc != CELL_OK)
        return rc;

    s->hd3_id  = hd3_id;
    s->hd3_gen = gen;
    if (s->status == PS3DK_SND3_PLAYSTATUS_ERROR) {
        rc = rewind_tracks(s);
        if (rc != CELL_OK)
            return rc;
        s->status = PS3DK_SND3_PLAYSTATUS_READY;
    }
    return CELL_OK;
}

static int32_t smf_play_common(uint32_t smf_id, uint32_t play_vel,
                               uint32_t play_pan, uint32_t play_pan_ex,
                               uint32_t play_count, uint32_t want_mode)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (ps3dk_snd3_core_get_output_mode() != want_mode)
        return CELL_SND3_ERROR_OUTPUTMODE;
    if (play_vel > 127u || play_pan > 127u || play_pan_ex > 127u
        || play_count == 0u)
        return CELL_SND3_ERROR_PARAM;

    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;
    rc = ps3dk_snd3_core_get_bank_gen(s->hd3_id, s->hd3_gen,
                                      NULL, NULL, NULL, NULL);
    if (rc != CELL_OK)
        return rc;

    if (s->status == PS3DK_SND3_PLAYSTATUS_PLAY
        || s->status == PS3DK_SND3_PLAYSTATUS_STOP) {
        rc = release_smf_all_voices(s);
        if (rc != CELL_OK)
            return rc;
    }

    rc = rewind_tracks(s);
    if (rc != CELL_OK) {
        s->status = PS3DK_SND3_PLAYSTATUS_ERROR;
        return rc;
    }

    s->play_mode       = want_mode;
    s->play_vel        = (uint8_t)play_vel;
    s->play_pan        = (uint8_t)play_pan;
    s->play_pan_ex     = (uint8_t)play_pan_ex;
    s->play_count      = play_count;
    s->loops_remaining = play_count;
    s->status          = PS3DK_SND3_PLAYSTATUS_PLAY;
    return CELL_OK;
}

int32_t _cellSnd3SmfPlay(uint32_t smf_id, uint32_t play_vel,
                         uint32_t play_pan, uint32_t play_count)
{
    return smf_play_common(smf_id, play_vel, play_pan, 64u, play_count,
                           PS3DK_SND3_OUTPUT_2CH);
}

int32_t _cellSnd3SmfPlayEx(uint32_t smf_id, uint32_t play_vel,
                           uint32_t play_pan, uint32_t play_pan_ex,
                           uint32_t play_count)
{
    return smf_play_common(smf_id, play_vel, play_pan, play_pan_ex, play_count,
                           PS3DK_SND3_OUTPUT_4CH);
}

int32_t _cellSnd3SmfStop(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);
    int32_t rel_rc;

    if (rc != CELL_OK)
        return rc;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    rel_rc = release_smf_all_voices(s);
    (void)rewind_tracks(s);
    s->status = PS3DK_SND3_PLAYSTATUS_READY;
    return is_hard_backend_error(rel_rc) ? rel_rc : CELL_OK;
}

int32_t _cellSnd3SmfPause(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    if (s->status == PS3DK_SND3_PLAYSTATUS_PLAY) {
        int32_t rel_rc = release_smf_all_voices(s);
        if (is_hard_backend_error(rel_rc))
            return rel_rc;
        s->status = PS3DK_SND3_PLAYSTATUS_STOP;
    }
    return CELL_OK;
}

int32_t _cellSnd3SmfResume(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;

    if (s->status == PS3DK_SND3_PLAYSTATUS_STOP) {
        if (ps3dk_snd3_core_get_output_mode() != s->play_mode)
            return CELL_SND3_ERROR_OUTPUTMODE;
        rc = ps3dk_snd3_core_check_backend_ready();
        if (rc != CELL_OK)
            return rc;
        rc = ps3dk_snd3_core_get_bank_gen(s->hd3_id, s->hd3_gen,
                                          NULL, NULL, NULL, NULL);
        if (rc != CELL_OK)
            return rc;
        s->status = PS3DK_SND3_PLAYSTATUS_PLAY;
    }
    return CELL_OK;
}

int32_t _cellSnd3SmfAtick(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    const void *hd3 = NULL, *bd3 = NULL;
    size_t hd3_size = 0u, bd3_size = 0u;
    uint64_t budget_units;
    uint32_t events_this_tick = 0u, loops_this_tick = 0u;
    int pass_advanced = 0;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (s->status != PS3DK_SND3_PLAYSTATUS_PLAY)
        return CELL_OK;

    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    rc = ps3dk_snd3_core_get_bank_gen(s->hd3_id, s->hd3_gen,
                                      &hd3, &hd3_size, &bd3, &bd3_size);
    if (rc != CELL_OK) {
        (void)release_smf_all_voices(s);
        s->status = PS3DK_SND3_PLAYSTATUS_ERROR;
        return rc;
    }

    /* One audio granularity tick = 256 / 48000 s = 16000 / 3 us.
     * In units of 1 / (3 * tpqn) us, that adds exactly 16000 * tpqn units,
     * and each MIDI tick costs exactly 3 * effective_tempo_us units.
     * Per-tick work is bounded by SMF_MAX_EVENTS_PER_TICK and
     * SMF_MAX_LOOPS_PER_TICK (resumable on the next tick, dropping excess
     * sub-tick remainder so pathological tiny loops cannot spin). */
    budget_units = s->carry_units + 16000ULL * (uint64_t)s->tpqn;

    for (;;) {
        uint32_t t, active_tracks = 0u, min_delta = 0xffffffffu;
        uint32_t ready_track = PS3DK_SND3_SMF_MAX_TRACKS;

        for (t = 0; t < s->num_tracks; ++t) {
            if (!s->tracks[t].ended) {
                ++active_tracks;
                if (s->tracks[t].wait_ticks < min_delta)
                    min_delta = s->tracks[t].wait_ticks;
                if (s->tracks[t].wait_ticks == 0u
                    && ready_track == PS3DK_SND3_SMF_MAX_TRACKS)
                    ready_track = t;
            }
        }

        if (active_tracks == 0u) {
            /* All tracks completed one pass. */
            rc = release_smf_all_voices(s);
            if (is_hard_backend_error(rc))
                return rc;

            if (s->play_count == PS3DK_SND3_SMF_INFINITY) {
                rc = rewind_tracks(s);
                if (rc != CELL_OK) {
                    s->status = PS3DK_SND3_PLAYSTATUS_ERROR;
                    return rc;
                }
                ++loops_this_tick;
                if (!pass_advanced || loops_this_tick >= SMF_MAX_LOOPS_PER_TICK) {
                    s->carry_units = 0u;
                    return CELL_OK;
                }
                pass_advanced = 0;
                continue;
            } else if (s->loops_remaining > 1u) {
                --s->loops_remaining;
                rc = rewind_tracks(s);
                if (rc != CELL_OK) {
                    s->status = PS3DK_SND3_PLAYSTATUS_ERROR;
                    return rc;
                }
                ++loops_this_tick;
                if (!pass_advanced || loops_this_tick >= SMF_MAX_LOOPS_PER_TICK) {
                    s->carry_units = 0u;
                    return CELL_OK;
                }
                pass_advanced = 0;
                continue;
            } else {
                (void)rewind_tracks(s);
                s->status = PS3DK_SND3_PLAYSTATUS_READY;
                return CELL_OK;
            }
        }

        if (ready_track < s->num_tracks) {
            if (events_this_tick >= SMF_MAX_EVENTS_PER_TICK) {
                s->carry_units = 0u;
                return CELL_OK;
            }
            ++events_this_tick;
            rc = dispatch_track_event(s, smf_id, &s->tracks[ready_track],
                                      hd3, hd3_size, bd3, bd3_size);
            if (rc == CELL_SND3_ERROR_SMF) {
                (void)release_smf_all_voices(s);
                s->status = PS3DK_SND3_PLAYSTATUS_ERROR;
                return rc;
            }
            if (rc != CELL_OK)
                return rc;
            continue;
        }

        /* Advance time toward the next scheduled event. */
        {
            uint64_t tick_cost  = 3ULL * (uint64_t)effective_tempo_us(s);
            uint64_t affordable = budget_units / tick_cost;
            uint32_t step;

            if (affordable == 0ULL) {
                s->carry_units = budget_units;
                return CELL_OK;
            }
            step = ((uint64_t)min_delta <= affordable)
                   ? min_delta : (uint32_t)affordable;
            for (t = 0; t < s->num_tracks; ++t) {
                if (!s->tracks[t].ended)
                    s->tracks[t].wait_ticks -= step;
            }
            budget_units -= (uint64_t)step * tick_cost;
            pass_advanced = 1;
            if (step < min_delta) {
                s->carry_units = budget_units;
                return CELL_OK;
            }
        }
    }
}

int32_t _cellSnd3SmfGetPlayStatus(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    return (int32_t)s->status;
}

int32_t _cellSnd3SmfGetKeyonID(uint32_t smf_id, uint32_t midi_ch,
                               uint32_t *key_on_id_out)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (midi_ch >= 16u || !key_on_id_out)
        return CELL_SND3_ERROR_PARAM;
    *key_on_id_out = smf_channel_keyon_id(smf_id, midi_ch);
    return CELL_OK;
}

int32_t _cellSnd3SmfSetPlayVelocity(uint32_t smf_id, uint32_t play_vel)
{
    SmfSlot *s = NULL;
    uint32_t ch;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (play_vel > 127u)
        return CELL_SND3_ERROR_PARAM;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    for (ch = 0; ch < 16u; ++ch) {
        rc = update_channel_voices_vel(s, ch, (uint8_t)play_vel,
                                       s->ch_vol[ch], s->ch_expr[ch]);
        if (rc != CELL_OK)
            return rc;
    }
    s->play_vel = (uint8_t)play_vel;
    return CELL_OK;
}

int32_t _cellSnd3SmfGetPlayVelocity(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    return (int32_t)s->play_vel;
}

int32_t _cellSnd3SmfSetPlayPanpot(uint32_t smf_id, uint32_t play_pan)
{
    SmfSlot *s = NULL;
    uint32_t ch;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (play_pan > 127u)
        return CELL_SND3_ERROR_PARAM;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    for (ch = 0; ch < 16u; ++ch) {
        rc = update_channel_voices_pan(s, ch, (uint8_t)play_pan, s->ch_pan[ch]);
        if (rc != CELL_OK)
            return rc;
    }
    s->play_pan = (uint8_t)play_pan;
    return CELL_OK;
}

int32_t _cellSnd3SmfGetPlayPanpot(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    return (int32_t)s->play_pan;
}

int32_t _cellSnd3SmfSetPlayPanpotEx(uint32_t smf_id, uint32_t play_pan_ex)
{
    SmfSlot *s = NULL;
    uint32_t ch;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (ps3dk_snd3_core_get_output_mode() != PS3DK_SND3_OUTPUT_4CH)
        return CELL_SND3_ERROR_OUTPUTMODE;
    if (play_pan_ex > 127u)
        return CELL_SND3_ERROR_PARAM;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    for (ch = 0; ch < 16u; ++ch) {
        rc = update_channel_voices_pan_ex(s, ch, (uint8_t)play_pan_ex);
        if (rc != CELL_OK)
            return rc;
    }
    s->play_pan_ex = (uint8_t)play_pan_ex;
    return CELL_OK;
}

int32_t _cellSnd3SmfGetPlayPanpotEx(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (ps3dk_snd3_core_get_output_mode() != PS3DK_SND3_OUTPUT_4CH)
        return CELL_SND3_ERROR_OUTPUTMODE;
    return (int32_t)s->play_pan_ex;
}

int32_t _cellSnd3SmfSetPlayPitch(uint32_t smf_id, int32_t add_pitch)
{
    SmfSlot *s = NULL;
    uint32_t ch;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    for (ch = 0; ch < 16u; ++ch) {
        rc = update_channel_voices_pitch(s, ch, add_pitch);
        if (rc != CELL_OK)
            return rc;
    }
    s->play_pitch = add_pitch;
    return CELL_OK;
}

int32_t cellSnd3SMFSetPlayPitch(uint32_t smfID, int32_t addPitch)
{
    return _cellSnd3SmfSetPlayPitch(smfID, addPitch);
}

int32_t _cellSnd3SmfAddTempo(uint32_t smf_id, int32_t add_tempo)
{
    SmfSlot *s = NULL;
    int64_t next;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    next = s->tempo_offset + (int64_t)add_tempo;
    if (next < -SMF_OFFSET_CLAMP)
        next = -SMF_OFFSET_CLAMP;
    if (next > SMF_OFFSET_CLAMP)
        next = SMF_OFFSET_CLAMP;
    s->tempo_offset = next;
    return CELL_OK;
}

int32_t _cellSnd3SmfGetTempo(uint32_t smf_id)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    return (int32_t)effective_tempo_us(s);
}

int32_t _cellSnd3SmfSetChannelMute(uint32_t smf_id, uint32_t midi_ch)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (midi_ch >= 16u)
        return CELL_SND3_ERROR_PARAM;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    rc = release_smf_channel_voices(s, midi_ch);
    if (is_hard_backend_error(rc))
        return rc;
    s->mute_mask |= (uint16_t)(1u << midi_ch);
    return CELL_OK;
}

int32_t _cellSnd3SmfResetChannelMute(uint32_t smf_id, uint32_t midi_ch)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (midi_ch >= 16u)
        return CELL_SND3_ERROR_PARAM;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    s->mute_mask &= (uint16_t)~(1u << midi_ch);
    return CELL_OK;
}

int32_t _cellSnd3SmfSetChannelMuteBit(uint32_t smf_id, uint32_t mute_bit)
{
    SmfSlot *s = NULL;
    uint32_t ch;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if ((mute_bit & ~0xffffu) != 0u)
        return CELL_SND3_ERROR_PARAM;
    rc = ps3dk_snd3_core_check_backend_ready();
    if (rc != CELL_OK)
        return rc;

    for (ch = 0; ch < 16u; ++ch) {
        if ((mute_bit & (1u << ch)) != 0u) {
            rc = release_smf_channel_voices(s, ch);
            if (is_hard_backend_error(rc))
                return rc;
        }
    }
    s->mute_mask = (uint16_t)mute_bit;
    return CELL_OK;
}

int32_t _cellSnd3SmfGetChannelMuteBit(uint32_t smf_id, uint32_t *mute_bit_out)
{
    SmfSlot *s = NULL;
    int32_t rc = check_smf_slot(smf_id, &s);

    if (rc != CELL_OK)
        return rc;
    if (!mute_bit_out)
        return CELL_SND3_ERROR_PARAM;

    *mute_bit_out = (uint32_t)s->mute_mask;
    return CELL_OK;
}
