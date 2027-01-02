/*
 * hello-ppu-libm-sysnames - extern-declared A1 + A2 (the system-library view).
 *
 * This translation unit deliberately does NOT include <simdmath.h> or
 * <libm_sysnames.h>.  It declares the 60 vector float4 names it uses as plain
 * `extern` functions — exactly the way code written against the system C maths
 * library (sys_libm) sees them — so every call is a real external reference the
 * linker must resolve from libm_sysnames.a (pulled in by libm_stub.a's
 * GROUP(-lm_sysnames -lm)).
 *
 * Why this file exists: the un-underscored fast forms (A1: acosf4fast …) and
 * the underscore accurate twins (A2: _acosf4 …) are `static inline` in
 * <simdmath.h> / its <simdmath/_name.h> per-name headers.  A TU that includes
 * <simdmath.h> and calls one of those names gets the header's inline (internal
 * linkage, C11 6.2.2p5), never the archive — which is why an nm -u of a
 * simdmath-including main.o shows zero of those 60.  Only a TU that declares the
 * names `extern` itself — like this one — forces the external symbol, which is
 * what proves the archive actually provides them.
 *
 * What is checked (F2): every one of the 60 names is called through its extern
 * symbol and the result is compared, lane for lane and bit for bit, against the
 * value the SAME expression produces through the <simdmath.h> static inline.
 * Those reference values are computed in main.c (which does include
 * <simdmath.h>) and exported through internal.h; the archive's bodies ARE those
 * inlines, so the two must agree exactly.  A mismatch is a real failure, not a
 * tautology: the extern call resolves to the archive member, the reference to
 * the header inline, and they are different code paths that must produce
 * identical bits.
 *
 * Clean room: declarations only; the bodies live in the archive.
 */
#include <stdio.h>

#include <altivec.h>
#include "internal.h"

/* The 60 names, declared extern exactly as the system library exports them.
 * No <simdmath.h>, no <libm_sysnames.h>: these are the real external symbols
 * the archive must provide. */

/* ---- A1: vector float4 fast forms, un-underscored (21) ---- */
vector float acosf4fast(vector float x);
vector float asinf4fast(vector float x);
vector float atan2f4fast(vector float y, vector float x);
vector float atanf4fast(vector float x);
vector float cbrtf4fast(vector float x);
vector float cosf4fast(vector float x);
vector float divf4fast(vector float n, vector float d);
vector float exp2f4fast(vector float x);
vector float expf4fast(vector float x);
vector float expm1f4fast(vector float x);
vector float log10f4fast(vector float x);
vector float log1pf4fast(vector float x);
vector float log2f4fast(vector float x);
vector float logf4fast(vector float x);
vector float powf4fast(vector float x, vector float y);
vector float recipf4fast(vector float x);
vector float rsqrtf4fast(vector float x);
void sincosf4fast(vector float x, vector float *s, vector float *c);
vector float sinf4fast(vector float x);
vector float sqrtf4fast(vector float x);
vector float tanf4fast(vector float x);

/* ---- A2: accurate vector float4 forms, underscore (39) ---- */
vector float _acosf4(vector float x);
vector float _asinf4(vector float x);
vector float _atan2f4(vector float y, vector float x);
vector float _atanf4(vector float x);
vector float _cbrtf4(vector float x);
vector float _ceilf4(vector float x);
vector float _copysignf4(vector float x, vector float y);
vector float _cosf4(vector float x);
vector float _divf4(vector float x, vector float y);
vector float _exp2f4(vector float x);
vector float _expf4(vector float x);
vector float _expm1f4(vector float x);
vector float _fabsf4(vector float x);
vector float _fdimf4(vector float x, vector float y);
vector float _floorf4(vector float x);
vector float _fmaf4(vector float x, vector float y, vector float z);
vector float _fmaxf4(vector float x, vector float y);
vector float _fminf4(vector float x, vector float y);
vector float _fmodf4(vector float x, vector float y);
vector float _frexpf4(vector float x, vector signed int *e);
vector float _hypotf4(vector float x, vector float y);
vector signed int _ilogbf4(vector float x);
vector float _ldexpf4(vector float x, vector signed int e);
vector float _log10f4(vector float x);
vector float _log1pf4(vector float x);
vector float _log2f4(vector float x);
vector float _logbf4(vector float x);
vector float _logf4(vector float x);
vector float _modff4(vector float x, vector float *iptr);
vector float _negatef4(vector float x);
vector float _powf4(vector float x, vector float y);
vector float _recipf4(vector float x);
vector float _remainderf4(vector float x, vector float y);
vector float _rsqrtf4(vector float x);
void _sincosf4(vector float x, vector float *s, vector float *c);
vector float _sinf4(vector float x);
vector float _sqrtf4(vector float x);
vector float _tanf4(vector float x);
vector float _truncf4(vector float x);

/* Bit-exact lane compare of an extern result against the inline reference that
 * main.c computed through the <simdmath.h> static inline. */
static void cmp_vector(const char *name, vector float got, const vector float *want)
{
    for (int l = 0; l < 4; l++) {
        msys_checks++;
        /* Bit-pattern compare, never float !=: a NaN result must match a NaN
         * reference lane even though NaN != NaN. */
        if (msys_lane(&got, l) != msys_lane(want, l)) {
            msys_failures++;
            printf("extern %s lane %d: got %08x want %08x\n",
                   name, l, msys_lane(&got, l), msys_lane(want, l));
        }
    }
}

static void cmp_int(const char *name, vector signed int got, const vector signed int *want)
{
    for (int l = 0; l < 4; l++) {
        msys_checks++;
        if ((int)msys_lane(&got, l) != (int)msys_lane(want, l)) {
            msys_failures++;
            printf("extern %s lane %d: got %d want %d\n",
                   name, l, (int)msys_lane(&got, l), (int)msys_lane(want, l));
        }
    }
}

void extern_a1a2_check(void)
{
    const vector float xv = msys_xv, ya = msys_ya, yb = msys_yb;
    const vector signed int ei = msys_ei;

    /* ---- A1: un-underscored fast forms, one-argument (17) ---- */
    {
        struct { const char *name; vector float (*fn)(vector float);
                 const vector float *ref; } one[] = {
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
        for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++)
            cmp_vector(one[i].name, one[i].fn(xv), one[i].ref);
    }
    /* A1 two-argument fast forms (3) */
    {
        struct { const char *name; vector float (*fn)(vector float, vector float);
                 const vector float *ref; } two[] = {
            { "atan2f4fast", atan2f4fast, msys_ref_a1_two[0] },
            { "divf4fast", divf4fast, msys_ref_a1_two[1] },
            { "powf4fast", powf4fast, msys_ref_a1_two[2] },
        };
        for (unsigned i = 0; i < sizeof two / sizeof two[0]; i++)
            cmp_vector(two[i].name, two[i].fn(ya, yb), two[i].ref);
    }
    /* A1 void three-output fast form */
    {
        vector float s1, c1;
        sincosf4fast(xv, &s1, &c1);
        cmp_vector("sincosf4fast(sin)", s1, msys_ref_a1_sin);
        cmp_vector("sincosf4fast(cos)", c1, msys_ref_a1_cos);
    }

    /* ---- A2: underscore accurate twins, one-argument (23) ---- */
    {
        struct { const char *name; vector float (*fn)(vector float);
                 const vector float *ref; } one[] = {
            { "_acosf4", _acosf4, msys_ref_a2_one[0] },
            { "_asinf4", _asinf4, msys_ref_a2_one[1] },
            { "_atanf4", _atanf4, msys_ref_a2_one[2] },
            { "_cbrtf4", _cbrtf4, msys_ref_a2_one[3] },
            { "_ceilf4", _ceilf4, msys_ref_a2_one[4] },
            { "_cosf4", _cosf4, msys_ref_a2_one[5] },
            { "_exp2f4", _exp2f4, msys_ref_a2_one[6] },
            { "_expf4", _expf4, msys_ref_a2_one[7] },
            { "_expm1f4", _expm1f4, msys_ref_a2_one[8] },
            { "_fabsf4", _fabsf4, msys_ref_a2_one[9] },
            { "_floorf4", _floorf4, msys_ref_a2_one[10] },
            { "_log10f4", _log10f4, msys_ref_a2_one[11] },
            { "_log1pf4", _log1pf4, msys_ref_a2_one[12] },
            { "_log2f4", _log2f4, msys_ref_a2_one[13] },
            { "_logbf4", _logbf4, msys_ref_a2_one[14] },
            { "_logf4", _logf4, msys_ref_a2_one[15] },
            { "_negatef4", _negatef4, msys_ref_a2_one[16] },
            { "_recipf4", _recipf4, msys_ref_a2_one[17] },
            { "_rsqrtf4", _rsqrtf4, msys_ref_a2_one[18] },
            { "_sinf4", _sinf4, msys_ref_a2_one[19] },
            { "_sqrtf4", _sqrtf4, msys_ref_a2_one[20] },
            { "_tanf4", _tanf4, msys_ref_a2_one[21] },
            { "_truncf4", _truncf4, msys_ref_a2_one[22] },
        };
        for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++)
            cmp_vector(one[i].name, one[i].fn(xv), one[i].ref);
    }
    /* A2 two-argument accurate twins (10) */
    {
        struct { const char *name; vector float (*fn)(vector float, vector float);
                 const vector float *ref; } two[] = {
            { "_atan2f4", _atan2f4, msys_ref_a2_two[0] },
            { "_copysignf4", _copysignf4, msys_ref_a2_two[1] },
            { "_divf4", _divf4, msys_ref_a2_two[2] },
            { "_fdimf4", _fdimf4, msys_ref_a2_two[3] },
            { "_fmaxf4", _fmaxf4, msys_ref_a2_two[4] },
            { "_fminf4", _fminf4, msys_ref_a2_two[5] },
            { "_fmodf4", _fmodf4, msys_ref_a2_two[6] },
            { "_hypotf4", _hypotf4, msys_ref_a2_two[7] },
            { "_powf4", _powf4, msys_ref_a2_two[8] },
            { "_remainderf4", _remainderf4, msys_ref_a2_two[9] },
        };
        for (unsigned i = 0; i < sizeof two / sizeof two[0]; i++)
            cmp_vector(two[i].name, two[i].fn(ya, yb), two[i].ref);
    }
    /* A2 three-argument */
    cmp_vector("_fmaf4", _fmaf4(ya, yb, xv), msys_ref_a2_fma);
    /* A2 output-pointer forms */
    {
        vector signed int e1 = {0};
        vector float m1 = _frexpf4(xv, &e1);
        cmp_vector("_frexpf4(mantissa)", m1, msys_ref_a2_frexp_m);
        cmp_int("_frexpf4(exponent)", e1, msys_ref_a2_frexp_e);
        vector float fr1, ip1 = {0};
        fr1 = _modff4(xv, &ip1);
        cmp_vector("_modff4(frac)", fr1, msys_ref_a2_modf_frac);
        cmp_vector("_modff4(iptr)", ip1, msys_ref_a2_modf_iptr);
    }
    /* A2 vector-signed-int second argument */
    cmp_vector("_ldexpf4", _ldexpf4(xv, ei), msys_ref_a2_ldexp);
    /* A2 void three-output */
    {
        vector float s1, c1;
        _sincosf4(xv, &s1, &c1);
        cmp_vector("_sincosf4(sin)", s1, msys_ref_a2_sincos_sin);
        cmp_vector("_sincosf4(cos)", c1, msys_ref_a2_sincos_cos);
    }
    /* A2 integer-returning */
    cmp_int("_ilogbf4", _ilogbf4(xv), msys_ref_a2_ilogb);
}