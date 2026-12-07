/* libsnd3-2-host.c -- focused host regression controls for libsnd3 Batch 2:
 *   - Overflow-safe BD3 VAG offset/size validation and HD3 bounds propagation
 *     in _cellSnd3VoiceGetNoteOnCommon / NoteOnByTone / NoteOn, verifying that
 *     output structs are never modified on error.
 *   - Safe clamping of adversarial HD3 detune, bend-range, and panpot values
 *     without signed integer overflow.
 *   - Priority stealing and reserved-voice exclusion in _cellSnd3VoiceAllocVoice.
 *   - Full sustain state transitions (active sustain + AllKeyOff, pending
 *     NOTEONSUSTAIN + early sustain release, pending NOTEONSUSTAIN -> SUSTAIN
 *     -> release) with real PCM peak and end-flag verification.
 *   - Cancelled first note vs cancelled retrigger on an already-sounding voice
 *     with real PCM peak and end-flag verification.
 *   - Backend failure propagation (uninitialized backend, exited backend, and
 *     manager/backend voice-count mismatch) without committing success states.
 */
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cell/snd3.h>

static uint32_t g_checks;
static uint32_t g_failures;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(cond)) {                                                        \
            ++g_failures;                                                     \
            fprintf(stderr, "libsnd3-2-host: FAIL [%u] %s\n",                 \
                    g_checks, (msg));                                         \
        }                                                                     \
    } while (0)

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static const uint8_t g_bd3[32] = {
    0x02, 0x04,
    0x44, 0x66, 0x64, 0x20, 0xec, 0xaa, 0xac, 0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xac,
    0x02, 0x03,
    0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xaa, 0xce, 0x02, 0x46, 0x64, 0x20, 0xec, 0xaa
};

static float g_pcm_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_pcm_r[PS3DK_SND3_SAMPLES_PER_TICK];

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

static float tick_and_peak(void)
{
    int32_t r1 = _cellSnd3VoiceRefresh();
    int32_t r2 = _cellSnd3ComSynth(g_pcm_l, g_pcm_r, NULL, NULL,
                                   PS3DK_SND3_SAMPLES_PER_TICK);
    int32_t r3 = _cellSnd3VoiceRefreshEnv();
    float pl, pr;

    CHECK(r1 == CELL_OK && r2 == CELL_OK && r3 == CELL_OK,
          "tick refresh + synth + refreshEnv succeeded");
    pl = peak_abs(g_pcm_l, PS3DK_SND3_SAMPLES_PER_TICK);
    pr = peak_abs(g_pcm_r, PS3DK_SND3_SAMPLES_PER_TICK);
    return pl > pr ? pl : pr;
}

static void build_hd3(uint8_t buf[0x480])
{
    const uint32_t pg_off  = 0x040u;
    const uint32_t pg0_off = 0x260u;
    const uint32_t tn_off  = 0x290u;
    const uint32_t va_off  = 0x390u;
    uint32_t i;

    memset(buf, 0, 0x480u);
    put_be32(buf + 0,  CELL_HD3_ID_COMMON_U32);
    put_be32(buf + 4,  56u);
    put_be32(buf + 8,  CELL_HD3_VERSION_1_0);
    put_be32(buf + 16, pg_off);
    put_be32(buf + 20, tn_off);
    put_be32(buf + 24, va_off);

    put_be32(buf + pg_off + 0, CELL_HD3_ID_PROGRAM_U32);
    put_be32(buf + pg_off + 4, 560u);
    for (i = 0; i < CELL_HD3_MAX_PROGRAMS; ++i)
        put_be32(buf + pg_off + 32u + i * 4u, CELL_HD3_UNUSED_INDEX);
    put_be32(buf + pg_off + 32u + 0u, pg0_off);
    put_be32(buf + pg0_off + 0,  1u);
    put_be32(buf + pg0_off + 16, 0u);

    put_be32(buf + tn_off + 0,  CELL_HD3_ID_TONE_U32);
    put_be32(buf + tn_off + 4,  32u - 8u + (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(buf + tn_off + 8,  (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(buf + tn_off + 16, 0u);
    put_be32(buf + tn_off + 20, 0u);
    {
        uint8_t *t0 = buf + tn_off + 32u;
        put_be32(t0 + 0,  0u);
        put_be32(t0 + 4,  64u);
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

    put_be32(buf + va_off + 0,  CELL_HD3_ID_VAG_U32);
    put_be32(buf + va_off + 4,  32u - 8u + (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(buf + va_off + 8,  (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(buf + va_off + 16, 0u);
    put_be32(buf + va_off + 20, 0u);
    put_be32(buf + va_off + 32u + 0, 0u);
    put_be32(buf + va_off + 32u + 4, 48000u);
    put_be32(buf + va_off + 32u + 8, 32u);
}

static void reset_pair(uint32_t com_voices, uint32_t mgr_voices)
{
    (void)_cellSnd3ComExit();
    if (com_voices > 0u)
        CHECK(_cellSnd3ComInit(com_voices, PS3DK_SND3_SAMPLES_PER_TICK) == CELL_OK,
              "com init");
    CHECK(_cellSnd3VoiceInit(mgr_voices) == CELL_OK, "voice init");
}

static void test_bd3_and_hd3_bounds(void)
{
    uint8_t hd3[0x480];
    Ps3dkSnd3VoiceNoteCommon out, sentinel;
    CellSnd3KeyOnParam kp = { 100u, 64u, 64u, 0 };

    memset(&sentinel, 0xa5, sizeof(sentinel));

    /* VAG offset + size wrapping 32-bit (voff = 0xfffffff0, vsize = 32 -> wraps to 16). */
    build_hd3(hd3);
    put_be32(hd3 + 0x390 + 32u + 0, 0xfffffff0u);
    put_be32(hd3 + 0x390 + 32u + 8, 32u);
    out = sentinel;
    CHECK(_cellSnd3VoiceGetNoteOnCommon(hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                        0u, 60u, &kp, &out)
          == CELL_SND3_ERROR_FORMAT,
          "bd3 wrapping voff+vsize rejected");
    CHECK(memcmp(&out, &sentinel, sizeof(out)) == 0,
          "bd3 wrapping error leaves out untouched");

    /* VAG offset + size past bd3_size (voff = 16, vsize = 32 on 32-byte bd3). */
    build_hd3(hd3);
    put_be32(hd3 + 0x390 + 32u + 0, 16u);
    put_be32(hd3 + 0x390 + 32u + 8, 32u);
    out = sentinel;
    CHECK(_cellSnd3VoiceGetNoteOnCommon(hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                        0u, 60u, &kp, &out)
          == CELL_SND3_ERROR_FORMAT,
          "bd3 overrun rejected");
    CHECK(memcmp(&out, &sentinel, sizeof(out)) == 0,
          "bd3 overrun leaves out untouched");

    /* Truncated hd3_size fails cleanly without touching out. */
    build_hd3(hd3);
    out = sentinel;
    CHECK(_cellSnd3VoiceGetNoteOnCommon(hd3, 0x100u, g_bd3, sizeof(g_bd3),
                                        0u, 60u, &kp, &out)
          == CELL_SND3_ERROR_FORMAT,
          "truncated hd3_size rejected");
    CHECK(memcmp(&out, &sentinel, sizeof(out)) == 0,
          "truncated hd3_size leaves out untouched");

    /* Adversarial extreme tone fields (detune INT32_MAX/MIN, bend 0x7fffffff, pan 0x7fffffff). */
    build_hd3(hd3);
    {
        uint8_t *t0 = hd3 + 0x290 + 32u;
        put_be32(t0 + 36, 0x7fffffffu); /* panpot */
        put_be32(t0 + 52, 0x7fffffffu); /* centerDetune */
        put_be32(t0 + 56, 0x80000000u); /* detune (INT32_MIN) */
        put_be32(t0 + 64, 0x7fffffffu); /* bendRange_lower */
        put_be32(t0 + 68, 0x7fffffffu); /* bendRange_upper */
        put_be32(t0 + 96, 0x7fffffffu); /* panpotEx */
    }
    CHECK(_cellSnd3VoiceGetNoteOnCommon(hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                        0u, 60u, &kp, &out) == CELL_OK,
          "extreme tone fields clamped cleanly");
    CHECK(out.bend_lower == 24u && out.bend_upper == 24u
          && out.pan <= 127u && out.pan_ex <= 127u,
          "clamped bend and pan bounds respected");
}

static void test_priority_stealing_and_reserve(void)
{
    uint8_t hd3[0x480];
    CellSnd3KeyOnParam kp = { 100u, 64u, 64u, 0 };
    uint32_t v = 0xdeadbeefu;

    build_hd3(hd3);
    reset_pair(2u, 2u);

    /* Reserve voice 1, fill voice 0 at priority 64 -> priority 32 cannot steal. */
    CHECK(_cellSnd3VoiceSetReservedVoice(1u, 1u) == CELL_OK, "reserve v1");
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 1u, &kp) == CELL_OK, "noteOn v0 prio 64");
    CHECK(_cellSnd3VoiceRefresh() == CELL_OK, "refresh v0");

    v = 0xdeadbeefu;
    CHECK(_cellSnd3VoiceAllocVoice(32u, 0u, &v) == CELL_SND3_ERROR_VOICENUM
          && v == 0xdeadbeefu,
          "lower priority cannot steal higher-priority busy voice or reserved voice");

    /* Equal or higher priority CAN steal voice 0 (still never touching reserved voice 1). */
    CHECK(_cellSnd3VoiceAllocVoice(64u, 0u, &v) == CELL_OK && v == 0u,
          "equal priority steals busy voice 0, skipping reserved voice 1");

    /* Extreme pitch bend on voice 0 with max bend range (24) works cleanly. */
    CHECK(_cellSnd3VoiceSetPitchBend(0u, 0) == CELL_OK, "bend min");
    CHECK(_cellSnd3VoiceSetPitchBend(0u, 16383) == CELL_OK, "bend max");

    CHECK(_cellSnd3ComExit() == CELL_OK, "com exit");
}

static void test_sustain_transitions(void)
{
    uint8_t hd3[0x480];
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    float peak;
    int t;

    build_hd3(hd3);

    /* F1a: active -> sustain=1 -> Keyoff -> AllKeyOff must release to IDLE + silent. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 10u, &kp) == CELL_OK, "f1a noteOn");
    peak = tick_and_peak();
    CHECK(peak > 0.01f && _cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
          "f1a voice active and sounding");
    CHECK(_cellSnd3VoiceSetSustain(0u, 1u) == CELL_OK, "f1a sustain=1");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "f1a keyoff under sustain");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_SUSTAIN,
          "f1a entered SUSTAIN");
    peak = tick_and_peak();
    CHECK(peak > 0.01f && cellSnd3VoiceGetEndFlag(0u) == 0, "f1a sustained still sounding");
    CHECK(_cellSnd3VoiceAllKeyOff() == CELL_OK, "f1a allKeyOff");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEOFF,
          "f1a allKeyOff transitioned SUSTAIN to NOTEOFF");
    for (t = 0; t < 20; ++t)
        peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "f1a allKeyOff released sustained voice to IDLE and silence");

    /* F1b: NoteOn -> sustain=1 -> Keyoff -> sustain=0 before first Refresh -> IDLE + silent. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 11u, &kp) == CELL_OK, "f1b noteOn");
    CHECK(_cellSnd3VoiceSetSustain(0u, 1u) == CELL_OK, "f1b sustain=1");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "f1b keyoff");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEONSUSTAIN,
          "f1b entered NOTEONSUSTAIN");
    CHECK(_cellSnd3VoiceSetSustain(0u, 0u) == CELL_OK, "f1b sustain=0 before refresh");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN,
          "f1b NOTEONSUSTAIN + sustain=0 -> NOTEOFFSUSTAIN");
    for (t = 0; t < 20; ++t) {
        peak = tick_and_peak();
        if (t == 0)
            CHECK(peak == 0.0f, "f1b never produced audio on tick 0");
    }
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "f1b early sustain release settled to IDLE and silence");

    /* F1c: NoteOn -> sustain=1 -> Keyoff -> Refresh starts voice in SUSTAIN, then sustain=0 releases. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 12u, &kp) == CELL_OK, "f1c noteOn");
    CHECK(_cellSnd3VoiceSetSustain(0u, 1u) == CELL_OK, "f1c sustain=1");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "f1c keyoff");
    peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_SUSTAIN
          && peak > 0.01f && cellSnd3VoiceGetEndFlag(0u) == 0,
          "f1c NOTEONSUSTAIN started in SUSTAIN and sounds");
    CHECK(_cellSnd3VoiceSetSustain(0u, 0u) == CELL_OK, "f1c sustain=0");
    for (t = 0; t < 20; ++t)
        peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "f1c sustain=0 released to IDLE and silence");

    /* F1d: NoteOn -> sustain=1 -> Keyoff -> AllKeyOff before first Refresh -> IDLE + silent. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 13u, &kp) == CELL_OK, "f1d noteOn");
    CHECK(_cellSnd3VoiceSetSustain(0u, 1u) == CELL_OK, "f1d sustain=1");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "f1d keyoff");
    CHECK(_cellSnd3VoiceAllKeyOff() == CELL_OK, "f1d allKeyOff before refresh");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN,
          "f1d allKeyOff moved NOTEONSUSTAIN to NOTEOFFSUSTAIN");
    peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "f1d cancelled pending sustained note cleanly");

    CHECK(_cellSnd3ComExit() == CELL_OK, "sustain com exit");
}

static void test_cancel_first_vs_retrigger(void)
{
    uint8_t hd3[0x480];
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    float peak;
    int t;

    build_hd3(hd3);

    /* F2a: Cancelled first note before Refresh produces zero audio and goes straight to IDLE. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 20u, &kp) == CELL_OK, "f2a noteOn");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "f2a keyoff before refresh");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN,
          "f2a NOTEOFFSUSTAIN");
    peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "f2a cancelled first note stays silent and IDLE");

    /* F2b: Cancelled retrigger on an already-sounding voice stops the old backend voice. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 21u, &kp) == CELL_OK, "f2b initial noteOn");
    peak = tick_and_peak();
    CHECK(peak > 0.01f && _cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
          "f2b initial note active and sounding");
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 64u, 22u, &kp) == CELL_OK, "f2b retrigger CONTINUE");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_CONTINUE,
          "f2b status is CONTINUE");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "f2b keyoff before refresh");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN,
          "f2b queued NOTEOFFSUSTAIN");
    CHECK(_cellSnd3VoiceRefresh() == CELL_OK, "f2b refresh");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_RELEASE,
          "f2b cancelled retrigger entered RELEASE (not IDLE while sounding)");
    for (t = 0; t < 20; ++t)
        peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "f2b old backend voice decayed to IDLE and silence");

    /* F2c: Cancelled retrigger via sustain=1 -> keyoff -> sustain=0 before Refresh. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 23u, &kp) == CELL_OK, "f2c initial noteOn");
    peak = tick_and_peak();
    CHECK(peak > 0.01f, "f2c sounding");
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 67u, 24u, &kp) == CELL_OK, "f2c retrigger");
    CHECK(_cellSnd3VoiceSetSustain(0u, 1u) == CELL_OK, "f2c sustain=1");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "f2c keyoff");
    CHECK(_cellSnd3VoiceSetSustain(0u, 0u) == CELL_OK, "f2c sustain=0 before refresh");
    for (t = 0; t < 20; ++t)
        peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "f2c retrigger with early sustain release stopped backend cleanly");

    /* R1a: Live voice -> reserve -> unreserve -> NoteOnByTone -> Keyoff before Refresh. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 25u, &kp) == CELL_OK, "r1a initial noteOn");
    peak = tick_and_peak();
    CHECK(peak > 0.01f && cellSnd3VoiceGetEndFlag(0u) == 0, "r1a voice sounding");
    CHECK(_cellSnd3VoiceSetReservedVoice(0u, 1u) == CELL_OK, "r1a reserve");
    CHECK(_cellSnd3VoiceSetReservedVoice(0u, 0u) == CELL_OK, "r1a unreserve");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
          "r1a unreserve reconciled live backend voice to BUSY");
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 64u, 26u, &kp) == CELL_OK, "r1a retrigger");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "r1a keyoff before refresh");
    for (t = 0; t < 20; ++t)
        peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "r1a reserve/unreserve retrigger cancel stopped backend voice cleanly");

    /* R1b: Live voice -> manager reinit -> NoteOnByTone -> Keyoff before Refresh. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 27u, &kp) == CELL_OK, "r1b initial noteOn");
    peak = tick_and_peak();
    CHECK(peak > 0.01f && cellSnd3VoiceGetEndFlag(0u) == 0, "r1b voice sounding");
    CHECK(_cellSnd3VoiceInit(1u) == CELL_OK, "r1b manager reinit without com exit");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
          "r1b manager reinit reconciled live backend voice to BUSY");
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 64u, 28u, &kp) == CELL_OK, "r1b retrigger");
    CHECK(_cellSnd3VoiceKeyoff(0u) == CELL_OK, "r1b keyoff before refresh");
    for (t = 0; t < 20; ++t)
        peak = tick_and_peak();
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "r1b manager reinit retrigger cancel stopped backend voice cleanly");

    CHECK(_cellSnd3ComExit() == CELL_OK, "cancel com exit");
}

static void test_backend_failure_propagation(void)
{
    uint8_t hd3[0x480];
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    uint32_t vout = 0xdeadbeefu, ef = 0x55555555u;
    uint16_t env = 0x1234u;

    build_hd3(hd3);

    /* F3a: Uninitialized backend (ComInit not active). */
    reset_pair(0u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 30u, &kp) == CELL_SND3_ERROR_NOTINIT,
          "f3a NoteOnByTone propagates NOTINIT");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "f3a voice remains IDLE after failed NoteOnByTone");
    CHECK(_cellSnd3VoiceNoteOn(hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                               0u, 60u, 31u, 0u, 0u, &kp, &vout)
          == CELL_SND3_ERROR_NOTINIT && vout == 0xdeadbeefu,
          "f3a NoteOn propagates NOTINIT without writing voice_out");
    CHECK(_cellSnd3VoiceRefresh() == CELL_SND3_ERROR_NOTINIT,
          "f3a Refresh propagates NOTINIT");
    CHECK(_cellSnd3VoiceRefreshEnv() == CELL_SND3_ERROR_NOTINIT,
          "f3a RefreshEnv propagates NOTINIT");
    CHECK(_cellSnd3VoiceSetPitch(0u, 0x1200u) == CELL_SND3_ERROR_NOTINIT,
          "f3a SetPitch propagates NOTINIT");
    CHECK(_cellSnd3VoiceSetPitchBend(0u, 12000) == CELL_SND3_ERROR_NOTINIT,
          "f3a SetPitchBend propagates NOTINIT");
    CHECK(_cellSnd3VoiceSetVelocity(0u, 80u) == CELL_SND3_ERROR_NOTINIT,
          "f3a SetVelocity propagates NOTINIT");
    CHECK(_cellSnd3VoiceSetPan(0u, 32u) == CELL_SND3_ERROR_NOTINIT,
          "f3a SetPan propagates NOTINIT");
    CHECK(_cellSnd3VoiceSetPanEx(0u, 32u) == CELL_SND3_ERROR_NOTINIT,
          "f3a SetPanEx propagates NOTINIT");
    CHECK(_cellSnd3VoiceGetEnvelope(0u, &env) == CELL_SND3_ERROR_NOTINIT && env == 0x1234u,
          "f3a GetEnvelope propagates NOTINIT without mutating out");
    CHECK(_cellSnd3VoiceGetEndFlag(0u, &ef) == CELL_SND3_ERROR_NOTINIT && ef == 0x55555555u,
          "f3a GetEndFlag propagates NOTINIT without mutating out");
    CHECK(cellSnd3VoiceGetEndFlag(0u) == CELL_SND3_ERROR_NOTINIT,
          "f3a public cellSnd3VoiceGetEndFlag propagates NOTINIT");

    /* F3b: Backend exited after init + queued NOTEON does not claim BUSY on Refresh. */
    reset_pair(1u, 1u);
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 32u, &kp) == CELL_OK, "f3b noteOn before exit");
    CHECK(_cellSnd3ComExit() == CELL_OK, "f3b com exit while NOTEON pending");
    CHECK(_cellSnd3VoiceRefresh() == CELL_SND3_ERROR_NOTINIT,
          "f3b Refresh after ComExit returns NOTINIT");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEON,
          "f3b failed Refresh does not transition NOTEON to BUSY");

    reset_pair(1u, 1u);
    CHECK(_cellSnd3ComExit() == CELL_OK, "f3b com exit before NoteOn");
    CHECK(_cellSnd3VoiceNoteOnByTone(0u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 33u, &kp) == CELL_SND3_ERROR_NOTINIT,
          "f3b NoteOnByTone after ComExit returns NOTINIT");
    CHECK(_cellSnd3VoiceRefresh() == CELL_SND3_ERROR_NOTINIT,
          "f3b Refresh after ComExit returns NOTINIT");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "f3b status stays IDLE after ComExit");

    /* F3c: Manager/backend voice-count mismatch (backend=1 voice, manager=2 voices). */
    reset_pair(1u, 2u);
    CHECK(_cellSnd3VoiceNoteOnByTone(1u, hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                                     0u, 60u, 34u, &kp) == CELL_SND3_ERROR_VOICENUM,
          "f3c NoteOnByTone on voice >= com.max_voice returns VOICENUM");
    CHECK(_cellSnd3VoiceGetVoiceStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "f3c voice 1 stays IDLE on mismatch");
    CHECK(_cellSnd3VoiceSetPitch(1u, 0x1000u) == CELL_SND3_ERROR_VOICENUM,
          "f3c SetPitch returns VOICENUM");
    CHECK(_cellSnd3VoiceSetVelocity(1u, 64u) == CELL_SND3_ERROR_VOICENUM,
          "f3c SetVelocity returns VOICENUM");
    CHECK(_cellSnd3VoiceSetPan(1u, 64u) == CELL_SND3_ERROR_VOICENUM,
          "f3c SetPan returns VOICENUM");
    CHECK(_cellSnd3VoiceSetPanEx(1u, 64u) == CELL_SND3_ERROR_VOICENUM,
          "f3c SetPanEx returns VOICENUM");
    env = 0x2222u;
    ef  = 0x3333u;
    CHECK(_cellSnd3VoiceGetEnvelope(1u, &env) == CELL_SND3_ERROR_VOICENUM && env == 0x2222u,
          "f3c GetEnvelope returns VOICENUM without mutating out");
    CHECK(_cellSnd3VoiceGetEndFlag(1u, &ef) == CELL_SND3_ERROR_VOICENUM && ef == 0x3333u,
          "f3c GetEndFlag returns VOICENUM without mutating out");
    CHECK(cellSnd3VoiceGetEndFlag(1u) == CELL_SND3_ERROR_VOICENUM,
          "f3c public cellSnd3VoiceGetEndFlag returns VOICENUM");
    CHECK(_cellSnd3VoiceRefresh() == CELL_SND3_ERROR_VOICENUM,
          "f3c Refresh catches manager/backend voice-count mismatch");
    CHECK(_cellSnd3VoiceRefreshEnv() == CELL_SND3_ERROR_VOICENUM,
          "f3c RefreshEnv catches manager/backend voice-count mismatch");

    /* R2a: Multi-tone program (2 copies of tone 0) under voice-count mismatch
     * must fail before any allocation or state change and leave voice_out untouched. */
    put_be32(hd3 + 0x260 + 0,  2u);
    put_be32(hd3 + 0x260 + 16, 0u);
    put_be32(hd3 + 0x260 + 20, 0u);
    vout = 999u;
    CHECK(_cellSnd3VoiceNoteOn(hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                               0u, 60u, 35u, 7u, 3u, &kp, &vout)
          == CELL_SND3_ERROR_VOICENUM,
          "r2a multi-tone NoteOn rejects mismatch upfront");
    CHECK(vout == 999u, "r2a multi-tone NoteOn error leaves voice_out unchanged");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && _cellSnd3VoiceGetVoiceStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "r2a multi-tone NoteOn error leaves both slots IDLE");
    CHECK(_cellSnd3ComExit() == CELL_OK, "f3c com exit");

    /* R2b: Same 2-tone program succeeds cleanly when backend and manager both have 2 voices. */
    reset_pair(2u, 2u);
    vout = 999u;
    CHECK(_cellSnd3VoiceNoteOn(hd3, sizeof(hd3), g_bd3, sizeof(g_bd3),
                               0u, 60u, 36u, 7u, 3u, &kp, &vout) == CELL_OK
          && vout == 0u,
          "r2b multi-tone NoteOn succeeds with matching 2-voice backend");
    CHECK(_cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEON
          && _cellSnd3VoiceGetVoiceStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_NOTEON,
          "r2b both voices queued NOTEON");
    {
        float peak = tick_and_peak();
        int t;

        CHECK(peak > 0.01f
              && _cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY
              && _cellSnd3VoiceGetVoiceStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
              "r2b both voices active and sounding");
        CHECK(_cellSnd3VoiceAllKeyOff() == CELL_OK, "r2b allKeyOff");
        for (t = 0; t < 20; ++t)
            peak = tick_and_peak();
        CHECK(peak == 0.0f
              && _cellSnd3VoiceGetVoiceStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
              && _cellSnd3VoiceGetVoiceStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
              "r2b both voices settled to IDLE and silence");
    }
    CHECK(_cellSnd3ComExit() == CELL_OK, "r2b com exit");
}

int main(void)
{
    test_bd3_and_hd3_bounds();
    test_priority_stealing_and_reserve();
    test_sustain_transitions();
    test_cancel_first_vs_retrigger();
    test_backend_failure_propagation();

    if (g_failures == 0) {
        printf("SND3_2_HOST_OK checks=%u\n", g_checks);
        return 0;
    }
    fprintf(stderr, "SND3_2_HOST_FAIL checks=%u failures=%u\n",
            g_checks, g_failures);
    return 1;
}
