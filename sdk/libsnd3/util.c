/* util.c -- pitch conversion, velocity curve, and memory utilities (libsnd3).
 *
 * Self-contained (no libm dependency): uses exact 12-semitone ratios and a
 * 4th-order Taylor expansion of 2^x over [0, 1/12) for 16-bit pitch values
 * (0x1000 == 1.0x, 128 fine units per semitone).
 */
#include <stddef.h>
#include <stdint.h>
#include <cell/snd3.h>

#define SND3_FINE_PER_SEMI   128
#define SND3_FINE_PER_OCT    (12 * SND3_FINE_PER_SEMI) /* 1536 */
#define SND3_PITCH_UNITY     0x1000u
#define SND3_PITCH_MAX       0x3fffu
#define SND3_GAIN_MAX        0x3fffu

/* 2^(k/12) for k = 0..11. */
static const double k_semi_ratio[12] = {
    1.0000000000000000,
    1.0594630943592953,
    1.1224620483093730,
    1.1892071150027211,
    1.2599210498948732,
    1.3348398541700344,
    1.4142135623730951,
    1.4983070768766815,
    1.5874010519681994,
    1.6817928305074290,
    1.7817974362806785,
    1.8877486253633868
};

/* Evaluate 2^x accurately for 0 <= x < 1/12 via exp(x * ln 2). */
static double exp2_frac(double x)
{
    const double ln2 = 0.6931471805599453;
    double t = x * ln2;
    double t2 = t * t;
    double t3 = t2 * t;
    double t4 = t2 * t2;

    return 1.0 + t + 0.5 * t2 + (1.0 / 6.0) * t3 + (1.0 / 24.0) * t4;
}

static uint16_t delta_fine_to_pitch(int32_t delta_fine)
{
    int32_t octaves, rem, semi, sub;
    double ratio, scaled;
    int32_t p;

    if (delta_fine >= 0) {
        octaves = delta_fine / SND3_FINE_PER_OCT;
        rem     = delta_fine % SND3_FINE_PER_OCT;
    } else {
        /* Floor division toward -infinity so rem is in [0, 1535]. */
        octaves = -((-delta_fine + SND3_FINE_PER_OCT - 1) / SND3_FINE_PER_OCT);
        rem     = delta_fine - octaves * SND3_FINE_PER_OCT;
    }

    semi  = rem / SND3_FINE_PER_SEMI;
    sub   = rem % SND3_FINE_PER_SEMI;
    ratio = k_semi_ratio[semi] * exp2_frac((double)sub / (double)SND3_FINE_PER_OCT);

    if (octaves >= 3)
        return SND3_PITCH_MAX;
    if (octaves <= -14)
        return 1u;

    scaled = ratio * (double)SND3_PITCH_UNITY;
    while (octaves > 0) {
        scaled *= 2.0;
        --octaves;
    }
    while (octaves < 0) {
        scaled *= 0.5;
        ++octaves;
    }

    p = (int32_t)(scaled + 0.5);
    if (p < 1)
        p = 1;
    if (p > (int32_t)SND3_PITCH_MAX)
        p = (int32_t)SND3_PITCH_MAX;
    return (uint16_t)p;
}

int32_t _cellSnd3N2pNote2Pitch(uint16_t center_note, uint16_t center_fine,
                               uint16_t note, int16_t fine, uint16_t *pitch)
{
    int32_t delta_fine;

    if (!pitch || center_note > 127u || note > 127u || center_fine > 127u)
        return CELL_SND3_ERROR_PARAM;

    delta_fine = ((int32_t)note - (int32_t)center_note) * SND3_FINE_PER_SEMI
               + ((int32_t)fine - (int32_t)center_fine);
    *pitch = delta_fine_to_pitch(delta_fine);
    return CELL_OK;
}

int32_t _cellSnd3N2pPitch2Note(uint16_t center_note, uint16_t center_fine,
                               uint16_t pitch, uint16_t *note, uint16_t *fine)
{
    int32_t lo, hi, best_delta, best_err;
    int32_t abs_fine, out_note, out_fine;

    if (!note || !fine || center_note > 127u || center_fine > 127u
        || pitch == 0 || pitch > SND3_PITCH_MAX)
        return CELL_SND3_ERROR_PARAM;

    /* Binary search monotone delta_fine in [-128*128, +128*128]. */
    lo = -128 * SND3_FINE_PER_SEMI;
    hi =  128 * SND3_FINE_PER_SEMI;
    while (lo < hi) {
        int32_t mid = lo + (hi - lo) / 2;
        uint16_t p = delta_fine_to_pitch(mid);

        if (p < pitch)
            lo = mid + 1;
        else
            hi = mid;
    }

    best_delta = lo;
    best_err   = (int32_t)delta_fine_to_pitch(lo) - (int32_t)pitch;
    if (best_err < 0)
        best_err = -best_err;
    if (lo > -128 * SND3_FINE_PER_SEMI) {
        int32_t err_prev = (int32_t)delta_fine_to_pitch(lo - 1) - (int32_t)pitch;
        if (err_prev < 0)
            err_prev = -err_prev;
        if (err_prev < best_err)
            best_delta = lo - 1;
    }

    abs_fine = (int32_t)center_note * SND3_FINE_PER_SEMI + (int32_t)center_fine
             + best_delta;
    if (abs_fine < 0)
        abs_fine = 0;
    if (abs_fine > 127 * SND3_FINE_PER_SEMI + 127)
        abs_fine = 127 * SND3_FINE_PER_SEMI + 127;

    out_note = abs_fine / SND3_FINE_PER_SEMI;
    out_fine = abs_fine % SND3_FINE_PER_SEMI;
    *note = (uint16_t)out_note;
    *fine = (uint16_t)out_fine;
    return CELL_OK;
}

int32_t _cellSnd3CalcAddPitch(uint16_t base_pitch, int32_t add_pitch,
                              uint16_t *out_pitch)
{
    int64_t sum;

    if (!out_pitch)
        return CELL_SND3_ERROR_PARAM;

    sum = (int64_t)base_pitch + (int64_t)add_pitch;
    if (sum < 0)
        sum = 0;
    if (sum > (int64_t)SND3_PITCH_MAX)
        sum = (int64_t)SND3_PITCH_MAX;
    *out_pitch = (uint16_t)sum;
    return CELL_OK;
}

/* Default exponential/quadratic velocity response (1); 0 selects linear. */
static uint32_t g_exp_vel_mode = 1u;

int32_t _cellSnd3SetExpVel(uint32_t mode)
{
    if (mode > 1u)
        return CELL_SND3_ERROR_PARAM;
    g_exp_vel_mode = mode;
    return CELL_OK;
}

uint32_t _cellSnd3GetExpVel(uint8_t vel)
{
    uint32_t v = vel > 127u ? 127u : (uint32_t)vel;

    if (v == 0)
        return 0u;
    if (g_exp_vel_mode == 0u)
        return (v * SND3_GAIN_MAX + 63u) / 127u;
    return (v * v * SND3_GAIN_MAX + 8064u) / (127u * 127u);
}

void *_cellSnd3Memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    size_t i;

    if (!d || !s || n == 0)
        return dst;
    for (i = 0; i < n; ++i)
        d[i] = s[i];
    return dst;
}
