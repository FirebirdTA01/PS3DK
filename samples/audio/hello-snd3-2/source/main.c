/* hello-snd3-2 -- CPU-only console-safe verification of libsnd3 Batch 2
 * (34 voice-management symbols).
 *
 * Exercises reservation, allocation priority and group mutual exclusion,
 * sustain hold, pitch/bend/velocity/pan/panEx controls, voice lookups, and
 * synthesis tick refresh into float PCM buffers, then plays a short melody
 * through the voice manager and a cellAudio port so it can be heard.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cell/snd3.h>
#ifdef __PPU__
#include "snd3_audio_out.h"
#include "snd3_listen.h"
#endif

static uint32_t g_checks;
static uint32_t g_failures;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(cond)) {                                                        \
            ++g_failures;                                                     \
            printf("hello-snd3-2: FAIL [%u] %s\n", g_checks, (msg));          \
        }                                                                     \
    } while (0)

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

/* Minimal big-endian HD3 with 2 programs and 2 tones:
 *   - Program 0 -> Tone 0 (VAG 0, priority 60, group 0, centerNote 60, bend +/-2)
 *   - Program 1 -> Tone 1 (VAG 0, priority 80, group 5, centerNote 60, bend +/-2)
 */
static uint8_t g_hd3[0x480];

static void build_test_hd3(void)
{
    const uint32_t pg_off   = 0x040u;
    const uint32_t pg0_off  = 0x260u;
    const uint32_t pg1_off  = 0x278u;
    const uint32_t tn_off   = 0x290u;
    const uint32_t va_off   = 0x390u;
    uint32_t i;

    memset(g_hd3, 0, sizeof(g_hd3));

    /* P3HD */
    put_be32(g_hd3 + 0,  CELL_HD3_ID_COMMON_U32);
    put_be32(g_hd3 + 4,  56u);
    put_be32(g_hd3 + 8,  CELL_HD3_VERSION_1_0);
    put_be32(g_hd3 + 16, pg_off);
    put_be32(g_hd3 + 20, tn_off);
    put_be32(g_hd3 + 24, va_off);

    /* P3PG */
    put_be32(g_hd3 + pg_off + 0, CELL_HD3_ID_PROGRAM_U32);
    put_be32(g_hd3 + pg_off + 4, 584u);
    for (i = 0; i < CELL_HD3_MAX_PROGRAMS; ++i)
        put_be32(g_hd3 + pg_off + 32u + i * 4u, CELL_HD3_UNUSED_INDEX);
    put_be32(g_hd3 + pg_off + 32u + 0u, pg0_off);
    put_be32(g_hd3 + pg_off + 32u + 4u, pg1_off);

    /* Program 0 -> Tone 0 */
    put_be32(g_hd3 + pg0_off + 0,  1u);
    put_be32(g_hd3 + pg0_off + 16, 0u);
    /* Program 1 -> Tone 1 (group 5) */
    put_be32(g_hd3 + pg1_off + 0,  1u);
    put_be32(g_hd3 + pg1_off + 16, 1u);

    /* P3TN (indices 0..1) */
    put_be32(g_hd3 + tn_off + 0,  CELL_HD3_ID_TONE_U32);
    put_be32(g_hd3 + tn_off + 4,  32u - 8u + 2u * (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 8,  (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 16, 0u);
    put_be32(g_hd3 + tn_off + 20, 1u);

    /* Tone 0 */
    {
        uint8_t *t0 = g_hd3 + tn_off + 32u;
        put_be32(t0 + 0,  0u);
        put_be32(t0 + 4,  60u);   /* priority */
        put_be32(t0 + 8,  0u);    /* group */
        put_be32(t0 + 16, 0u);    /* note_low */
        put_be32(t0 + 20, 127u);  /* note_high */
        put_be32(t0 + 32, 4096u); /* volume */
        put_be32(t0 + 36, 64u);   /* panpot */
        put_be32(t0 + 48, 60u);   /* centerNote */
        put_be32(t0 + 64, 2u);    /* bendRange_lower */
        put_be32(t0 + 68, 2u);    /* bendRange_upper */
        put_be32(t0 + 96, 64u);   /* panpotEx */
    }
    /* Tone 1 (mutual-exclusion group 5, priority 80) */
    {
        uint8_t *t1 = g_hd3 + tn_off + 32u + sizeof(CellHd3ToneParamCtx);
        put_be32(t1 + 0,  0u);
        put_be32(t1 + 4,  80u);
        put_be32(t1 + 8,  5u);
        put_be32(t1 + 16, 0u);
        put_be32(t1 + 20, 127u);
        put_be32(t1 + 32, 4096u);
        put_be32(t1 + 36, 64u);
        put_be32(t1 + 48, 60u);
        put_be32(t1 + 64, 2u);
        put_be32(t1 + 68, 2u);
        put_be32(t1 + 96, 64u);
    }

    /* P3VA (index 0..0) */
    put_be32(g_hd3 + va_off + 0,  CELL_HD3_ID_VAG_U32);
    put_be32(g_hd3 + va_off + 4,  32u - 8u + (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(g_hd3 + va_off + 8,  (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(g_hd3 + va_off + 16, 0u);
    put_be32(g_hd3 + va_off + 20, 0u);
    put_be32(g_hd3 + va_off + 32u + 0, 0u);
    put_be32(g_hd3 + va_off + 32u + 4, 48000u);
    put_be32(g_hd3 + va_off + 32u + 8, 32u);
}

static const uint8_t g_vag_loop[32] = {
    0x02, 0x04,
    0x44, 0x66, 0x64, 0x20, 0xec, 0xaa, 0xac, 0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xac,
    0x02, 0x03,
    0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xaa, 0xce, 0x02, 0x46, 0x64, 0x20, 0xec, 0xaa
};

static float g_out_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_r[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rl[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rr[PS3DK_SND3_SAMPLES_PER_TICK];

static float peak_abs(const float *buf, uint32_t n)
{
    float p = 0.0f;
    for (uint32_t i = 0; i < n; ++i) {
        float a = buf[i] < 0.0f ? -buf[i] : buf[i];
        if (!isfinite(buf[i]))
            return -1.0f;
        if (a > p)
            p = a;
    }
    return p;
}

static void tick_synth(int quad)
{
    (void)_cellSnd3VoiceRefresh();
    if (quad)
        (void)_cellSnd3ComSynth(g_out_l, g_out_r, g_out_rl, g_out_rr,
                                PS3DK_SND3_SAMPLES_PER_TICK);
    else
        (void)_cellSnd3ComSynth(g_out_l, g_out_r, NULL, NULL,
                                PS3DK_SND3_SAMPLES_PER_TICK);
    (void)_cellSnd3VoiceRefreshEnv();
}

#ifdef __PPU__ /* listening helpers: target only (the host suites build the checks) */
/* Listening phase: the shared melody through the voice manager. */
static uint8_t g_listen_hd3[sizeof(g_hd3)];

typedef struct { uint32_t tick; uint32_t notes; CellSnd3KeyOnParam *kp; } voice_listen_t;

static int render_voice_melody(float *l, float *r, void *ctx)
{
    voice_listen_t *c = (voice_listen_t *)ctx;
    int32_t rc;
    const int off = snd3_listen_note_off_at(c->tick);
    if (off >= 0 && (rc = _cellSnd3VoiceNoteOff(0u, 0u, snd3_listen_notes[off])) != CELL_OK)
        return (int)rc;
    const int on = snd3_listen_note_on_at(c->tick);
    if (on >= 0) {
        uint32_t voice = 0;
        rc = _cellSnd3VoiceNoteOn(g_listen_hd3, sizeof(g_listen_hd3), snd3_listen_vag, sizeof(snd3_listen_vag),
                                  0u, snd3_listen_notes[on], 5000u + (uint32_t)on, 0u, 0u, c->kp, &voice);
        if (rc != CELL_OK)
            return (int)rc;
        c->notes++;
    }
    c->tick++;
    if ((rc = _cellSnd3VoiceRefresh()) != CELL_OK)
        return (int)rc;
    if ((rc = _cellSnd3ComSynth(l, r, NULL, NULL, PS3DK_SND3_SAMPLES_PER_TICK)) != CELL_OK)
        return (int)rc;
    rc = _cellSnd3VoiceRefreshEnv();
    return rc == CELL_OK ? 0 : (int)rc;
}
#endif /* __PPU__ */

int main(void)
{
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    Ps3dkSnd3VoiceNoteCommon common;
    uint32_t v = 0, v1 = 0, v2 = 0, st = 0, ef = 0;
    uint32_t found[8], cnt = 0;
    uint16_t env = 0;

    build_test_hd3();

    /* Backend + voice manager init (4 voices for easy stealing/reservation tests). */
    CHECK(_cellSnd3ComInit(4u, PS3DK_SND3_SAMPLES_PER_TICK) == CELL_OK, "com init");
    CHECK(_cellSnd3VoiceInit(0u) == CELL_SND3_ERROR_PARAM, "voice init 0 rejected");
    CHECK(_cellSnd3VoiceInit(4u) == CELL_OK, "voice init 4");

    /* Reservation & reserve mode checks. */
    CHECK(_cellSnd3VoiceSetReserveMode(3u, 2u) == CELL_SND3_ERROR_PARAM, "reserve bad mode");
    CHECK(_cellSnd3VoiceSetReservedVoice(3u, 1u) == CELL_OK, "reserve voice 3");
    CHECK(_cellSnd3VoiceGetStatus(3u, &st) == CELL_OK
          && st == PS3DK_SND3_VOICESTATUS_RESERVED, "voice 3 RESERVED");
    CHECK(_cellSnd3VoiceGetVoiceStatus(3u) == (int32_t)PS3DK_SND3_VOICESTATUS_RESERVED,
          "getVoiceStatus RESERVED");
    CHECK(_cellSnd3VoiceKeyoff(3u) == CELL_SND3_ERROR_RESERVEDVOICE, "keyoff reserved fails");
    CHECK(_cellSnd3VoiceSetVoicePitch(3u, 0x1000u) == CELL_SND3_ERROR_RESERVEDVOICE,
          "setVoicePitch reserved fails");
    CHECK(_cellSnd3VoiceSetReserveMode(3u, 0u) == CELL_OK, "unreserve voice 3");
    CHECK(_cellSnd3VoiceGetVoiceStatus(3u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "voice 3 back to IDLE");

    /* Note-on common extraction. */
    CHECK(_cellSnd3VoiceGetNoteOnCommon(g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop),
                                        0u, 72u, &kp, &common) == CELL_OK
          && common.pitch == 0x2000u && common.vag_size == 32u && common.is_noise == 0u,
          "getNoteOnCommon +1 oct");

    /* Direct NoteOnByTone + KeyOnByTone + tick refresh + PCM verification. */
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop),
                                     0u, 60u, 1001u, &kp) == CELL_OK,
          "noteOnByTone v0");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEON,
          "v0 NOTEON before refresh");
    CHECK(_cellSnd3VoiceKeyOnByTone(1u, g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop),
                                    0u, 1002u, &kp) == CELL_OK,
          "keyOnByTone v1");
    tick_synth(0);
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
          "v0 BUSY after refresh");
    CHECK(_cellSnd3VoiceGetEnvelope(0u, &env) == CELL_OK && env > 0u, "v0 env > 0");
    CHECK(_cellSnd3VoiceGetEndFlag(0u, &ef) == CELL_OK && ef == 0u, "v0 endFlag 0");
    CHECK(cellSnd3VoiceGetEndFlag(0u) == 0, "public cellSnd3VoiceGetEndFlag 0");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "2ch PCM active from managed voices");

    /* Live controls: pitch, bend, velocity, pan, panEx (4ch). */
    CHECK(_cellSnd3VoiceSetPitch(0u, 0x1200u) == CELL_OK, "setPitch");
    CHECK(_cellSnd3VoiceSetVoicePitch(0u, 0x1400u) == CELL_OK, "setVoicePitch");
    CHECK(_cellSnd3VoiceSetPitchBend(0u, 16383) == CELL_OK, "setPitchBend up");
    CHECK(_cellSnd3VoiceSetPitchBend(0u, 16384) == CELL_SND3_ERROR_PARAM, "setPitchBend OOB");
    CHECK(_cellSnd3VoiceSetVelocity(0u, 110u) == CELL_OK, "setVelocity");
    CHECK(_cellSnd3VoiceSetVoiceVelocity(0u, 120u) == CELL_OK, "setVoiceVelocity");
    CHECK(_cellSnd3VoiceSetPan(0u, 32u) == CELL_OK, "setPan");
    CHECK(_cellSnd3VoiceSetPanpot(0u, 64u) == CELL_OK, "setPanpot");
    CHECK(_cellSnd3VoiceSetPanEx(0u, 96u) == CELL_OK, "setPanEx");
    CHECK(_cellSnd3VoiceSetPanpotEx(0u, 64u) == CELL_OK, "setPanpotEx");
    tick_synth(1);
    CHECK(peak_abs(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK) > 0.005f
          && peak_abs(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK) > 0.005f,
          "4ch rear PCM active after panEx");

    /* Sustain hold lifecycle: hold ON -> keyoff -> SUSTAIN -> hold OFF -> NOTEOFF -> RELEASE -> IDLE. */
    CHECK(_cellSnd3VoiceSetSustain(0u, 1u) == CELL_OK, "setSustain on");
    CHECK(_cellSnd3VoiceSetSustainHold(0u, 1u) == CELL_OK, "setSustainHold on");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "keyoff under sustain");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_SUSTAIN,
          "v0 enters SUSTAIN");
    CHECK(_cellSnd3VoiceSetSustainHold(0u, 0u) == CELL_OK, "release sustain hold");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEOFF,
          "v0 enters NOTEOFF");
    for (int t = 0; t < 5; ++t)
        tick_synth(0);
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1, "v0 returned to IDLE and endFlag=1");

    /* Program NoteOn + lookups (ID, group, MIDI, channel, channel2) + group mutual exclusion. */
    CHECK(_cellSnd3VoiceNoteOn(g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop),
                               1u, 64u, 2001u, 7u, 3u, &kp, &v1) == CELL_OK,
          "noteOn prog 1 (group 5)");
    tick_synth(0);
    CHECK(_cellSnd3VoiceGetVoiceByID(2001u, found, 8u, &cnt) == CELL_OK
          && cnt == 1u && found[0] == v1, "getVoiceByID");
    CHECK(_cellSnd3VoiceGetVoiceByGroup(5u, found, 8u, &cnt) == CELL_OK
          && cnt == 1u && found[0] == v1, "getVoiceByGroup");
    CHECK(_cellSnd3VoiceGetVoiceByMidi(3u, 64u, found, 8u, &cnt) == CELL_OK
          && cnt == 1u && found[0] == v1, "getVoiceByMidi");
    CHECK(_cellSnd3VoiceGetVoiceByChannel(3u, found, 8u, &cnt) == CELL_OK
          && cnt == 1u && found[0] == v1, "getVoiceByChannel");
    CHECK(_cellSnd3VoiceGetVoiceByChannel2(7u, 3u, found, 8u, &cnt) == CELL_OK
          && cnt == 1u && found[0] == v1, "getVoiceByChannel2");

    /* Trigger another note in group 5 -> must key-off v1 via mutual exclusion. */
    CHECK(_cellSnd3VoiceNoteOn(g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop),
                               1u, 67u, 2002u, 7u, 3u, &kp, &v2) == CELL_OK,
          "second noteOn in group 5");
    CHECK(_cellSnd3VoiceGetVoiceStatus(v1) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEOFF,
          "group 5 mutual exclusion keyed off v1");

    /* AllocVoice + NoteOff + AllKeyOff. */
    CHECK(_cellSnd3VoiceAllocVoice(90u, 0u, &v) == CELL_OK && v < 4u, "allocVoice");
    tick_synth(0);
    CHECK(_cellSnd3VoiceNoteOff(7u, 3u, 67u) == CELL_OK, "noteOff smf 7 ch 3 note 67");
    CHECK(_cellSnd3VoiceGetVoiceStatus(v2) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEOFF,
          "v2 keyed off by noteOff");
    CHECK(_cellSnd3VoiceAllKeyOff() == CELL_OK, "allKeyOff");
    for (int t = 0; t < 6; ++t)
        tick_synth(0);
    CHECK(_cellSnd3VoiceGetVoiceByID(1002u, found, 8u, &cnt) == CELL_OK && cnt == 0u,
          "all voices reclaimed after allKeyOff");

#ifdef __PPU__ /* listening phase: target only (the host suites build the checks) */
    /* Listen: the shared melody through the voice manager (NoteOn / NoteOff
     * per note on a sine-voiced copy of the test bank) and a cellAudio port. */
    {
        snd3_audio_out_t out;
        voice_listen_t vl = { 0u, 0u, &kp };
        snd3_listen_make_vag();
        memcpy(g_listen_hd3, g_hd3, sizeof(g_hd3));
        snd3_listen_patch_hd3(g_listen_hd3, 0x390u);
        const int open_rc = snd3_audio_out_open(&out);
        CHECK(open_rc == 0, "audio port open");
        if (open_rc == 0)
            CHECK(snd3_audio_out_play(&out, SND3_LISTEN_TICKS, render_voice_melody, &vl) == 0,
                  "melody played through the audio port");
        CHECK(vl.notes == SND3_LISTEN_NOTES, "all sixteen notes started");
        CHECK(snd3_audio_out_close(&out) == 0, "audio port closed cleanly");
        CHECK(_cellSnd3VoiceAllKeyOff() == CELL_OK, "allKeyOff after playback");
    }

#endif /* __PPU__ */
    CHECK(_cellSnd3ComExit() == CELL_OK, "com exit");

    if (g_failures == 0) {
        printf("SND3_2_OK checks=%u\n", g_checks);
        return 0;
    }
    printf("SND3_2_FAIL checks=%u failures=%u\n", g_checks, g_failures);
    return 1;
}
