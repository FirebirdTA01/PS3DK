/* hello-snd3-5 -- CPU-only console-safe verification of libsnd3 Batch 5
 * (51 implemented symbols: 18 documented public cellSnd3SMF* functions + 20
 * internal _cellSnd3SMF* wrappers + 13 internal _cellSnd3* core wrappers;
 * plus check that the 1 unsupported opaque-context stub cellSnd3SMFBind
 * returns CELL_SND3_ERROR_SYNTH without touching caller memory).
 *
 * Renders 2ch and 4ch float PCM into memory buffers for the checks, then
 * (on the console) plays a short melody through the public cellSnd3SMF* API
 * and an audio port.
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
            printf("hello-snd3-5: FAIL [%u] %s\n", g_checks, (msg));          \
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

static const uint8_t g_vag_loop[32] = {
    0x02, 0x04,
    0x44, 0x66, 0x64, 0x20, 0xec, 0xaa, 0xac, 0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xac,
    0x02, 0x03,
    0xe0, 0x24, 0x66, 0x42, 0x0e, 0xca, 0xaa, 0xce, 0x02, 0x46, 0x64, 0x20, 0xec, 0xaa
};

static uint8_t g_smf_buf[64];
static size_t  g_smf_len;

static void build_smf(void)
{
    static const uint8_t trk[] = {
        0x00, 0xc0, 0x00,       /* prog 0 on ch 0 */
        0x00, 0x90, 0x3c, 0x78, /* NoteOn 60 vel 120 */
        0x40, 0x80, 0x3c, 0x00, /* +64: NoteOff 60 */
        0x00, 0xff, 0x2f, 0x00  /* End of Track */
    };
    const uint8_t hdr[14] = {
        'M', 'T', 'h', 'd', 0x00, 0x00, 0x00, 0x06,
        0x00, 0x00, 0x00, 0x01, 0x01, 0xe0
    };
    memcpy(g_smf_buf, hdr, sizeof(hdr));
    memcpy(g_smf_buf + 14, "MTrk", 4);
    put_be32(g_smf_buf + 18, (uint32_t)sizeof(trk));
    memcpy(g_smf_buf + 22, trk, sizeof(trk));
    g_smf_len = 22u + sizeof(trk);
}

static float g_out_l[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_r[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rl[PS3DK_SND3_SAMPLES_PER_TICK];
static float g_out_rr[PS3DK_SND3_SAMPLES_PER_TICK];

#ifdef __PPU__ /* listening helpers: target only (the host suites build the checks) */
/* ---- Listening content (samples/audio/common/snd3_listen.h) -------------
 * The check bank above, pointed at a sine waveform, and the shared melody
 * as an SMF, played through the public SMF API. */
static uint8_t g_listen_hd3[sizeof(g_hd3)];
static uint8_t g_listen_smf[256];
static size_t  g_listen_smf_len;

static void build_listen_content(void)
{
    snd3_listen_make_vag();
    memcpy(g_listen_hd3, g_hd3, sizeof(g_hd3));
    snd3_listen_patch_hd3(g_listen_hd3, 0x390u);
    g_listen_smf_len = snd3_listen_make_smf(g_listen_smf, sizeof(g_listen_smf));
}

typedef struct { uint32_t smf; int started; int done; } listen_ctx;

/* One playback tick of the melody; stops once the song has ended.  The
 * public cellSnd3SMFPlay is queued, so the status reads PLAY only after the
 * first synthesis has drained it. */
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
    if (cellSnd3SMFGetPlayStatus(c->smf) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY)
        c->started = 1;
    else if (c->started)
        c->done = 1;
    return 0;
}
#endif /* __PPU__ */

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
    CellSnd3KeyOnParam kp = { 120u, 64u, 64u, 0 };
    uint8_t opaque_ctx[16], opaque_expect[16];
    uint32_t ch_bits = 0u, key_id = 0u, key_id2 = 0u;
    int32_t hd3_id, smf0, smf1;
    int t;

    build_test_hd3();
    build_smf();
    memset(opaque_ctx, 0xa5, sizeof(opaque_ctx));
    memset(opaque_expect, 0xa5, sizeof(opaque_expect));

    /* Internal _cellSnd3Note2Pitch / _cellSnd3Pitch2Note work before init. */
    CHECK(_cellSnd3Note2Pitch(60u, 0u, 72u, 0) == 0x2000u, "_cellSnd3Note2Pitch +1 oct");
    CHECK((_cellSnd3Pitch2Note(60u, 0u, 0x2000u) >> 8) == 72u, "_cellSnd3Pitch2Note round-trip");

    /* Internal core lifecycle & trigger wrappers. */
    CHECK(_cellSnd3Init(8u, PS3DK_SND3_SAMPLES_PER_TICK, NULL) == CELL_OK, "_cellSnd3Init");
    CHECK(_cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH) == CELL_OK, "_cellSnd3SetOutputMode 2ch");
    hd3_id = _cellSnd3BindSoundData(g_hd3, sizeof(g_hd3), g_vag_loop, sizeof(g_vag_loop));
    CHECK(hd3_id == 0, "bind sound bank 0");

    CHECK(_cellSnd3SetEffectType(PS3DK_SND3_EFFECT_DELAY, 0x1000, 4u, 24u) == CELL_OK,
          "_cellSnd3SetEffectType");
    CHECK(_cellSnd3NoteOnByTone(0u, 0u, 60u, 3001u, &kp) == CELL_OK, "_cellSnd3NoteOnByTone");
    CHECK(_cellSnd3KeyOnByTone(0u, 0u, 0x1200u, 3002u, &kp) == CELL_OK, "_cellSnd3KeyOnByTone");
    CHECK(_cellSnd3NoteOn(0u, 2u, 0u, 64u, PS3DK_SND3_ON, &kp, 3003u) == CELL_OK, "_cellSnd3NoteOn");
    CHECK(_cellSnd3Synthesis(g_out_l, g_out_r, NULL, NULL) == CELL_OK, "_cellSnd3Synthesis 2ch");
    CHECK(peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f, "_cellSnd3Synthesis PCM active");
    CHECK(_cellSnd3NoteOff(2u, 64u, 3003u) == CELL_OK, "_cellSnd3NoteOff");
    CHECK(_cellSnd3SetSustainHold(2u, PS3DK_SND3_OFF, 3003u) == CELL_OK, "_cellSnd3SetSustainHold");
    CHECK(_cellSnd3KeyOffByID(3001u) == (uint32_t)CELL_OK
          && _cellSnd3KeyOffByID(3002u) == (uint32_t)CELL_OK, "_cellSnd3KeyOffByID");
    for (t = 0; t < 15; ++t)
        (void)_cellSnd3Synthesis(g_out_l, g_out_r, NULL, NULL);

    /* Unsupported opaque-context cellSnd3SMFBind stub leaves caller buffer untouched. */
    CHECK(cellSnd3SMFBind((CellSnd3SmfCtx *)(void *)opaque_ctx, g_smf_buf, 0u)
          == CELL_SND3_ERROR_SYNTH
          && memcmp(opaque_ctx, opaque_expect, sizeof(opaque_ctx)) == 0,
          "cellSnd3SMFBind unsupported stub leaves buffer untouched");

    /* Bounded _cellSnd3SMFBind binds slots 0 and 1. */
    smf0 = _cellSnd3SMFBind(g_smf_buf, g_smf_len, 0u);
    smf1 = _cellSnd3SMFBind(g_smf_buf, g_smf_len, 0u);
    CHECK(smf0 == 0 && smf1 == 1, "_cellSnd3SMFBind slots 0 and 1");

    /* Public queued cellSnd3SMF* 2ch flow: Play, Velocity, Panpot, Tempo, Channel, Pause, Resume, Stop. */
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY, "public READY");
    CHECK(cellSnd3SMFGetPlayChannel(0u, &ch_bits) == CELL_OK && ch_bits == 0xffffu,
          "public default playChannelBit == 0xffff");
    CHECK(cellSnd3SMFPlay(0u, 120u, 64u, PS3DK_SND3_SMF_INFINITY) == CELL_OK, "public SMFPlay queued");
    CHECK(cellSnd3SMFSetPlayVelocity(0u, 110u) == CELL_OK, "public SetPlayVelocity queued");
    CHECK(cellSnd3SMFSetPlayPanpot(0u, 48u) == CELL_OK, "public SetPlayPanpot queued");
    CHECK(cellSnd3SMFAddTempo(0u, 10000) == CELL_OK, "public AddTempo queued");
    CHECK(cellSnd3SMFSetPlayChannel(0u, 0xffffu) == CELL_OK, "public SetPlayChannel queued");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "2ch synthesis applies queued SMF cmds");
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY
          && cellSnd3SMFGetPlayVelocity(0u) == 110
          && cellSnd3SMFGetPlayPanpot(0u) == 48
          && cellSnd3SMFGetTempo(0u) == 510000
          && peak_abs(g_out_l, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "public queued SMF state & PCM active");
    CHECK(cellSnd3SMFGetKeyOnID(0u, 0u, &key_id) == CELL_OK
          && _cellSnd3SMFGetKeyOnID(0u, 0u, &key_id2) == CELL_OK
          && key_id == key_id2, "public & internal GetKeyOnID match");

    CHECK(cellSnd3SMFPause(0u) == CELL_OK, "public SMFPause queued");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "synthesis applies Pause");
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_STOP, "public STOP");
    CHECK(cellSnd3SMFResume(0u) == CELL_OK, "public SMFResume queued");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "synthesis applies Resume");
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY, "public PLAY");
    CHECK(cellSnd3SMFStop(0u) == CELL_OK, "public SMFStop queued");
    CHECK(cellSnd3Synthesis(g_out_l, g_out_r) == CELL_OK, "synthesis applies Stop");
    CHECK(cellSnd3SMFGetPlayStatus(0u) == (int32_t)PS3DK_SND3_PLAYSTATUS_READY, "public READY after Stop");

    /* 4ch public cellSnd3SMFPlayEx / SetPlayPanpotEx / GetPlayPanpotEx + _cellSnd3Synthesis 4ch. */
    CHECK(_cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_4CH) == CELL_OK, "switch 4ch");
    CHECK(cellSnd3SMFPlayEx(0u, 120u, 64u, 96u, 1u) == CELL_OK, "public SMFPlayEx queued");
    CHECK(cellSnd3SMFSetPlayPanpotEx(0u, 112u) == CELL_OK, "public SetPlayPanpotEx queued");
    CHECK(_cellSnd3Synthesis(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK,
          "_cellSnd3Synthesis 4ch");
    CHECK(cellSnd3SMFGetPlayPanpotEx(0u) == 112
          && peak_abs(g_out_rl, PS3DK_SND3_SAMPLES_PER_TICK) > 0.01f,
          "4ch public PlayEx + PanpotEx PCM active");
    CHECK(cellSnd3SMFStop(0u) == CELL_OK, "stop smf0");
    CHECK(_cellSnd3Synthesis(g_out_l, g_out_r, g_out_rl, g_out_rr) == CELL_OK, "apply stop");

    /* Direct internal _cellSnd3SMF* wrappers on slot 1 (4ch + 2ch). */
    CHECK(_cellSnd3SMFPlayEx(1u, 115u, 64u, 80u, 1u) == CELL_OK, "_cellSnd3SMFPlayEx");
    CHECK(_cellSnd3SMFGetPlayPanpotEx(1u) == 80, "_cellSnd3SMFGetPlayPanpotEx");
    CHECK(_cellSnd3SMFSetPlayPanpotEx(1u, 90u) == CELL_OK
          && _cellSnd3SMFGetPlayPanpotEx(1u) == 90, "_cellSnd3SMFSetPlayPanpotEx");
    CHECK(_cellSnd3SMFSetPlayVelocity(1u, 105u) == CELL_OK
          && _cellSnd3SMFGetPlayVelocity(1u) == 105, "_cellSnd3SMFSet/GetPlayVelocity");
    CHECK(_cellSnd3SMFSetPlayPanpot(1u, 70u) == CELL_OK
          && _cellSnd3SMFGetPlayPanpot(1u) == 70, "_cellSnd3SMFSet/GetPlayPanpot");
    CHECK(_cellSnd3SMFSetPlayPitch(1u, 0x0100) == CELL_OK, "_cellSnd3SMFSetPlayPitch");
    CHECK(_cellSnd3SMFAddTempo(1u, -5000) == CELL_OK
          && _cellSnd3SMFGetTempo(1u) == 495000, "_cellSnd3SMFAdd/GetTempo");
    CHECK(_cellSnd3SMFSetPlayChannel(1u, 0xfffeu) == CELL_OK
          && _cellSnd3SMFGetPlayChannel(1u, &ch_bits) == CELL_OK
          && ch_bits == 0xfffeu, "_cellSnd3SMFSet/GetPlayChannel");
    CHECK(_cellSnd3SMFPause(1u) == CELL_OK
          && _cellSnd3SMFGetPlayStatus(1u) == (int32_t)PS3DK_SND3_PLAYSTATUS_STOP,
          "_cellSnd3SMFPause");
    CHECK(_cellSnd3SMFResume(1u) == CELL_OK
          && _cellSnd3SMFGetPlayStatus(1u) == (int32_t)PS3DK_SND3_PLAYSTATUS_PLAY,
          "_cellSnd3SMFResume");
    CHECK(_cellSnd3SMFStop(1u) == CELL_OK, "_cellSnd3SMFStop");

    CHECK(_cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH) == CELL_OK, "back to 2ch");
    CHECK(_cellSnd3SMFPlay(1u, 120u, 64u, 1u) == CELL_OK, "_cellSnd3SMFPlay 2ch");
    CHECK(_cellSnd3SMFStop(1u) == CELL_OK, "_cellSnd3SMFStop 2ch");

#ifdef __PPU__ /* listening phase: target only (the host suites build the checks) */
    /* Listen: a sine-voiced bank and a short melody (about 8.5 s at 120 bpm),
     * started with the public cellSnd3SMFPlay and played once through the
     * audio port.  1700 ticks of 256 frames at 48 kHz is about 9 s; the song
     * stops itself before that. */
    {
        snd3_audio_out_t out;
        listen_ctx lc = { 0u, 0, 0 };
        build_listen_content();
        const int32_t hd3_l = _cellSnd3BindSoundData(g_listen_hd3, sizeof(g_listen_hd3),
                                                     snd3_listen_vag, sizeof(snd3_listen_vag));
        CHECK(hd3_l >= 0, "bind the listening bank (sine VAG)");
        const int32_t smf_l = _cellSnd3SMFBind(g_listen_smf, g_listen_smf_len, (uint32_t)hd3_l);
        CHECK(smf_l >= 0, "bind the listening melody");
        lc.smf = (uint32_t)smf_l;
        CHECK(cellSnd3SMFPlay(lc.smf, 110u, 64u, 1u) == CELL_OK, "cellSnd3SMFPlay the melody once");
        const int open_rc = snd3_audio_out_open(&out);
        CHECK(open_rc == 0, "audio port open");
        if (open_rc == 0)
            CHECK(snd3_audio_out_play(&out, 1700u, render_song, &lc) == 0, "melody played through the audio port");
        CHECK(lc.started && lc.done, "melody started and reached its end");
        CHECK(snd3_audio_out_close(&out) == 0, "audio port closed cleanly");
        CHECK(_cellSnd3SMFUnbind(lc.smf) == CELL_OK, "unbind the listening melody");
        CHECK(_cellSnd3UnbindSoundData((uint32_t)hd3_l) == CELL_OK, "unbind the listening bank");
    }
#endif /* __PPU__ */

    /* Unbind: cellSnd3SMFUnbind returns smfID (1 for slot 1); _cellSnd3SMFUnbind returns CELL_OK. */
    CHECK(cellSnd3SMFUnbind(1u) == 1, "cellSnd3SMFUnbind returns assigned smfID (1)");
    CHECK(_cellSnd3SMFUnbind(0u) == CELL_OK, "_cellSnd3SMFUnbind returns CELL_OK");
    CHECK(_cellSnd3Exit() == CELL_OK, "_cellSnd3Exit");

    if (g_failures == 0) {
        printf("SND3_5_OK checks=%u\n", g_checks);
        return 0;
    }
    printf("SND3_5_FAIL checks=%u failures=%u\n", g_checks, g_failures);
    return 1;
}
