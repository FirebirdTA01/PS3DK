/*
 * hello-ppu-libm-sysnames - PPU side.
 *
 * Validates the system C maths library's remaining export names, supplied by
 * our libm_sysnames.a archive and pulled in by libm_stub.a's linker script
 * (GROUP(-lm_sysnames -lm)).
 *
 * This TU includes <simdmath.h>, so the A1 (<name>f4fast) and A2 (_<name>f4)
 * names resolve to the header's static inlines here — they never reach the
 * archive from this file.  That is the point of the second TU,
 * extern_a1a2.c: it declares those 60 names `extern` itself (the way code
 * built against the system library sees them), calls them, and compares each
 * result bit-for-bit against the inline value this file computes.  See
 * internal.h for the shared declarations.
 *
 * Checked here:
 *   - A1b (_<name>f4fast) and A3 (_f_<name>): bit-exact with the API they
 *     wrap (the archive's bodies are the inlines / newlib functions);
 *   - A1 / A2 reference values: computed through the <simdmath.h> inline and
 *     handed to extern_a1a2.c, which compares them against the extern call.
 *
 * Prints a per-group count, then LIBMSYS_OK or LIBMSYS_FAIL, and exits by
 * itself (returns the failure count).
 */
#include <stdio.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include <simdmath.h>
#include <libm_sysnames.h>
#include "internal.h"

int msys_failures;
int msys_checks;

/* Shared inputs (defined here, declared extern in internal.h). */
const vector float msys_xv = { 0.25f, 0.5f, -0.5f, 0.75f };
const vector float msys_ya = { 0.5f, -0.5f, 0.25f, 0.75f };
const vector float msys_yb = { 0.5f, 0.5f, -0.25f, -0.75f };
const vector signed int msys_ei = { 2, 3, -1, 4 };

/* Inline reference values, computed through the <simdmath.h> static inlines and
 * compared bit-for-bit by extern_a1a2.c against the extern calls. */
vector float msys_ref_a1_one[17][4];
vector float msys_ref_a1_two[3][4];
vector float msys_ref_a1_sin[4];
vector float msys_ref_a1_cos[4];
vector float msys_ref_a2_one[23][4];
vector float msys_ref_a2_two[10][4];
vector float msys_ref_a2_fma[4];
vector signed int msys_ref_a2_frexp_e[4];
vector float msys_ref_a2_frexp_m[4];
vector float msys_ref_a2_modf_frac[4];
vector float msys_ref_a2_modf_iptr[4];
vector float msys_ref_a2_ldexp[4];
vector signed int msys_ref_a2_ilogb[4];
vector float msys_ref_a2_sincos_sin[4];
vector float msys_ref_a2_sincos_cos[4];

/* A1 fast-form tolerance: the fast forms promise at most reduced accuracy.
 * The libsimdmath fast forms are ~12-bit estimates for recip/rsqrt/div and
 * polynomial approximations for the transcendental ones; 2^-11 relative is a
 * conservative band that the documented accuracies fit inside. */
#define FAST_TOL 4.8828125e-4f

static int near_i(long long got, long long want)
{
    return got == want;
}

/* Store a vector's four lanes into a reference array row. */
static void store_ref(vector float *dst, vector float v)
{
    for (int l = 0; l < 4; l++)
        ((float *)dst)[l] = ((float *)&v)[l];
}

/* ---- A1: vector float4 fast forms (un-underscored) ----
 * These are the <simdmath.h> static inlines in this TU.  We compute their
 * reference values into msys_ref_a1_* for extern_a1a2.c to compare against the
 * extern calls; the inline result itself is the reference, so we only store it. */
static void check_a1(void)
{
    const vector float v = msys_xv;
    const vector float a = msys_ya, b = msys_yb;
    vector float r;
    struct { const char *name; vector float (*fn)(vector float);
             vector float *ref; } one[] = {
        { "acosf4fast", acosf4fast, msys_ref_a1_one[0] },
        { "asinf4fast", asinf4fast, msys_ref_a1_one[1] },
        { "atanf4fast", atanf4fast, msys_ref_a1_one[2] },
        { "cbrtf4fast", cbrtf4fast, msys_ref_a1_one[3] },
        { "cosf4fast", cosf4fast, msys_ref_a1_one[4] },
        { "exp2f4fast", exp2f4fast, msys_ref_a1_one[5] },
        { "expf4fast", expf4fast, msys_ref_a1_one[6] },
        { "expm1f4fast", expm1f4fast, msys_ref_a1_one[7] },
        { "log10f4fast", log10f4fast, msys_ref_a1_one[8] },
        { "log1pf4fast", log1pf4fast, msys_ref_a1_one[9] },
        { "log2f4fast", log2f4fast, msys_ref_a1_one[10] },
        { "logf4fast", logf4fast, msys_ref_a1_one[11] },
        { "recipf4fast", recipf4fast, msys_ref_a1_one[12] },
        { "rsqrtf4fast", rsqrtf4fast, msys_ref_a1_one[13] },
        { "sinf4fast", sinf4fast, msys_ref_a1_one[14] },
        { "sqrtf4fast", sqrtf4fast, msys_ref_a1_one[15] },
        { "tanf4fast", tanf4fast, msys_ref_a1_one[16] },
    };
    for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++) {
        r = one[i].fn(v);
        store_ref(one[i].ref, r);
    }
    /* two-argument fast forms */
    struct { const char *name; vector float (*fn)(vector float, vector float);
             vector float *ref; } two[] = {
        { "atan2f4fast", atan2f4fast, msys_ref_a1_two[0] },
        { "divf4fast", divf4fast, msys_ref_a1_two[1] },
        { "powf4fast", powf4fast, msys_ref_a1_two[2] },
    };
    for (unsigned i = 0; i < sizeof two / sizeof two[0]; i++) {
        r = two[i].fn(a, b);
        store_ref(two[i].ref, r);
    }
    /* three-argument void fast form */
    {
        vector float s, c;
        sincosf4fast(v, &s, &c);
        store_ref(msys_ref_a1_sin, s);
        store_ref(msys_ref_a1_cos, c);
    }
}

/* ---- A1b: underscore twins of the fast forms ----
 * The archive's out-of-line wrappers over the A1 inlines.  Checked bit-exact
 * against the A1 inline result (the twin must be identical to what it wraps). */
static void check_a1b(void)
{
    const vector float v = msys_xv;
    const vector float a = msys_ya, b = msys_yb;
    vector float r;
    struct { const char *name; vector float (*fn)(vector float);
             const vector float *ref; } one[] = {
        { "_acosf4fast", _acosf4fast, msys_ref_a1_one[0] },
        { "_asinf4fast", _asinf4fast, msys_ref_a1_one[1] },
        { "_atanf4fast", _atanf4fast, msys_ref_a1_one[2] },
        { "_cbrtf4fast", _cbrtf4fast, msys_ref_a1_one[3] },
        { "_cosf4fast", _cosf4fast, msys_ref_a1_one[4] },
        { "_exp2f4fast", _exp2f4fast, msys_ref_a1_one[5] },
        { "_expf4fast", _expf4fast, msys_ref_a1_one[6] },
        { "_expm1f4fast", _expm1f4fast, msys_ref_a1_one[7] },
        { "_log10f4fast", _log10f4fast, msys_ref_a1_one[8] },
        { "_log1pf4fast", _log1pf4fast, msys_ref_a1_one[9] },
        { "_log2f4fast", _log2f4fast, msys_ref_a1_one[10] },
        { "_logf4fast", _logf4fast, msys_ref_a1_one[11] },
        { "_recipf4fast", _recipf4fast, msys_ref_a1_one[12] },
        { "_rsqrtf4fast", _rsqrtf4fast, msys_ref_a1_one[13] },
        { "_sinf4fast", _sinf4fast, msys_ref_a1_one[14] },
        { "_sqrtf4fast", _sqrtf4fast, msys_ref_a1_one[15] },
        { "_tanf4fast", _tanf4fast, msys_ref_a1_one[16] },
    };
    for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++) {
        r = one[i].fn(v);
        for (int l = 0; l < 4; l++) {
            msys_checks++;
            if (((uint32_t *)&r)[l] != ((const uint32_t *)one[i].ref)[l]) {
                msys_failures++;
                printf("A1b %s lane %d: got %08x want %08x\n",
                       one[i].name, l, ((uint32_t *)&r)[l], ((const uint32_t *)one[i].ref)[l]);
            }
        }
    }
    /* two-argument */
    struct { const char *name; vector float (*fn)(vector float, vector float);
             const vector float *ref; } two[] = {
        { "_atan2f4fast", _atan2f4fast, msys_ref_a1_two[0] },
        { "_divf4fast", _divf4fast, msys_ref_a1_two[1] },
        { "_powf4fast", _powf4fast, msys_ref_a1_two[2] },
    };
    for (unsigned i = 0; i < sizeof two / sizeof two[0]; i++) {
        r = two[i].fn(a, b);
        for (int l = 0; l < 4; l++) {
            msys_checks++;
            if (((uint32_t *)&r)[l] != ((const uint32_t *)two[i].ref)[l]) {
                msys_failures++;
                printf("A1b %s lane %d: got %08x want %08x\n",
                       two[i].name, l, ((uint32_t *)&r)[l], ((const uint32_t *)two[i].ref)[l]);
            }
        }
    }
    /* three-argument void fast form */
    {
        vector float s, c;
        _sincosf4fast(v, &s, &c);
        for (int l = 0; l < 4; l++) {
            msys_checks += 2;
            if (((uint32_t *)&s)[l] != ((const uint32_t *)msys_ref_a1_sin)[l]) {
                msys_failures++; printf("A1b _sincosf4fast sin lane %d\n", l);
            }
            if (((uint32_t *)&c)[l] != ((const uint32_t *)msys_ref_a1_cos)[l]) {
                msys_failures++; printf("A1b _sincosf4fast cos lane %d\n", l);
            }
        }
    }
}

/* ---- A2: underscore accurate vector twins, bit-exact with the API they wrap ----
 * The archive's out-of-line definitions.  Checked bit-exact against the
 * un-underscored accurate API each twin wraps (the <simdmath.h> inline), and
 * the reference values are stored in msys_ref_a2_* for extern_a1a2.c. */
static void check_a2(void)
{
    const vector float v = msys_xv;
    const vector float a = msys_ya, b = msys_yb;
    vector float r, want;
    struct { const char *name; vector float (*fn)(vector float);
             vector float (*ref)(vector float); vector float *store; } one[] = {
        { "_acosf4", _acosf4, acosf4, msys_ref_a2_one[0] },
        { "_asinf4", _asinf4, asinf4, msys_ref_a2_one[1] },
        { "_atanf4", _atanf4, atanf4, msys_ref_a2_one[2] },
        { "_cbrtf4", _cbrtf4, cbrtf4, msys_ref_a2_one[3] },
        { "_ceilf4", _ceilf4, ceilf4, msys_ref_a2_one[4] },
        { "_cosf4", _cosf4, cosf4, msys_ref_a2_one[5] },
        { "_exp2f4", _exp2f4, exp2f4, msys_ref_a2_one[6] },
        { "_expf4", _expf4, expf4, msys_ref_a2_one[7] },
        { "_expm1f4", _expm1f4, expm1f4, msys_ref_a2_one[8] },
        { "_fabsf4", _fabsf4, fabsf4, msys_ref_a2_one[9] },
        { "_floorf4", _floorf4, floorf4, msys_ref_a2_one[10] },
        { "_log10f4", _log10f4, log10f4, msys_ref_a2_one[11] },
        { "_log1pf4", _log1pf4, log1pf4, msys_ref_a2_one[12] },
        { "_log2f4", _log2f4, log2f4, msys_ref_a2_one[13] },
        { "_logbf4", _logbf4, logbf4, msys_ref_a2_one[14] },
        { "_logf4", _logf4, logf4, msys_ref_a2_one[15] },
        { "_negatef4", _negatef4, negatef4, msys_ref_a2_one[16] },
        { "_recipf4", _recipf4, recipf4, msys_ref_a2_one[17] },
        { "_rsqrtf4", _rsqrtf4, rsqrtf4, msys_ref_a2_one[18] },
        { "_sinf4", _sinf4, sinf4, msys_ref_a2_one[19] },
        { "_sqrtf4", _sqrtf4, sqrtf4, msys_ref_a2_one[20] },
        { "_tanf4", _tanf4, tanf4, msys_ref_a2_one[21] },
        { "_truncf4", _truncf4, truncf4, msys_ref_a2_one[22] },
    };
    for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++) {
        r = one[i].fn(v);
        want = one[i].ref(v);
        store_ref(one[i].store, r);
        for (int l = 0; l < 4; l++) {
            msys_checks++;
            if (((uint32_t *)&r)[l] != ((const uint32_t *)&want)[l]) {
                msys_failures++;
                printf("A2 %s lane %d: got %08x want %08x\n", one[i].name, l,
                       ((uint32_t *)&r)[l], ((const uint32_t *)&want)[l]);
            }
        }
    }
    /* two-argument accurate twins */
    struct { const char *name; vector float (*fn)(vector float, vector float);
             vector float (*ref)(vector float, vector float); vector float *store; } two[] = {
        { "_atan2f4", _atan2f4, atan2f4, msys_ref_a2_two[0] },
        { "_copysignf4", _copysignf4, copysignf4, msys_ref_a2_two[1] },
        { "_divf4", _divf4, divf4, msys_ref_a2_two[2] },
        { "_fdimf4", _fdimf4, fdimf4, msys_ref_a2_two[3] },
        { "_fmaxf4", _fmaxf4, fmaxf4, msys_ref_a2_two[4] },
        { "_fminf4", _fminf4, fminf4, msys_ref_a2_two[5] },
        { "_fmodf4", _fmodf4, fmodf4, msys_ref_a2_two[6] },
        { "_hypotf4", _hypotf4, hypotf4, msys_ref_a2_two[7] },
        { "_powf4", _powf4, powf4, msys_ref_a2_two[8] },
        { "_remainderf4", _remainderf4, remainderf4, msys_ref_a2_two[9] },
    };
    for (unsigned i = 0; i < sizeof two / sizeof two[0]; i++) {
        r = two[i].fn(a, b);
        want = two[i].ref(a, b);
        store_ref(two[i].store, r);
        for (int l = 0; l < 4; l++) {
            msys_checks++;
            if (((uint32_t *)&r)[l] != ((const uint32_t *)&want)[l]) {
                msys_failures++;
                printf("A2 %s lane %d: got %08x want %08x\n", two[i].name, l,
                       ((uint32_t *)&r)[l], ((const uint32_t *)&want)[l]);
            }
        }
    }
    /* three-argument: the SAME operand expression the extern TU uses, so the
     * extern call and this reference agree. */
    {
        r = _fmaf4(a, b, v);
        want = fmaf4(a, b, v);
        store_ref(msys_ref_a2_fma, r);
        for (int l = 0; l < 4; l++) {
            msys_checks++;
            if (((uint32_t *)&r)[l] != ((const uint32_t *)&want)[l]) {
                msys_failures++; printf("A2 _fmaf4 lane %d\n", l);
            }
        }
    }
    /* output-pointer forms.  modff4/_modff4 return the FRACTION and store the
     * INTEGRAL part through the pointer; the reference is the API (modff4) and
     * the got is the archive's _modff4, compared bit-for-bit on both the return
     * value and the stored integral part. */
    {
        vector signed int e_got = {0}, e_want = {0};
        vector float ip_got = {0}, ip_want = {0};
        vector float frac_got, frac_want;
        vector float m = _frexpf4(v, &e_got);
        vector float rf = frexpf4(v, &e_want);
        frac_got = _modff4(v, &ip_got);
        frac_want = modff4(v, &ip_want);
        store_ref(msys_ref_a2_frexp_m, m);
        store_ref(msys_ref_a2_modf_frac, frac_got);
        store_ref(msys_ref_a2_modf_iptr, ip_got);
        for (int l = 0; l < 4; l++) {
            ((int *)msys_ref_a2_frexp_e)[l] = ((int *)&e_got)[l];
            msys_checks++;
            if (((uint32_t *)&m)[l] != ((const uint32_t *)&rf)[l]) {
                msys_failures++; printf("A2 _frexpf4 lane %d\n", l);
            }
        }
        for (int l = 0; l < 4; l++) {
            msys_checks += 2;
            if (((uint32_t *)&frac_got)[l] != ((const uint32_t *)&frac_want)[l]) {
                msys_failures++; printf("A2 _modff4 frac lane %d\n", l);
            }
            if (((uint32_t *)&ip_got)[l] != ((const uint32_t *)&ip_want)[l]) {
                msys_failures++; printf("A2 _modff4 iptr lane %d\n", l);
            }
        }
    }
    /* vector-signed-int second argument */
    {
        const vector signed int e = msys_ei;
        r = _ldexpf4(v, e);
        vector float w = ldexpf4(v, e);
        store_ref(msys_ref_a2_ldexp, r);
        for (int l = 0; l < 4; l++) {
            msys_checks++;
            if (((uint32_t *)&r)[l] != ((const uint32_t *)&w)[l]) {
                msys_failures++; printf("A2 _ldexpf4 lane %d\n", l);
            }
        }
    }
    /* void three-output */
    {
        vector float s, c2, sw, cw;
        _sincosf4(v, &s, &c2);
        sincosf4(v, &sw, &cw);
        store_ref(msys_ref_a2_sincos_sin, s);
        store_ref(msys_ref_a2_sincos_cos, c2);
        for (int l = 0; l < 4; l++) {
            msys_checks += 2;
            if (((uint32_t *)&s)[l] != ((const uint32_t *)&sw)[l]) {
                msys_failures++; printf("A2 _sincosf4 sin lane %d\n", l);
            }
            if (((uint32_t *)&c2)[l] != ((const uint32_t *)&cw)[l]) {
                msys_failures++; printf("A2 _sincosf4 cos lane %d\n", l);
            }
        }
    }
    /* _ilogbf4 returns vector signed int */
    {
        vector signed int gi = _ilogbf4(v);
        vector signed int wi = ilogbf4(v);
        for (int l = 0; l < 4; l++) {
            ((int *)msys_ref_a2_ilogb)[l] = ((int *)&gi)[l];
            msys_checks++;
            if (((int *)&gi)[l] != ((int *)&wi)[l]) {
                msys_failures++; printf("A2 _ilogbf4 lane %d\n", l);
            }
        }
    }
}

/* ---- A3: underscore scalar fast forms, bit-exact with the API they wrap ---- */
static void check_a3(void)
{
    struct { const char *name; float (*fn)(float); float (*ref)(float); } one[] = {
        { "_f_ceilf", _f_ceilf, ceilf }, { "_f_cosf", _f_cosf, cosf },
        { "_f_exp2f", _f_exp2f, exp2f }, { "_f_expf", _f_expf, expf },
        { "_f_floorf", _f_floorf, floorf }, { "_f_log10f", _f_log10f, log10f },
        { "_f_log2f", _f_log2f, log2f }, { "_f_logf", _f_logf, logf },
        { "_f_sinf", _f_sinf, sinf }, { "_f_sqrtf", _f_sqrtf, sqrtf },
        { "_f_nearbyintf", _f_nearbyintf, nearbyintf }, { "_f_rintf", _f_rintf, rintf },
    };
    float xs[] = { 0.25f, 0.5f, -0.5f, 0.75f, 1.5f, -1.5f };
    for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++) {
        for (unsigned k = 0; k < sizeof xs / sizeof xs[0]; k++) {
            float got = one[i].fn(xs[k]);
            float want = one[i].ref(xs[k]);
            msys_checks++;
            /* bit-exact: the fast form only promises at most reduced accuracy,
             * and our wrapper returns the accurate result, so these must match
             * the API bit for bit. */
            if (memcmp(&got, &want, sizeof got) != 0) {
                msys_failures++;
                printf("A3 %s(%g): got %g want %g\n", one[i].name, xs[k], got, want);
            }
        }
    }
    struct { const char *name; float (*fn)(float, float); float (*ref)(float, float); } two[] = {
        { "_f_copysignf", _f_copysignf, copysignf }, { "_f_fdimf", _f_fdimf, fdimf },
        { "_f_fmaxf", _f_fmaxf, fmaxf }, { "_f_fminf", _f_fminf, fminf },
        { "_f_fmodf", _f_fmodf, fmodf }, { "_f_hypotf", _f_hypotf, hypotf },
    };
    for (unsigned i = 0; i < sizeof two / sizeof two[0]; i++) {
        for (unsigned k = 0; k < sizeof xs / sizeof xs[0]; k++) {
            float got = two[i].fn(xs[k], 0.5f);
            float want = two[i].ref(xs[k], 0.5f);
            msys_checks++;
            if (memcmp(&got, &want, sizeof got) != 0) {
                msys_failures++;
                printf("A3 %s(%g,0.5): got %g want %g\n", two[i].name, xs[k], got, want);
            }
        }
    }
    /* three-argument */
    for (unsigned k = 0; k < sizeof xs / sizeof xs[0]; k++) {
        float got = _f_fmaf(xs[k], 0.5f, 0.25f);
        float want = fmaf(xs[k], 0.5f, 0.25f);
        msys_checks++;
        if (memcmp(&got, &want, sizeof got) != 0) {
            msys_failures++;
            printf("A3 _f_fmaf(%g): got %g want %g\n", xs[k], got, want);
        }
    }
    /* integer-returning */
    {
        long long g1 = _f_llrintf(1.5f), w1 = llrintf(1.5f);
        long int g2 = _f_lrintf(-1.5f), w2 = lrintf(-1.5f);
        msys_checks += 2;
        if (!near_i(g1, w1)) { msys_failures++; printf("A3 _f_llrintf\n"); }
        if (!near_i(g2, w2)) { msys_failures++; printf("A3 _f_lrintf\n"); }
    }
}

/* Fill the A1b/A3 reference arrays that extern_a1a2.c compares against, by
 * computing the inline / API result here (this TU has <simdmath.h>). */
static void fill_refs(void)
{
    check_a1();   /* stores msys_ref_a1_* */
    check_a2();   /* stores msys_ref_a2_* and checks A2 bit-exact */
}

int main(void)
{
    printf("hello-ppu-libm-sysnames: system libm export names via libm_stub\n");
    fill_refs();
    check_a1b();
    check_a3();
    extern_a1a2_check();
    extern_g4_check();
    printf("A1 fast vector (un-underscored): %d refs computed\n", 17 * 4 + 3 * 4 + 8);
    printf("A1b fast vector (underscore):    checked bit-exact vs A1 inline\n");
    printf("A2 accurate vector (underscore): checked bit-exact vs the API\n");
    printf("A3 scalar fast (underscore):     checked bit-exact vs the API\n");
    printf("G4 scalar fast (no underscore):  checked bit-exact vs the API\n");
    printf("extern A1+A2 (60 names):         checked bit-exact vs the inline\n");
    if (msys_failures)
        printf("LIBMSYS_FAIL (%d of %d checks)\n", msys_failures, msys_checks);
    else
        printf("LIBMSYS_OK (%d checks)\n", msys_checks);
    return msys_failures != 0;
}
