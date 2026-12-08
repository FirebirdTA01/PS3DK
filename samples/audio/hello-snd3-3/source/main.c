/* hello-snd3-3 -- CPU-only console-safe verification of libsnd3 Batch 3
 * (32 implemented core API symbols: 28 documented public cellSnd3* core entry
 * points plus 4 bounded internal bind/query helpers; plus checks that the 3
 * documented unsupported opaque-context compatibility stubs return
 * CELL_SND3_ERROR_SYNTH without touching caller buffers).
 *
 * Renders 2ch and 4ch float PCM through the double-buffered request queue,
 * then plays a short melody through the core API and a cellAudio port so it
 * can be heard.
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
            printf("hello-snd3-3: FAIL [%u] %s\n", g_checks, (msg));          \
        }                                                                     \
    } while (0)

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static uint8_t g_hd3[0x480];

static void build_test_hd3(void)
{
    const uint32_t pg_off  = 0x040u;
    const uint32_t pg0_off = 0x260u;
    const uint32_t pg1_off = 0x278u;
    const uint32_t tn_off  = 0x290u;
    const uint32_t va_off  = 0x390u;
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

    /* Program 0 -> Tone 0; Program 1 -> Tone 1 */
    put_be32(g_hd3 + pg0_off + 0,  1u);
    put_be32(g_hd3 + pg0_off + 16, 0u);
    put_be32(g_hd3 + pg1_off + 0,  1u);
    put_be32(g_hd3 + pg1_off + 16, 1u);

    /* P3TN (indices 0..1) */
    put_be32(g_hd3 + tn_off + 0,  CELL_HD3_ID_TONE_U32);
    put_be32(g_hd3 + tn_off + 4,  32u - 8u + 2u * (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 8,  (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 16, 0u);
    put_be32(g_hd3 + tn_off + 20, 1u);

    /* Tone 0 (VAG 0, priority 60, group 0, center 60, bend +/-2) */
    {
        uint8_t *t0 = g_hd3 + tn_off + 32u;
        put_be32(t0 + 0,  0u);
        put_be32(t0 + 4,  60u);
        put_be32(t0 + 8,  0u);
        put_be32(t0 + 16, 0u);
        put_be32(t0 + 20, 127u);
        put_be32(t0 + 32, 4096u);
        put_be32(t0 + 36, 64u);
        put_be32(t0 + 48, 60u);
        put_be32(t0 + 64, 2u);
        put_be32(t0 + 68, 2u);
        put_be32(t0 + 96, 64u);
    }
    /* Tone 1 (VAG 0, priority 80, group 3, center 60, bend +/-2) */
    {
        uint8_t *t1 = g_hd3 + tn_off + 32u + sizeof(CellHd3ToneParamCtx);
        put_be32(t1 + 0,  0u);
        put_be32(t1 + 4,  80u);
        put_be32(t1 + 8,  3u);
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

static uint8_t g_q0[1024];
static uint8_t g_q1[1024];
static float g_out_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_r[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rl[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rr[PS3DK_SND3_SAMPLES_PER_TICK];

static float peak_abs(const float *buf, uint32_t n)
{
    float p = 0.0f;
    uint32_t i;

    for (i = 0; i < n; ++i) {
        float a = buf[i] < 0.0f ? -buf[i] : buf[i];
        if (!isfinite(buf[i]))
            return -1.0f;
        if (a > p)
            p = a;
    }
    return p;
}

#ifdef __PPU__ /* listening helpers: target only (the host suites build the checks) */
/* Listening phase: the shared melody through the core API. */
static uint8_t g_listen_hd3[sizeof(g_hd3)];

typedef struct { uint32_t tick; uint32_t notes; uint32_t hd3; CellSnd3KeyOnParam *kp; } core_listen_t;

static int render_core_melody(float *l, float *r, void *ctx)
{
    core_listen_t *c = (core_listen_t *)ctx;
    int32_t rc;
    const int off = snd3_listen_note_off_at(c->tick);
    if (off >= 0 && (rc = cellSnd3NoteOff(0u, snd3_listen_notes[off], 6000u + (uint32_t)off)) != CELL_OK)
        return (int)rc;
    const int on = snd3_listen_note_on_at(c->tick);
    if (on >= 0) {
        rc = cellSnd3NoteOn(c->hd3, 0u, 0u, snd3_listen_notes[on], PS3DK_SND3_OFF, c->kp, 6000u + (uint32_t)on);
        if (rc != CELL_OK)
            return (int)rc;
        c->notes++;
    }
    c->tick++;
    rc = cellSnd3Synthesis(l, r);
    return rc == CELL_OK ? 0 : (int)rc;
}
#endif /* __PPU__ */

int main(void)
{
    CellSnd3RequestQueueCtx q = { g_q0, sizeof(g_q0), g_q1, sizeof(g_q1) };
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    uint8_t opaque_buf[16];
    uint8_t opaque_expect[16];
    uint32_t found[8];
    uint32_t cnt = 0u;
    int32_t hd3_id, hd3_tmp;
    uint16_t pitch, nf;
    int t;

    build_test_hd3();
    memset(opaque_buf, 0xa5, sizeof(opaque_buf));
    memset(opaque_expect, 0xa5, sizeof(opaque_expect));

    /* Pitch service helpers work before init. */
    pitch = cellSnd3Note2Pitch(60u, 0u, 72u, 0);
    CHECK(pitch == 0x2000u, "cellSnd3Note2Pitch +1 oct == 0x2000");
    nf = cellSnd3Pitch2Note(60u, 0u, 0x2000u);
    CHECK((nf >> 8) == 72u && (nf & 0xffu) == 0u, "cellSnd3Pitch2Note round-trip");

    /* Init & lifecycle. */
    CHECK(cellSnd3Exit() == CELL_SND3_ERROR_NOTINIT, "exit before init fails");
    CHECK(cellSnd3Init(8u, PS3DK_SND3_SAMPLES_PER_TICK, &q) == CELL_OK, "cellSnd3Init");
    CHECK(cellSnd3Init(8u, PS3DK_SND3_SAMPLES_PER_TICK, &q) == CELL_SND3_ERROR_ALREADY,
          "double cellSnd3Init fails");

    /* BindSoundData: opaque libsynth2 stub returns ERROR_SYNTH without touching
     * the caller buffer; bounded _cellSnd3BindSoundData binds the HD3/BD3 pair. */
    CHECK(cellSnd3BindSoundData((CellSnd3DataCtx *)(void *)opaque_buf, g_hd3, 0u)
          == CELL_SND3_ERROR_SYNTH
          && memcmp(opaque_buf, opaque_expect, sizeof(opaque_buf)) == 0,
          "cellSnd3BindSoundData unsupported stub leaves buffer untouched");
    hd3_id = _cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop));
    CHECK(hd3_id == 0, "_cellSnd3BindSoundData returns id 0");
    hd3_tmp = _cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop));
    CHECK(hd3_tmp == 1, "second bank binds slot 1");
    CHECK(_cellSnd3UnbindSoundData((uint32_t)hd3_tmp) == CELL_OK, "_cellSnd3UnbindSoundData slot 1");

    /* Reserve mode check on voice 7. */
    CHECK(cellSnd3VoiceSetReserveMode(7u, PS3DK_SND3_ON) == CELL_OK, "reserve voice 7");
    CHECK(cellSnd3VoiceGetStatus(7u) == (int32_t)PS3DK_SND3_VOICESTATUS_RESERVED,
          "voice 7 RESERVED");
    CHECK(cellSnd3VoiceKeyOff(7u) == CELL_SND3_ERROR_RESERVEDVOICE, "keyoff reserved fails");
    CHECK(cellSnd3VoiceSetReserveMode(7u, PS3DK_SND3_OFF) == CELL_OK, "unreserve voice 7");
    CHECK(cellSnd3VoiceGetStatus(7u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "voice 7 IDLE");

    /* 2ch mode: direct VoiceNoteOnByTone + VoiceKeyOnByTone + live controls + Synthesis. */
    CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH) == CELL_OK, "setOutputMode 2ch");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr)
          == CELL_SND3_ERROR_OUTPUTMODE, "SynthesisEx rejected in 2ch mode");
    CHECK(cellSnd3VoiceNoteOnByTone((uint32_t)hd3_id, 0u, 0u, 60u, 1001u, &kp) == CELL_OK,
          "voiceNoteOnByTone v0");
    CHECK(cellSnd3VoiceKeyOnByTone((uint32_t)hd3_id, 1u, 0u, 0x1200u, 1002u, &kp) == CELL_OK,
          "voiceKeyOnByTone v1");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "2ch synthesis tick 1");
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY
          && cellSnd3VoiceGetEnvelope(0u) > 0, "v0 BUSY and env > 0");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "2ch PCM active");

    /* Live voice controls queued and applied on next synthesis tick. */
    CHECK(cellSnd3VoiceSetPitch(0u, 0x0200) == CELL_OK, "voiceSetPitch +0x200");
    CHECK(cellSnd3VoiceSetVelocity(0u, 110u) == CELL_OK, "voiceSetVelocity");
    CHECK(cellSnd3VoiceSetPanpot(0u, 48u) == CELL_OK, "voiceSetPanpot");
    CHECK(cellSnd3VoiceSetPitchBend(0u, 12000u) == CELL_OK, "voiceSetPitchBend");
    CHECK(cellSnd3VoiceSetSustainHold(0u, PS3DK_SND3_ON) == CELL_OK, "voiceSetSustainHold ON");
    CHECK(cellSnd3VoiceKeyOff(0u) == CELL_OK, "voiceKeyOff v0 under sustain");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "2ch synthesis tick 2");
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_SUSTAIN,
          "v0 held in SUSTAIN");
    CHECK(cellSnd3VoiceSetSustainHold(0u, PS3DK_SND3_OFF) == CELL_OK, "voiceSetSustainHold OFF");
    CHECK(cellSnd3KeyOffByID(1002u) == (uint32_t)CELL_OK, "keyOffByID 1002");
    for (t = 0; t < 10; ++t)
        (void)cellSnd3Synthesis(g_out_l, g_out_r);
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "v0 and v1 settled to IDLE and silence");

    /* Auto-allocated NoteOnByTone, KeyOnByTone, NoteOn (sustain), queries, NoteOff, Effect. */
    CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_4CH) == CELL_OK, "setOutputMode 4ch");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_OUTPUTMODE,
          "2ch Synthesis rejected in 4ch mode");
    CHECK(cellSnd3SetEffectType(PS3DK_SND3_EFFECT_DELAY, 0x1800, 4u, 32u) == CELL_OK,
          "setEffectType delay");
    CHECK(cellSnd3NoteOnByTone((uint32_t)hd3_id, 0u, 64u, 2001u, &kp) == CELL_OK,
          "noteOnByTone auto");
    CHECK(cellSnd3KeyOnByTone((uint32_t)hd3_id, 0u, 0x1400u, 2002u, &kp) == CELL_OK,
          "keyOnByTone auto");
    CHECK(cellSnd3NoteOn((uint32_t)hd3_id, 3u, 1u, 67u, PS3DK_SND3_ON, &kp, 2003u) == CELL_OK,
          "noteOn ch 3 prog 1 sustain ON");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK,
          "4ch synthesis tick 1");

    /* Voice queries (bounded helpers + unsupported opaque compatibility stubs). */
    CHECK(_cellSnd3GetVoiceByID(2001u, found, 8u, &cnt) == CELL_OK && cnt == 1u,
          "_cellSnd3GetVoiceByID 2001");
    CHECK(_cellSnd3GetVoice(3u, 2003u, found, 8u, &cnt) == CELL_OK && cnt == 1u,
          "_cellSnd3GetVoice ch 3 id 2003");
    CHECK(cellSnd3GetVoiceByID(2002u, (CellSnd3VoiceBitCtx *)(void *)opaque_buf)
          == CELL_SND3_ERROR_SYNTH
          && memcmp(opaque_buf, opaque_expect, sizeof(opaque_buf)) == 0,
          "cellSnd3GetVoiceByID unsupported stub leaves buffer untouched");
    CHECK(cellSnd3GetVoice(3u, 2003u, (CellSnd3VoiceBitCtx *)(void *)opaque_buf)
          == CELL_SND3_ERROR_SYNTH
          && memcmp(opaque_buf, opaque_expect, sizeof(opaque_buf)) == 0,
          "cellSnd3GetVoice unsupported stub leaves buffer untouched");

    /* 4ch panEx + rear PCM verification. */
    CHECK(cellSnd3VoiceSetPanpotEx(found[0], 80u) == CELL_OK, "voiceSetPanpotEx 4ch");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK,
          "4ch synthesis tick 2");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK) > 0.005f
          && peak_abs(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK) > 0.005f,
          "4ch PCM active on all 4 channels");

    /* NoteOff under sustain -> SetSustainHold OFF -> AllKeyOff -> silence. */
    CHECK(cellSnd3NoteOff(3u, 67u, 2003u) == CELL_OK, "noteOff ch 3 note 67 id 2003");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK,
          "4ch synthesis after noteOff");
    CHECK(cellSnd3VoiceGetStatus(found[0]) == (int32_t)PS3DK_SND3_VOICESTATUS_SUSTAIN,
          "ch 3 voice held in SUSTAIN");
    CHECK(cellSnd3SetSustainHold(3u, PS3DK_SND3_OFF, 2003u) == CELL_OK,
          "setSustainHold OFF ch 3 id 2003");
    CHECK(cellSnd3VoiceAllKeyOff() == CELL_OK, "voiceAllKeyOff");
    for (t = 0; t < 20; ++t)
        (void)cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr);
    CHECK(cellSnd3VoiceGetStatus(found[0]) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(found[0]) == 1,
          "all voices reclaimed after AllKeyOff");

#ifdef __PPU__ /* listening phase: target only (the host suites build the checks) */
    /* Listen: the shared melody through the core API (cellSnd3NoteOn /
     * cellSnd3NoteOff per note on a sine-voiced bank) and a cellAudio port. */
    {
        snd3_audio_out_t out;
        core_listen_t cl = { 0u, 0u, 0u, &kp };
        snd3_listen_make_vag();
        memcpy(g_listen_hd3, g_hd3, sizeof(g_hd3));
        snd3_listen_patch_hd3(g_listen_hd3, 0x390u);
        const int32_t hd3_l = _cellSnd3BindSoundData(g_listen_hd3, sizeof(g_listen_hd3),
                                                     snd3_listen_vag, sizeof(snd3_listen_vag));
        CHECK(hd3_l >= 0, "bind the listening bank (sine VAG)");
        cl.hd3 = (uint32_t)hd3_l;
        CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH) == CELL_OK, "setOutputMode 2ch for playback");
        const int open_rc = snd3_audio_out_open(&out);
        CHECK(open_rc == 0, "audio port open");
        if (open_rc == 0)
            CHECK(snd3_audio_out_play(&out, SND3_LISTEN_TICKS, render_core_melody, &cl) == 0,
                  "melody played through the audio port");
        CHECK(cl.notes == SND3_LISTEN_NOTES, "all sixteen notes started");
        CHECK(snd3_audio_out_close(&out) == 0, "audio port closed cleanly");
        CHECK(cellSnd3VoiceAllKeyOff() == CELL_OK, "voiceAllKeyOff after playback");
        CHECK(cellSnd3UnbindSoundData(cl.hd3) == CELL_OK, "unbind the listening bank");
    }

#endif /* __PPU__ */
    /* Unbind sound data and exit. */
    CHECK(cellSnd3UnbindSoundData((uint32_t)hd3_id) == CELL_OK, "cellSnd3UnbindSoundData 0");
    CHECK(cellSnd3Exit() == CELL_OK, "cellSnd3Exit");
    CHECK(cellSnd3VoiceGetStatus(0u) == CELL_SND3_ERROR_NOTINIT, "post-exit query returns NOTINIT");

    if (g_failures == 0) {
        printf("SND3_3_OK checks=%u\n", g_checks);
        return 0;
    }
    printf("SND3_3_FAIL checks=%u failures=%u\n", g_checks, g_failures);
    return 1;
}
