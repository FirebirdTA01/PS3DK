/* hello-snd3-4 -- CPU-only console-safe verification of libsnd3 Batch 4
 * (26 SMF sequencer core symbols: 25 internal _cellSnd3Smf* functions plus
 * cellSnd3SMFSetPlayPitch).
 *
 * Checks 2ch and 4ch float PCM rendered through the SMF sequencer and PPU
 * software synthesizer, then plays a short melody on a sine-voiced bank
 * through a cellAudio port so it can be heard.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cell/snd3.h>
#include "snd3_audio_out.h"

static uint32_t g_checks;
static uint32_t g_failures;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(cond)) {                                                        \
            ++g_failures;                                                     \
            printf("hello-snd3-4: FAIL [%u] %s\n", g_checks, (msg));          \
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
        put_be32(t0 + 36, 64u);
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
        put_be32(t1 + 36, 64u);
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

static const uint8_t g_vag_loop[32] = {
    0x02, 0x04,
    0x44, 0x66, 0x64, 0x20, 0xec, 0xaa, 0xac, 0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xac,
    0x02, 0x03,
    0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xaa, 0xce, 0x02, 0x46, 0x64, 0x20, 0xec, 0xaa
};

/* Format 1 multi-track SMF:
 * Track 0: tempo 400000 us/qn, End of Track
 * Track 1: Ch 0 NoteOn 60 at t=0, NoteOff at t=40
 * Track 2: Ch 1 Prog 1, NoteOn 67 at t=0, NoteOff at t=40
 */
static const uint8_t g_smf_fmt1[] = {
    'M', 'T', 'h', 'd', 0x00, 0x00, 0x00, 0x06,
    0x00, 0x01, /* format 1 */
    0x00, 0x03, /* 3 tracks */
    0x01, 0xe0, /* TPQN = 480 */

    /* Track 0: 11 bytes */
    'M', 'T', 'r', 'k', 0x00, 0x00, 0x00, 0x0b,
    0x00, 0xff, 0x51, 0x03, 0x06, 0x1a, 0x80, /* tempo 400000 us/qn */
    0x00, 0xff, 0x2f, 0x00,

    /* Track 1: 12 bytes (ch 0) */
    'M', 'T', 'r', 'k', 0x00, 0x00, 0x00, 0x0c,
    0x00, 0x90, 0x3c, 0x78,
    0x28, 0x80, 0x3c, 0x00,
    0x00, 0xff, 0x2f, 0x00,

    /* Track 2: 15 bytes (ch 1) */
    'M', 'T', 'r', 'k', 0x00, 0x00, 0x00, 0x0f,
    0x00, 0xc1, 0x01,
    0x00, 0x91, 0x43, 0x78,
    0x28, 0x81, 0x43, 0x00,
    0x00, 0xff, 0x2f, 0x00
};

static uint8_t g_smf0_buf[64];
static size_t  g_smf0_len;

static void build_smf0(void)
{
    static const uint8_t trk[] = {
        0x00, 0xff, 0x51, 0x03, 0x07, 0xa1, 0x20, /* tempo 500000 us/qn */
        0x00, 0xc0, 0x00,                         /* prog 0 on ch 0 */
        0x00, 0xb0, 0x40, 0x7f,                   /* CC 64 sustain ON */
        0x00, 0x90, 0x3c, 0x78,                   /* NoteOn 60 vel 120 */
        0x0a, 0x80, 0x3c, 0x00,                   /* +10: NoteOff 60 */
        0x0a, 0xb0, 0x40, 0x00,                   /* +10: CC 64 OFF */
        0x00, 0x90, 0x40, 0x78,                   /* +0:  NoteOn 64 */
        0x0f, 0x80, 0x40, 0x00,                   /* +15: NoteOff 64 */
        0x01, 0xff, 0x2f, 0x00                    /* +1:  End of Track */
    };
    const uint8_t hdr[14] = {
        'M', 'T', 'h', 'd', 0x00, 0x00, 0x00, 0x06,
        0x00, 0x00, 0x00, 0x01, 0x01, 0xe0
    };
    memcpy(g_smf0_buf, hdr, sizeof(hdr));
    memcpy(g_smf0_buf + 14, "MTrk", 4);
    put_be32(g_smf0_buf + 18, (uint32_t)sizeof(trk));
    memcpy(g_smf0_buf + 22, trk, sizeof(trk));
    g_smf0_len = 22u + sizeof(trk);
}

static float g_out_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_r[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rl[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rr[PS3DK_SND3_SAMPLES_PER_TICK];

/* ---- Listening content (separate from the check data above) -------------
 * A sine waveform encoded to VAG ADPCM at startup, a bank whose VAG sample
 * rate makes note 60 sound at C4, and a short original melody. */
#define LISTEN_CYCLE    168u                      /* samples per sine cycle (6 frames) */
#define LISTEN_FRAMES   (LISTEN_CYCLE / 28u)
#define LISTEN_RATE     43953u                    /* 261.63 Hz x 168: note 60 = C4 */

static uint8_t g_listen_hd3[sizeof(g_hd3)];
static uint8_t g_listen_vag[LISTEN_FRAMES * 16u];
static uint8_t g_listen_smf[256];
static size_t  g_listen_smf_len;

static const int32_t k_enc_f0[5] = { 0, 60, 115,  98, 122 };
static const int32_t k_enc_f1[5] = { 0,  0, -52, -55, -60 };

/* Decode one candidate frame exactly as the synthesizer does; returns the
 * squared error and leaves the history it would end with. */
static double enc_try(const int16_t *x, uint32_t filter, uint32_t shift, int32_t *h1, int32_t *h2, uint8_t *nib)
{
    double err = 0.0;
    for (uint32_t i = 0; i < 28u; i++) {
        const int32_t pred = (*h1 * k_enc_f0[filter] + *h2 * k_enc_f1[filter] + 32) >> 6;
        const int32_t want = (int32_t)x[i] - pred;
        const int32_t step = 1 << (12u - shift);          /* a nibble decodes to nibble * step */
        int32_t q = (want >= 0 ? want + step / 2 : want - step / 2) / step;
        if (q > 7) q = 7;
        if (q < -8) q = -8;
        int32_t s = (int32_t)(int16_t)((uint16_t)((q & 0xf) << 12)) >> shift;
        s += pred;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        nib[i] = (uint8_t)(q & 0xf);
        err += (double)(s - x[i]) * (double)(s - x[i]);
        *h2 = *h1;
        *h1 = s;
    }
    return err;
}

static void build_listen_content(void)
{
    int16_t pcm[LISTEN_CYCLE];
    for (uint32_t i = 0; i < LISTEN_CYCLE; i++)
        pcm[i] = (int16_t)lrintf(16384.0f * sinf(6.2831853f * (float)i / (float)LISTEN_CYCLE));

    int32_t h1 = 0, h2 = 0;
    for (uint32_t f = 0; f < LISTEN_FRAMES; f++) {
        uint32_t best_f = 0, best_s = 0;
        double best = -1.0;
        uint8_t nib[28], best_nib[28];
        int32_t bh1 = h1, bh2 = h2;
        /* The loop's first frame uses filter 0, so it decodes the same after
         * a loop jump whatever history the decoder carries. */
        const uint32_t nfilters = (f == 0u) ? 1u : 5u;
        for (uint32_t flt = 0; flt < nfilters; flt++) {
            for (uint32_t sh = 0; sh <= 12u; sh++) {
                int32_t t1 = h1, t2 = h2;
                const double e = enc_try(&pcm[f * 28u], flt, sh, &t1, &t2, nib);
                if (best < 0.0 || e < best) {
                    best = e; best_f = flt; best_s = sh; bh1 = t1; bh2 = t2;
                    memcpy(best_nib, nib, sizeof(nib));
                }
            }
        }
        h1 = bh1; h2 = bh2;
        uint8_t *out = &g_listen_vag[f * 16u];
        out[0] = (uint8_t)((best_f << 4) | best_s);
        out[1] = (f == 0u) ? 0x04u : (f == LISTEN_FRAMES - 1u) ? 0x03u : 0x00u;   /* loop start / loop end + repeat */
        for (uint32_t i = 0; i < 14u; i++)
            out[2u + i] = (uint8_t)(best_nib[2u * i] | (best_nib[2u * i + 1u] << 4));
    }

    /* The check bank, with its VAG entry pointing at the sine: rate and size. */
    memcpy(g_listen_hd3, g_hd3, sizeof(g_hd3));
    put_be32(g_listen_hd3 + 0x390u + 32u + 4u, LISTEN_RATE);
    put_be32(g_listen_hd3 + 0x390u + 32u + 8u, (uint32_t)sizeof(g_listen_vag));

    /* Format 0, TPQN 480, 120 bpm: an original sixteen-note phrase. */
    static const uint8_t notes[] = { 60, 64, 67, 72, 71, 67, 62, 67, 60, 64, 67, 72, 74, 71, 67, 72 };
    uint8_t trk[200];
    size_t n = 0;
    trk[n++] = 0x00; trk[n++] = 0xff; trk[n++] = 0x51; trk[n++] = 0x03;     /* tempo 500000 us/qn */
    trk[n++] = 0x07; trk[n++] = 0xa1; trk[n++] = 0x20;
    for (size_t k = 0; k < sizeof(notes); k++) {
        const uint32_t len = (k == sizeof(notes) - 1u) ? 900u : 400u;   /* last note held */
        const uint32_t gap = 480u - 400u;
        if (k == 0) trk[n++] = 0x00;
        else { trk[n++] = (uint8_t)(0x80u | (gap >> 7)); trk[n++] = (uint8_t)(gap & 0x7fu); }
        trk[n++] = 0x90; trk[n++] = notes[k]; trk[n++] = 0x64;
        trk[n++] = (uint8_t)(0x80u | (len >> 7)); trk[n++] = (uint8_t)(len & 0x7fu);
        trk[n++] = 0x80; trk[n++] = notes[k]; trk[n++] = 0x00;
    }
    trk[n++] = 0x00; trk[n++] = 0xff; trk[n++] = 0x2f; trk[n++] = 0x00;
    static const uint8_t hdr[14] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xe0 };
    memcpy(g_listen_smf, hdr, sizeof(hdr));
    memcpy(g_listen_smf + 14, "MTrk", 4);
    put_be32(g_listen_smf + 18, (uint32_t)n);
    memcpy(g_listen_smf + 22, trk, n);
    g_listen_smf_len = 22u + n;
}

typedef struct { uint32_t smf; int done; } listen_ctx;

/* One playback tick of the melody; stops once the song has ended. */
static int render_song(float *l, float *r, void *ctx)
{
    listen_ctx *c = (listen_ctx *)ctx;
    if (c->done) {
        memset(l, 0, PS3DK_SND3_SAMPLES_PER_TICK * sizeof(float));
        memset(r, 0, PS3DK_SND3_SAMPLES_PER_TICK * sizeof(float));
        return 0;
    }
    const int32_t rc = cellSnd3Synthesis(l, r);
    if (rc != CELL_OK)
        return (int)rc;
    if (_cellSnd3SmfGetPlayStatus(c->smf) != (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY)
        c->done = 1;
    return 0;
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

int main(void)
{
    int32_t hd3_id0, hd3_id1, smf0, smf1;
    uint32_t key_id = 0u, mute_bit = 0u, found[8], cnt = 0u;
    int t;

    build_test_hd3();
    build_smf0();

    /* Core init also initialises SMF core; explicit _cellSnd3SmfInit resets cleanly. */
    CHECK(cellSnd3Init(8u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "cellSnd3Init");
    CHECK(_cellSnd3SmfInit() == CELL_OK, "_cellSnd3SmfInit");

    hd3_id0 = _cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop));
    hd3_id1 = _cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop));
    CHECK(hd3_id0 == 0 && hd3_id1 == 1, "bind two sound banks");

    smf0 = _cellSnd3SmfBindSmf(g_smf0_buf, g_smf0_len, (uint32_t)hd3_id0);
    smf1 = _cellSnd3SmfBindSmf(g_smf_fmt1, sizeof(g_smf_fmt1), (uint32_t)hd3_id0);
    CHECK(smf0 == 0 && smf1 == 1, "bind Format 0 and Format 1 SMFs");
    CHECK(_cellSnd3SmfGetPlayStatus((uint32_t)smf0) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY,
          "smf0 initial status READY");
    CHECK(_cellSnd3SmfSetHdId((uint32_t)smf1, (uint32_t)hd3_id1) == CELL_OK,
          "_cellSnd3SmfSetHdId to bank 1");

    /* Tempo add/get and live control defaults. */
    CHECK(_cellSnd3SmfGetTempo((uint32_t)smf0) == 500000, "default tempo 500000 us/qn");
    CHECK(_cellSnd3SmfAddTempo((uint32_t)smf0, 25000) == CELL_OK, "_cellSnd3SmfAddTempo +25000");
    CHECK(_cellSnd3SmfGetTempo((uint32_t)smf0) == 525000, "tempo updated to 525000");
    CHECK(_cellSnd3SmfAddTempo((uint32_t)smf0, -25000) == CELL_OK, "restore tempo 500000");

    /* 2ch playback of Format 0 SMF: starts sounding, keyOnID matches active voice. */
    CHECK(_cellSnd3SmfPlay((uint32_t)smf0, 120u, 64u, 1u) == CELL_OK, "_cellSnd3SmfPlay 2ch");
    CHECK(_cellSnd3SmfGetPlayStatus((uint32_t)smf0) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
          "smf0 status PLAY");
    CHECK(_cellSnd3SmfGetPlayVelocity((uint32_t)smf0) == 120, "play velocity == 120");
    CHECK(_cellSnd3SmfGetPlayPanpot((uint32_t)smf0) == 64, "play panpot == 64");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "2ch synthesis tick 1");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "smf0 2ch PCM active on tick 1");

    CHECK(_cellSnd3SmfGetKeyonID((uint32_t)smf0, 0u, &key_id) == CELL_OK, "_cellSnd3SmfGetKeyonID");
    CHECK(_cellSnd3GetVoiceByID(key_id, found, 8u, &cnt) == CELL_OK && cnt == 1u,
          "active SMF voice found via keyOnID");

    /* Live velocity, panpot, and pitch updates during playback. */
    CHECK(_cellSnd3SmfSetPlayVelocity((uint32_t)smf0, 110u) == CELL_OK
          && _cellSnd3SmfGetPlayVelocity((uint32_t)smf0) == 110, "live SetPlayVelocity");
    CHECK(_cellSnd3SmfSetPlayPanpot((uint32_t)smf0, 0u) == CELL_OK
          && _cellSnd3SmfGetPlayPanpot((uint32_t)smf0) == 0, "live SetPlayPanpot hard-left");
    CHECK(_cellSnd3SmfSetPlayPitch((uint32_t)smf0, 0x0200) == CELL_OK, "_cellSnd3SmfSetPlayPitch");
    CHECK(cellSnd3SMFSetPlayPitch((uint32_t)smf0, 0) == CELL_OK, "cellSnd3SMFSetPlayPitch reset");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "2ch synthesis tick 2 (hard-left)");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_r, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "hard-left panpot reflected in PCM");

    /* Advance past t=10 NoteOff while CC 64 sustain is ON, then Pause:
     * Pause MUST clear sustain hold and silence PCM. */
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "2ch synthesis tick 3 (sustained)");
    CHECK(_cellSnd3SmfPause((uint32_t)smf0) == CELL_OK, "_cellSnd3SmfPause");
    CHECK(_cellSnd3SmfGetPlayStatus((uint32_t)smf0) == (int32_t)PS3DK_SND3_PLAYSTATUS_STOP,
          "smf0 status STOP while paused");
    for (t = 0; t < 15; ++t)
        (void)cellSnd3Synthesis(g_out_l, g_out_r);
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) == 0.0f,
          "paused sustained SMF settled to silence");

    /* Resume plays note 64 at t=20, then finishes pass -> status READY. */
    CHECK(_cellSnd3SmfSetPlayPanpot((uint32_t)smf0, 64u) == CELL_OK, "center panpot");
    CHECK(_cellSnd3SmfResume((uint32_t)smf0) == CELL_OK, "_cellSnd3SmfResume");
    CHECK(_cellSnd3SmfGetPlayStatus((uint32_t)smf0) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
          "smf0 resumed to PLAY");
    {
        float max_resumed = 0.0f;
        for (t = 0; t < 12; ++t) {
            float p;
            (void)cellSnd3Synthesis(g_out_l, g_out_r);
            p = peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK);
            if (p > max_resumed)
                max_resumed = p;
        }
        CHECK(max_resumed > 0.01f, "resumed SMF triggered note 64");
    }
    CHECK(_cellSnd3SmfGetPlayStatus((uint32_t)smf0) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY,
          "smf0 natural end returned to READY");

    /* 4ch Format 1 multi-track playback, channel mute controls, direct _cellSnd3SmfAtick, Stop. */
    CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_4CH) == CELL_OK, "setOutputMode 4ch");
    CHECK(_cellSnd3SmfPlayEx((uint32_t)smf1, 120u, 64u, 96u, PS3DK_SND3_SMF_INFINITY) == CELL_OK,
          "_cellSnd3SmfPlayEx 4ch infinite loop");
    CHECK(_cellSnd3SmfGetPlayPanpotEx((uint32_t)smf1) == 96, "getPlayPanpotEx == 96");
    CHECK(_cellSnd3SmfSetPlayPanpotEx((uint32_t)smf1, 127u) == CELL_OK
          && _cellSnd3SmfGetPlayPanpotEx((uint32_t)smf1) == 127, "setPlayPanpotEx rear 127");
    CHECK(cellSnd3SynthesisEx(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK,
          "4ch synthesis tick 1");
    CHECK(_cellSnd3SmfGetTempo((uint32_t)smf1) == 400000, "Track 0 meta tempo 400000 applied");
    CHECK(peak_abs(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f
          && peak_abs(g_out_rr, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "4ch rear PCM active");

    /* Channel mute bitmask & single-channel mute/unmute. */
    CHECK(_cellSnd3SmfSetChannelMute((uint32_t)smf1, 0u) == CELL_OK, "mute ch 0");
    CHECK(_cellSnd3SmfGetChannelMuteBit((uint32_t)smf1, &mute_bit) == CELL_OK
          && mute_bit == 0x0001u, "mute bit == 0x0001");
    CHECK(_cellSnd3SmfResetChannelMute((uint32_t)smf1, 0u) == CELL_OK, "unmute ch 0");
    CHECK(_cellSnd3SmfSetChannelMuteBit((uint32_t)smf1, 0x0003u) == CELL_OK, "mute ch 0+1");
    CHECK(_cellSnd3SmfGetChannelMuteBit((uint32_t)smf1, &mute_bit) == CELL_OK
          && mute_bit == 0x0003u, "mute bit == 0x0003");
    CHECK(_cellSnd3SmfAtick((uint32_t)smf1) == CELL_OK, "direct _cellSnd3SmfAtick");
    CHECK(_cellSnd3SmfStop((uint32_t)smf1) == CELL_OK, "_cellSnd3SmfStop");
    CHECK(_cellSnd3SmfGetPlayStatus((uint32_t)smf1) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY,
          "smf1 status READY after Stop");

    /* Listen: a sine-voiced bank and a short melody (about 8.5 s at 120 bpm),
     * played once through the audio port.  1700 ticks of 256 frames at
     * 48 kHz is about 9 s; the song stops itself before that. */
    {
        snd3_audio_out_t out;
        listen_ctx lc = { 0u, 0 };
        build_listen_content();
        const int32_t hd3_l = _cellSnd3BindSoundData(g_listen_hd3, sizeof(g_listen_hd3),
                                                     g_listen_vag, sizeof(g_listen_vag));
        CHECK(hd3_l >= 0, "bind the listening bank (sine VAG)");
        const int32_t smf_l = _cellSnd3SmfBindSmf(g_listen_smf, g_listen_smf_len, (uint32_t)hd3_l);
        CHECK(smf_l >= 0, "bind the listening melody");
        lc.smf = (uint32_t)smf_l;
        CHECK(cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH) == CELL_OK, "setOutputMode 2ch for playback");
        CHECK(_cellSnd3SmfPlay(lc.smf, 110u, 64u, 1u) == CELL_OK, "_cellSnd3SmfPlay the melody once");
        const int open_rc = snd3_audio_out_open(&out);
        CHECK(open_rc == 0, "audio port open");
        if (open_rc == 0)
            CHECK(snd3_audio_out_play(&out, 1700u, render_song, &lc) == 0, "melody played through the audio port");
        CHECK(lc.done, "melody reached its end");
        CHECK(snd3_audio_out_close(&out) == 0, "audio port closed cleanly");
        CHECK(_cellSnd3SmfUnbindSmf(lc.smf) == CELL_OK, "unbind the listening melody");
        CHECK(_cellSnd3UnbindSoundData((uint32_t)hd3_l) == CELL_OK, "unbind the listening bank");
    }

    /* Unbind both SMFs and exit cleanly. */
    CHECK(_cellSnd3SmfUnbindSmf((uint32_t)smf0) == CELL_OK, "unbind smf0");
    CHECK(_cellSnd3SmfUnbindSmf((uint32_t)smf1) == CELL_OK, "unbind smf1");
    CHECK(_cellSnd3SmfGetPlayStatus((uint32_t)smf0) == CELL_SND3_ERROR_SMFID,
          "unbound smf0 returns SMFID");
    CHECK(cellSnd3Exit() == CELL_OK, "cellSnd3Exit");

    if (g_failures == 0) {
        printf("SND3_4_OK checks=%u\n", g_checks);
        return 0;
    }
    printf("SND3_4_FAIL checks=%u failures=%u\n", g_checks, g_failures);
    return 1;
}
