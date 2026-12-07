/* libsnd3-4-host.c -- focused host regression controls for libsnd3 Batch 4
 * (26 SMF sequencer core symbols):
 *   - Overflow-safe SMF container and stream validation (bad magic, truncated
 *     headers/tracks, hdr_len/chunk_len 0xfffffff8, format 2, >32 tracks,
 *     tpqn=0, SMPTE division, truncated/>4-byte VLQ, missing running status,
 *     Meta/SysEx 0x0fffffff length, truncated channel messages).
 *   - 127-slot SMF capacity (SMFFULL) and generation-tagged HD3 bank
 *     invalidation before Play and during active playback (same-slot bank
 *     rebind transitions SMF to PLAYSTATUS_ERROR, silences active voices, and
 *     recovers via _cellSnd3SmfSetHdId).
 *   - Multi-pass looping, Format 1 multi-track timing, tempo add speedup +
 *     INT32_MIN/INT32_MAX clamping, and 0-duration infinite-loop non-hang guard.
 *   - Pause/Resume and Channel Mute/Unmute/Bitmask with active MIDI CC 64
 *     sustain pedal (real-PCM silence & end-flag verification).
 *   - Layered multi-tone SMF programs preserving per-voice pitch/pan/panEx at
 *     zero delta (_cellSnd3SmfSetPlayPitch, cellSnd3SMFSetPlayPitch, Panpot,
 *     PanpotEx), and strict voice isolation between SMF slot 0 and manual
 *     cellSnd3NoteOn on the same MIDI channel.
 *   - Output-mode enforcement and backend failure propagation (external
 *     ComExit, voice-count mismatch) without mutating SMF state or PCM buffers.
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
            fprintf(stderr, "libsnd3-4-host: FAIL [%u] %s\n",                 \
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

/* Multi-program HD3:
 *   Program 0: layered [Tone 0 (center 60, pan 0 left, panEx 0 front),
 *                       Tone 1 (center 72, pan 127 right, panEx 127 rear)]
 *   Program 1: solo [Tone 1 (hard-right, center 72)]
 *   Program 2: solo [Tone 0 (hard-left, center 60)]
 */
static uint8_t g_hd3[0x580];
static float g_out_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_r[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rl[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rr[PS3DK_SND3_SAMPLES_PER_TICK];

static void build_hd3(void)
{
    const uint32_t pg_off  = 0x040u;
    const uint32_t pg0_off = 0x260u;
    const uint32_t pg1_off = 0x280u;
    const uint32_t pg2_off = 0x298u;
    const uint32_t tn_off  = 0x2c0u;
    const uint32_t va_off  = 0x400u;
    uint32_t i;

    memset(g_hd3, 0, sizeof(g_hd3));
    put_be32(g_hd3 + 0,  CELL_HD3_ID_COMMON_U32);
    put_be32(g_hd3 + 4,  56u);
    put_be32(g_hd3 + 8,  CELL_HD3_VERSION_1_0);
    put_be32(g_hd3 + 16, pg_off);
    put_be32(g_hd3 + 20, tn_off);
    put_be32(g_hd3 + 24, va_off);

    put_be32(g_hd3 + pg_off + 0, CELL_HD3_ID_PROGRAM_U32);
    put_be32(g_hd3 + pg_off + 4, 624u);
    for (i = 0; i < CELL_HD3_MAX_PROGRAMS; ++i)
        put_be32(g_hd3 + pg_off + 32u + i * 4u, CELL_HD3_UNUSED_INDEX);
    put_be32(g_hd3 + pg_off + 32u + 0u, pg0_off);
    put_be32(g_hd3 + pg_off + 32u + 4u, pg1_off);
    put_be32(g_hd3 + pg_off + 32u + 8u, pg2_off);

    put_be32(g_hd3 + pg0_off + 0,  2u);
    put_be32(g_hd3 + pg0_off + 16, 0u);
    put_be32(g_hd3 + pg0_off + 20, 1u);
    put_be32(g_hd3 + pg1_off + 0,  1u);
    put_be32(g_hd3 + pg1_off + 16, 1u);
    put_be32(g_hd3 + pg2_off + 0,  1u);
    put_be32(g_hd3 + pg2_off + 16, 0u);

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
        put_be32(t0 + 96, 0u);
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
        put_be32(t1 + 48, 72u);
        put_be32(t1 + 64, 2u);
        put_be32(t1 + 68, 2u);
        put_be32(t1 + 96, 127u);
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

static size_t make_single_track_smf(uint8_t *dst, uint16_t tpqn,
                                    const uint8_t *trk, size_t trk_len)
{
    memcpy(dst, "MThd", 4);
    put_be32(dst + 4, 6u);
    put_be16(dst + 8, 0u);
    put_be16(dst + 10, 1u);
    put_be16(dst + 12, tpqn);
    memcpy(dst + 14, "MTrk", 4);
    put_be32(dst + 18, (uint32_t)trk_len);
    memcpy(dst + 22, trk, trk_len);
    return 22u + trk_len;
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

static void test_malformed_smf_parsing(void)
{
    uint8_t buf[64];
    size_t len;
    int32_t id;

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "m init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "m bind bank");

    /* NULL and too-small inputs. */
    CHECK(_cellSnd3SmfBindSmf(NULL, 32u, 0u) == CELL_SND3_ERROR_PARAM, "m NULL smf");
    memset(buf, 0, sizeof(buf));
    CHECK(_cellSnd3SmfBindSmf(buf, 13u, 0u) == CELL_SND3_ERROR_SMF, "m <14 bytes");
    CHECK(_cellSnd3SmfBindSmf(buf, 32u, 0u) == CELL_SND3_ERROR_SMF, "m bad magic");

    /* hdr_len < 6 and hdr_len = 0xfffffff8 (overflow check). */
    memcpy(buf, "MThd", 4);
    put_be32(buf + 4, 4u);
    CHECK(_cellSnd3SmfBindSmf(buf, 32u, 0u) == CELL_SND3_ERROR_SMF, "m hdr_len < 6");
    put_be32(buf + 4, 0xfffffff8u);
    CHECK(_cellSnd3SmfBindSmf(buf, 32u, 0u) == CELL_SND3_ERROR_SMF, "m hdr_len 0xfffffff8 wrap");

    /* Format 2, 0 tracks, 33 tracks, Format 0 with 2 tracks, tpqn 0, SMPTE division. */
    {
        static const uint8_t eot[] = { 0x00, 0xff, 0x2f, 0x00 };
        len = make_single_track_smf(buf, 480u, eot, sizeof(eot));

        put_be16(buf + 8, 2u);
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m format 2 rejected");
        put_be16(buf + 8, 1u);
        put_be16(buf + 10, 0u);
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m 0 tracks rejected");
        put_be16(buf + 10, 33u);
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m 33 tracks rejected");
        put_be16(buf + 8, 0u);
        put_be16(buf + 10, 2u);
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m fmt0 with 2 tracks rejected");
        put_be16(buf + 10, 1u);
        put_be16(buf + 12, 0u);
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m tpqn 0 rejected");
        put_be16(buf + 12, 0x8018u);
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m SMPTE division rejected");
    }

    /* MTrk chunk_len = 0xfffffff8 (overflow check) and truncated track. */
    {
        static const uint8_t eot[] = { 0x00, 0xff, 0x2f, 0x00 };
        len = make_single_track_smf(buf, 480u, eot, sizeof(eot));
        put_be32(buf + 18, 0xfffffff8u);
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m MTrk len 0xfffffff8 wrap");
        put_be32(buf + 18, 100u);
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m MTrk truncated");
    }

    /* Truncated VLQ and 5-byte (>4-byte) VLQ rejected at bind time. */
    {
        static const uint8_t trunc_vlq[] = { 0x81, 0x82 };
        static const uint8_t long_vlq[]  = { 0x81, 0x81, 0x81, 0x81, 0x00, 0xff, 0x2f, 0x00 };
        len = make_single_track_smf(buf, 480u, trunc_vlq, sizeof(trunc_vlq));
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m truncated VLQ rejected");
        len = make_single_track_smf(buf, 480u, long_vlq, sizeof(long_vlq));
        CHECK(_cellSnd3SmfBindSmf(buf, len, 0u) == CELL_SND3_ERROR_SMF, "m 5-byte VLQ rejected");
    }

    /* Runtime stream errors: missing running status, Meta len 0x0fffffff, SysEx len 0x0fffffff,
     * truncated NoteOn -> _cellSnd3SmfAtick returns SMF error and enters PLAYSTATUS_ERROR. */
    {
        static const uint8_t bad_rs[]    = { 0x00, 0x3c, 0x78 };
        static const uint8_t bad_meta[]  = { 0x00, 0xff, 0x01, 0xff, 0xff, 0xff, 0x7f, 0x00 };
        static const uint8_t bad_sysex[] = { 0x00, 0xf0, 0xff, 0xff, 0xff, 0x7f, 0x00 };
        static const uint8_t bad_note[]  = { 0x00, 0x90, 0x3c };
        const uint8_t *cases[4] = { bad_rs, bad_meta, bad_sysex, bad_note };
        const size_t lens[4]    = { sizeof(bad_rs), sizeof(bad_meta), sizeof(bad_sysex), sizeof(bad_note) };
        int c;

        for (c = 0; c < 4; ++c) {
            len = make_single_track_smf(buf, 480u, cases[c], lens[c]);
            id = _cellSnd3SmfBindSmf(buf, len, 0u);
            CHECK(id == 0, "m runtime bad stream binds container");
            CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "m runtime bad stream play");
            CHECK(_cellSnd3SmfAtick(0u) == CELL_SND3_ERROR_SMF, "m runtime bad stream direct Atick returns SMF");
            CHECK(_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_ERROR,
                  "m runtime bad stream enters ERROR");
            CHECK(_cellSnd3SmfUnbindSmf(0u) == CELL_OK, "m runtime bad stream unbind");

            /* F1: Same runtime stream error through automatic cellSnd3Synthesis ticking
             * MUST propagate CELL_SND3_ERROR_SMF and leave sentinel PCM untouched. */
            id = _cellSnd3SmfBindSmf(buf, len, 0u);
            CHECK(id == 0, "m runtime auto-tick bind");
            CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "m runtime auto-tick play");
            fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.25f);
            fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.25f);
            CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_SMF,
                  "m runtime bad stream Synthesis propagates SMF");
            CHECK(_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_ERROR,
                  "m runtime bad stream Synthesis enters ERROR");
            CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.25f)
                  && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.25f),
                  "m runtime bad stream Synthesis leaves PCM untouched");
            CHECK(_cellSnd3SmfUnbindSmf(0u) == CELL_OK, "m runtime auto-tick unbind");
        }
    }

    CHECK(cellSnd3Exit() == CELL_OK, "m exit");
}

static void test_capacity_and_bank_generations(void)
{
    static const uint8_t trk[] = {
        0x00, 0xc0, 0x02,       /* prog 2 (Tone 0) */
        0x00, 0xb0, 0x40, 0x7f, /* sustain ON */
        0x00, 0x90, 0x3c, 0x78, /* NoteOn 60 */
        0x60, 0x80, 0x3c, 0x00, /* +96: NoteOff */
        0x00, 0xff, 0x2f, 0x00
    };
    uint8_t smf[64];
    size_t len = make_single_track_smf(smf, 480u, trk, sizeof(trk));
    uint32_t i;
    int t;

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "c init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "c bind bank 0");

    /* 127 SMF slots fill up; 128th fails SMFFULL; unbind slot 0 reuses slot 0. */
    for (i = 0; i < PS3DK_SND3_MAX_SMFS; ++i)
        CHECK(_cellSnd3SmfBindSmf(smf, len, 0u) == (int32_t)i, "c bind smf slot");
    CHECK(_cellSnd3SmfBindSmf(smf, len, 0u) == CELL_SND3_ERROR_SMFFULL, "c 128th returns SMFFULL");
    CHECK(_cellSnd3SmfUnbindSmf(0u) == CELL_OK, "c unbind slot 0");
    CHECK(_cellSnd3SmfBindSmf(smf, len, 0u) == 0, "c rebind reuses slot 0");
    for (i = 1u; i < PS3DK_SND3_MAX_SMFS; ++i)
        CHECK(_cellSnd3SmfUnbindSmf(i) == CELL_OK, "c unbind remaining");

    /* Bank generation invalidation BEFORE Play: unbind slot 0 + rebind replacement in slot 0. */
    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "c unbind bank 0");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "c rebind bank 0");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_SND3_ERROR_HD3ID,
          "c stale bank generation rejected by Play after same-slot rebind");

    /* Re-associate via _cellSnd3SmfSetHdId, start playing, then unbind+rebind slot 0 MID-PLAY! */
    CHECK(_cellSnd3SmfSetHdId(0u, 0u) == CELL_OK, "c SetHdId updates generation");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "c Play succeeds with new generation");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "c tick 1");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f, "c sounding on tick 1");

    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "c mid-play unbind bank 0");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0,
          "c mid-play rebind replacement in slot 0");
    CHECK(_cellSnd3SmfAtick(0u) == CELL_SND3_ERROR_HD3ID,
          "c mid-play Atick catches stale generation after same-slot rebind");
    CHECK(_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_ERROR,
          "c mid-play stale bank transitions SMF to ERROR");
    for (t = 0; t < 15; ++t)
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "c decay after error");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && cellSnd3VoiceGetStatus(0u) == (int32_t)PS3DK_SND3_VOICESTATUS_IDLE,
          "c sustained voice silenced and reclaimed on bank error");

    /* SetHdId recovers ERROR -> READY cleanly; also verify automatic cellSnd3Synthesis
     * propagates CELL_SND3_ERROR_HD3ID and leaves sentinel PCM untouched on mid-play rebind. */
    CHECK(_cellSnd3SmfSetHdId(0u, 0u) == CELL_OK, "c SetHdId recovery");
    CHECK(_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY,
          "c recovered to READY");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "c auto-tick play");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "c auto-tick tick 1");
    CHECK(cellSnd3UnbindSoundData(0u) == CELL_OK, "c auto-tick unbind bank 0");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0,
          "c auto-tick rebind bank 0");
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.75f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.75f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_HD3ID,
          "c mid-play Synthesis propagates HD3ID on stale generation");
    CHECK(_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_ERROR,
          "c mid-play Synthesis sets ERROR");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.75f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.75f),
          "c mid-play Synthesis leaves PCM untouched on HD3ID");
    CHECK(cellSnd3Exit() == CELL_OK, "c exit");
}

static void test_timing_loops_tempo_and_zero_duration_guard(void)
{
    /* Short 1-note song: 24 ticks at TPQN=480, tempo=500000 -> ~5 ticks at 1x, ~3 ticks at 2x. */
    static const uint8_t trk_short[] = {
        0x00, 0xc0, 0x02,
        0x00, 0x90, 0x3c, 0x78,
        0x18, 0x80, 0x3c, 0x00, /* +24 ticks */
        0x00, 0xff, 0x2f, 0x00
    };
    static const uint8_t trk_zero[] = {
        0x00, 0xff, 0x2f, 0x00
    };
    uint8_t smf_short[64], smf_zero[64];
    size_t len_short = make_single_track_smf(smf_short, 480u, trk_short, sizeof(trk_short));
    size_t len_zero  = make_single_track_smf(smf_zero,  480u, trk_zero,  sizeof(trk_zero));
    int ticks_1x = 0, ticks_2x = 0, ticks_loop2 = 0, i;

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "t init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "t bind bank");
    CHECK(_cellSnd3SmfBindSmf(smf_short, len_short, 0u) == 0, "t bind short");
    CHECK(_cellSnd3SmfBindSmf(smf_zero,  len_zero,  0u) == 1, "t bind zero");

    /* Measure 1x duration (tempo 500000 us/qn). */
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "t play 1x");
    while (_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY
           && ticks_1x < 50) {
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "t synth 1x");
        ++ticks_1x;
    }
    CHECK(_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY, "t 1x done");

    /* Measure play_count=2 duration (must be ~2x ticks_1x). */
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 2u) == CELL_OK, "t play 2 passes");
    while (_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY
           && ticks_loop2 < 50) {
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "t synth 2 passes");
        ++ticks_loop2;
    }
    CHECK(ticks_loop2 > ticks_1x && ticks_loop2 <= ticks_1x * 2 + 1,
          "t 2-pass loop takes ~2x duration");

    /* Speed up 2x via _cellSnd3SmfAddTempo(-250000) -> tempo 250000 us/qn. */
    CHECK(_cellSnd3SmfAddTempo(0u, -250000) == CELL_OK, "t addTempo -250000");
    CHECK(_cellSnd3SmfGetTempo(0u) == 250000, "t tempo 250000");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "t play 2x speed");
    while (_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY
           && ticks_2x < 50) {
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "t synth 2x speed");
        ++ticks_2x;
    }
    CHECK(ticks_2x > 0 && ticks_2x < ticks_1x, "t 2x tempo finishes faster than 1x");

    /* Extreme signed tempo deltas clamp safely without signed overflow. */
    CHECK(_cellSnd3SmfAddTempo(0u, INT32_MIN) == CELL_OK
          && _cellSnd3SmfGetTempo(0u) == 1, "t INT32_MIN clamps tempo to 1");
    CHECK(_cellSnd3SmfAddTempo(0u, INT32_MAX) == CELL_OK
          && _cellSnd3SmfGetTempo(0u) == 0x00ffffff, "t INT32_MAX clamps tempo to 0x00ffffff");

    /* Zero-duration infinite-loop SMF MUST NOT hang _cellSnd3SmfAtick! */
    CHECK(_cellSnd3SmfPlay(1u, 120u, 64u, PS3DK_SND3_SMF_INFINITY) == CELL_OK, "t play zero loop");
    for (i = 0; i < 4; ++i)
        CHECK(_cellSnd3SmfAtick(1u) == CELL_OK, "t zero-duration infinite loop returns cleanly");
    CHECK(_cellSnd3SmfGetPlayStatus(1u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY, "t zero loop still PLAY");
    CHECK(_cellSnd3SmfStop(1u) == CELL_OK
          && _cellSnd3SmfGetPlayStatus(1u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY,
          "t zero loop Stop -> READY");

    /* F3: Positive-duration 1-tick loop at max TPQN (32767) and min tempo (1 us/qn via
     * AddTempo(INT32_MIN)) would otherwise run ~174M passes per audio tick; per-tick loop
     * budget MUST bound work and return promptly for both infinite and huge finite loops. */
    {
        static const uint8_t trk_1tick[] = { 0x01, 0xff, 0x2f, 0x00 };
        uint8_t smf_fast[64];
        size_t len_fast = make_single_track_smf(smf_fast, 32767u, trk_1tick, sizeof(trk_1tick));
        int32_t fast_id = _cellSnd3SmfBindSmf(smf_fast, len_fast, 0u);

        CHECK(fast_id == 2, "t f3 bind max-tpqn 1-tick smf");
        CHECK(_cellSnd3SmfAddTempo(2u, INT32_MIN) == CELL_OK
              && _cellSnd3SmfGetTempo(2u) == 1, "t f3 min tempo 1 us/qn");
        CHECK(_cellSnd3SmfPlay(2u, 127u, 64u, PS3DK_SND3_SMF_INFINITY) == CELL_OK,
              "t f3 play infinite 1-tick loop");
        for (i = 0; i < 4; ++i)
            CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK,
                  "t f3 bounded Synthesis on extreme infinite loop");
        CHECK(_cellSnd3SmfGetPlayStatus(2u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
              "t f3 infinite loop stays PLAY");
        CHECK(_cellSnd3SmfPlay(2u, 127u, 64u, 100000u) == CELL_OK,
              "t f3 play huge finite 1-tick loop");
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK
              && _cellSnd3SmfGetPlayStatus(2u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
              "t f3 bounded Synthesis on huge finite loop");
        CHECK(_cellSnd3SmfStop(2u) == CELL_OK
              && _cellSnd3SmfGetPlayStatus(2u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY,
              "t f3 Stop -> READY");
    }

    /* Dense-event per-tick cap resume control: 4096 zero-delta Program Changes followed
     * by a zero-delta Note On at event 4097.  Tick 1 stops at the 4096-event cap with
     * zero audio, and Tick 2 resumes at event 4097 and sounds Note On 60 cleanly. */
    {
        static uint8_t trk_dense[13000];
        static uint8_t smf_dense[13100];
        size_t n = 0u, len_dense;
        int32_t dense_id;
        float p1, p2;

        for (i = 0; i < 4096; ++i) {
            trk_dense[n++] = 0x00u;
            trk_dense[n++] = 0xc0u;
            trk_dense[n++] = 0x02u;
        }
        trk_dense[n++] = 0x00u;
        trk_dense[n++] = 0x90u;
        trk_dense[n++] = 60u;
        trk_dense[n++] = 120u;
        trk_dense[n++] = 0x83u;
        trk_dense[n++] = 0x60u;
        trk_dense[n++] = 0xffu;
        trk_dense[n++] = 0x2fu;
        trk_dense[n++] = 0x00u;
        len_dense = make_single_track_smf(smf_dense, 480u, trk_dense, n);

        dense_id = _cellSnd3SmfBindSmf(smf_dense, len_dense, 0u);
        CHECK(dense_id == 3, "t dense bind smf");
        CHECK(_cellSnd3SmfPlay(3u, 120u, 64u, 1u) == CELL_OK, "t dense play");
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "t dense tick 1");
        p1 = peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK);
        CHECK(p1 == 0.0f && _cellSnd3SmfGetPlayStatus(3u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
              "t dense tick 1 stopped at 4096-event cap with zero audio");
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "t dense tick 2");
        p2 = peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK);
        CHECK(p2 > 0.01f, "t dense tick 2 resumed at event 4097 and sounded note 60");
        CHECK(_cellSnd3SmfStop(3u) == CELL_OK, "t dense stop");
    }

    CHECK(cellSnd3Exit() == CELL_OK, "t exit");
}

static void test_pause_resume_and_mute_with_sustain(void)
{
    /* Format 1, 2 tracks:
     *   Track 0 (ch 0, prog 2 = Tone 0 hard-left): CC 64 ON, NoteOn 60, +5 NoteOff, +15 NoteOn 64, +40 NoteOff
     *   Track 1 (ch 1, prog 1 = Tone 1 hard-right): CC 64 ON, NoteOn 60, +5 NoteOff, +55 EOT
     */
    static const uint8_t trk0[] = {
        0x00, 0xc0, 0x02,
        0x00, 0xb0, 0x40, 0x7f,
        0x00, 0x90, 0x3c, 0x78,
        0x05, 0x80, 0x3c, 0x00,
        0x0f, 0x90, 0x40, 0x78,
        0x78, 0x80, 0x40, 0x00, /* +120 ticks -> song total 140 ticks (~27 audio ticks) */
        0x00, 0xff, 0x2f, 0x00
    };
    static const uint8_t trk1[] = {
        0x00, 0xc1, 0x01,
        0x00, 0xb1, 0x40, 0x7f,
        0x00, 0x91, 0x3c, 0x78,
        0x05, 0x81, 0x3c, 0x00,
        0x81, 0x07, 0xff, 0x2f, 0x00 /* +135 ticks -> matches 140 total ticks */
    };
    uint8_t smf[128];
    size_t off = 0u;
    uint32_t mbit = 0u;
    int t;

    memcpy(smf + off, "MThd", 4); off += 4;
    put_be32(smf + off, 6u);      off += 4;
    put_be16(smf + off, 1u);      off += 2;
    put_be16(smf + off, 2u);      off += 2;
    put_be16(smf + off, 480u);    off += 2;
    memcpy(smf + off, "MTrk", 4); off += 4;
    put_be32(smf + off, (uint32_t)sizeof(trk0)); off += 4;
    memcpy(smf + off, trk0, sizeof(trk0));       off += sizeof(trk0);
    memcpy(smf + off, "MTrk", 4); off += 4;
    put_be32(smf + off, (uint32_t)sizeof(trk1)); off += 4;
    memcpy(smf + off, trk1, sizeof(trk1));       off += sizeof(trk1);

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "pm init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "pm bind bank");
    CHECK(_cellSnd3SmfBindSmf(smf, off, 0u) == 0, "pm bind fmt1");

    /* Start playing; advance 2 ticks past t=5 NoteOff -> BOTH channels held in SUSTAIN! */
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "pm play");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "pm tick 1");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "pm tick 2");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "pm both L (ch0) and R (ch1) active under sustain");

    /* Mute ch 0 ONLY: L MUST clear sustain and silence while R stays sounding! */
    CHECK(_cellSnd3SmfSetChannelMuteBit(0u, 0x10000u) == CELL_SND3_ERROR_PARAM,
          "pm mute_bit > 0xffff rejected");
    CHECK(_cellSnd3SmfSetChannelMute(0u, 0u) == CELL_OK, "pm mute ch 0");
    CHECK(_cellSnd3SmfGetChannelMuteBit(0u, &mbit) == CELL_OK && mbit == 0x0001u,
          "pm mute_bit == 0x0001");
    /* Wait 15 ticks (ch 0 note 64 at t=20 arrives while muted -> MUST be suppressed!). */
    for (t = 0; t < 15; ++t)
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "pm tick while ch0 muted");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "pm ch0 muted (sustained note silenced & t=20 note suppressed) while ch1 sounds");

    /* Unmute ch 0, restart, then Pause under sustain -> BOTH L and R silence; Resume plays t=20! */
    CHECK(_cellSnd3SmfResetChannelMute(0u, 0u) == CELL_OK, "pm unmute ch 0");
    CHECK(_cellSnd3SmfGetChannelMuteBit(0u, &mbit) == CELL_OK && mbit == 0u, "pm mute_bit == 0");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "pm restart");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "pm tick 1b");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "pm tick 2b");
    CHECK(_cellSnd3SmfPause(0u) == CELL_OK, "pm pause under sustain");
    CHECK(_cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_STOP, "pm STOP");
    for (t = 0; t < 15; ++t)
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "pm decay while paused");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "pm paused sustained voices completely silent");

    CHECK(_cellSnd3SmfResume(0u) == CELL_OK, "pm resume");
    {
        float max_l = 0.0f;
        for (t = 0; t < 6; ++t) {
            float pl;
            CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "pm resumed synth");
            pl = peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK);
            if (pl > max_l)
                max_l = pl;
        }
        CHECK(max_l > 0.01f, "pm resumed SMF triggered t=20 note on L");
    }

    CHECK(cellSnd3Exit() == CELL_OK, "pm exit");
}

static void test_layered_smf_pcm_and_manual_isolation(void)
{
    static const uint8_t trk_layered[] = {
        0x00, 0xc0, 0x00,       /* Program 0: Tone 0 (c60, L, F) + Tone 1 (c72, R, Rr) */
        0x00, 0x90, 0x3c, 0x78, /* NoteOn 60 vel 120 */
        0x60, 0x80, 0x3c, 0x00,
        0x00, 0xff, 0x2f, 0x00
    };
    static const uint8_t trk_right[] = {
        0x00, 0xc0, 0x01,       /* Program 1: solo Tone 1 (hard-right) on ch 0 */
        0x00, 0x90, 0x3c, 0x78,
        0x60, 0x80, 0x3c, 0x00,
        0x00, 0xff, 0x2f, 0x00
    };
    uint8_t smf_lay[64], smf_r[64];
    size_t len_lay = make_single_track_smf(smf_lay, 480u, trk_layered, sizeof(trk_layered));
    size_t len_r   = make_single_track_smf(smf_r,   480u, trk_right,   sizeof(trk_right));
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    float ref2048_t2_r[PS3DK_SND3_SAMPLES_PER_TICK];
    float ref4096_t2_r[PS3DK_SND3_SAMPLES_PER_TICK];
    int t;

    /* Capture solo pitch-2048 vs pitch-4096 tick-2 waveforms on Tone 1 (hard-right). */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "l ref1 init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "l ref1 bank");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 1u, 60u, 1u, &kp) == CELL_OK, "l ref2048 trigger");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "l ref2048 t1");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "l ref2048 t2");
    memcpy(ref2048_t2_r, g_out_r, sizeof(ref2048_t2_r));
    CHECK(cellSnd3Exit() == CELL_OK, "l ref1 exit");

    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "l ref2 init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "l ref2 bank");
    CHECK(cellSnd3VoiceNoteOnByTone(0u, 0u, 1u, 60u, 2u, &kp) == CELL_OK, "l ref4096 trigger");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "l ref4096 t1");
    CHECK(cellSnd3VoiceSetPitch(0u, 2048) == CELL_OK, "l ref4096 shift");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "l ref4096 t2");
    memcpy(ref4096_t2_r, g_out_r, sizeof(ref4096_t2_r));
    CHECK(max_abs_diff(ref2048_t2_r, ref4096_t2_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "l pitch 2048 and 4096 baselines distinct");
    CHECK(cellSnd3Exit() == CELL_OK, "l ref2 exit");

    /* Layered 2ch SMF: after SetPlayPitch(0, 0), cellSnd3SMFSetPlayPitch(0, 0),
     * SetPlayPanpot(0, 64), voice 1 MUST keep exact pitch 2048 and hard-right pan=127! */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "l 2ch init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "l 2ch bank");
    CHECK(_cellSnd3SmfBindSmf(smf_lay, len_lay, 0u) == 0, "l 2ch bind");
    CHECK(_cellSnd3SmfPlay(0u, 127u, 64u, 1u) == CELL_OK, "l 2ch play");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "l 2ch tick 1");
    CHECK(cellSnd3VoiceSetVelocity(0u, 0u) == CELL_OK, "l mute v0");
    CHECK(_cellSnd3SmfSetPlayPitch(0u, 0) == CELL_OK, "l _cellSnd3SmfSetPlayPitch 0");
    CHECK(cellSnd3SMFSetPlayPitch(0u, 0) == CELL_OK, "l cellSnd3SMFSetPlayPitch 0");
    CHECK(_cellSnd3SmfSetPlayPanpot(0u, 64u) == CELL_OK, "l SetPlayPanpot 64");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "l 2ch tick 2");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "l v1 preserved hard-right pan=127");
    CHECK(max_abs_diff(g_out_r, ref2048_t2_r, PS3DK_SND3_SAMPLES_PER_TICK) < 1e-6f
          && max_abs_diff(g_out_r, ref4096_t2_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "l v1 preserved exact pitch 2048 (not moved to 4096)");
    CHECK(cellSnd3Exit() == CELL_OK, "l 2ch exit");

    /* Layered 4ch SMF: SetPlayPanpotEx(0, 64) keeps v1 in rear-right only. */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "l 4ch init");
    CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_4CH) == CELL_OK, "l 4ch mode");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "l 4ch bank");
    CHECK(_cellSnd3SmfBindSmf(smf_lay, len_lay, 0u) == 0, "l 4ch bind");
    CHECK(_cellSnd3SmfPlayEx(0u, 127u, 64u, 64u, 1u) == CELL_OK, "l 4ch playEx");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK, "l 4ch tick 1");
    CHECK(cellSnd3VoiceSetVelocity(0u, 0u) == CELL_OK, "l 4ch mute v0");
    CHECK(_cellSnd3SmfSetPlayPanpotEx(0u, 64u) == CELL_OK, "l 4ch SetPlayPanpotEx 64");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK, "l 4ch tick 2");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f
          && peak_abs(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "l 4ch v1 preserved rear-right panEx=127");
    CHECK(cellSnd3Exit() == CELL_OK, "l 4ch exit");

    /* Strict isolation between SMF slot 0 (ch 0, hard-right) and manual cellSnd3NoteOn
     * on the SAME MIDI channel 0 (hard-left, sustain ON): Stop/Mute on SMF 0 MUST NOT
     * affect the manual voice! */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "l iso init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "l iso bank");
    CHECK(_cellSnd3SmfBindSmf(smf_r, len_r, 0u) == 0, "l iso bind smf0");
    CHECK(cellSnd3NoteOn(0u, 0u, 2u, 60u, PS3DK_SND3_ON, &kp, 999u) == CELL_OK,
          "l iso manual NoteOn ch 0 hard-left");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "l iso smf0 play ch 0 hard-right");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "l iso tick 1");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "l iso both manual L and SMF R sounding");
    CHECK(_cellSnd3SmfStop(0u) == CELL_OK, "l iso smf0 Stop");
    for (t = 0; t < 15; ++t)
        CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "l iso decay");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "l iso SMF Stop silenced R without touching manual ch 0 voice on L");
    CHECK(cellSnd3Exit() == CELL_OK, "l iso exit");
}

static void test_backend_and_output_mode_failures(void)
{
    static const uint8_t trk[] = {
        0x00, 0xc0, 0x02,
        0x00, 0x90, 0x3c, 0x78,
        0x40, 0x80, 0x3c, 0x00,
        0x00, 0xff, 0x2f, 0x00
    };
    uint8_t smf[64];
    size_t len = make_single_track_smf(smf, 480u, trk, sizeof(trk));

    /* Output mode checks in 2ch and 4ch modes. */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "b init");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "b bank");
    CHECK(_cellSnd3SmfBindSmf(smf, len, 0u) == 0, "b bind smf");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 0u) == CELL_SND3_ERROR_PARAM, "b playCount 0 rejected");
    CHECK(_cellSnd3SmfPlayEx(0u, 120u, 64u, 64u, 1u) == CELL_SND3_ERROR_OUTPUTMODE,
          "b PlayEx rejected in 2ch");
    CHECK(_cellSnd3SmfSetPlayPanpotEx(0u, 64u) == CELL_SND3_ERROR_OUTPUTMODE,
          "b SetPlayPanpotEx rejected in 2ch");
    CHECK(_cellSnd3SmfGetPlayPanpotEx(0u) == CELL_SND3_ERROR_OUTPUTMODE,
          "b GetPlayPanpotEx rejected in 2ch");

    CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_4CH) == CELL_OK, "b switch 4ch");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_SND3_ERROR_OUTPUTMODE,
          "b Play rejected in 4ch");
    CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH) == CELL_OK, "b back to 2ch");

    /* External _cellSnd3ComExit() while SMF playing: every runtime mutator (transport,
     * mute, tempo, bank rebind, live controls) and Atick/Synthesis propagates NOTINIT
     * without mutating SMF status, mute mask, tempo, velocity/pan/pitch, or PCM buffers. */
    CHECK(_cellSnd3SmfPlay(0u, 100u, 50u, 1u) == CELL_OK, "b play 2ch");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "b tick 1");
    CHECK(_cellSnd3ComExit() == CELL_OK, "b external com exit");

    CHECK(_cellSnd3SmfAtick(0u) == CELL_SND3_ERROR_NOTINIT, "b Atick propagates NOTINIT");
    CHECK(_cellSnd3SmfPause(0u) == CELL_SND3_ERROR_NOTINIT
          && _cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
          "b Pause propagates NOTINIT without mutating PLAY -> STOP");
    CHECK(_cellSnd3SmfStop(0u) == CELL_SND3_ERROR_NOTINIT
          && _cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
          "b Stop propagates NOTINIT without mutating PLAY -> READY");
    {
        uint32_t mbit = 0xdeadbeefu;
        CHECK(_cellSnd3SmfSetChannelMute(0u, 0u) == CELL_SND3_ERROR_NOTINIT
              && _cellSnd3SmfGetChannelMuteBit(0u, &mbit) == CELL_OK && mbit == 0u,
              "b SetChannelMute propagates NOTINIT without mutating mute mask");
        CHECK(_cellSnd3SmfSetChannelMuteBit(0u, 0x0003u) == CELL_SND3_ERROR_NOTINIT
              && _cellSnd3SmfGetChannelMuteBit(0u, &mbit) == CELL_OK && mbit == 0u,
              "b SetChannelMuteBit propagates NOTINIT without mutating mute mask");
        CHECK(_cellSnd3SmfResetChannelMute(0u, 0u) == CELL_SND3_ERROR_NOTINIT,
              "b ResetChannelMute propagates NOTINIT");
    }
    CHECK(_cellSnd3SmfAddTempo(0u, 10000) == CELL_SND3_ERROR_NOTINIT
          && _cellSnd3SmfGetTempo(0u) == 500000,
          "b AddTempo propagates NOTINIT without mutating tempo");
    CHECK(_cellSnd3SmfSetHdId(0u, 0u) == CELL_SND3_ERROR_NOTINIT,
          "b SetHdId propagates NOTINIT");
    CHECK(_cellSnd3SmfSetPlayVelocity(0u, 10u) == CELL_SND3_ERROR_NOTINIT
          && _cellSnd3SmfGetPlayVelocity(0u) == 100,
          "b SetPlayVelocity propagates NOTINIT without committing");
    CHECK(_cellSnd3SmfSetPlayPanpot(0u, 10u) == CELL_SND3_ERROR_NOTINIT
          && _cellSnd3SmfGetPlayPanpot(0u) == 50,
          "b SetPlayPanpot propagates NOTINIT without committing");
    CHECK(_cellSnd3SmfSetPlayPitch(0u, 512) == CELL_SND3_ERROR_NOTINIT,
          "b SetPlayPitch propagates NOTINIT");
    CHECK(cellSnd3SMFSetPlayPitch(0u, 512) == CELL_SND3_ERROR_NOTINIT,
          "b cellSnd3SMFSetPlayPitch propagates NOTINIT");
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.25f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.25f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_NOTINIT,
          "b Synthesis propagates NOTINIT");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.25f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.25f),
          "b PCM buffers untouched on NOTINIT");
    /* Teardown exception: UnbindSmf still frees the slot even after external ComExit. */
    CHECK(_cellSnd3SmfUnbindSmf(0u) == CELL_OK
          && _cellSnd3SmfGetPlayStatus(0u) == CELL_SND3_ERROR_SMFID,
          "b UnbindSmf teardown clears slot after external ComExit");
    CHECK(cellSnd3Exit() == CELL_SND3_ERROR_NOTINIT, "b exit after external com exit");

    /* Voice-count mismatch -> Atick, Play, Pause, Stop, Mute, and Synthesis return VOICENUM
     * without mutating SMF state or PCM buffers. */
    CHECK(cellSnd3Init(4u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "b2 init 4 voices");
    CHECK(_cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_bd3, sizeof(g_bd3)) == 0, "b2 bank");
    CHECK(_cellSnd3SmfBindSmf(smf, len, 0u) == 0, "b2 bind smf");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_OK, "b2 play before mismatch");
    CHECK(_cellSnd3ComExit() == CELL_OK, "b2 com exit");
    CHECK(_cellSnd3ComInit(1u, PS3DK_SND3_SAMPLES_PER_TICK) == CELL_OK, "b2 com reinit 1 voice");
    CHECK(_cellSnd3SmfPause(0u) == CELL_SND3_ERROR_VOICENUM
          && _cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
          "b2 Pause detects mismatch without mutating status");
    CHECK(_cellSnd3SmfStop(0u) == CELL_SND3_ERROR_VOICENUM
          && _cellSnd3SmfGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
          "b2 Stop detects mismatch without mutating status");
    CHECK(_cellSnd3SmfSetChannelMute(0u, 0u) == CELL_SND3_ERROR_VOICENUM,
          "b2 SetChannelMute detects mismatch");
    CHECK(_cellSnd3SmfPlay(0u, 120u, 64u, 1u) == CELL_SND3_ERROR_VOICENUM,
          "b2 Play detects voice-count mismatch");
    fill_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.5f);
    fill_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.5f);
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_SND3_ERROR_VOICENUM,
          "b2 Synthesis detects voice-count mismatch");
    CHECK(check_sentinel(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK, 0.5f)
          && check_sentinel(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK, -0.5f),
          "b2 PCM buffers untouched on VOICENUM");
    CHECK(cellSnd3Exit() == CELL_OK, "b2 exit");
}

int main(void)
{
    build_hd3();
    test_malformed_smf_parsing();
    test_capacity_and_bank_generations();
    test_timing_loops_tempo_and_zero_duration_guard();
    test_pause_resume_and_mute_with_sustain();
    test_layered_smf_pcm_and_manual_isolation();
    test_backend_and_output_mode_failures();

    if (g_failures == 0) {
        printf("SND3_4_HOST_OK checks=%u\n", g_checks);
        return 0;
    }
    fprintf(stderr, "SND3_4_HOST_FAIL checks=%u failures=%u\n",
            g_checks, g_failures);
    return 1;
}
