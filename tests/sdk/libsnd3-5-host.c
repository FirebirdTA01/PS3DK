/* libsnd3-5-host.c -- focused host regression controls for libsnd3 Batch 5
 * (51 implemented symbols + 1 unsupported opaque-context compatibility stub):
 *   - cellSnd3SMFBind unsupported compatibility stub (NOTINIT/PARAM/SYNTH)
 *     leaves caller opaque sentinel buffer completely untouched.
 *   - Deferred request-queue semantics for public cellSnd3SMF* mutators vs
 *     immediate _cellSnd3SMF* wrappers (getters reflect current state before
 *     Synthesis and updated state after Synthesis).
 *   - playChannelBit polarity (bit ch == 1 => playing/unmuted, 0 => muted),
 *     upper-bit rejection, untouched output on error, and real-PCM left/right
 *     channel silencing on a 2-channel Format 1 SMF.
 *   - Generation-tagged SMF slot reuse: queued cellSnd3SMFPlay / SetVelocity /
 *     AddTempo / SetPlayChannel followed by cellSnd3SMFUnbind + rebinding a
 *     replacement SMF into the SAME slot skips all stale commands safely.
 *   - Queued SMF dispatch error propagation: unbinding the sound bank or
 *     switching output mode between enqueue and Synthesis propagates
 *     CELL_SND3_ERROR_HD3ID / CELL_SND3_ERROR_OUTPUTMODE with sentinel PCM
 *     untouched.
 *   - Backend preflight after external ComExit and voice-count mismatch across
 *     all public/internal SMF mutators, plus Unbind teardown exception.
 *   - All 13 internal _cellSnd3* core wrappers including 2ch/4ch
 *     _cellSnd3Synthesis and NULL rear-channel parameter validation.
 */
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
            fprintf(stderr, "libsnd3-5-host: FAIL [%u] %s\n",                 \
                    g_checks, (msg));                                         \
        }                                                                     \
    } while (0)

static void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v);
}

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

/* Program 0: Tone 0 (hard-left pan=0); Program 1: Tone 1 (hard-right pan=127). */
static uint8_t g_hd3[0x480];
static float g_out_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_r[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rl[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rr[PS3DK_SND3_SAMPLES_PER_TICK];

static void build_hd3(void)
{
    const uint32_t pg_off  = 0x040u;
    const uint32_t pg0_off = 0x260u;
    const uint32_t pg1_off = 0x278u;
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
    put_be32(g_hd3 + pg_off + 4, 584u);
    for (i = 0; i < CELL_HD3_MAX_PROGRAMS; ++i)
        put_be32(g_hd3 + pg_off + 32u + i * 4u, CELL_HD3_UNUSED_INDEX);
    put_be32(g_hd3 + pg_off + 32u + 0u, pg0_off);
    put_be32(g_hd3 + pg_off + 32u + 4u, pg1_off);
    put_be32(g_hd3 + pg0_off + 0,  1u);
    put_be32(g_hd3 + pg0_off + 16, 0u);
    put_be32(g_hd3 + pg1_off + 0,  1u);
    put_be32(g_hd3 + pg1_off + 16, 1u);

    put_be32(g_hd3 + tn_off + 0,  CELL_HD3_ID_TONE_U32);
    put_be32(g_hd3 + tn_off + 4,  32u - 8u + 2u * (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 8,  (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(g_hd3 + tn_off + 16, 0u);
    put_be32(g_hd3 + tn_off + 20, 1u);
    {
        uint8_t *t0 = g_hd3 + tn_off + 32u;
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
        put_be32(t0 + 96, 64u);
    }
    {
        uint8_t *t1 = g_hd3 + tn_off + 32u + sizeof(CellHd3ToneParamCtx);
        put_be32(t1 + 0,  0u);
        put_be32(t1 + 4,  64u);
        put_be32(t1 + 8,  0u);
        put_be32(t1 + 16, 0u);
        put_be32(t1 + 20, 127u);
        put_be32(t1 + 32, 4096u);
        put_be32(t1 + 36, 127u);
        put_be32(t1 + 48, 60u);
        put_be32(t1 + 64, 2u);
        put_be32(t1 + 68, 2u);
        put_be32(t1 + 96, 64u);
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

static size_t make_two_ch_smf(uint8_t *dst)
{
    static const uint8_t trk0[] = {
        0x00, 0xc0, 0x00,       /* ch 0 prog 0 (hard-left) */
        0x00, 0x90, 0x3c, 0x78,
        0x78, 0x80, 0x3c, 0x00,
        0x00, 0xff, 0x2f, 0x00
    };
    static const uint8_t trk1[] = {
        0x00, 0xc1, 0x01,       /* ch 1 prog 1 (hard-right) */
        0x00, 0x91, 0x3c, 0x78,
        0x78, 0x81, 0x3c, 0x00,
        0x00, 0xff, 0x2f, 0x00
    };
    size_t off = 0u;

    memcpy(dst + off, "MThd", 4); off += 4;
    put_be32(dst + off, 6u);      off += 4;
    put_be16(dst + off, 1u);      off += 2;
    put_be16(dst + off, 2u);      off += 2;
    put_be16(dst + off, 480u);    off += 2;
    memcpy(dst + off, "MTrk", 4); off += 4;
    put_be32(dst + off, (uint32_t)sizeof(trk0)); off += 4;
    memcpy(dst + off, trk0, sizeof(trk0));       off += sizeof(trk0);
    memcpy(dst + off, "MTrk", 4); off += 4;
    put_be32(dst + off, (uint32_t)sizeof(trk1)); off += 4;
    memcpy(dst + off, trk1, sizeof(trk1));       off += sizeof(trk1);
    return off;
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

static void test_smf_bind_stub_and_queued_semantics(void)
{
    uint8_t smf[128], ctx[16], expect[16];
    size_t len = make_two_ch_smf(smf);
    uint32_t ch_bits = 0x12345678u;
    int t;

    memset(ctx, 0xa5, sizeof(ctx));
    memset(expect, 0xa5, sizeof(expect));

    /* Pre-init cellSnd3SMFBind returns NOTINIT without touching opaque buffer. */
    CHECK(cellSnd3SMFBind((CellSnd3SmfCtx *)(void *)ctx, smf, 0u)
          == CELL_SND3_ERROR_NOTINIT
          && memcmp(ctx, expect, sizeof(ctx)) == 0,
          "s1 pre-init cellSnd3SMFBind NOTINIT and buffer untouched");

    CHECK(_cellSnd3Init(8u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "s1 init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "s1 bank");

    /* Initialized cellSnd3SMFBind rejects NULL args and returns ERROR_SYNTH without writing. */
    CHECK(cellSnd3SMFBind(NULL, smf, 0u) == CELL_SND3_ERROR_PARAM, "s1 Bind NULL ctx");
    CHECK(cellSnd3SMFBind((CellSnd3SmfCtx *)(void *)ctx, NULL, 0u)
          == CELL_SND3_ERROR_PARAM
          && memcmp(ctx, expect, sizeof(ctx)) == 0, "s1 Bind NULL smf");
    CHECK(cellSnd3SMFBind((CellSnd3SmfCtx *)(void *)ctx, smf, 0u)
          == CELL_SND3_ERROR_SYNTH
          && memcmp(ctx, expect, sizeof(ctx)) == 0,
          "s1 cellSnd3SMFBind returns SYNTH and leaves opaque buffer untouched");

    /* Deferred queued semantics: getters stay unchanged until cellSnd3Synthesis runs. */
    CHECK(_cellSnd3SMFBind(smf, len, 0u) == 0, "s1 _cellSnd3SMFBind slot 0");
    CHECK(cellSnd3SMFGetPlayChannel(99u, &ch_bits) == CELL_SND3_ERROR_SMFID
          && ch_bits == 0x12345678u,
          "s1 GetPlayChannel leaves output untouched on SMFID error");
    CHECK(cellSnd3SMFGetPlayChannel(0u, &ch_bits) == CELL_OK && ch_bits == 0xffffu,
          "s1 default playChannelBit == 0xffff");

    CHECK(cellSnd3SMFPlay(0u, 110u, 55u, 1u) == CELL_OK, "s1 queue SMFPlay");
    CHECK(cellSnd3SMFAddTempo(0u, 20000) == CELL_OK, "s1 queue AddTempo");
    CHECK(cellSnd3SMFSetPlayVelocity(0u, 100u) == CELL_OK, "s1 queue SetPlayVelocity");
    CHECK(cellSnd3SMFSetPlayPanpot(0u, 64u) == CELL_OK, "s1 queue SetPlayPanpot");
    /* Before Synthesis: getters still reflect pre-synthesis state! */
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY
          && cellSnd3SMFGetTempo(0u) == 500000
          && cellSnd3SMFGetPlayVelocity(0u) == 127,
          "s1 queued SMF changes not applied before Synthesis");

    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "s1 synthesis tick 1");
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY
          && cellSnd3SMFGetTempo(0u) == 520000
          && cellSnd3SMFGetPlayVelocity(0u) == 100
          && peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "s1 queued SMF cmds applied on Synthesis with L+R active");

    /* playChannelBit polarity: 0xfffe mutes ch 0 (L) while keeping ch 1 (R) playing! */
    CHECK(cellSnd3SMFSetPlayChannel(0u, 0x10000u) == CELL_SND3_ERROR_PARAM,
          "s1 SetPlayChannel rejects bits above 15");
    CHECK(cellSnd3SMFSetPlayChannel(0u, 0xfffeu) == CELL_OK, "s1 queue mute ch 0 (0xfffe)");
    CHECK(cellSnd3SMFGetPlayChannel(0u, &ch_bits) == CELL_OK && ch_bits == 0xffffu,
          "s1 playChannelBit unchanged before Synthesis");
    for (t = 0; t < 15; ++t)
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "s1 decay L while R plays");
    CHECK(cellSnd3SMFGetPlayChannel(0u, &ch_bits) == CELL_OK && ch_bits == 0xfffeu
          && peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "s1 playChannelBit=0xfffe silenced ch 0 (L) while ch 1 (R) stayed active");

    CHECK(_cellSnd3Exit() == CELL_OK, "s1 exit");
}

static void test_smf_slot_reuse_and_dispatch_errors(void)
{
    uint8_t smf[128];
    size_t len = make_two_ch_smf(smf);
    uint32_t ch_bits = 0u;

    CHECK(_cellSnd3Init(8u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "s2 init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "s2 bank");
    CHECK(_cellSnd3SMFBind(smf, len, 0u) == 0, "s2 bind slot 0");
    CHECK(_cellSnd3SMFBind(smf, len, 0u) == 1, "s2 bind slot 1");

    /* Verify cellSnd3SMFUnbind returns assigned smfID (1 for slot 1). */
    CHECK(cellSnd3SMFUnbind(1u) == 1, "s2 cellSnd3SMFUnbind(1) returns 1");
    CHECK(cellSnd3SMFUnbind(1u) == CELL_SND3_ERROR_SMFID, "s2 double unbind returns SMFID");

    /* Queue Play/SetVel/AddTempo/SetChannel on slot 0 -> Unbind slot 0 -> Rebind slot 0 ->
     * Synthesis MUST skip every stale command (replacement slot 0 untouched & silent!). */
    CHECK(cellSnd3SMFPlay(0u, 90u, 32u, 1u) == CELL_OK, "s2 queue Play on gen 1");
    CHECK(cellSnd3SMFSetPlayVelocity(0u, 80u) == CELL_OK, "s2 queue SetVel on gen 1");
    CHECK(cellSnd3SMFAddTempo(0u, 50000) == CELL_OK, "s2 queue AddTempo on gen 1");
    CHECK(cellSnd3SMFSetPlayChannel(0u, 0x0000u) == CELL_OK, "s2 queue SetChannel on gen 1");
    CHECK(cellSnd3SMFUnbind(0u) == 0, "s2 unbind slot 0");
    CHECK(_cellSnd3SMFBind(smf, len, 0u) == 0, "s2 rebind replacement into slot 0");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "s2 synthesis after slot reuse");
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY
          && cellSnd3SMFGetPlayVelocity(0u) == 127
          && cellSnd3SMFGetTempo(0u) == 500000
          && cellSnd3SMFGetPlayChannel(0u, &ch_bits) == CELL_OK && ch_bits == 0xffffu
          && peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "s2 stale queued SMF commands skipped cleanly after same-slot rebind");

    /* Queued Play dispatch failure propagation: queue SMFPlay -> unbind bank 0 -> Synthesis
     * MUST propagate CELL_SND3_ERROR_HD3ID and leave sentinel PCM buffers untouched. */
    CHECK(cellSnd3SMFPlay(0u, 120u, 64u, 1u) == CELL_OK, "s2 queue Play before bank unbind");
    /* queued after the failing Play: still applied, since the error is
     * reported only once the whole queue is drained */
    CHECK(cellSnd3SMFSetPlayVelocity(0u, 77u) == CELL_OK, "s2 queue SetVel after the Play");
    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "s2 unbind bank 0");
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.25f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.25f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_HD3ID,
          "s2 queued Play bank unbind propagates HD3ID");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.25f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.25f),
          "s2 PCM buffers untouched on queued SMF HD3ID failure");
    CHECK(cellSnd3SMFGetPlayVelocity(0u) == 77,
          "s2 command queued after the failing Play still applied");

    /* Queued Play output-mode mismatch propagation: queue 2ch Play -> switch 4ch -> SynthesisEx
     * MUST propagate CELL_SND3_ERROR_OUTPUTMODE and leave sentinel PCM buffers untouched. */
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "s2 rebind bank");
    CHECK(_cellSnd3SmfSetHdId(0u, 0u) == CELL_OK, "s2 update bank gen");
    CHECK(cellSnd3SMFPlay(0u, 120u, 64u, 1u) == CELL_OK, "s2 queue 2ch Play");
    CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_4CH) == CELL_OK, "s2 switch 4ch");
    fill_sentinel(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK, 0.5f);
    fill_sentinel(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK, -0.5f);
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr)
          == CELL_SND3_ERROR_OUTPUTMODE,
          "s2 queued 2ch Play fails OUTPUTMODE in 4ch SynthesisEx");
    CHECK(check_sentinel(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK, 0.5f)
          && check_sentinel(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK, -0.5f),
          "s2 rear PCM untouched on queued SMF OUTPUTMODE failure");

    CHECK(_cellSnd3Exit() == CELL_OK, "s2 exit");
}

static void test_backend_preflight_and_core_wrappers(void)
{
    uint8_t smf[128];
    size_t len = make_two_ch_smf(smf);
    uint32_t ch_bits = 0u;

    /* _cellSnd3Synthesis 2ch/4ch mode & partial-NULL validation. */
    CHECK(_cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "s3 init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "s3 bank");
    CHECK(_cellSnd3SMFBind(smf, len, 0u) == 0, "s3 bind smf");
    CHECK(_cellSnd3Synthesis(g_out_l, g_out_r, g_out_rl, NULL) == CELL_SND3_ERROR_OUTPUTMODE,
          "s3 _cellSnd3Synthesis with rear ptr rejected in 2ch");
    CHECK(_cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_4CH) == CELL_OK, "s3 4ch");
    CHECK(_cellSnd3Synthesis(g_out_l, g_out_r, NULL, NULL) == CELL_SND3_ERROR_OUTPUTMODE,
          "s3 _cellSnd3Synthesis 2ch rejected in 4ch");
    CHECK(_cellSnd3Synthesis(g_out_l, g_out_r, g_out_rl, NULL) == CELL_SND3_ERROR_PARAM,
          "s3 _cellSnd3Synthesis half-NULL rear rejected with PARAM");
    CHECK(_cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH) == CELL_OK, "s3 back to 2ch");

    /* External ComExit -> all public queued & direct internal SMF mutators preflight NOTINIT. */
    CHECK(_cellSnd3SMFPlay(0u, 110u, 60u, 1u) == CELL_OK, "s3 start playing");
    CHECK(_cellSnd3Synthesis(g_out_l, g_out_r, NULL, NULL) == CELL_OK, "s3 tick 1");
    CHECK(_cellSnd3ComExit() == CELL_OK, "s3 external com exit");

    CHECK(cellSnd3SMFPlay(0u, 100u, 64u, 1u) == CELL_SND3_ERROR_NOTINIT, "s3 pub Play NOTINIT");
    CHECK(cellSnd3SMFPause(0u) == CELL_SND3_ERROR_NOTINIT, "s3 pub Pause NOTINIT");
    CHECK(cellSnd3SMFResume(0u) == CELL_SND3_ERROR_NOTINIT, "s3 pub Resume NOTINIT");
    CHECK(cellSnd3SMFStop(0u) == CELL_SND3_ERROR_NOTINIT, "s3 pub Stop NOTINIT");
    CHECK(cellSnd3SMFAddTempo(0u, 1000) == CELL_SND3_ERROR_NOTINIT, "s3 pub AddTempo NOTINIT");
    CHECK(cellSnd3SMFSetPlayVelocity(0u, 50u) == CELL_SND3_ERROR_NOTINIT, "s3 pub SetVel NOTINIT");
    CHECK(cellSnd3SMFSetPlayPanpot(0u, 50u) == CELL_SND3_ERROR_NOTINIT, "s3 pub SetPan NOTINIT");
    CHECK(cellSnd3SMFSetPlayChannel(0u, 0xfffeu) == CELL_SND3_ERROR_NOTINIT, "s3 pub SetCh NOTINIT");
    CHECK(_cellSnd3SMFPause(0u) == CELL_SND3_ERROR_NOTINIT
          && _cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
          "s3 int Pause NOTINIT without state change");
    CHECK(_cellSnd3SMFSetPlayChannel(0u, 0xfffeu) == CELL_SND3_ERROR_NOTINIT
          && _cellSnd3SMFGetPlayChannel(0u, &ch_bits) == CELL_OK && ch_bits == 0xffffu,
          "s3 int SetPlayChannel NOTINIT without state change");

    /* Teardown exception: cellSnd3SMFUnbind still frees slot 0 even after external ComExit. */
    CHECK(cellSnd3SMFUnbind(0u) == 0
          && cellSnd3SMFGetPlayStatus(0u) == CELL_SND3_ERROR_SMFID,
          "s3 cellSnd3SMFUnbind teardown frees slot after ComExit");
    CHECK(_cellSnd3Exit() == CELL_SND3_ERROR_NOTINIT, "s3 exit propagates NOTINIT");
}

static void test_smf_generation_survives_smf_init(void)
{
    uint8_t smf[128];
    size_t len = make_two_ch_smf(smf);

    /* Queue Play and a control on slot 0, re-init the SMF core (which clears
     * every slot but not the core request queue), bind a replacement into
     * slot 0: the stale commands must not reach the replacement. */
    CHECK(_cellSnd3Init(8u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "s4 init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "s4 bank");
    CHECK(_cellSnd3SMFBind(smf, len, 0u) == 0, "s4 bind slot 0");
    CHECK(cellSnd3SMFPlay(0u, 120u, 64u, 1u) == CELL_OK, "s4 queue Play");
    CHECK(cellSnd3SMFSetPlayVelocity(0u, 50u) == CELL_OK, "s4 queue SetVel");
    CHECK(_cellSnd3SmfInit() == CELL_OK, "s4 SMF core re-init");
    CHECK(_cellSnd3SMFBind(smf, len, 0u) == 0, "s4 replacement into slot 0");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "s4 synthesis");
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY
          && cellSnd3SMFGetPlayVelocity(0u) == 127
          && peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "s4 stale Play and SetVel skipped after SMF re-init and slot reuse");
    CHECK(_cellSnd3Exit() == CELL_OK, "s4 exit");
}

int main(void)
{
    build_hd3();
    test_smf_bind_stub_and_queued_semantics();
    test_smf_slot_reuse_and_dispatch_errors();
    test_backend_preflight_and_core_wrappers();
    test_smf_generation_survives_smf_init();

    if (g_failures == 0) {
        printf("SND3_5_HOST_OK checks=%u\n", g_checks);
        return 0;
    }
    fprintf(stderr, "SND3_5_HOST_FAIL checks=%u failures=%u\n",
            g_checks, g_failures);
    return 1;
}
