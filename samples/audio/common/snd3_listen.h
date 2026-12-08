/* snd3_listen.h - listening content shared by the hello-snd3 samples.
 *
 * The samples check libsnd3 with small test waveforms that are not meant to
 * be heard.  For their listening phase they use this content instead:
 *
 * - a sine waveform encoded to VAG ADPCM at startup (one cycle of 168
 *   samples, looped), with a VAG sample rate that makes MIDI note 60 sound
 *   at C4 when played at the base pitch;
 * - a short original sixteen-note melody at 120 bpm, as a tick schedule
 *   (one libsnd3 tick = 256 frames at 48 kHz = 5.33 ms) and as a format-0
 *   SMF for the sequencer sample.
 */
#ifndef SND3_LISTEN_H
#define SND3_LISTEN_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SND3_LISTEN_CYCLE      168u                        /* samples per sine cycle (6 frames) */
#define SND3_LISTEN_FRAMES     (SND3_LISTEN_CYCLE / 28u)
#define SND3_LISTEN_VAG_SIZE   (SND3_LISTEN_FRAMES * 16u)
#define SND3_LISTEN_RATE       43953u                      /* 261.63 Hz x 168: note 60 = C4 */
#define SND3_LISTEN_NOTES      16u
#define SND3_LISTEN_BEAT_TICKS 94u                         /* about 0.5 s */
#define SND3_LISTEN_GATE_TICKS 78u
#define SND3_LISTEN_LAST_GATE  170u
/* The whole melody plus room for the last note's release. */
#define SND3_LISTEN_TICKS      ((SND3_LISTEN_NOTES - 1u) * SND3_LISTEN_BEAT_TICKS + SND3_LISTEN_LAST_GATE + 60u)

static const uint8_t snd3_listen_notes[SND3_LISTEN_NOTES] = {
    60, 64, 67, 72, 71, 67, 62, 67, 60, 64, 67, 72, 74, 71, 67, 72
};

static uint8_t snd3_listen_vag[SND3_LISTEN_VAG_SIZE];

/* Index of the note that starts at `tick`, or -1. */
static int snd3_listen_note_on_at(uint32_t tick)
{
    if (tick % SND3_LISTEN_BEAT_TICKS != 0u)
        return -1;
    const uint32_t k = tick / SND3_LISTEN_BEAT_TICKS;
    return k < SND3_LISTEN_NOTES ? (int)k : -1;
}

/* Index of the note that ends at `tick`, or -1. */
static int snd3_listen_note_off_at(uint32_t tick)
{
    for (uint32_t k = 0; k < SND3_LISTEN_NOTES; k++) {
        const uint32_t gate = (k == SND3_LISTEN_NOTES - 1u) ? SND3_LISTEN_LAST_GATE : SND3_LISTEN_GATE_TICKS;
        if (tick == k * SND3_LISTEN_BEAT_TICKS + gate)
            return (int)k;
    }
    return -1;
}

/* Backend pitch for `note` (0x1000 plays the waveform at its VAG rate). */
static uint16_t snd3_listen_pitch(uint32_t note)
{
    return (uint16_t)lrintf(4096.0f * powf(2.0f, ((float)note - 60.0f) / 12.0f));
}

static const int32_t snd3_listen_f0[5] = { 0, 60, 115,  98, 122 };
static const int32_t snd3_listen_f1[5] = { 0,  0, -52, -55, -60 };

/* Encode one 28-sample frame with one filter and shift, decoding exactly as
 * the synthesizer does; returns the squared error and the history it ends
 * with. */
static double snd3_listen_try(const int16_t *x, uint32_t filter, uint32_t shift, int32_t *h1, int32_t *h2,
                              uint8_t *nib)
{
    double err = 0.0;
    for (uint32_t i = 0; i < 28u; i++) {
        const int32_t pred = (*h1 * snd3_listen_f0[filter] + *h2 * snd3_listen_f1[filter] + 32) >> 6;
        const int32_t want = (int32_t)x[i] - pred;
        const int32_t step = 1 << (12u - shift);            /* a nibble decodes to nibble * step */
        int32_t q = (want >= 0 ? want + step / 2 : want - step / 2) / step;
        if (q > 7) q = 7;
        if (q < -8) q = -8;
        int32_t s = ((int32_t)(int16_t)(uint16_t)((uint32_t)(q & 0xf) << 12) >> shift) + pred;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        nib[i] = (uint8_t)(q & 0xf);
        err += (double)(s - x[i]) * (double)(s - x[i]);
        *h2 = *h1;
        *h1 = s;
    }
    return err;
}

/* Fill snd3_listen_vag with the looped sine.  The loop's first frame uses
 * filter 0 so it decodes the same after a loop jump. */
static void snd3_listen_make_vag(void)
{
    int16_t pcm[SND3_LISTEN_CYCLE];
    for (uint32_t i = 0; i < SND3_LISTEN_CYCLE; i++)
        pcm[i] = (int16_t)lrintf(16384.0f * sinf(6.2831853f * (float)i / (float)SND3_LISTEN_CYCLE));

    int32_t h1 = 0, h2 = 0;
    for (uint32_t f = 0; f < SND3_LISTEN_FRAMES; f++) {
        uint32_t best_f = 0, best_s = 0;
        double best = -1.0;
        uint8_t nib[28], best_nib[28];
        int32_t bh1 = h1, bh2 = h2;
        const uint32_t nfilters = (f == 0u) ? 1u : 5u;
        for (uint32_t flt = 0; flt < nfilters; flt++) {
            for (uint32_t sh = 0; sh <= 12u; sh++) {
                int32_t t1 = h1, t2 = h2;
                const double e = snd3_listen_try(&pcm[f * 28u], flt, sh, &t1, &t2, nib);
                if (best < 0.0 || e < best) {
                    best = e; best_f = flt; best_s = sh; bh1 = t1; bh2 = t2;
                    memcpy(best_nib, nib, sizeof(nib));
                }
            }
        }
        h1 = bh1; h2 = bh2;
        uint8_t *out = &snd3_listen_vag[f * 16u];
        out[0] = (uint8_t)((best_f << 4) | best_s);
        out[1] = (f == 0u) ? 0x04u : (f == SND3_LISTEN_FRAMES - 1u) ? 0x03u : 0x00u;  /* loop start / end + repeat */
        for (uint32_t i = 0; i < 14u; i++)
            out[2u + i] = (uint8_t)(best_nib[2u * i] | (best_nib[2u * i + 1u] << 4));
    }
}

static void snd3_listen_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

/* Point a copy of a sample's test bank at the sine: the first VAG entry
 * (at `va_off`) gets the listening rate and size. */
static void snd3_listen_patch_hd3(uint8_t *hd3, uint32_t va_off)
{
    snd3_listen_be32(hd3 + va_off + 32u + 4u, SND3_LISTEN_RATE);
    snd3_listen_be32(hd3 + va_off + 32u + 8u, SND3_LISTEN_VAG_SIZE);
}

/* The melody as a format-0 SMF (TPQN 480, 120 bpm) in `out`; returns its
 * length, or 0 if `cap` is too small. */
static size_t snd3_listen_make_smf(uint8_t *out, size_t cap)
{
    uint8_t trk[200];
    size_t n = 0;
    trk[n++] = 0x00; trk[n++] = 0xff; trk[n++] = 0x51; trk[n++] = 0x03;    /* tempo 500000 us/qn */
    trk[n++] = 0x07; trk[n++] = 0xa1; trk[n++] = 0x20;
    for (uint32_t k = 0; k < SND3_LISTEN_NOTES; k++) {
        const uint32_t len = (k == SND3_LISTEN_NOTES - 1u) ? 900u : 400u;
        const uint32_t gap = 480u - 400u;
        if (k == 0u) trk[n++] = 0x00;
        else { trk[n++] = (uint8_t)(0x80u | (gap >> 7)); trk[n++] = (uint8_t)(gap & 0x7fu); }
        trk[n++] = 0x90; trk[n++] = snd3_listen_notes[k]; trk[n++] = 0x64;
        trk[n++] = (uint8_t)(0x80u | (len >> 7)); trk[n++] = (uint8_t)(len & 0x7fu);
        trk[n++] = 0x80; trk[n++] = snd3_listen_notes[k]; trk[n++] = 0x00;
    }
    trk[n++] = 0x00; trk[n++] = 0xff; trk[n++] = 0x2f; trk[n++] = 0x00;
    if (cap < 22u + n)
        return 0;
    static const uint8_t hdr[14] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xe0 };
    memcpy(out, hdr, sizeof(hdr));
    memcpy(out + 14, "MTrk", 4);
    snd3_listen_be32(out + 18, (uint32_t)n);
    memcpy(out + 22, trk, n);
    return 22u + n;
}

#endif /* SND3_LISTEN_H */
