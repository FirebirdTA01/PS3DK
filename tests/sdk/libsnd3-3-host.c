/* libsnd3-3-host.c -- focused host regression controls for libsnd3 Batch 3:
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
 *   - Sound-bank capacity (128 slots, SOUNDDATAFULL), stale-bank unbind before
 *     Synthesis, NoteOff keyOnID isolation, and extreme addPitch clamping.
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
static float g_out_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_r[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rl[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rr[PS3DK_SND3_SAMPLES_PER_TICK];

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
    uint8_t q0[64], q1[64];
    CellSnd3RequestQueueCtx q = { q0, sizeof(q0), q1, sizeof(q1) };
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    int32_t hd3_id;
    uint32_t corrupt;

    /* Q1: Small 64-byte queue hits REQUESTQUEFULL cleanly, then drains on Synthesis. */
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

int main(void)
{
    build_hd3();
    test_queue_backpressure_and_corruption();
    test_queued_sustain_and_cancel_pcm();
    test_backend_failures_and_rollback();
    test_banks_isolation_and_pitch_clamp();

    if (g_failures == 0) {
        printf("SND3_3_HOST_OK checks=%u\n", g_checks);
        return 0;
    }
    fprintf(stderr, "SND3_3_HOST_FAIL checks=%u failures=%u\n",
            g_checks, g_failures);
    return 1;
}
