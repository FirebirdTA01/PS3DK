/*
 * hello-ppu-libm-sysnames - extern-declared G4 (the no-underscore scalar
 * "fast" math names, f_<name>).
 *
 * This translation unit deliberately does NOT include <simdmath.h> or
 * <libm_sysnames.h>.  It declares the 32 f_<name> names it uses as plain
 * `extern` functions — exactly the way code written against the system C maths
 * library (sys_libm) sees them — so every call is a real external reference the
 * linker must resolve from libm_sysnames.a (pulled in by libm_stub.a's
 * GROUP(-lm_sysnames -lm)).
 *
 * Why this file exists: the f_<name> group is NOT in <simdmath.h> or newlib's
 * <math.h> at all — the system library exports those names as real functions,
 * and only this TU's extern declarations force the external symbol, proving the
 * archive provides them.  (A TU that included <libm_sysnames.h> would get the
 * same declarations but through the header; the point here is the raw external
 * reference, the way system-library code sees it.)
 *
 * What is checked: every one of the 32 names is called through its extern
 * symbol and the result is compared, bit for bit, against the value the SAME
 * expression produces through the accurate newlib <math.h> function of the same
 * base name.  The archive's bodies ARE those newlib calls, so the two must
 * agree exactly; a mismatch is a real failure, not a tautology.
 *
 * Clean room: declarations only; the bodies live in the archive.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "internal.h"

/* The 32 names, declared extern exactly as the system library exports them.
 * No <simdmath.h>, no <libm_sysnames.h>: these are the real external symbols
 * the archive must provide. */

/* ---- G4: scalar fast forms, no underscore (32) ---- */
float f_acosf(float x);
float f_asinf(float x);
float f_atanf(float x);
float f_atan2f(float x, float y);
float f_ceilf(float x);
float f_copysignf(float x, float y);
float f_cosf(float x);
float f_exp2f(float x);
float f_expf(float x);
float f_fdimf(float x, float y);
float f_floorf(float x);
float f_fmaf(float x, float y, float z);
float f_fmaxf(float x, float y);
float f_fminf(float x, float y);
float f_fmodf(float x, float y);
float f_frexpf(float x, int *e);
float f_hypotf(float x, float y);
float f_ldexpf(float x, int e);
long long int f_llrintf(float x);
long long int f_llroundf(float x);
float f_log10f(float x);
float f_log1pf(float x);
float f_log2f(float x);
float f_logf(float x);
long int f_lrintf(float x);
long int f_lroundf(float x);
float f_nearbyintf(float x);
float f_powf(float x, float y);
float f_rintf(float x);
float f_sinf(float x);
float f_sqrtf(float x);
float f_tanf(float x);

/* Bit-exact compare of an extern result against the accurate newlib reference.
 * A NaN result must match a NaN reference even though NaN != NaN, so the
 * compare is by bit pattern, never float !=. */
static void cmp_f(const char *name, float got, float want)
{
    uint32_t gb, wb;
    memcpy(&gb, &got, sizeof got);
    memcpy(&wb, &want, sizeof want);
    msys_checks++;
    if (gb != wb) {
        msys_failures++;
        printf("G4 %s: got %08x want %08x\n", name, gb, wb);
    }
}

static void cmp_i(const char *name, long long got, long long want)
{
    msys_checks++;
    if (got != want) {
        msys_failures++;
        printf("G4 %s: got %lld want %lld\n", name, got, want);
    }
}

void extern_g4_check(void)
{
    const float xs[] = { 0.25f, 0.5f, -0.5f, 0.75f, 1.5f, -1.5f };
    const unsigned nx = sizeof xs / sizeof xs[0];

    /* ---- one-argument float -> float (17) ---- */
    struct { const char *name; float (*fn)(float); float (*ref)(float); } one[] = {
        { "f_acosf", f_acosf, acosf }, { "f_asinf", f_asinf, asinf },
        { "f_atanf", f_atanf, atanf }, { "f_ceilf", f_ceilf, ceilf },
        { "f_cosf", f_cosf, cosf }, { "f_exp2f", f_exp2f, exp2f },
        { "f_expf", f_expf, expf }, { "f_floorf", f_floorf, floorf },
        { "f_log10f", f_log10f, log10f }, { "f_log1pf", f_log1pf, log1pf },
        { "f_log2f", f_log2f, log2f }, { "f_logf", f_logf, logf },
        { "f_nearbyintf", f_nearbyintf, nearbyintf }, { "f_rintf", f_rintf, rintf },
        { "f_sinf", f_sinf, sinf }, { "f_sqrtf", f_sqrtf, sqrtf },
        { "f_tanf", f_tanf, tanf },
    };
    for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++)
        for (unsigned k = 0; k < nx; k++)
            cmp_f(one[i].name, one[i].fn(xs[k]), one[i].ref(xs[k]));

    /* ---- one-argument float -> integer (4) ----
     * f_lrintf/f_lroundf return long (the system library's prototypes), so
     * they are called through long (*)(float) pointers; f_llrintf/f_llroundf
     * return long long, through long long (*)(float).  No casts between
     * function types — each entry's pointer type matches its real prototype. */
    struct { const char *name; long long (*fn)(float); long long (*ref)(float); } ll[] = {
        { "f_llrintf", f_llrintf, llrintf },
        { "f_llroundf", f_llroundf, llroundf },
    };
    for (unsigned i = 0; i < sizeof ll / sizeof ll[0]; i++)
        for (unsigned k = 0; k < nx; k++)
            cmp_i(ll[i].name, ll[i].fn(xs[k]), ll[i].ref(xs[k]));
    struct { const char *name; long (*fn)(float); long (*ref)(float); } l[] = {
        { "f_lrintf", f_lrintf, lrintf },
        { "f_lroundf", f_lroundf, lroundf },
    };
    for (unsigned i = 0; i < sizeof l / sizeof l[0]; i++)
        for (unsigned k = 0; k < nx; k++)
            cmp_i(l[i].name, l[i].fn(xs[k]), l[i].ref(xs[k]));

    /* ---- two-argument float (8) ---- */
    struct { const char *name; float (*fn)(float, float); float (*ref)(float, float); } two[] = {
        { "f_atan2f", f_atan2f, atan2f }, { "f_copysignf", f_copysignf, copysignf },
        { "f_fdimf", f_fdimf, fdimf }, { "f_fmaxf", f_fmaxf, fmaxf },
        { "f_fminf", f_fminf, fminf }, { "f_fmodf", f_fmodf, fmodf },
        { "f_hypotf", f_hypotf, hypotf }, { "f_powf", f_powf, powf },
    };
    for (unsigned i = 0; i < sizeof two / sizeof two[0]; i++)
        for (unsigned k = 0; k < nx; k++)
            cmp_f(two[i].name, two[i].fn(xs[k], 0.5f), two[i].ref(xs[k], 0.5f));

    /* ---- ldexpf: float result, int exponent ---- */
    for (unsigned k = 0; k < nx; k++) {
        int e = (int)(k - 2);
        cmp_f("f_ldexpf", f_ldexpf(xs[k], e), ldexpf(xs[k], e));
    }

    /* ---- frexpf: float result, exponent through an int* ---- */
    for (unsigned k = 0; k < nx; k++) {
        int ge = 0, we = 0;
        float gm = f_frexpf(xs[k], &ge);
        float wm = frexpf(xs[k], &we);
        cmp_f("f_frexpf", gm, wm);
        cmp_i("f_frexpf(exp)", ge, we);
    }

    /* ---- three-argument fmaf ---- */
    for (unsigned k = 0; k < nx; k++)
        cmp_f("f_fmaf", f_fmaf(xs[k], 0.5f, 0.25f), fmaf(xs[k], 0.5f, 0.25f));
}