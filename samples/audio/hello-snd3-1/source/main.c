/* hello-snd3-1 -- CPU-only console-safe verification of libsnd3 Batch 1
 * (32 low-level foundation symbols: HD3 parser, pitch/velocity utilities,
 * double-buffered request queue, and VAG/ADPCM software synthesizer).
 *
 * Checks 2ch and 4ch float PCM from the software synthesizer, then plays a
 * short melody on a sine waveform straight through the backend and a
 * cellAudio port so it can be heard.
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
            printf("hello-snd3-1: FAIL [%u] %s\n", g_checks, (msg));          \
        }                                                                     \
    } while (0)

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

/* Minimal valid big-endian HD3 image in RAM:
 *   0x000: P3HD common attribute (64 B)
 *   0x040: P3PG program attribute header (544 B) + prog 0 entry (24 B) -> 568 B
 *   0x280: P3TN tone attribute header (32 B) + 3 tones (3 * 104 B = 312 B)
 *   0x3e0: P3VA VAG attribute header (32 B) + 1 VAG entry (16 B)
 */
static uint8_t g_hd3[0x440];

static void build_test_hd3(void)
{
    const uint32_t pg_off   = 0x040u;
    const uint32_t pg0_off  = 0x260u;
    const uint32_t tn_off   = 0x280u;
    const uint32_t va_off   = 0x3e0u;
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
    put_be32(g_hd3 + pg_off + 4, 560u);
    for (i = 0; i < CELL_HD3_MAX_PROGRAMS; ++i)
        put_be32(g_hd3 + pg_off + 32u + i * 4u, CELL_HD3_UNUSED_INDEX);
    put_be32(g_hd3 + pg_off + 32u + 0u, pg0_off);

    /* Program 0 -> 2 tones (indices 0 and 1) */
    put_be32(g_hd3 + pg0_off + 0,  2u);
    put_be32(g_hd3 + pg0_off + 16, 0u);
    put_be32(g_hd3 + pg0_off + 20, 1u);

    /* P3TN (indices 0..2: tone 0 = VAG 0, tone 1 = TONE_NOISE, tone 2 = unused) */
    put_be32(g_hd3 + tn_off + 0,  CELL_HD3_ID_TONE_U32);
    put_be32(g_hd3 + tn_off + 4,  32u - 8u + 3u * (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 8,  (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 16, 0u);
    put_be32(g_hd3 + tn_off + 20, 2u);

    /* Tone 0 */
    {
        uint8_t *t0 = g_hd3 + tn_off + 32u;
        put_be32(t0 + 0,  0u);     /* vagParamCtxIndex = 0 */
        put_be32(t0 + 4,  64u);    /* priority */
        put_be32(t0 + 8,  0u);     /* group */
        put_be32(t0 + 16, 0u);     /* note_low */
        put_be32(t0 + 20, 127u);   /* note_high */
        put_be32(t0 + 32, 4096u);  /* volume */
        put_be32(t0 + 36, 64u);    /* panpot */
        put_be32(t0 + 48, 60u);    /* centerNote */
        put_be32(t0 + 96, 64u);    /* panpotEx */
    }
    /* Tone 1 (valid noise tone) */
    {
        uint8_t *t1 = g_hd3 + tn_off + 32u + sizeof(CellHd3ToneParamCtx);
        put_be32(t1 + 0,  TONE_NOISE);
        put_be32(t1 + 4,  32u);
        put_be32(t1 + 8,  1u);
        put_be32(t1 + 16, 36u);
        put_be32(t1 + 20, 84u);
        put_be32(t1 + 32, 2048u);
        put_be32(t1 + 36, 64u);
    }
    /* Tone 2 (unused slot filled with 0xff) */
    memset(g_hd3 + tn_off + 32u + 2u * sizeof(CellHd3ToneParamCtx),
           0xff, sizeof(CellHd3ToneParamCtx));

    /* P3VA (index 0..0) */
    put_be32(g_hd3 + va_off + 0,  CELL_HD3_ID_VAG_U32);
    put_be32(g_hd3 + va_off + 4,  32u - 8u + (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(g_hd3 + va_off + 8,  (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(g_hd3 + va_off + 16, 0u);
    put_be32(g_hd3 + va_off + 20, 0u);
    put_be32(g_hd3 + va_off + 32u + 0, 0u);      /* offset */
    put_be32(g_hd3 + va_off + 32u + 4, 48000u);  /* fs */
    put_be32(g_hd3 + va_off + 32u + 8, 32u);     /* size */
}

/* 2-block looping PSX VAG ADPCM waveform (filter 0, shift 2, alternating +/- nibbles). */
static const uint8_t g_vag_loop[32] = {
    0x02, 0x04, /* block 0: filter=0, shift=2, flag=loop_start */
    0x44, 0x66, 0x64, 0x20, 0xec, 0xaa, 0xac, 0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xac,
    0x02, 0x03, /* block 1: filter=0, shift=2, flag=end|loop */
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

#ifdef __PPU__ /* listening helpers: target only (the host suites build the checks) */
/* Listening phase: one tick of the shared melody on backend voice 0. */
typedef struct { uint32_t tick; uint32_t notes; } com_listen_t;

static int render_com_melody(float *l, float *r, void *ctx)
{
    com_listen_t *c = (com_listen_t *)ctx;
    int32_t rc;
    const int off = snd3_listen_note_off_at(c->tick);
    if (off >= 0 && (rc = _cellSnd3ComSetKeyOff(0u)) != CELL_OK)
        return (int)rc;
    const int on = snd3_listen_note_on_at(c->tick);
    if (on >= 0) {
        if ((rc = _cellSnd3ComSetPitch(0u, snd3_listen_pitch(snd3_listen_notes[on]))) != CELL_OK)
            return (int)rc;
        if ((rc = _cellSnd3ComSetKeyOn(0u)) != CELL_OK)
            return (int)rc;
        c->notes++;
    }
    c->tick++;
    rc = _cellSnd3ComSynth(l, r, NULL, NULL, PS3DK_SND3_SAMPLES_PER_TICK);
    return rc == CELL_OK ? 0 : (int)rc;
}
#endif /* __PPU__ */


static void test_hd3(void)
{
    uint32_t ver = 0;
    const CellHd3ProgramParamCtx *pg = NULL;
    const CellHd3ToneParamCtx *tn = NULL;
    const CellHd3VagParamCtx *va = NULL;
    uint8_t bad[64] = {0};

    build_test_hd3();

    CHECK(_cellSnd3Sdhd3GetVersion(NULL, sizeof(g_hd3), &ver) == CELL_SND3_ERROR_PARAM,
          "hd3 version NULL");
    CHECK(_cellSnd3Sdhd3GetVersion(bad, sizeof(bad), &ver) == CELL_SND3_ERROR_FORMAT,
          "hd3 version bad magic");
    CHECK(_cellSnd3Sdhd3GetVersion(g_hd3, sizeof(g_hd3), &ver) == CELL_OK
          && ver == CELL_HD3_VERSION_1_0, "hd3 version 0x00010000");

    CHECK(_cellSnd3Sdhd3GetProgramParam(g_hd3, sizeof(g_hd3), 128, &pg) == CELL_SND3_ERROR_PARAM,
          "hd3 prog 128");
    CHECK(_cellSnd3Sdhd3GetProgramParam(g_hd3, sizeof(g_hd3), 1, &pg) == CELL_SND3_ERROR_FORMAT,
          "hd3 prog 1 unused");
    CHECK(_cellSnd3Sdhd3GetProgramParam(g_hd3, sizeof(g_hd3), 0, &pg) == CELL_OK && pg != NULL,
          "hd3 prog 0");

    CHECK(_cellSnd3Sdhd3GetToneParam(g_hd3, sizeof(g_hd3), 0, &tn) == CELL_OK && tn != NULL,
          "hd3 tone 0");
    CHECK(_cellSnd3Sdhd3GetToneParam(g_hd3, sizeof(g_hd3), 1, &tn) == CELL_OK && tn != NULL,
          "hd3 tone 1 noise");
    CHECK(_cellSnd3Sdhd3GetToneParam(g_hd3, sizeof(g_hd3), 2, &tn) == CELL_SND3_ERROR_FORMAT,
          "hd3 tone 2 unused");
    CHECK(_cellSnd3Sdhd3GetToneParam(g_hd3, sizeof(g_hd3), 9, &tn) == CELL_SND3_ERROR_FORMAT,
          "hd3 tone out-of-range");

    CHECK(_cellSnd3Sdhd3GetVagParam(g_hd3, sizeof(g_hd3), 0, &va) == CELL_OK && va != NULL,
          "hd3 vag 0");
    CHECK(_cellSnd3Sdhd3GetVagParam(g_hd3, sizeof(g_hd3), 1, &va) == CELL_SND3_ERROR_FORMAT,
          "hd3 vag out-of-range");
}

static void test_util(void)
{
    uint16_t pitch = 0, out_p = 0, note = 0, fine = 0;
    uint8_t src[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    uint8_t dst[8] = { 0 };

    CHECK(_cellSnd3N2pNote2Pitch(60, 0, 60, 0, &pitch) == CELL_OK && pitch == 0x1000u,
          "n2p unity 0x1000");
    CHECK(_cellSnd3N2pNote2Pitch(60, 0, 72, 0, &pitch) == CELL_OK && pitch == 0x2000u,
          "n2p +1 oct 0x2000");
    CHECK(_cellSnd3N2pNote2Pitch(60, 0, 48, 0, &pitch) == CELL_OK && pitch == 0x0800u,
          "n2p -1 oct 0x0800");
    CHECK(_cellSnd3N2pNote2Pitch(60, 0, 128, 0, &pitch) == CELL_SND3_ERROR_PARAM,
          "n2p invalid note");

    CHECK(_cellSnd3N2pNote2Pitch(60, 0, 67, 32, &pitch) == CELL_OK, "n2p note 67 fine 32");
    CHECK(_cellSnd3N2pPitch2Note(60, 0, pitch, &note, &fine) == CELL_OK
          && note == 67u && (fine >= 31u && fine <= 33u), "p2n round-trip");
    CHECK(_cellSnd3N2pPitch2Note(60, 0, 0, &note, &fine) == CELL_SND3_ERROR_PARAM,
          "p2n pitch 0 rejected");

    CHECK(_cellSnd3CalcAddPitch(0x1000u, 0x0200, &out_p) == CELL_OK && out_p == 0x1200u,
          "calcAddPitch +0x200");
    CHECK(_cellSnd3CalcAddPitch(0x1000u, -0x5000, &out_p) == CELL_OK && out_p == 0u,
          "calcAddPitch clamp low");
    CHECK(_cellSnd3CalcAddPitch(0x3000u, 0x2000, &out_p) == CELL_OK && out_p == 0x3fffu,
          "calcAddPitch clamp high");

    CHECK(_cellSnd3SetExpVel(2u) == CELL_SND3_ERROR_PARAM, "setExpVel bad mode");
    CHECK(_cellSnd3SetExpVel(0u) == CELL_OK, "setExpVel linear");
    uint32_t lin64 = _cellSnd3GetExpVel(64u);
    CHECK(_cellSnd3GetExpVel(0u) == 0u && _cellSnd3GetExpVel(127u) == 0x3fffu, "linear vel endpoints");
    CHECK(_cellSnd3SetExpVel(1u) == CELL_OK, "setExpVel exp");
    uint32_t exp64 = _cellSnd3GetExpVel(64u);
    CHECK(exp64 > 0u && exp64 < lin64 && _cellSnd3GetExpVel(127u) == 0x3fffu, "exp vel curve");

    CHECK(_cellSnd3Memcpy(dst, src, sizeof(src)) == dst
          && memcmp(dst, src, sizeof(src)) == 0, "memcpy exact");
}

static void test_queue(void)
{
    uint8_t q0[64], q1[64];
    CellSnd3RequestQueueCtx ctx = { q0, sizeof(q0), q1, sizeof(q1) };
    uint32_t p1 = 0x11223344u, p2 = 0x55667788u, cmd = 0, out_sz = 0, val = 0;

    CHECK(_cellSnd3QueUnbindRequestQue() == CELL_SND3_ERROR_NOTINIT, "unbind before bind");
    CHECK(_cellSnd3QueBindRequestQue(NULL) == CELL_SND3_ERROR_PARAM, "bind NULL");
    CHECK(_cellSnd3QueBindRequestQue(&ctx) == CELL_OK, "bind queue");
    CHECK(_cellSnd3QueBindRequestQue(&ctx) == CELL_SND3_ERROR_ALREADY, "double bind");

    CHECK(_cellSnd3QueAddQue(10u, &p1, sizeof(p1)) == CELL_OK, "add cmd 1");
    CHECK(_cellSnd3QueAddQue(20u, &p2, sizeof(p2)) == CELL_OK, "add cmd 2");
    CHECK(_cellSnd3QueAddQue(30u, q0, 60u) == CELL_SND3_ERROR_REQUESTQUEFULL, "queue overflow");
    CHECK(_cellSnd3QueCheckQue() == 0u, "read queue empty before swap");

    CHECK(_cellSnd3QueChangeActiveQue() == CELL_OK, "swap active queue");
    CHECK(_cellSnd3QueCheckQue() == 2u, "2 commands pending after swap");

    CHECK(_cellSnd3QueReadQue(&cmd, &val, sizeof(val), &out_sz) == CELL_OK
          && cmd == 10u && out_sz == 4u && val == p1, "read cmd 1");
    CHECK(_cellSnd3QueReadQue(&cmd, &val, sizeof(val), &out_sz) == CELL_OK
          && cmd == 20u && out_sz == 4u && val == p2, "read cmd 2");
    CHECK(_cellSnd3QueReadQue(&cmd, &val, sizeof(val), &out_sz) == 1, "read empty returns 1");
    CHECK(_cellSnd3QueCheckQue() == 0u, "0 commands left");
    CHECK(_cellSnd3QueUnbindRequestQue() == CELL_OK, "unbind queue");
}

static void test_com_synth(void)
{
    uint16_t env = 0;
    uint32_t end_flag = 0;

    CHECK(_cellSnd3ComExit() == CELL_SND3_ERROR_NOTINIT, "com exit before init");
    CHECK(_cellSnd3ComInit(0u, PS3DK_SND3_SAMPLES_PER_TICK) == CELL_SND3_ERROR_PARAM, "com init 0 voices");
    CHECK(_cellSnd3ComInit(16u, PS3DK_SND3_SAMPLES_PER_TICK) == CELL_OK, "com init 16 voices");
    CHECK(_cellSnd3ComInit(16u, PS3DK_SND3_SAMPLES_PER_TICK) == CELL_SND3_ERROR_ALREADY, "com double init");

    /* Voice 0: VAG ADPCM tone, 2-channel synth + ADSR attack/release. */
    CHECK(_cellSnd3ComSetVoice(0u, g_vag_loop, sizeof(g_vag_loop), 48000u) == CELL_OK, "com setVoice");
    CHECK(_cellSnd3ComSetADSR(0u, 0u, 0u) == CELL_OK, "com setADSR");
    CHECK(_cellSnd3ComSetPitch(0u, 0x1000u) == CELL_OK, "com setPitch");
    CHECK(_cellSnd3ComSetVolume(0u, 0x3fffu, 0x2000u) == CELL_OK, "com setVolume");
    CHECK(_cellSnd3ComSetKeyOn(0u) == CELL_OK, "com keyOn");

    CHECK(_cellSnd3ComSynth(g_out_l, g_out_r, NULL, NULL, 256u) == CELL_OK, "com synth 2ch");
    float pl = peak_abs(g_out_l, 256u);
    float pr = peak_abs(g_out_r, 256u);
    CHECK(pl > 0.01f && pr > 0.005f && pl > pr, "com 2ch VAG PCM non-zero and panned");

    CHECK(_cellSnd3ComGetEnvelope(0u, &env) == CELL_OK && env > 0u, "com envelope active");
    CHECK(_cellSnd3ComGetEndFlag(0u, &end_flag) == CELL_OK && end_flag == 0u, "com end_flag 0");

    /* Release voice 0 until envelope reaches 0 and end_flag becomes 1. */
    CHECK(_cellSnd3ComSetKeyOff(0u) == CELL_OK, "com keyOff");
    for (int t = 0; t < 4; ++t)
        (void)_cellSnd3ComSynth(g_out_l, g_out_r, NULL, NULL, 256u);
    CHECK(_cellSnd3ComGetEnvelope(0u, &env) == CELL_OK && env == 0u, "com envelope released to 0");
    CHECK(_cellSnd3ComGetEndFlag(0u, &end_flag) == CELL_OK && end_flag == 1u, "com end_flag 1");

    /* Voice 1: LFSR noise + 4-channel volume + delay/feedback wet effect. */
    CHECK(_cellSnd3ComSetNoise(1u, 1u, 12u) == CELL_OK, "com setNoise");
    CHECK(_cellSnd3ComSetVolumeEx(1u, 0x2000u, 0x1800u, 0x3000u, 0x2800u) == CELL_OK, "com setVolumeEx");
    CHECK(_cellSnd3ComSetEffectType(PS3DK_SND3_EFFECT_DELAY, 4u, 40u) == CELL_OK, "com setEffectType");
    CHECK(_cellSnd3ComSetEffectVolume(0x2000, 0x2000) == CELL_OK, "com setEffectVolume");
    CHECK(_cellSnd3ComSetEffectVolumeEx(0x1800, 0x1800, 0x1000, 0x1000) == CELL_OK, "com setEffectVolumeEx");
    CHECK(_cellSnd3ComSetKeyOn(1u) == CELL_OK, "com keyOn noise");

    CHECK(_cellSnd3ComSynth(g_out_l, g_out_r, g_out_rl, g_out_rr, 256u) == CELL_OK, "com synth 4ch tick 1");
    CHECK(_cellSnd3ComSynth(g_out_l, g_out_r, g_out_rl, g_out_rr, 256u) == CELL_OK, "com synth 4ch tick 2");
    CHECK(peak_abs(g_out_l, 256u) > 0.01f && peak_abs(g_out_r, 256u) > 0.01f
          && peak_abs(g_out_rl, 256u) > 0.01f && peak_abs(g_out_rr, 256u) > 0.01f,
          "com 4ch noise+effect PCM active on all 4 channels");

#ifdef __PPU__ /* listening phase: target only (the host suites build the checks) */
    /* Listen: silence the noise voice and the effect, then play the shared
     * melody on voice 0 straight through the backend (pitch + key-on per
     * note) and a cellAudio port. */
    {
        snd3_audio_out_t out;
        com_listen_t cl = { 0u, 0 };
        snd3_listen_make_vag();
        CHECK(_cellSnd3ComSetKeyOff(1u) == CELL_OK && _cellSnd3ComSetNoise(1u, 0u, 0u) == CELL_OK,
              "noise voice off for playback");
        CHECK(_cellSnd3ComSetEffectVolume(0, 0) == CELL_OK, "effect return off for playback");
        CHECK(_cellSnd3ComSetVoice(0u, snd3_listen_vag, sizeof(snd3_listen_vag), SND3_LISTEN_RATE) == CELL_OK,
              "voice 0 set to the sine waveform");
        CHECK(_cellSnd3ComSetVolume(0u, 0x2400u, 0x2400u) == CELL_OK, "voice 0 volume for playback");
        const int open_rc = snd3_audio_out_open(&out);
        CHECK(open_rc == 0, "audio port open");
        if (open_rc == 0)
            CHECK(snd3_audio_out_play(&out, SND3_LISTEN_TICKS, render_com_melody, &cl) == 0,
                  "melody played through the audio port");
        CHECK(cl.notes == SND3_LISTEN_NOTES, "all sixteen notes keyed on");
        CHECK(snd3_audio_out_close(&out) == 0, "audio port closed cleanly");
    }

#endif /* __PPU__ */
    CHECK(_cellSnd3ComExit() == CELL_OK, "com exit");
    CHECK(_cellSnd3ComExit() == CELL_SND3_ERROR_NOTINIT, "com double exit");
}

int main(void)
{
    test_hd3();
    test_util();
    test_queue();
    test_com_synth();

    if (g_failures == 0) {
        printf("SND3_1_OK checks=%u\n", g_checks);
        return 0;
    }
    printf("SND3_1_FAIL checks=%u failures=%u\n", g_checks, g_failures);
    return 1;
}
