/* libpadfilter -- second-order low-pass filter for 10-bit pad sensor data
 * (<cell/padfilter.h>).
 *
 * The filter is a direct form II biquad in fixed point.  A sample is centred
 * on 512 and scaled by 16 (INPUT_SHIFT) so the delay line keeps four
 * fractional bits; coefficients have 14 fractional bits (COEF_SHIFT).
 *
 *     w[n] = x[n] + a1 * w[n-1] + a2 * w[n-2]
 *     y[n] = b0 * w[n] + b1 * w[n-1] + b2 * w[n-2]
 *
 * a1 and a2 are stored with the sign this form adds them with.
 */
#include <stddef.h>
#include <stdint.h>

#include <cell/padfilter.h>

#define COEF_SHIFT   14
#define COEF_ROUND   (1u << (COEF_SHIFT - 1))
#define INPUT_SHIFT  4
#define SAMPLE_MID   512
#define SAMPLE_MAX   1023

/* Butterworth low-pass (bilinear transform), times 2^14, truncated toward
 * zero.  With k = tan(pi * fc / 2) and d = 1 + sqrt(2) * k + k * k, where fc
 * is the cutoff as a fraction of the Nyquist frequency:
 *     b0 = b2 = k * k / d      b1 = 2 * b0
 *     a1 = 2 * (1 - k * k) / d      a2 = -(1 - sqrt(2) * k + k * k) / d
 */
static const struct { int32_t a1, a2, b0, b1, b2; } coefficients[] = {
    [CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_050] = {     0,  -2811, 4798, 9597, 4798 },
    [CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_020] = { 18726,  -6763, 1105, 2210, 1105 },
    [CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_010] = { 25575, -10507,  329,  658,  329 },
};

/* Wrapping 32-bit multiply: samples outside 0..1023 can overflow the sums,
 * which is undefined for signed integers. */
static inline uint32_t mul(int32_t a, int32_t b)
{
    return (uint32_t)a * (uint32_t)b;
}

/* Round a sum of products to the nearest integer, halves upward. */
static inline int32_t descale(uint32_t sum)
{
    return (int32_t)(sum + COEF_ROUND) >> COEF_SHIFT;
}

int32_t cellPadFilterIIRInit(CellPadFilterIIRSos *sos, int32_t cutoff)
{
    if (sos == NULL || cutoff < 0 ||
        cutoff >= (int32_t)(sizeof coefficients / sizeof coefficients[0]))
        return CELL_PADFILTER_ERROR_INVALID_PARAMETER;

    sos->u[0] = sos->u[1] = sos->u[2] = 0;
    sos->a1 = coefficients[cutoff].a1;
    sos->a2 = coefficients[cutoff].a2;
    sos->b0 = coefficients[cutoff].b0;
    sos->b1 = coefficients[cutoff].b1;
    sos->b2 = coefficients[cutoff].b2;
    return CELL_PADFILTER_OK;
}

uint32_t cellPadFilterIIRFilter(CellPadFilterIIRSos *sos, uint32_t in)
{
    const int32_t w1 = sos->u[1], w2 = sos->u[2];
    const uint32_t x = (in - SAMPLE_MID) << (INPUT_SHIFT + COEF_SHIFT);
    const int32_t w = descale(x + mul(sos->a1, w1) + mul(sos->a2, w2));
    const int32_t y = descale(mul(sos->b0, w) + mul(sos->b1, w1) +
                              mul(sos->b2, w2));
    const int32_t out = (y >> INPUT_SHIFT) + SAMPLE_MID;

    sos->u[2] = w1;
    sos->u[1] = w;
    return out < 0 ? 0u : out > SAMPLE_MAX ? (uint32_t)SAMPLE_MAX : (uint32_t)out;
}
