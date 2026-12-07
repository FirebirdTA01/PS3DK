/* libsnd3-3-host.c -- focused host regression controls for libsnd3 Batch 3:
 *   - Unsupported opaque-context compatibility stubs (cellSnd3BindSoundData,
 *     cellSnd3GetVoice, cellSnd3GetVoiceByID) return CELL_SND3_ERROR_SYNTH
 *     without dereferencing or mutating caller buffers.
 *   - Request-queue backpressure (REQUESTQUEFULL), swap/drain, and corrupted
 *     queue framing (CELL_SND3_ERROR_FORMAT with output buffers untouched).
 *   - Full sustain & cancellation lifecycles through the public queued core
 *     API (AllKeyOff on sustained voice, early sustain release before first
 *     Synthesis, cancelled first note vs cancelled retrigger, and
 *     reserve/unreserve retrigger cancel) with real PCM peak & end-flag checks.
 *   - Backend failure propagation and rollback (Init rollback on bad queue or
 *     pre-existing ComInit, external ComExit, external queue unbind,
 *     manager/backend voice-count mismatch, output-mode mismatches) verifying
 *     output PCM buffers remain untouched on every error.
 *   - Sound-bank capacity (128 slots, SOUNDDATAFULL), bank-generation invalidation
 *     when a slot is unbound and immediately rebound before Synthesis (no stale
 *     voice or audio), NoteOff keyOnID isolation, and extreme addPitch clamping.
 *   - Layered multi-tone programs capturing exact per-tone pitch/pan/panEx
 *     metadata (verified by real-PCM comparison at zero pitch/pan/panEx delta)
 *     without clobbering earlier pending notes sharing the same keyOnID.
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
            fprintf(stderr, "libsnd3-3-host: FAIL [%u] %s\n",                 \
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

static uint8_t g_hd3[0x480];
static uint8_t g_hd3_multi[0x580];
static float g_out_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_r[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rl[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rr[PS3DK_SND3_SAMPLES_PER_TICK];

static void build_multi_hd3(void)
{
    const uint32_t pg_off  = 0x040u;
    const uint32_t pg0_off = 0x260u; /* Program 0: layered Tone 0 + Tone 1 */
    const uint32_t pg1_off = 0x280u; /* Program 1: solo Tone 1 */
    const uint32_t pg2_off = 0x298u; /* Program 2: solo Tone 0 */
    const uint32_t tn_off  = 0x2c0u;
    const uint32_t va_off  = 0x400u;
    uint32_t i;

    memset(g_hd3_multi, 0, sizeof(g_hd3_multi));
    put_be32(g_hd3_multi + 0,  CELL_HD3_ID_COMMON_U32);
    put_be32(g_hd3_multi + 4,  56u);
    put_be32(g_hd3_multi + 8,  CELL_HD3_VERSION_1_0);
    put_be32(g_hd3_multi + 16, pg_off);
    put_be32(g_hd3_multi + 20, tn_off);
    put_be32(g_hd3_multi + 24, va_off);

    put_be32(g_hd3_multi + pg_off + 0, CELL_HD3_ID_PROGRAM_U32);
    put_be32(g_hd3_multi + pg_off + 4, 624u);
    for (i = 0; i < CELL_HD3_MAX_PROGRAMS; ++i)
        put_be32(g_hd3_multi + pg_off + 32u + i * 4u, CELL_HD3_UNUSED_INDEX);
    put_be32(g_hd3_multi + pg_off + 32u + 0u, pg0_off);
    put_be32(g_hd3_multi + pg_off + 32u + 4u, pg1_off);
    put_be32(g_hd3_multi + pg_off + 32u + 8u, pg2_off);

    /* Program 0: 2 tones [0, 1] */
    put_be32(g_hd3_multi + pg0_off + 0,  2u);
    put_be32(g_hd3_multi + pg0_off + 16, 0u);
    put_be32(g_hd3_multi + pg0_off + 20, 1u);
    /* Program 1: 1 tone [1] */
    put_be32(g_hd3_multi + pg1_off + 0,  1u);
    put_be32(g_hd3_multi + pg1_off + 16, 1u);
    /* Program 2: 1 tone [0] */
    put_be32(g_hd3_multi + pg2_off + 0,  1u);
    put_be32(g_hd3_multi + pg2_off + 16, 0u);

    /* P3TN (indices 0..1) */
    put_be32(g_hd3_multi + tn_off + 0,  CELL_HD3_ID_TONE_U32);
    put_be32(g_hd3_multi + tn_off + 4,  32u - 8u + 2u * (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3_multi + tn_off + 8,  (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3_multi + tn_off + 16, 0u);
    put_be32(g_hd3_multi + tn_off + 20, 1u);

    /* Tone 0: centerNote=60 (pitch 4096 at note 60), hard-left pan=0, front panEx=0 */
    {
        uint8_t *t0 = g_hd3_multi + tn_off + 32u;
        put_be32(t0 + 0,  0u);
        put_be32(t0 + 4,  64u);
        put_be32(t0 + 8,  0u);
        put_be32(t0 + 16, 0u);
        put_be32(t0 + 20, 127u);
        put_be32(t0 + 32, 4096u);
        put_be32(t0 + 36, 0u);
        put_be32(t0 + 48, 60u);
        put_be32(t0 + 64, 2u);
        put_be32(t0 + 68, 2u);
        put_be32(t0 + 96, 0u);
    }
    /* Tone 1: centerNote=72 (pitch 2048 at note 60), hard-right pan=127, rear panEx=127 */
    {
        uint8_t *t1 = g_hd3_multi + tn_off + 32u + sizeof(CellHd3ToneParamCtx);
        put_be32(t1 + 0,  0u);
        put_be32(t1 + 4,  64u);
        put_be32(t1 + 8,  0u);
        put_be32(t1 + 16, 0u);
        put_be32(t1 + 20, 127u);
        put_be32(t1 + 32, 4096u);
        put_be32(t1 + 36, 127u);
        put_be32(t1 + 48, 72u);
        put_be32(t1 + 64, 2u);
        put_be32(t1 + 68, 2u);
        put_be32(t1 + 96, 127u);
    }

    put_be32(g_hd3_multi + va_off + 0,  CELL_HD3_ID_VAG_U32);
    put_be32(g_hd3_multi + va_off + 4,  32u - 8u + (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(g_hd3_multi + va_off + 8,  (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(g_hd3_multi + va_off + 16, 0u);
    put_be32(g_hd3_multi + va_off + 20, 0u);
    put_be32(g_hd3_multi + va_off + 32u + 0, 0u);
    put_be32(g_hd3_multi + va_off + 32u + 4, 48000u);
    put_be32(g_hd3_multi + va_off + 32u + 8, 32u);
}

static float max_abs_diff(const float *a, const float *b, uint32_t n)
{
    float m = 0.0f;
    uint32_t i;

    for (i = 0; i < n; ++i) {
        float d = a[i] - b[i];
        if (d < 0.0f)
            d = -d;
        if (d > m)
            m = d;
    }
    return m;
}

static void build_hd3(void)
{
    const uint32_t pg_off  = 0x040u;
    const uint32_t pg0_off = 0x260u;
    const uint32_t tn_off  = 0x290u;
    const uint32_t va_off  = 0x390u;
    uint32_t i;

    memset(g_hd3, 0, sizeof(g_hd3));
    put_be32(g_hd3 + 0,  CELL_HD3_ID_COMMON_U32);
    put_be32(g_hd3 + 4,  56u);
    put_be32(g_hd3 + 8,  CELL_HD3_VERSION_1_0);
    put_be32(g_hd3 + 16, pg_off);
    put_be32(g_hd3 + 20, tn_off);
    put_be32(g_hd3 + 24, va_off);

    put_be32(g_hd3 + pg_off + 0, CELL_HD3_ID_PROGRAM_U32);
    put_be32(g_hd3 + pg_off + 4, 560u);
    for (i = 0; i < CELL_HD3_MAX_PROGRAMS; ++i)
        put_be32(g_hd3 + pg_off + 32u + i * 4u, CELL_HD3_UNUSED_INDEX);
    put_be32(g_hd3 + pg_off + 32u + 0u, pg0_off);
    put_be32(g_hd3 + pg0_off + 0,  1u);
    put_be32(g_hd3 + pg0_off + 16, 0u);

    put_be32(g_hd3 + tn_off + 0,  CELL_HD3_ID_TONE_U32);
    put_be32(g_hd3 + tn_off + 4,  32u - 8u + (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 8,  (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 16, 0u);
    put_be32(g_hd3 + tn_off + 20, 0u);
    {
        uint8_t *t0 = g_hd3 + tn_off + 32u;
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

    put_be32(g_hd3 + va_off + 0,  CELL_HD3_ID_VAG_U32);
    put_be32(g_hd3 + va_off + 4,  32u - 8u + (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(g_hd3 + va_off + 8,  (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(g_hd3 + va_off + 16, 0u);
    put_be32(g_hd3 + va_off + 20, 0u);
    put_be32(g_hd3 + va_off + 32u + 0, 0u);
    put_be32(g_hd3 + va_off + 32u + 4, 48000u);
    put_be32(g_hd3 + va_off + 32u + 8, 32u);
}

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

static void fill_sentinel(float *buf, uint32_t n, float val)
{
    uint32_t i;
    for (i = 0; i < n; ++i)
        buf[i] = val;
}

static int check_sentinel(const float *buf, uint32_t n, float val)
{
    uint32_t i;
    for (i = 0; i < n; ++i) {
        if (buf[i] != val)
            return 0;
    }
    return 1;
}

static float synth2_peak(void)
{
    int32_t rc = cellSnd3Synthesis(g_out_l, g_out_r);
    float pl, pr;

    CHECK(rc == CELL_OK, "cellSnd3Synthesis succeeded");
    pl = peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK);
    pr = peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK);
    return pl > pr ? pl : pr;
}

static void test_queue_backpressure_and_corruption(void)
{
    uint8_t q0[80], q1[80];
    CellSnd3RequestQueueCtx q = { q0, sizeof(q0), q1, sizeof(q1) };
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    int32_t hd3_id;
    uint32_t corrupt;

    /* Q1: Small 80-byte queue hits REQUESTQUEFULL cleanly, then drains on Synthesis. */
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, &q) == CELL_OK, "q1 init");
    hd3_id = _cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3));
    CHECK(hd3_id == 0, "q1 bind");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 0u, 60u, 1u, &kp) == CELL_OK, "q1 cmd 1 fits");
    CHECK(cellSnd3VoiceSetVelocity(0u, 100u) == CELL_OK, "q1 cmd 2 fits");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 1u, 0u, 64u, 2u, &kp)
          == CELL_SND3_ERROR_REQUESTQUEFULL, "q1 cmd 3 returns REQUESTQUEFULL");
    CHECK(synth2_peak() > 0.01f, "q1 synthesis drained queued cmds and produced audio");
    CHECK(cellSnd3VoiceAllKeyOff() == CELL_OK, "q1 queue accepts cmds after swap");
    CHECK(cellSnd3Exit() == CELL_OK, "q1 exit");

    /* Q2a: Corrupted payload_size = 0xfffffff8 in active write buffer fails Synthesis
     * with CELL_SND3_ERROR_FORMAT without modifying output buffers. */
    memset(q0, 0, sizeof(q0));
    memset(q1, 0, sizeof(q1));
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, &q) == CELL_OK, "q2a init");
    CHECK(cellSnd3VoiceAllKeyOff() == CELL_OK, "q2a enqueue seed cmd");
    corrupt = 0xfffffff8u;
    memcpy(q0 + 4, &corrupt, sizeof(corrupt));
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.25f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.25f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_FORMAT,
          "q2a corrupted payload_size returns FORMAT");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.25f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.25f),
          "q2a output buffers untouched on FORMAT error");
    CHECK(cellSnd3Exit() == CELL_OK, "q2a exit");

    /* Q2b: Corrupted unknown cmd_id fails Synthesis with FORMAT, outputs untouched. */
    memset(q0, 0, sizeof(q0));
    memset(q1, 0, sizeof(q1));
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, &q) == CELL_OK, "q2b init");
    CHECK(cellSnd3VoiceAllKeyOff() == CELL_OK, "q2b enqueue seed cmd");
    corrupt = 0x9999u;
    memcpy(q0 + 0, &corrupt, sizeof(corrupt));
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.5f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.5f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_FORMAT,
          "q2b unknown cmd_id returns FORMAT");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.5f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.5f),
          "q2b output buffers untouched on unknown cmd_id");
    CHECK(cellSnd3Exit() == CELL_OK, "q2b exit");
}

static void test_queued_sustain_and_cancel_pcm(void)
{
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    int32_t hd3_id;
    float peak;
    int t;

    /* Q3a: NoteOn(sustain=ON) -> Synthesis -> NoteOff -> Synthesis (SUSTAIN) -> AllKeyOff -> silence. */
    CHECK(cellSnd3Init(1u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q3a init");
    hd3_id = _cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3));
    CHECK(hd3_id == 0, "q3a bind");
    CHECK(cellSnd3NoteOn(0u, 2u, 0u, 60u, PS3DK_SND3_ON, &kp, 100u) == CELL_OK, "q3a noteOn");
    peak = synth2_peak();
    CHECK(peak > 0.01f && cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
          "q3a sounding BUSY");
    CHECK(cellSnd3NoteOff(2u, 60u, 100u) == CELL_OK, "q3a noteOff");
    peak = synth2_peak();
    CHECK(peak > 0.01f && cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_SUSTAIN
          && cellSnd3VoiceGetEndFlag(0u) == 0, "q3a held in SUSTAIN and sounding");
    CHECK(cellSnd3VoiceAllKeyOff() == CELL_OK, "q3a allKeyOff");
    for (t = 0; t < 20; ++t)
        peak = synth2_peak();
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "q3a allKeyOff settled sustained voice to IDLE and silence");
    CHECK(cellSnd3Exit() == CELL_OK, "q3a exit");

    /* Q3b: NoteOn(sustain=ON) + NoteOff + SetSustainHold(OFF) ALL before first Synthesis. */
    CHECK(cellSnd3Init(1u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q3b init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "q3b bind");
    CHECK(cellSnd3NoteOn(0u, 2u, 0u, 60u, PS3DK_SND3_ON, &kp, 101u) == CELL_OK, "q3b noteOn");
    CHECK(cellSnd3NoteOff(2u, 60u, 101u) == CELL_OK, "q3b noteOff");
    CHECK(cellSnd3SetSustainHold(2u, PS3DK_SND3_OFF, 101u) == CELL_OK, "q3b sustain OFF");
    for (t = 0; t < 20; ++t) {
        peak = synth2_peak();
        if (t == 0)
            CHECK(peak == 0.0f, "q3b zero audio on tick 0");
    }
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "q3b early release settled to IDLE and silence");
    CHECK(cellSnd3Exit() == CELL_OK, "q3b exit");

    /* Q4a: Cancelled first note via VoiceNoteOnByTone + VoiceKeyOff before first Synthesis. */
    CHECK(cellSnd3Init(1u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q4a init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "q4a bind");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 0u, 60u, 200u, &kp) == CELL_OK, "q4a trigger");
    CHECK(cellSnd3VoiceKeyOff(0u) == CELL_OK, "q4a keyoff");
    peak = synth2_peak();
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "q4a cancelled first note stays IDLE and silent");
    CHECK(cellSnd3Exit() == CELL_OK, "q4a exit");

    /* Q4b: Cancelled retrigger on already-sounding voice stops backend cleanly. */
    CHECK(cellSnd3Init(1u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q4b init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "q4b bind");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 0u, 60u, 201u, &kp) == CELL_OK, "q4b start");
    peak = synth2_peak();
    CHECK(peak > 0.01f, "q4b sounding");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 0u, 64u, 202u, &kp) == CELL_OK, "q4b retrigger");
    CHECK(cellSnd3VoiceKeyOff(0u) == CELL_OK, "q4b cancel retrigger");
    for (t = 0; t < 20; ++t)
        peak = synth2_peak();
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "q4b cancelled retrigger stopped backend to silence");
    CHECK(cellSnd3Exit() == CELL_OK, "q4b exit");

    /* Q4c: Sounding voice -> Reserve -> Unreserve -> Retrigger + KeyOff before Synthesis. */
    CHECK(cellSnd3Init(1u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q4c init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "q4c bind");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 0u, 60u, 203u, &kp) == CELL_OK, "q4c start");
    peak = synth2_peak();
    CHECK(peak > 0.01f, "q4c sounding");
    CHECK(cellSnd3VoiceSetReserveMode(0u, PS3DK_SND3_ON) == CELL_OK, "q4c reserve");
    CHECK(cellSnd3VoiceSetReserveMode(0u, PS3DK_SND3_OFF) == CELL_OK, "q4c unreserve");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 0u, 67u, 204u, &kp) == CELL_OK, "q4c retrigger");
    CHECK(cellSnd3VoiceKeyOff(0u) == CELL_OK, "q4c cancel");
    for (t = 0; t < 20; ++t)
        peak = synth2_peak();
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1 && peak == 0.0f,
          "q4c reserve/unreserve retrigger cancel stopped backend to silence");
    CHECK(cellSnd3Exit() == CELL_OK, "q4c exit");
}

static void test_backend_failures_and_rollback(void)
{
    uint8_t tiny[4];
    CellSnd3RequestQueueCtx bad_q = { tiny, sizeof(tiny), tiny, sizeof(tiny) };

    /* Q5a: cellSnd3Init rollback on invalid queue leaves system clean for next init. */
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, &bad_q) == CELL_SND3_ERROR_PARAM,
          "q5a bad queue rejected");
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK,
          "q5a subsequent valid init succeeds after bad queue rollback");
    CHECK(cellSnd3Exit() == CELL_OK, "q5a exit");

    /* Q5b: cellSnd3Init rollback when backend was already initialized externally. */
    CHECK(_cellSnd3ComInit(2u, PS3DK_SND3_SAMPLES_PER_TICK) == CELL_OK, "q5b pre-init com");
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_SND3_ERROR_ALREADY,
          "q5b cellSnd3Init propagates ALREADY from com");
    CHECK(_cellSnd3ComExit() == CELL_OK, "q5b clean up external com");
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK,
          "q5b init succeeds after rollback unbound queue");

    /* Q5c: External _cellSnd3ComExit while initialized -> Synthesis & GetEnvelope fail,
     * output buffers untouched, Exit tears down and propagates NOTINIT. */
    CHECK(_cellSnd3ComExit() == CELL_OK, "q5c external com exit");
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.75f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.75f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_NOTINIT,
          "q5c Synthesis propagates NOTINIT");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.75f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.75f),
          "q5c output buffers untouched on NOTINIT");
    CHECK(cellSnd3VoiceGetEnvelope(0u) == CELL_SND3_ERROR_NOTINIT,
          "q5c GetEnvelope propagates NOTINIT");
    CHECK(cellSnd3Exit() == CELL_SND3_ERROR_NOTINIT,
          "q5c Exit propagates NOTINIT while clearing core state");

    /* Q5d: External queue unbind while initialized -> Synthesis returns NOTINIT. */
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q5d re-init");
    CHECK(_cellSnd3QueUnbindRequestQue() == CELL_OK, "q5d external queue unbind");
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.125f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.125f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_NOTINIT,
          "q5d Synthesis propagates queue NOTINIT");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.125f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.125f),
          "q5d output buffers untouched on queue NOTINIT");
    CHECK(cellSnd3Exit() == CELL_SND3_ERROR_NOTINIT, "q5d Exit tears down and reports queue error");

    /* Q5e: Backend voice-count mismatch -> Synthesis returns VOICENUM, outputs untouched. */
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q5e init 2 voices");
    CHECK(_cellSnd3ComExit() == CELL_OK, "q5e com exit");
    CHECK(_cellSnd3ComInit(1u, PS3DK_SND3_SAMPLES_PER_TICK) == CELL_OK, "q5e com reinit 1 voice");
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.375f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.375f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_VOICENUM,
          "q5e Synthesis detects voice-count mismatch");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.375f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.375f),
          "q5e output buffers untouched on mismatch");
    CHECK(cellSnd3Exit() == CELL_OK, "q5e exit");

    /* Q5f: Output-mode mismatch checks leave buffers untouched. */
    CHECK(cellSnd3Init(2u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q5f init");
    CHECK(cellSnd3VoiceSetPanpotEx(0u, 64u) == CELL_SND3_ERROR_OUTPUTMODE,
          "q5f PanpotEx rejected in 2ch mode");
    fill_sentinel(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK, 0.625f);
    fill_sentinel(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK, -0.625f);
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr)
          == CELL_SND3_ERROR_OUTPUTMODE, "q5f SynthesisEx rejected in 2ch mode");
    CHECK(check_sentinel(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK, 0.625f)
          && check_sentinel(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK, -0.625f),
          "q5f rear buffers untouched on OUTPUTMODE error");
    CHECK(cellSnd3Exit() == CELL_OK, "q5f exit");
}

static void test_banks_isolation_and_pitch_clamp(void)
{
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    uint32_t i, found[4], cnt = 0u;
    int32_t id;
    float peak;
    int t;

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "q6 init");

    /* 128 banks fill table; 129th fails SOUNDDATAFULL; unbind frees slot 0. */
    for (i = 0; i < PS3DK_SND3_MAX_BANKS; ++i) {
        id = _cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3));
        CHECK(id == (int32_t)i, "q6 bind bank slot");
    }
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3))
          == CELL_SND3_ERROR_SOUNDDATAFULL, "q6 129th bind returns SOUNDDATAFULL");
    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "q6 unbind slot 0");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0,
          "q6 rebind reuses slot 0");
    for (i = 1u; i < PS3DK_SND3_MAX_BANKS; ++i)
        CHECK(cellSnd3UnbindSoundData(i) == CELL_OK, "q6 unbind remaining");

    /* Enqueue NoteOnByTone then unbind bank before Synthesis -> safe skip, zero audio. */
    CHECK(cellSnd3NoteOnByTone(0u, 0u, 60u, 500u, &kp) == CELL_OK, "q6 enqueue before unbind");
    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "q6 unbind before synthesis");
    peak = synth2_peak();
    CHECK(peak == 0.0f && cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "q6 stale bank skipped safely during synthesis");

    /* F2a: NoteOn queued on bank 0 -> unbind -> bind replacement in SAME slot 0 -> Synthesis
     * MUST skip the stale queued command (zero stale voice and zero audio). */
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "f2a bind 0");
    CHECK(cellSnd3NoteOn(0u, 1u, 0u, 60u, PS3DK_SND3_OFF, &kp, 501u) == CELL_OK,
          "f2a enqueue NoteOn on bank 0");
    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "f2a unbind slot 0");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0,
          "f2a rebind replacement into slot 0");
    peak = synth2_peak();
    CHECK(peak == 0.0f
          && cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(0u) == 1,
          "f2a stale NoteOn skipped after same-slot rebind");

    /* F2b: NoteOnByTone & VoiceNoteOnByTone queued on bank 0 -> unbind -> rebind slot 0 ->
     * Synthesis MUST skip both stale tone triggers, while a fresh trigger on the new
     * generation in slot 0 sounds normally. */
    CHECK(cellSnd3NoteOnByTone(0u, 0u, 60u, 502u, &kp) == CELL_OK,
          "f2b enqueue NoteOnByTone on bank 0");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 1u, 0u, 60u, 503u, &kp) == CELL_OK,
          "f2b enqueue VoiceNoteOnByTone on bank 0");
    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "f2b unbind slot 0");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0,
          "f2b rebind replacement into slot 0");
    peak = synth2_peak();
    CHECK(peak == 0.0f
          && cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "f2b stale tone triggers skipped after same-slot rebind");
    CHECK(cellSnd3NoteOn(0u, 1u, 0u, 60u, PS3DK_SND3_OFF, &kp, 504u) == CELL_OK,
          "f2b fresh NoteOn on replacement bank 0");
    CHECK(synth2_peak() > 0.01f, "f2b replacement bank sounds normally");
    CHECK(cellSnd3VoiceAllKeyOff() == CELL_OK, "f2b allKeyOff");
    for (t = 0; t < 15; ++t)
        (void)synth2_peak();
    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "f2b unbind 0");

    /* NoteOff keyOnID isolation: stopping id 601 on (ch 1, note 60) keeps id 602 sounding. */
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "q6 rebind 0");
    CHECK(cellSnd3NoteOn(0u, 1u, 0u, 60u, PS3DK_SND3_OFF, &kp, 601u) == CELL_OK, "q6 noteOn 601");
    CHECK(cellSnd3NoteOn(0u, 1u, 0u, 60u, PS3DK_SND3_OFF, &kp, 602u) == CELL_OK, "q6 noteOn 602");
    CHECK(synth2_peak() > 0.01f, "q6 both 601 and 602 active");
    CHECK(cellSnd3NoteOff(1u, 60u, 601u) == CELL_OK, "q6 noteOff only 601");
    for (t = 0; t < 15; ++t)
        peak = synth2_peak();
    CHECK(_cellSnd3GetVoiceByID(601u, found, 4u, &cnt) == CELL_OK && cnt == 0u,
          "q6 id 601 stopped");
    CHECK(_cellSnd3GetVoiceByID(602u, found, 4u, &cnt) == CELL_OK && cnt == 1u && peak > 0.01f,
          "q6 id 602 still sounding");

    /* Extreme signed addPitch clamps cleanly without signed overflow. */
    CHECK(cellSnd3VoiceSetPitch(found[0], INT32_MIN) == CELL_OK, "q6 addPitch INT32_MIN");
    CHECK(synth2_peak() >= 0.0f, "q6 synth after INT32_MIN pitch clamp");
    CHECK(cellSnd3VoiceSetPitch(found[0], INT32_MAX) == CELL_OK, "q6 addPitch INT32_MAX");
    CHECK(synth2_peak() > 0.01f, "q6 synth after INT32_MAX pitch clamp");

    /* Invalid tone/program index fails immediately at enqueue time. */
    CHECK(cellSnd3NoteOnByTone(0u, 99u, 60u, 700u, &kp) == CELL_SND3_ERROR_FORMAT,
          "q6 bad toneIndex rejected at enqueue");
    CHECK(cellSnd3NoteOn(0u, 1u, 99u, 60u, PS3DK_SND3_OFF, &kp, 701u) == CELL_SND3_ERROR_FORMAT,
          "q6 bad program rejected at enqueue");

    CHECK(cellSnd3Exit() == CELL_OK, "q6 exit");
}

static void test_opaque_compat_stubs(void)
{
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    uint8_t buf[16], expect[16];
    uint32_t found[4], cnt = 0u;

    memset(buf, 0xa5, sizeof(buf));
    memset(expect, 0xa5, sizeof(expect));

    /* Pre-init calls return NOTINIT without touching opaque buffers. */
    CHECK(cellSnd3BindSoundData((CellSnd3DataCtx *)(void *)buf, g_hd3, 0u)
          == CELL_SND3_ERROR_NOTINIT
          && memcmp(buf, expect, sizeof(buf)) == 0,
          "f1 pre-init BindSoundData NOTINIT and buffer untouched");
    CHECK(cellSnd3GetVoice(0u, 1u, (CellSnd3VoiceBitCtx *)(void *)buf)
          == CELL_SND3_ERROR_NOTINIT
          && memcmp(buf, expect, sizeof(buf)) == 0,
          "f1 pre-init GetVoice NOTINIT and buffer untouched");
    CHECK(cellSnd3GetVoiceByID(1u, (CellSnd3VoiceBitCtx *)(void *)buf)
          == CELL_SND3_ERROR_NOTINIT
          && memcmp(buf, expect, sizeof(buf)) == 0,
          "f1 pre-init GetVoiceByID NOTINIT and buffer untouched");

    /* Initialized with an active voice: compatibility stubs reject bad params
     * with PARAM and valid opaque pointers with ERROR_SYNTH without writing. */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "f1 init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "f1 bind");
    CHECK(cellSnd3NoteOn(0u, 2u, 0u, 60u, PS3DK_SND3_OFF, &kp, 777u) == CELL_OK, "f1 noteOn");
    CHECK(synth2_peak() > 0.01f, "f1 voice active");
    CHECK(_cellSnd3GetVoice(2u, 777u, found, 4u, &cnt) == CELL_OK && cnt == 1u,
          "f1 bounded _cellSnd3GetVoice finds active voice");

    CHECK(cellSnd3BindSoundData(NULL, g_hd3, 0u) == CELL_SND3_ERROR_PARAM, "f1 Bind NULL ctx");
    CHECK(cellSnd3GetVoice(2u, 777u, NULL) == CELL_SND3_ERROR_PARAM, "f1 GetVoice NULL ctx");
    CHECK(cellSnd3GetVoice(16u, 777u, (CellSnd3VoiceBitCtx *)(void *)buf)
          == CELL_SND3_ERROR_PARAM
          && memcmp(buf, expect, sizeof(buf)) == 0, "f1 GetVoice bad channel");
    CHECK(cellSnd3GetVoiceByID(777u, NULL) == CELL_SND3_ERROR_PARAM, "f1 GetVoiceByID NULL ctx");

    CHECK(cellSnd3BindSoundData((CellSnd3DataCtx *)(void *)buf, g_hd3, 0u)
          == CELL_SND3_ERROR_SYNTH
          && memcmp(buf, expect, sizeof(buf)) == 0,
          "f1 BindSoundData returns SYNTH and leaves opaque buffer untouched");
    CHECK(cellSnd3GetVoice(2u, 777u, (CellSnd3VoiceBitCtx *)(void *)buf)
          == CELL_SND3_ERROR_SYNTH
          && memcmp(buf, expect, sizeof(buf)) == 0,
          "f1 GetVoice returns SYNTH and leaves opaque buffer untouched");
    CHECK(cellSnd3GetVoiceByID(777u, (CellSnd3VoiceBitCtx *)(void *)buf)
          == CELL_SND3_ERROR_SYNTH
          && memcmp(buf, expect, sizeof(buf)) == 0,
          "f1 GetVoiceByID returns SYNTH and leaves opaque buffer untouched");

    CHECK(cellSnd3Exit() == CELL_OK, "f1 exit");
}

static void test_layered_program_and_keyonid_isolation(void)
{
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    float ref2048_t2_r[PS3DK_SND3_SAMPLES_PER_TICK];
    float ref4096_t2_r[PS3DK_SND3_SAMPLES_PER_TICK];
    float ref4096_t2_l[PS3DK_SND3_SAMPLES_PER_TICK];
    float ref2048_t2_l[PS3DK_SND3_SAMPLES_PER_TICK];
    float pl, pr, prl, prr;
    int t;

    /* Capture exact tick-2 solo waveforms for pitch 2048 vs pitch 4096 on Tone 1
     * (hard-right pan=127) and Tone 0 (hard-left pan=0). */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "f3 ref init 1");
    CHECK(_cellSnd3BindSoundData(g_hd3_multi, sizeof(g_hd3_multi),
                                 g_bd3, sizeof(g_bd3)) == 0, "f3 ref bind 1");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 1u, 60u, 10u, &kp) == CELL_OK, "f3 ref2048 trigger");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3 ref2048 tick 1");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3 ref2048 tick 2");
    memcpy(ref2048_t2_r, g_out_r, sizeof(ref2048_t2_r));
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(ref2048_t2_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "f3 ref2048 is hard-right");
    CHECK(cellSnd3Exit() == CELL_OK, "f3 ref exit 1");

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "f3 ref init 2");
    CHECK(_cellSnd3BindSoundData(g_hd3_multi, sizeof(g_hd3_multi),
                                 g_bd3, sizeof(g_bd3)) == 0, "f3 ref bind 2");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 1u, 60u, 11u, &kp) == CELL_OK, "f3 ref4096r trigger");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3 ref4096r tick 1");
    CHECK(cellSnd3VoiceSetPitch(0u, 2048) == CELL_OK, "f3 ref4096r shift to 4096");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3 ref4096r tick 2");
    memcpy(ref4096_t2_r, g_out_r, sizeof(ref4096_t2_r));
    CHECK(max_abs_diff(ref2048_t2_r, ref4096_t2_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "f3 pitch 2048 and pitch 4096 waveforms are distinct");
    CHECK(cellSnd3Exit() == CELL_OK, "f3 ref exit 2");

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "f3 ref init 3");
    CHECK(_cellSnd3BindSoundData(g_hd3_multi, sizeof(g_hd3_multi),
                                 g_bd3, sizeof(g_bd3)) == 0, "f3 ref bind 3");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 0u, 60u, 12u, &kp) == CELL_OK, "f3 ref4096l trigger");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3 ref4096l tick 1");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3 ref4096l tick 2");
    memcpy(ref4096_t2_l, g_out_l, sizeof(ref4096_t2_l));
    CHECK(cellSnd3Exit() == CELL_OK, "f3 ref exit 3");

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "f3 ref init 4");
    CHECK(_cellSnd3BindSoundData(g_hd3_multi, sizeof(g_hd3_multi),
                                 g_bd3, sizeof(g_bd3)) == 0, "f3 ref bind 4");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 0u, 60u, 13u, &kp) == CELL_OK, "f3 ref2048l trigger");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3 ref2048l tick 1");
    CHECK(cellSnd3VoiceSetPitch(0u, -2048) == CELL_OK, "f3 ref2048l shift to 2048");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3 ref2048l tick 2");
    memcpy(ref2048_t2_l, g_out_l, sizeof(ref2048_t2_l));
    CHECK(max_abs_diff(ref4096_t2_l, ref2048_t2_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "f3 left pitch 4096 and pitch 2048 waveforms are distinct");
    CHECK(cellSnd3Exit() == CELL_OK, "f3 ref exit 4");

    /* F3a: Two-tone layered program (Tone 0: center 60, pan 0; Tone 1: center 72, pan 127).
     * After VoiceSetPitch(1, 0) and VoiceSetPanpot(1, 64), voice 1 MUST keep pitch 2048
     * and hard-right pan=127 (NOT inherit tone 0's pitch 4096 or pan=0). */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "f3a init");
    CHECK(_cellSnd3BindSoundData(g_hd3_multi, sizeof(g_hd3_multi),
                                 g_bd3, sizeof(g_bd3)) == 0, "f3a bind");
    CHECK(cellSnd3NoteOn(0u, 2u, 0u, 60u, PS3DK_SND3_OFF, &kp, 700u) == CELL_OK,
          "f3a layered NoteOn");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3a tick 1");
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY
          && cellSnd3VoiceGetStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
          "f3a both layered voices BUSY");
    CHECK(cellSnd3VoiceSetVelocity(0u, 0u) == CELL_OK, "f3a mute v0");
    CHECK(cellSnd3VoiceSetPitch(1u, 0) == CELL_OK, "f3a zero addPitch on v1");
    CHECK(cellSnd3VoiceSetPanpot(1u, 64u) == CELL_OK, "f3a neutral panpot on v1");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3a tick 2");
    pl = peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK);
    pr = peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK);
    CHECK(pl == 0.0f && pr > 0.01f, "f3a v1 preserved hard-right pan=127");
    CHECK(max_abs_diff(g_out_r, ref2048_t2_r, PS3DK_SND3_SAMPLES_PER_TICK) < 1e-6f,
          "f3a v1 preserved pitch 2048 after VoiceSetPitch(1, 0)");
    CHECK(max_abs_diff(g_out_r, ref4096_t2_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "f3a v1 was not moved to tone 0 pitch 4096");
    CHECK(cellSnd3Exit() == CELL_OK, "f3a exit");

    /* F3b: Same two-tone layered program in 4ch mode: Tone 0 has panEx=0 (front),
     * Tone 1 has panEx=127 (rear). VoiceSetPanpotEx(1, 64) MUST keep v1 in rear-right. */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "f3b init");
    CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_4CH) == CELL_OK, "f3b 4ch");
    CHECK(_cellSnd3BindSoundData(g_hd3_multi, sizeof(g_hd3_multi),
                                 g_bd3, sizeof(g_bd3)) == 0, "f3b bind");
    CHECK(cellSnd3NoteOn(0u, 2u, 0u, 60u, PS3DK_SND3_OFF, &kp, 701u) == CELL_OK,
          "f3b layered 4ch NoteOn");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK, "f3b tick 1");
    CHECK(cellSnd3VoiceSetVelocity(0u, 0u) == CELL_OK, "f3b mute v0");
    CHECK(cellSnd3VoiceSetPanpotEx(1u, 64u) == CELL_OK, "f3b neutral panpotEx on v1");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK, "f3b tick 2");
    pl  = peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK);
    pr  = peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK);
    prl = peak_abs(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK);
    prr = peak_abs(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK);
    CHECK(pl == 0.0f && pr == 0.0f && prl == 0.0f && prr > 0.01f,
          "f3b v1 preserved rear-right panEx=127 after VoiceSetPanpotEx(1, 64)");
    CHECK(cellSnd3Exit() == CELL_OK, "f3b exit");

    /* F3c: Earlier pending note sharing (midiCh, keyOnID) MUST NOT have its pitch,
     * pan, or sustain=ON overwritten by a second NoteOn with sustain=OFF in the same tick. */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "f3c init");
    CHECK(_cellSnd3BindSoundData(g_hd3_multi, sizeof(g_hd3_multi),
                                 g_bd3, sizeof(g_bd3)) == 0, "f3c bind");
    CHECK(cellSnd3NoteOn(0u, 2u, 2u, 60u, PS3DK_SND3_ON, &kp, 888u) == CELL_OK,
          "f3c pending note 1 (Tone 0, sustain ON, keyOnID 888)");
    CHECK(cellSnd3NoteOn(0u, 2u, 1u, 60u, PS3DK_SND3_OFF, &kp, 888u) == CELL_OK,
          "f3c pending note 2 (Tone 1, sustain OFF, same keyOnID 888)");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3c tick 1");
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY
          && cellSnd3VoiceGetStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_BUSY,
          "f3c both voices BUSY");
    /* Zero-delta pitch/pan on v0 + mute v1: verify v0 kept pitch 4096 and hard-left pan=0. */
    CHECK(cellSnd3VoiceSetVelocity(1u, 0u) == CELL_OK, "f3c mute v1 for tick 2 check");
    CHECK(cellSnd3VoiceSetPitch(0u, 0) == CELL_OK, "f3c zero addPitch on v0");
    CHECK(cellSnd3VoiceSetPanpot(0u, 64u) == CELL_OK, "f3c neutral panpot on v0");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3c tick 2");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "f3c v0 kept hard-left pan=0");
    CHECK(max_abs_diff(g_out_l, ref4096_t2_l, PS3DK_SND3_SAMPLES_PER_TICK) < 1e-6f
          && max_abs_diff(g_out_l, ref2048_t2_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "f3c v0 kept pitch 4096 (not overwritten by note 2)");
    /* Keyoff both voices: v0 (sustain=ON) must hold in SUSTAIN while v1 (sustain=OFF) settles IDLE. */
    CHECK(cellSnd3VoiceSetVelocity(1u, 120u) == CELL_OK, "f3c restore v1 vel");
    CHECK(cellSnd3VoiceKeyOff(0u) == CELL_OK, "f3c keyoff v0");
    CHECK(cellSnd3VoiceKeyOff(1u) == CELL_OK, "f3c keyoff v1");
    for (t = 0; t < 15; ++t)
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "f3c decay tick");
    CHECK(cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_SUSTAIN
          && cellSnd3VoiceGetEndFlag(0u) == 0
          && peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "f3c v0 preserved sustain=ON and keeps sounding on L");
    CHECK(cellSnd3VoiceGetStatus(1u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE
          && cellSnd3VoiceGetEndFlag(1u) == 1
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "f3c v1 (sustain=OFF) settled to IDLE and R is silent");
    CHECK(cellSnd3Exit() == CELL_OK, "f3c exit");
}

int main(void)
{
    build_hd3();
    build_multi_hd3();
    test_opaque_compat_stubs();
    test_queue_backpressure_and_corruption();
    test_queued_sustain_and_cancel_pcm();
    test_backend_failures_and_rollback();
    test_banks_isolation_and_pitch_clamp();
    test_layered_program_and_keyonid_isolation();

    if (g_failures == 0) {
        printf("SND3_3_HOST_OK checks=%u\n", g_checks);
        return 0;
    }
    fprintf(stderr, "SND3_3_HOST_FAIL checks=%u failures=%u\n",
            g_checks, g_failures);
    return 1;
}
