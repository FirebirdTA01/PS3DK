/* core.c -- public libsnd3 core API and bounded sound-bank/query helpers.
 *
 * Implements Batch 3 (32 implemented symbols: 28 documented public cellSnd3*
 * core entry points plus 4 bounded internal helpers _cellSnd3{Bind,Unbind}SoundData
 * and _cellSnd3GetVoice[ByID]; plus 3 documented unsupported compatibility stubs
 * cellSnd3BindSoundData, cellSnd3GetVoice, and cellSnd3GetVoiceByID that return
 * CELL_SND3_ERROR_SYNTH without dereferencing opaque context pointers) over our
 * request queue (queue.c), voice manager (voice.c), HD3 parser (sdhd3.c),
 * utilities (util.c), and PPU software synthesizer backend (com.c).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <cell/snd3.h>
#include "snd3_priv.h"

#define CORE_DEFAULT_QUE_BYTES 4096u
#define CORE_CMD_PAYLOAD_MAX   96u

enum {
    CMD_NOTEON_BY_TONE       = 1u,
    CMD_KEYON_BY_TONE        = 2u,
    CMD_VOICE_NOTEON_BY_TONE = 3u,
    CMD_VOICE_KEYON_BY_TONE  = 4u,
    CMD_NOTEON               = 5u,
    CMD_NOTEOFF              = 6u,
    CMD_KEYOFF_BY_ID         = 7u,
    CMD_SET_SUSTAIN_HOLD     = 8u,
    CMD_VOICE_SET_SUSTAIN    = 9u,
    CMD_VOICE_KEYOFF         = 10u,
    CMD_VOICE_ALL_KEYOFF     = 11u,
    CMD_VOICE_SET_PITCH      = 12u,
    CMD_VOICE_SET_VELOCITY   = 13u,
    CMD_VOICE_SET_PANPOT     = 14u,
    CMD_VOICE_SET_PANPOT_EX  = 15u,
    CMD_VOICE_SET_PITCH_BEND = 16u,
    CMD_SET_EFFECT_TYPE      = 17u
};

typedef struct Snd3BankSlot {
    int         in_use;
    uint64_t    generation;
    const void *hd3;
    size_t      hd3_size;
    const void *bd3;
    size_t      bd3_size;
} Snd3BankSlot;

typedef struct Snd3CoreState {
    int          initialized;
    uint32_t     max_voice;
    uint32_t     output_mode; /* PS3DK_SND3_OUTPUT_2CH or PS3DK_SND3_OUTPUT_4CH */
    int          effect_active;
    int16_t      effect_return_vol;
    uint64_t     next_bank_gen;
    Snd3BankSlot banks[PS3DK_SND3_MAX_BANKS];
    uint16_t     voice_base_pitch[PS3DK_SND3_MAX_VOICES];
    uint8_t      voice_tone_pan[PS3DK_SND3_MAX_VOICES];
    uint8_t      voice_tone_pan_ex[PS3DK_SND3_MAX_VOICES];
    uint8_t      voice_fixed_pitch[PS3DK_SND3_MAX_VOICES];
} Snd3CoreState;

typedef struct CmdToneTrigger {
    uint64_t           bank_gen;
    uint32_t           hd3_id;
    uint32_t           voice_num;
    uint32_t           tone_index;
    uint32_t           note_or_pitch;
    uint32_t           key_on_id;
    uint32_t           has_param;
    CellSnd3KeyOnParam param;
} CmdToneTrigger;

typedef struct CmdNoteOn {
    uint64_t           bank_gen;
    uint32_t           hd3_id;
    uint32_t           midi_ch;
    uint32_t           program;
    uint32_t           note;
    uint32_t           sustain;
    uint32_t           key_on_id;
    uint32_t           has_param;
    CellSnd3KeyOnParam param;
} CmdNoteOn;

typedef char core_check_tone_trigger_fit[sizeof(CmdToneTrigger) <= CORE_CMD_PAYLOAD_MAX ? 1 : -1];
typedef char core_check_note_on_fit[sizeof(CmdNoteOn) <= CORE_CMD_PAYLOAD_MAX ? 1 : -1];

typedef struct CmdNoteOff {
    uint32_t midi_ch;
    uint32_t note;
    uint32_t key_on_id;
} CmdNoteOff;

typedef struct CmdKeyOffByID {
    uint32_t key_on_id;
} CmdKeyOffByID;

typedef struct CmdSetSustainHold {
    uint32_t midi_ch;
    uint32_t sustain_hold;
    uint32_t key_on_id;
} CmdSetSustainHold;

typedef struct CmdVoiceU32 {
    uint32_t voice_num;
    uint32_t value;
} CmdVoiceU32;

typedef struct CmdVoiceI32 {
    uint32_t voice_num;
    int32_t  value;
} CmdVoiceI32;

typedef struct CmdSetEffect {
    uint16_t effect_type;
    int16_t  return_vol;
    uint16_t delay;
    uint16_t feedback;
} CmdSetEffect;

static Snd3CoreState g_core;
static uint8_t       g_default_que[2][CORE_DEFAULT_QUE_BYTES];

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

static int32_t check_core_backend_ready(void)
{
    uint32_t probe_ef = 0u;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    return _cellSnd3ComGetEndFlag(g_core.max_voice - 1u, &probe_ef);
}

int32_t ps3dk_snd3_core_check_backend_ready(void)
{
    return check_core_backend_ready();
}

uint32_t ps3dk_snd3_core_get_output_mode(void)
{
    return g_core.initialized ? g_core.output_mode : PS3DK_SND3_OUTPUT_2CH;
}

int32_t ps3dk_snd3_core_get_bank(uint32_t hd3_id,
                                 const void **hd3_out, size_t *hd3_size_out,
                                 const void **bd3_out, size_t *bd3_size_out,
                                 uint64_t *gen_out)
{
    const Snd3BankSlot *b;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (hd3_id >= PS3DK_SND3_MAX_BANKS || !g_core.banks[hd3_id].in_use)
        return CELL_SND3_ERROR_HD3ID;
    b = &g_core.banks[hd3_id];
    if (hd3_out)
        *hd3_out = b->hd3;
    if (hd3_size_out)
        *hd3_size_out = b->hd3_size;
    if (bd3_out)
        *bd3_out = b->bd3;
    if (bd3_size_out)
        *bd3_size_out = b->bd3_size;
    if (gen_out)
        *gen_out = b->generation;
    return CELL_OK;
}

int32_t ps3dk_snd3_core_get_bank_gen(uint32_t hd3_id, uint64_t expected_gen,
                                     const void **hd3_out, size_t *hd3_size_out,
                                     const void **bd3_out, size_t *bd3_size_out)
{
    const Snd3BankSlot *b;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (hd3_id >= PS3DK_SND3_MAX_BANKS || !g_core.banks[hd3_id].in_use
        || g_core.banks[hd3_id].generation != expected_gen)
        return CELL_SND3_ERROR_HD3ID;
    b = &g_core.banks[hd3_id];
    if (hd3_out)
        *hd3_out = b->hd3;
    if (hd3_size_out)
        *hd3_size_out = b->hd3_size;
    if (bd3_out)
        *bd3_out = b->bd3;
    if (bd3_size_out)
        *bd3_size_out = b->bd3_size;
    return CELL_OK;
}

static int32_t check_managed_voice_arg(uint32_t voice_num)
{
    int32_t st;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (voice_num >= g_core.max_voice)
        return CELL_SND3_ERROR_VOICENUM;
    st = _cellSnd3VoiceGetVoiceStatus(voice_num);
    if (st < 0)
        return st;
    if (st == (int32_t)PS3DK_SND3_VOICESTATUS_RESERVED)
        return CELL_SND3_ERROR_RESERVEDVOICE;
    return CELL_OK;
}

static int32_t check_bank_id(uint32_t hd3_id)
{
    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (hd3_id >= PS3DK_SND3_MAX_BANKS || !g_core.banks[hd3_id].in_use)
        return CELL_SND3_ERROR_HD3ID;
    return CELL_OK;
}

static int is_hard_dispatch_error(int32_t rc)
{
    return rc == CELL_SND3_ERROR_NOTINIT
        || rc == CELL_SND3_ERROR_FORMAT
        || rc == CELL_SND3_ERROR_SYNTH;
}

static void record_voice_meta(uint32_t voice, const Ps3dkSnd3VoiceNoteCommon *common,
                              uint16_t base_pitch, uint8_t fixed_pitch)
{
    if (voice >= PS3DK_SND3_MAX_VOICES)
        return;
    g_core.voice_base_pitch[voice]  = base_pitch;
    g_core.voice_tone_pan[voice]    = common ? common->pan : 64u;
    g_core.voice_tone_pan_ex[voice] = common ? common->pan_ex : 64u;
    g_core.voice_fixed_pitch[voice] = fixed_pitch;
}

static int32_t read_tone_base_pan(const Snd3BankSlot *bank, uint32_t tone_index,
                                  uint8_t *pan_out, uint8_t *pan_ex_out)
{
    const CellHd3ToneParamCtx *tone = NULL;
    const uint8_t *tb;
    uint32_t raw_pan, raw_pan_ex;
    int32_t rc = _cellSnd3Sdhd3GetToneParam(bank->hd3, bank->hd3_size,
                                            tone_index, &tone);
    if (rc != CELL_OK)
        return rc;

    tb = (const uint8_t *)tone;
    raw_pan    = ((uint32_t)tb[36] << 24) | ((uint32_t)tb[37] << 16)
               | ((uint32_t)tb[38] << 8)  |  (uint32_t)tb[39];
    raw_pan_ex = ((uint32_t)tb[96] << 24) | ((uint32_t)tb[97] << 16)
               | ((uint32_t)tb[98] << 8)  |  (uint32_t)tb[99];
    *pan_out    = raw_pan > 127u ? 127u : (uint8_t)raw_pan;
    *pan_ex_out = raw_pan_ex > 127u ? 127u : (uint8_t)raw_pan_ex;
    return CELL_OK;
}

static int32_t intersect_voices(const uint32_t *a, uint32_t na,
                                const uint32_t *b, uint32_t nb,
                                uint32_t *out, uint32_t max_out,
                                uint32_t *count_out)
{
    uint32_t i, j, n = 0u;

    for (i = 0; i < na; ++i) {
        for (j = 0; j < nb; ++j) {
            if (a[i] == b[j]) {
                if (n < max_out)
                    out[n] = a[i];
                ++n;
                break;
            }
        }
    }
    *count_out = n;
    return CELL_OK;
}

/* ---- Lifecycle & output mode -------------------------------------------- */

int32_t cellSnd3Init(uint32_t maxVoice, uint32_t samples,
                     CellSnd3RequestQueueCtx *queue)
{
    CellSnd3RequestQueueCtx def_q;
    const CellSnd3RequestQueueCtx *use_q;
    uint32_t i;
    int32_t rc;

    if (g_core.initialized)
        return CELL_SND3_ERROR_ALREADY;
    if (maxVoice == 0u || maxVoice > PS3DK_SND3_MAX_VOICES)
        return CELL_SND3_ERROR_PARAM;
    if ((samples & 0xffffu) != PS3DK_SND3_SAMPLES_PER_TICK)
        return CELL_SND3_ERROR_PARAM;

    if (queue != NULL) {
        use_q = queue;
    } else {
        memset(g_default_que, 0, sizeof(g_default_que));
        def_q.frontQueue     = g_default_que[0];
        def_q.frontQueueSize = CORE_DEFAULT_QUE_BYTES;
        def_q.rearQueue      = g_default_que[1];
        def_q.rearQueueSize  = CORE_DEFAULT_QUE_BYTES;
        use_q = &def_q;
    }

    rc = _cellSnd3QueBindRequestQue(use_q);
    if (rc != CELL_OK)
        return rc;

    rc = _cellSnd3ComInit(maxVoice, samples);
    if (rc != CELL_OK) {
        (void)_cellSnd3QueUnbindRequestQue();
        return rc;
    }

    rc = _cellSnd3VoiceInit(maxVoice);
    if (rc != CELL_OK) {
        (void)_cellSnd3ComExit();
        (void)_cellSnd3QueUnbindRequestQue();
        return rc;
    }

    rc = _cellSnd3SmfInit();
    if (rc != CELL_OK) {
        (void)_cellSnd3ComExit();
        (void)_cellSnd3QueUnbindRequestQue();
        return rc;
    }

    memset(&g_core, 0, sizeof(g_core));
    g_core.initialized = 1;
    g_core.max_voice   = maxVoice;
    g_core.output_mode = PS3DK_SND3_OUTPUT_2CH;
    for (i = 0; i < PS3DK_SND3_MAX_VOICES; ++i) {
        g_core.voice_base_pitch[i]  = 0x1000u;
        g_core.voice_tone_pan[i]    = 64u;
        g_core.voice_tone_pan_ex[i] = 64u;
        g_core.voice_fixed_pitch[i] = 0u;
    }
    return CELL_OK;
}

int32_t cellSnd3Exit(void)
{
    int32_t rc_que, rc_com;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;

    ps3dk_snd3_smf_reset();
    rc_que = _cellSnd3QueUnbindRequestQue();
    rc_com = _cellSnd3ComExit();
    memset(&g_core, 0, sizeof(g_core));

    if (rc_com != CELL_OK)
        return rc_com;
    if (rc_que != CELL_OK)
        return rc_que;
    return CELL_OK;
}

int32_t cellSnd3SetOutputMode(uint32_t mode)
{
    int32_t rc;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (mode != PS3DK_SND3_OUTPUT_2CH && mode != PS3DK_SND3_OUTPUT_4CH)
        return CELL_SND3_ERROR_PARAM;

    if (g_core.effect_active) {
        int16_t rv = g_core.effect_return_vol;
        if (mode == PS3DK_SND3_OUTPUT_4CH)
            rc = _cellSnd3ComSetEffectVolumeEx(rv, rv, rv, rv);
        else
            rc = _cellSnd3ComSetEffectVolume(rv, rv);
        if (rc != CELL_OK)
            return rc;
    }

    g_core.output_mode = mode;
    return CELL_OK;
}

/* ---- Sound-bank binding ------------------------------------------------- */

int32_t _cellSnd3BindSoundData(const void *hd3, size_t hd3_size,
                               const void *bd3, size_t bd3_size)
{
    uint32_t ver = 0u, i;
    int32_t rc;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!hd3 || (bd3_size > 0u && !bd3))
        return CELL_SND3_ERROR_PARAM;

    rc = _cellSnd3Sdhd3GetVersion(hd3, hd3_size, &ver);
    if (rc != CELL_OK)
        return rc;

    for (i = 0; i < PS3DK_SND3_MAX_BANKS; ++i) {
        if (!g_core.banks[i].in_use) {
            g_core.banks[i].in_use     = 1;
            g_core.banks[i].generation = ++g_core.next_bank_gen;
            g_core.banks[i].hd3        = hd3;
            g_core.banks[i].hd3_size   = hd3_size;
            g_core.banks[i].bd3        = bd3;
            g_core.banks[i].bd3_size   = bd3_size;
            return (int32_t)i;
        }
    }
    return CELL_SND3_ERROR_SOUNDDATAFULL;
}

int32_t _cellSnd3UnbindSoundData(uint32_t hd3_id)
{
    int32_t rc = check_bank_id(hd3_id);

    if (rc != CELL_OK)
        return rc;
    memset(&g_core.banks[hd3_id], 0, sizeof(g_core.banks[hd3_id]));
    return CELL_OK;
}

int32_t cellSnd3BindSoundData(CellSnd3DataCtx *snd3Ctx, void *hd3,
                              uint32_t synthMemOffset)
{
    (void)synthMemOffset;
    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!snd3Ctx || !hd3)
        return CELL_SND3_ERROR_PARAM;
    /* Unsupported compatibility stub: our PPU software synthesizer has no
     * libsynth2 local memory backing synthMemOffset and CellSnd3DataCtx has
     * no published layout. Never read or write through snd3Ctx; callers
     * register bounded HD3/BD3 banks via _cellSnd3BindSoundData(). */
    return CELL_SND3_ERROR_SYNTH;
}

int32_t cellSnd3UnbindSoundData(uint32_t hd3ID)
{
    return _cellSnd3UnbindSoundData(hd3ID);
}

/* ---- Queued trigger & control commands ---------------------------------- */

static int32_t enqueue_tone_trigger(uint32_t cmd_id, uint32_t hd3_id,
                                    uint32_t voice_num, uint32_t tone_index,
                                    uint32_t note_or_pitch, uint32_t key_on_id,
                                    const CellSnd3KeyOnParam *param)
{
    CmdToneTrigger cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.bank_gen      = g_core.banks[hd3_id].generation;
    cmd.hd3_id        = hd3_id;
    cmd.voice_num     = voice_num;
    cmd.tone_index    = tone_index;
    cmd.note_or_pitch = note_or_pitch;
    cmd.key_on_id     = key_on_id;
    if (param != NULL) {
        cmd.has_param = 1u;
        cmd.param     = *param;
    }
    return _cellSnd3QueAddQue(cmd_id, &cmd, (uint32_t)sizeof(cmd));
}

static int32_t check_bank_tone(uint32_t hd3_id, uint32_t tone_index)
{
    const CellHd3ToneParamCtx *tone = NULL;
    int32_t rc = check_bank_id(hd3_id);

    if (rc != CELL_OK)
        return rc;
    return _cellSnd3Sdhd3GetToneParam(g_core.banks[hd3_id].hd3,
                                      g_core.banks[hd3_id].hd3_size,
                                      tone_index, &tone);
}

static int32_t check_bank_program(uint32_t hd3_id, uint32_t program)
{
    const CellHd3ProgramParamCtx *pg = NULL;
    int32_t rc = check_bank_id(hd3_id);

    if (rc != CELL_OK)
        return rc;
    return _cellSnd3Sdhd3GetProgramParam(g_core.banks[hd3_id].hd3,
                                         g_core.banks[hd3_id].hd3_size,
                                         program, &pg);
}

int32_t cellSnd3NoteOnByTone(uint32_t hd3ID, uint32_t toneIndex, uint32_t note,
                             uint32_t keyOnID, CellSnd3KeyOnParam *keyOnParam)
{
    int32_t rc = check_bank_tone(hd3ID, toneIndex);

    if (rc != CELL_OK)
        return rc;
    if (note > 127u)
        return CELL_SND3_ERROR_PARAM;
    return enqueue_tone_trigger(CMD_NOTEON_BY_TONE, hd3ID, 0u, toneIndex,
                                note, keyOnID, keyOnParam);
}

int32_t cellSnd3KeyOnByTone(uint32_t hd3ID, uint32_t toneIndex, uint32_t pitch,
                            uint32_t keyOnID, CellSnd3KeyOnParam *keyOnParam)
{
    int32_t rc = check_bank_tone(hd3ID, toneIndex);

    if (rc != CELL_OK)
        return rc;
    if (pitch == 0u || pitch > 0x4000u)
        return CELL_SND3_ERROR_PARAM;
    return enqueue_tone_trigger(CMD_KEYON_BY_TONE, hd3ID, 0u, toneIndex,
                                pitch, keyOnID, keyOnParam);
}

int32_t cellSnd3VoiceNoteOnByTone(uint32_t hd3ID, uint32_t voiceNum,
                                  uint32_t toneIndex, uint32_t note,
                                  uint32_t keyOnID,
                                  CellSnd3KeyOnParam *keyOnParam)
{
    int32_t rc = check_bank_tone(hd3ID, toneIndex);

    if (rc != CELL_OK)
        return rc;
    rc = check_managed_voice_arg(voiceNum);
    if (rc != CELL_OK)
        return rc;
    if (note > 127u)
        return CELL_SND3_ERROR_PARAM;
    return enqueue_tone_trigger(CMD_VOICE_NOTEON_BY_TONE, hd3ID, voiceNum,
                                toneIndex, note, keyOnID, keyOnParam);
}

int32_t cellSnd3VoiceKeyOnByTone(uint32_t hd3ID, uint32_t voiceNum,
                                 uint32_t toneIndex, uint32_t pitch,
                                 uint32_t keyOnID,
                                 CellSnd3KeyOnParam *keyOnParam)
{
    int32_t rc = check_bank_tone(hd3ID, toneIndex);

    if (rc != CELL_OK)
        return rc;
    rc = check_managed_voice_arg(voiceNum);
    if (rc != CELL_OK)
        return rc;
    if (pitch == 0u || pitch > 0x4000u)
        return CELL_SND3_ERROR_PARAM;
    return enqueue_tone_trigger(CMD_VOICE_KEYON_BY_TONE, hd3ID, voiceNum,
                                toneIndex, pitch, keyOnID, keyOnParam);
}

int32_t cellSnd3NoteOn(uint32_t hd3ID, uint32_t midiChannel,
                       uint32_t midiProgram, uint32_t midiNote,
                       uint32_t sustain, CellSnd3KeyOnParam *keyOnParam,
                       uint32_t keyOnID)
{
    CmdNoteOn cmd;
    int32_t rc = check_bank_id(hd3ID);

    if (rc != CELL_OK)
        return rc;
    if (midiChannel >= 16u || midiProgram >= CELL_HD3_MAX_PROGRAMS
        || midiNote > 127u || sustain > PS3DK_SND3_ON)
        return CELL_SND3_ERROR_PARAM;
    rc = check_bank_program(hd3ID, midiProgram);
    if (rc != CELL_OK)
        return rc;

    memset(&cmd, 0, sizeof(cmd));
    cmd.bank_gen  = g_core.banks[hd3ID].generation;
    cmd.hd3_id    = hd3ID;
    cmd.midi_ch   = midiChannel;
    cmd.program   = midiProgram;
    cmd.note      = midiNote;
    cmd.sustain   = sustain;
    cmd.key_on_id = keyOnID;
    if (keyOnParam != NULL) {
        cmd.has_param = 1u;
        cmd.param     = *keyOnParam;
    }
    return _cellSnd3QueAddQue(CMD_NOTEON, &cmd, (uint32_t)sizeof(cmd));
}

int32_t cellSnd3NoteOff(uint32_t midiChannel, uint32_t midiNote,
                        uint32_t keyOnID)
{
    CmdNoteOff cmd;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (midiChannel >= 16u || midiNote > 127u)
        return CELL_SND3_ERROR_PARAM;

    memset(&cmd, 0, sizeof(cmd));
    cmd.midi_ch   = midiChannel;
    cmd.note      = midiNote;
    cmd.key_on_id = keyOnID;
    return _cellSnd3QueAddQue(CMD_NOTEOFF, &cmd, (uint32_t)sizeof(cmd));
}

uint32_t cellSnd3KeyOffByID(uint32_t keyOnID)
{
    CmdKeyOffByID cmd;

    if (!g_core.initialized)
        return (uint32_t)CELL_SND3_ERROR_NOTINIT;

    memset(&cmd, 0, sizeof(cmd));
    cmd.key_on_id = keyOnID;
    return (uint32_t)_cellSnd3QueAddQue(CMD_KEYOFF_BY_ID, &cmd,
                                        (uint32_t)sizeof(cmd));
}

int32_t cellSnd3SetSustainHold(uint32_t midiChannel, uint32_t sustainHold,
                               uint32_t ID)
{
    CmdSetSustainHold cmd;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (midiChannel >= 16u || sustainHold > PS3DK_SND3_ON)
        return CELL_SND3_ERROR_PARAM;

    memset(&cmd, 0, sizeof(cmd));
    cmd.midi_ch      = midiChannel;
    cmd.sustain_hold = sustainHold;
    cmd.key_on_id    = ID;
    return _cellSnd3QueAddQue(CMD_SET_SUSTAIN_HOLD, &cmd,
                              (uint32_t)sizeof(cmd));
}

int32_t cellSnd3VoiceSetReserveMode(uint32_t voiceNum, uint32_t reserveMode)
{
    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    return _cellSnd3VoiceSetReserveMode(voiceNum, reserveMode);
}

int32_t cellSnd3VoiceSetSustainHold(uint32_t voiceNum, uint32_t sustainHold)
{
    CmdVoiceU32 cmd;
    int32_t rc = check_managed_voice_arg(voiceNum);

    if (rc != CELL_OK)
        return rc;
    if (sustainHold > PS3DK_SND3_ON)
        return CELL_SND3_ERROR_PARAM;

    memset(&cmd, 0, sizeof(cmd));
    cmd.voice_num = voiceNum;
    cmd.value     = sustainHold;
    return _cellSnd3QueAddQue(CMD_VOICE_SET_SUSTAIN, &cmd,
                              (uint32_t)sizeof(cmd));
}

int32_t cellSnd3VoiceKeyOff(uint32_t voiceNum)
{
    CmdVoiceU32 cmd;
    int32_t rc = check_managed_voice_arg(voiceNum);

    if (rc != CELL_OK)
        return rc;

    memset(&cmd, 0, sizeof(cmd));
    cmd.voice_num = voiceNum;
    return _cellSnd3QueAddQue(CMD_VOICE_KEYOFF, &cmd, (uint32_t)sizeof(cmd));
}

int32_t cellSnd3VoiceAllKeyOff(void)
{
    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    return _cellSnd3QueAddQue(CMD_VOICE_ALL_KEYOFF, NULL, 0u);
}

int32_t cellSnd3VoiceSetPitch(uint32_t voiceNum, int32_t addPitch)
{
    CmdVoiceI32 cmd;
    int32_t rc = check_managed_voice_arg(voiceNum);

    if (rc != CELL_OK)
        return rc;

    memset(&cmd, 0, sizeof(cmd));
    cmd.voice_num = voiceNum;
    cmd.value     = addPitch;
    return _cellSnd3QueAddQue(CMD_VOICE_SET_PITCH, &cmd, (uint32_t)sizeof(cmd));
}

int32_t cellSnd3VoiceSetVelocity(uint32_t voiceNum, uint32_t velocity)
{
    CmdVoiceU32 cmd;
    int32_t rc = check_managed_voice_arg(voiceNum);

    if (rc != CELL_OK)
        return rc;
    if (velocity > 127u)
        return CELL_SND3_ERROR_PARAM;

    memset(&cmd, 0, sizeof(cmd));
    cmd.voice_num = voiceNum;
    cmd.value     = velocity;
    return _cellSnd3QueAddQue(CMD_VOICE_SET_VELOCITY, &cmd,
                              (uint32_t)sizeof(cmd));
}

int32_t cellSnd3VoiceSetPanpot(uint32_t voiceNum, uint32_t panpot)
{
    CmdVoiceU32 cmd;
    int32_t rc = check_managed_voice_arg(voiceNum);

    if (rc != CELL_OK)
        return rc;
    if (panpot > 127u)
        return CELL_SND3_ERROR_PARAM;

    memset(&cmd, 0, sizeof(cmd));
    cmd.voice_num = voiceNum;
    cmd.value     = panpot;
    return _cellSnd3QueAddQue(CMD_VOICE_SET_PANPOT, &cmd,
                              (uint32_t)sizeof(cmd));
}

int32_t cellSnd3VoiceSetPanpotEx(uint32_t voiceNum, uint32_t panpotEx)
{
    CmdVoiceU32 cmd;
    int32_t rc = check_managed_voice_arg(voiceNum);

    if (rc != CELL_OK)
        return rc;
    if (g_core.output_mode != PS3DK_SND3_OUTPUT_4CH)
        return CELL_SND3_ERROR_OUTPUTMODE;
    if (panpotEx > 127u)
        return CELL_SND3_ERROR_PARAM;

    memset(&cmd, 0, sizeof(cmd));
    cmd.voice_num = voiceNum;
    cmd.value     = panpotEx;
    return _cellSnd3QueAddQue(CMD_VOICE_SET_PANPOT_EX, &cmd,
                              (uint32_t)sizeof(cmd));
}

int32_t cellSnd3VoiceSetPitchBend(uint32_t voiceNum, uint32_t bendValue)
{
    CmdVoiceU32 cmd;
    int32_t rc = check_managed_voice_arg(voiceNum);

    if (rc != CELL_OK)
        return rc;
    if (bendValue > 16383u)
        return CELL_SND3_ERROR_PARAM;

    memset(&cmd, 0, sizeof(cmd));
    cmd.voice_num = voiceNum;
    cmd.value     = bendValue;
    return _cellSnd3QueAddQue(CMD_VOICE_SET_PITCH_BEND, &cmd,
                              (uint32_t)sizeof(cmd));
}

int32_t cellSnd3SetEffectType(uint16_t effectType, int16_t returnVol,
                              uint16_t delay, uint16_t feedback)
{
    CmdSetEffect cmd;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (effectType > PS3DK_SND3_EFFECT_MAX || delay > 127u || feedback > 127u)
        return CELL_SND3_ERROR_PARAM;

    memset(&cmd, 0, sizeof(cmd));
    cmd.effect_type = effectType;
    cmd.return_vol  = returnVol;
    cmd.delay       = delay;
    cmd.feedback    = feedback;
    return _cellSnd3QueAddQue(CMD_SET_EFFECT_TYPE, &cmd, (uint32_t)sizeof(cmd));
}

/* ---- Immediate queries & pitch service functions ------------------------ */

int32_t cellSnd3VoiceGetEnvelope(uint32_t voiceNum)
{
    uint16_t env = 0u;
    int32_t rc;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    rc = _cellSnd3VoiceGetEnvelope(voiceNum, &env);
    if (rc != CELL_OK)
        return rc;
    return (int32_t)env;
}

int32_t cellSnd3VoiceGetStatus(uint32_t voiceNum)
{
    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    return _cellSnd3VoiceGetVoiceStatus(voiceNum);
}

int32_t _cellSnd3GetVoiceByID(uint32_t key_on_id, uint32_t *voices_out,
                              uint32_t max_out, uint32_t *count_out)
{
    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    return _cellSnd3VoiceGetVoiceByID(key_on_id, voices_out, max_out, count_out);
}

int32_t _cellSnd3GetVoice(uint32_t midi_ch, uint32_t key_on_id,
                          uint32_t *voices_out, uint32_t max_out,
                          uint32_t *count_out)
{
    uint32_t by_ch[PS3DK_SND3_MAX_VOICES], by_id[PS3DK_SND3_MAX_VOICES];
    uint32_t n_ch = 0u, n_id = 0u;
    int32_t rc;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!count_out || midi_ch >= 16u || (max_out > 0u && !voices_out))
        return CELL_SND3_ERROR_PARAM;

    rc = _cellSnd3VoiceGetVoiceByChannel(midi_ch, by_ch, PS3DK_SND3_MAX_VOICES, &n_ch);
    if (rc != CELL_OK)
        return rc;
    rc = _cellSnd3VoiceGetVoiceByID(key_on_id, by_id, PS3DK_SND3_MAX_VOICES, &n_id);
    if (rc != CELL_OK)
        return rc;

    return intersect_voices(by_ch, n_ch, by_id, n_id,
                            voices_out, max_out, count_out);
}

int32_t cellSnd3GetVoice(uint32_t midiChannel, uint32_t keyOnID,
                         CellSnd3VoiceBitCtx *voiceBit)
{
    (void)keyOnID;
    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!voiceBit || midiChannel >= 16u)
        return CELL_SND3_ERROR_PARAM;
    /* Unsupported compatibility stub: CellSnd3VoiceBitCtx has no published
     * layout so writing a bitmask through it would be an unchecked memory
     * write. Never read or write through voiceBit; callers use
     * _cellSnd3GetVoice(). */
    return CELL_SND3_ERROR_SYNTH;
}

int32_t cellSnd3GetVoiceByID(uint32_t keyOnID, CellSnd3VoiceBitCtx *voiceBit)
{
    (void)keyOnID;
    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (!voiceBit)
        return CELL_SND3_ERROR_PARAM;
    /* Unsupported compatibility stub: CellSnd3VoiceBitCtx has no published
     * layout so writing a bitmask through it would be an unchecked memory
     * write. Never read or write through voiceBit; callers use
     * _cellSnd3GetVoiceByID(). */
    return CELL_SND3_ERROR_SYNTH;
}

uint16_t cellSnd3Note2Pitch(uint16_t center_note, uint16_t center_fine,
                            uint16_t note, int16_t fine)
{
    uint16_t pitch = 0u;

    if (_cellSnd3N2pNote2Pitch(center_note, center_fine, note, fine, &pitch) != CELL_OK)
        return 0u;
    return pitch;
}

uint16_t cellSnd3Pitch2Note(uint16_t center_note, uint16_t center_fine,
                            uint16_t pitch)
{
    uint16_t note = 0u, fine = 0u;

    if (_cellSnd3N2pPitch2Note(center_note, center_fine, pitch, &note, &fine) != CELL_OK)
        return 0u;
    return (uint16_t)(((note & 0xffu) << 8) | (fine & 0xffu));
}

/* ---- Request-queue command dispatcher & synthesis tick ------------------ */

static int32_t dispatch_tone_trigger(uint32_t cmd_id, const CmdToneTrigger *cmd)
{
    const Snd3BankSlot *bank;
    const CellSnd3KeyOnParam *kp = cmd->has_param ? &cmd->param : NULL;
    Ps3dkSnd3VoiceNoteCommon common;
    uint32_t voice = cmd->voice_num;
    uint8_t tone_pan = 64u, tone_pan_ex = 64u, eff_pan_ex;
    uint16_t base_pitch;
    int is_keyon = (cmd_id == CMD_KEYON_BY_TONE || cmd_id == CMD_VOICE_KEYON_BY_TONE);
    int auto_alloc = (cmd_id == CMD_NOTEON_BY_TONE || cmd_id == CMD_KEYON_BY_TONE);
    int32_t rc;

    if (cmd->hd3_id >= PS3DK_SND3_MAX_BANKS
        || !g_core.banks[cmd->hd3_id].in_use
        || g_core.banks[cmd->hd3_id].generation != cmd->bank_gen)
        return CELL_SND3_ERROR_HD3ID;
    bank = &g_core.banks[cmd->hd3_id];

    if (is_keyon) {
        const CellHd3ToneParamCtx *tone = NULL;
        uint32_t center_note;

        rc = _cellSnd3Sdhd3GetToneParam(bank->hd3, bank->hd3_size,
                                        cmd->tone_index, &tone);
        if (rc != CELL_OK)
            return rc;
        {
            const uint8_t *tb = (const uint8_t *)tone;
            center_note = ((uint32_t)tb[48] << 24) | ((uint32_t)tb[49] << 16)
                        | ((uint32_t)tb[50] << 8)  |  (uint32_t)tb[51];
            if (center_note > 127u)
                center_note = 60u;
        }
        rc = _cellSnd3VoiceGetNoteOnCommon(bank->hd3, bank->hd3_size,
                                           bank->bd3, bank->bd3_size,
                                           cmd->tone_index, center_note, kp, &common);
        if (rc != CELL_OK)
            return rc;
    } else {
        rc = _cellSnd3VoiceGetNoteOnCommon(bank->hd3, bank->hd3_size,
                                           bank->bd3, bank->bd3_size,
                                           cmd->tone_index, cmd->note_or_pitch,
                                           kp, &common);
        if (rc != CELL_OK)
            return rc;
    }

    if (auto_alloc) {
        rc = _cellSnd3VoiceAllocVoice(common.priority, common.group, &voice);
        if (rc != CELL_OK)
            return rc;
    }

    eff_pan_ex = common.pan_ex;
    if (is_keyon) {
        uint16_t target_pitch;

        rc = _cellSnd3VoiceKeyOnByTone(voice, bank->hd3, bank->hd3_size,
                                       bank->bd3, bank->bd3_size,
                                       cmd->tone_index, cmd->key_on_id, kp);
        if (rc != CELL_OK)
            return rc;
        base_pitch   = clamp_pitch_i64((int64_t)cmd->note_or_pitch);
        target_pitch = clamp_pitch_i64((int64_t)cmd->note_or_pitch
                                       + (kp ? (int64_t)kp->addPitch : 0));
        rc = _cellSnd3VoiceSetVoicePitch(voice, target_pitch);
        if (rc != CELL_OK)
            return rc;
        if (read_tone_base_pan(bank, cmd->tone_index, &tone_pan, &tone_pan_ex) == CELL_OK) {
            common.pan    = tone_pan;
            common.pan_ex = tone_pan_ex;
        }
        record_voice_meta(voice, &common, base_pitch, 1u);
    } else {
        rc = _cellSnd3VoiceNoteOnByTone(voice, bank->hd3, bank->hd3_size,
                                        bank->bd3, bank->bd3_size,
                                        cmd->tone_index, cmd->note_or_pitch,
                                        cmd->key_on_id, kp);
        if (rc != CELL_OK)
            return rc;
        base_pitch = common.pitch;
        if (kp && kp->addPitch != 0) {
            Ps3dkSnd3VoiceNoteCommon unoffset;
            if (_cellSnd3VoiceGetNoteOnCommon(bank->hd3, bank->hd3_size,
                                              bank->bd3, bank->bd3_size,
                                              cmd->tone_index, cmd->note_or_pitch,
                                              NULL, &unoffset) == CELL_OK)
                base_pitch = unoffset.pitch;
        }
        if (read_tone_base_pan(bank, cmd->tone_index, &tone_pan, &tone_pan_ex) == CELL_OK) {
            common.pan    = tone_pan;
            common.pan_ex = tone_pan_ex;
        }
        record_voice_meta(voice, &common, base_pitch, 0u);
    }

    if (g_core.output_mode == PS3DK_SND3_OUTPUT_4CH) {
        rc = _cellSnd3VoiceSetPanpotEx(voice, eff_pan_ex);
        if (rc != CELL_OK)
            return rc;
    }
    return CELL_OK;
}

static int32_t dispatch_note_on(const CmdNoteOn *cmd)
{
    const Snd3BankSlot *bank;
    const CellSnd3KeyOnParam *kp = cmd->has_param ? &cmd->param : NULL;
    const CellHd3ProgramParamCtx *pg = NULL;
    const uint8_t *pb;
    uint32_t tc, k, triggered = 0u;
    int32_t rc, last_err = CELL_OK;

    if (cmd->hd3_id >= PS3DK_SND3_MAX_BANKS
        || !g_core.banks[cmd->hd3_id].in_use
        || g_core.banks[cmd->hd3_id].generation != cmd->bank_gen)
        return CELL_SND3_ERROR_HD3ID;
    bank = &g_core.banks[cmd->hd3_id];

    rc = check_core_backend_ready();
    if (rc != CELL_OK)
        return rc;

    rc = _cellSnd3Sdhd3GetProgramParam(bank->hd3, bank->hd3_size,
                                       cmd->program, &pg);
    if (rc != CELL_OK)
        return rc;

    pb = (const uint8_t *)pg;
    tc = ((uint32_t)pb[0] << 24) | ((uint32_t)pb[1] << 16)
       | ((uint32_t)pb[2] << 8)  |  (uint32_t)pb[3];

    /* Trigger each covering tone directly so every newly allocated voice
     * captures its own tone pitch, pan, panEx, and sustain hold without
     * touching any earlier pending voices that happen to share keyOnID. */
    for (k = 0; k < tc; ++k) {
        uint32_t ti = ((uint32_t)pb[16u + k * 4u] << 24)
                    | ((uint32_t)pb[17u + k * 4u] << 16)
                    | ((uint32_t)pb[18u + k * 4u] << 8)
                    |  (uint32_t)pb[19u + k * 4u];
        Ps3dkSnd3VoiceNoteCommon common;
        uint32_t voice = 0u;
        uint8_t tp = 64u, tpe = 64u, eff_pan_ex;
        uint16_t base_pitch;

        if (_cellSnd3VoiceGetNoteOnCommon(bank->hd3, bank->hd3_size,
                                          bank->bd3, bank->bd3_size,
                                          ti, cmd->note, kp, &common) != CELL_OK)
            continue;
        rc = _cellSnd3VoiceAllocVoice(common.priority, common.group, &voice);
        if (rc != CELL_OK) {
            last_err = rc;
            continue;
        }
        rc = _cellSnd3VoiceNoteOnByTone(voice, bank->hd3, bank->hd3_size,
                                        bank->bd3, bank->bd3_size,
                                        ti, cmd->note, cmd->key_on_id, kp);
        if (rc != CELL_OK)
            return rc;
        rc = ps3dk_snd3_voice_set_channel(voice, 0u, cmd->midi_ch);
        if (rc != CELL_OK)
            return rc;
        rc = _cellSnd3VoiceSetSustainHold(voice, cmd->sustain);
        if (rc != CELL_OK)
            return rc;

        eff_pan_ex = common.pan_ex;
        base_pitch = common.pitch;
        if (kp && kp->addPitch != 0) {
            Ps3dkSnd3VoiceNoteCommon unoffset;
            if (_cellSnd3VoiceGetNoteOnCommon(bank->hd3, bank->hd3_size,
                                              bank->bd3, bank->bd3_size,
                                              ti, cmd->note, NULL, &unoffset) == CELL_OK)
                base_pitch = unoffset.pitch;
        }
        if (read_tone_base_pan(bank, ti, &tp, &tpe) == CELL_OK) {
            common.pan    = tp;
            common.pan_ex = tpe;
        }
        record_voice_meta(voice, &common, base_pitch, 0u);

        if (g_core.output_mode == PS3DK_SND3_OUTPUT_4CH) {
            rc = _cellSnd3VoiceSetPanpotEx(voice, eff_pan_ex);
            if (rc != CELL_OK)
                return rc;
        }
        ++triggered;
    }

    if (triggered == 0u)
        return last_err != CELL_OK ? last_err : CELL_SND3_ERROR_VOICENUM;
    return CELL_OK;
}

static int32_t dispatch_command(uint32_t cmd_id, const uint8_t *buf, uint32_t size)
{
    uint32_t i;

    switch (cmd_id) {
    case CMD_NOTEON_BY_TONE:
    case CMD_KEYON_BY_TONE:
    case CMD_VOICE_NOTEON_BY_TONE:
    case CMD_VOICE_KEYON_BY_TONE:
    {
        CmdToneTrigger cmd;
        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        return dispatch_tone_trigger(cmd_id, &cmd);
    }
    case CMD_NOTEON:
    {
        CmdNoteOn cmd;
        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        return dispatch_note_on(&cmd);
    }
    case CMD_NOTEOFF:
    {
        CmdNoteOff cmd;
        uint32_t by_midi[PS3DK_SND3_MAX_VOICES], by_id[PS3DK_SND3_MAX_VOICES];
        uint32_t both[PS3DK_SND3_MAX_VOICES];
        uint32_t nm = 0u, ni = 0u, nb = 0u;
        int32_t rc;

        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        rc = _cellSnd3VoiceGetVoiceByMidi(cmd.midi_ch, cmd.note, by_midi,
                                          PS3DK_SND3_MAX_VOICES, &nm);
        if (rc != CELL_OK)
            return rc;
        rc = _cellSnd3VoiceGetVoiceByID(cmd.key_on_id, by_id,
                                        PS3DK_SND3_MAX_VOICES, &ni);
        if (rc != CELL_OK)
            return rc;
        (void)intersect_voices(by_midi, nm, by_id, ni, both,
                               PS3DK_SND3_MAX_VOICES, &nb);
        for (i = 0; i < nb; ++i) {
            rc = _cellSnd3VoiceKeyoff(both[i]);
            if (is_hard_dispatch_error(rc))
                return rc;
        }
        return CELL_OK;
    }
    case CMD_KEYOFF_BY_ID:
    {
        CmdKeyOffByID cmd;
        uint32_t by_id[PS3DK_SND3_MAX_VOICES];
        uint32_t ni = 0u;
        int32_t rc;

        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        rc = _cellSnd3VoiceGetVoiceByID(cmd.key_on_id, by_id,
                                        PS3DK_SND3_MAX_VOICES, &ni);
        if (rc != CELL_OK)
            return rc;
        for (i = 0; i < ni; ++i) {
            rc = _cellSnd3VoiceKeyoff(by_id[i]);
            if (is_hard_dispatch_error(rc))
                return rc;
        }
        return CELL_OK;
    }
    case CMD_SET_SUSTAIN_HOLD:
    {
        CmdSetSustainHold cmd;
        uint32_t matched[PS3DK_SND3_MAX_VOICES];
        uint32_t nm = 0u;
        int32_t rc;

        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        rc = _cellSnd3GetVoice(cmd.midi_ch, cmd.key_on_id, matched,
                               PS3DK_SND3_MAX_VOICES, &nm);
        if (rc != CELL_OK)
            return rc;
        for (i = 0; i < nm; ++i) {
            rc = _cellSnd3VoiceSetSustainHold(matched[i], cmd.sustain_hold);
            if (is_hard_dispatch_error(rc))
                return rc;
        }
        return CELL_OK;
    }
    case CMD_VOICE_SET_SUSTAIN:
    {
        CmdVoiceU32 cmd;
        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        return _cellSnd3VoiceSetSustainHold(cmd.voice_num, cmd.value);
    }
    case CMD_VOICE_KEYOFF:
    {
        CmdVoiceU32 cmd;
        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        return _cellSnd3VoiceKeyoff(cmd.voice_num);
    }
    case CMD_VOICE_ALL_KEYOFF:
        if (size != 0u)
            return CELL_SND3_ERROR_FORMAT;
        return _cellSnd3VoiceAllKeyOff();
    case CMD_VOICE_SET_PITCH:
    {
        CmdVoiceI32 cmd;
        uint16_t target;

        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        if (cmd.voice_num >= g_core.max_voice)
            return CELL_SND3_ERROR_VOICENUM;
        target = clamp_pitch_i64((int64_t)g_core.voice_base_pitch[cmd.voice_num]
                                 + (int64_t)cmd.value);
        return _cellSnd3VoiceSetVoicePitch(cmd.voice_num, target);
    }
    case CMD_VOICE_SET_VELOCITY:
    {
        CmdVoiceU32 cmd;
        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        return _cellSnd3VoiceSetVoiceVelocity(cmd.voice_num, (uint8_t)cmd.value);
    }
    case CMD_VOICE_SET_PANPOT:
    {
        CmdVoiceU32 cmd;
        uint8_t eff;

        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        if (cmd.voice_num >= g_core.max_voice)
            return CELL_SND3_ERROR_VOICENUM;
        eff = clamp_u7_i32((int32_t)g_core.voice_tone_pan[cmd.voice_num]
                           + (int32_t)cmd.value - 64);
        return _cellSnd3VoiceSetPanpot(cmd.voice_num, eff);
    }
    case CMD_VOICE_SET_PANPOT_EX:
    {
        CmdVoiceU32 cmd;
        uint8_t eff;

        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        if (cmd.voice_num >= g_core.max_voice)
            return CELL_SND3_ERROR_VOICENUM;
        eff = clamp_u7_i32((int32_t)g_core.voice_tone_pan_ex[cmd.voice_num]
                           + (int32_t)cmd.value - 64);
        return _cellSnd3VoiceSetPanpotEx(cmd.voice_num, eff);
    }
    case CMD_VOICE_SET_PITCH_BEND:
    {
        CmdVoiceU32 cmd;

        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        if (cmd.voice_num >= g_core.max_voice)
            return CELL_SND3_ERROR_VOICENUM;
        /* Pitch bend applies only to note-triggered voices (not fixed-pitch KeyOn). */
        if (g_core.voice_fixed_pitch[cmd.voice_num])
            return CELL_OK;
        return _cellSnd3VoiceSetPitchBend(cmd.voice_num, (int32_t)cmd.value);
    }
    case CMD_SET_EFFECT_TYPE:
    {
        CmdSetEffect cmd;
        int32_t rc;

        if (size != sizeof(cmd))
            return CELL_SND3_ERROR_FORMAT;
        _cellSnd3Memcpy(&cmd, buf, sizeof(cmd));
        rc = _cellSnd3ComSetEffectType(cmd.effect_type, cmd.delay, cmd.feedback);
        if (rc != CELL_OK)
            return rc;
        if (g_core.output_mode == PS3DK_SND3_OUTPUT_4CH)
            rc = _cellSnd3ComSetEffectVolumeEx(cmd.return_vol, cmd.return_vol,
                                               cmd.return_vol, cmd.return_vol);
        else
            rc = _cellSnd3ComSetEffectVolume(cmd.return_vol, cmd.return_vol);
        if (rc != CELL_OK)
            return rc;
        g_core.effect_active     = (cmd.effect_type != PS3DK_SND3_EFFECT_OFF) ? 1 : 0;
        g_core.effect_return_vol = cmd.return_vol;
        return CELL_OK;
    }
    default:
        return CELL_SND3_ERROR_FORMAT;
    }
}

static int32_t synth_common(float *pOutL, float *pOutR,
                            float *pOutRL, float *pOutRR,
                            uint32_t want_mode)
{
    uint8_t payload[CORE_CMD_PAYLOAD_MAX];
    uint32_t cmd_id = 0u, sz = 0u;
    int32_t rc;

    if (!g_core.initialized)
        return CELL_SND3_ERROR_NOTINIT;
    if (g_core.output_mode != want_mode)
        return CELL_SND3_ERROR_OUTPUTMODE;
    if (!pOutL || !pOutR)
        return CELL_SND3_ERROR_PARAM;
    if (want_mode == PS3DK_SND3_OUTPUT_4CH && (!pOutRL || !pOutRR))
        return CELL_SND3_ERROR_PARAM;

    /* Check backend readiness and voice-count parity before swapping/draining
     * the request queue or touching output buffers. */
    rc = check_core_backend_ready();
    if (rc != CELL_OK)
        return rc;

    rc = _cellSnd3QueChangeActiveQue();
    if (rc != CELL_OK)
        return rc;

    for (;;) {
        rc = _cellSnd3QueReadQue(&cmd_id, payload, (uint32_t)sizeof(payload), &sz);
        if (rc == 1)
            break; /* empty */
        if (rc < 0)
            return rc;
        rc = dispatch_command(cmd_id, payload, sz);
        if (is_hard_dispatch_error(rc))
            return rc;
    }

    rc = ps3dk_snd3_smf_tick_all();
    if (rc != CELL_OK)
        return rc;

    rc = _cellSnd3VoiceRefresh();
    if (rc != CELL_OK)
        return rc;

    rc = _cellSnd3ComSynth(pOutL, pOutR, pOutRL, pOutRR,
                           PS3DK_SND3_SAMPLES_PER_TICK);
    if (rc != CELL_OK)
        return rc;

    return _cellSnd3VoiceRefreshEnv();
}

int32_t cellSnd3Synthesis(float *pOutL, float *pOutR)
{
    return synth_common(pOutL, pOutR, NULL, NULL, PS3DK_SND3_OUTPUT_2CH);
}

int32_t cellSnd3SynthesisEx(float *pOutL, float *pOutR,
                            float *pOutRL, float *pOutRR)
{
    return synth_common(pOutL, pOutR, pOutRL, pOutRR, PS3DK_SND3_OUTPUT_4CH);
}
