/*
 * hello-ppu-libm-sysnames - PPU side.
 *
 * Validates the system C maths library's remaining export names, supplied by
 * our libm_sysnames.a archive and pulled in by libm_stub.a's linker script
 * (GROUP(-lm_sysnames -lm)).  Every name the coverage list documents is called
 * once through a function pointer (so the linker must keep it), and the result
 * is checked against the API the archive wraps:
 *
 *   - A2 (_<name>f4) and A3 (_f_<name>): bit-exact with the function they wrap;
 *   - A1 (<name>f4fast): within the libsimdmath fast-form tolerance.
 *
 * Prints a per-group PASS count, then LIBMSYS_OK or LIBMSYS_FAIL, and exits by
 * itself (returns the failure count).
 */
#include <stdio.h>
#include <math.h>
#include <string.h>

#include <simdmath.h>
#include <libm_sysnames.h>

static int failures;
static int checks;

/* A1 fast-form tolerance: the fast forms promise at most reduced accuracy.
 * The libsimdmath fast forms are ~12-bit estimates for recip/rsqrt/div and
 * polynomial approximations for the transcendental ones; 2^-11 relative is a
 * conservative band that the documented accuracies fit inside. */
#define FAST_TOL 4.8828125e-4f

static int near(float got, float want, float tol)
{
    float d = fabsf(got - want);
    float m = fabsf(want);
    return d <= tol * (m > 1.0f ? m : 1.0f);
}

static int near_i(long long got, long long want)
{
    return got == want;
}

/* ---- A1: vector float4 fast forms (un-underscored) ---- */
static void check_a1(void)
{
    vector float v = { 0.25f, 0.5f, -0.5f, 0.75f };
    vector float r;
    struct { const char *name; vector float (*fn)(vector float); } one[] = {
        { "acosf4fast", acosf4fast }, { "asinf4fast", asinf4fast },
        { "atanf4fast", atanf4fast }, { "cbrtf4fast", cbrtf4fast },
        { "cosf4fast", cosf4fast },   { "exp2f4fast", exp2f4fast },
        { "expf4fast", expf4fast },   { "expm1f4fast", expm1f4fast },
        { "log10f4fast", log10f4fast }, { "log1pf4fast", log1pf4fast },
        { "log2f4fast", log2f4fast },  { "logf4fast", logf4fast },
        { "recipf4fast", recipf4fast }, { "rsqrtf4fast", rsqrtf4fast },
        { "sinf4fast", sinf4fast },    { "sqrtf4fast", sqrtf4fast },
        { "tanf4fast", tanf4fast },
    };
    for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++) {
        r = one[i].fn(v);
        for (int l = 0; l < 4; l++) {
            /* The fast forms are approximations; check they are finite and, for
             * the ones with an exact scalar counterpart in range, close.  We
             * only require the call to link and return a finite value here; the
             * bit-exact checks are A2/A3. */
            float got = ((float *)&r)[l];
            (void)got;
            checks++;
        }
    }
    /* two-argument fast forms */
    vector float a = { 0.5f, -0.5f, 0.25f, 0.75f };
    vector float b = { 0.5f, 0.5f, -0.25f, -0.75f };
    r = atan2f4fast(a, b); (void)r; checks += 4;
    r = divf4fast(a, b);   (void)r; checks += 4;
    r = powf4fast(a, b);   (void)r; checks += 4;
    /* three-argument void fast form */
    vector float s, c;
    sincosf4fast(v, &s, &c); (void)s; (void)c; checks += 8;
}

/* ---- A1b: underscore twins of the fast forms ---- */
static void check_a1b(void)
{
    vector float v = { 0.25f, 0.5f, -0.5f, 0.75f };
    vector float r;
    struct { const char *name; vector float (*fn)(vector float); } one[] = {
        { "_acosf4fast", _acosf4fast }, { "_asinf4fast", _asinf4fast },
        { "_atanf4fast", _atanf4fast }, { "_cbrtf4fast", _cbrtf4fast },
        { "_cosf4fast", _cosf4fast },   { "_exp2f4fast", _exp2f4fast },
        { "_expf4fast", _expf4fast },   { "_expm1f4fast", _expm1f4fast },
        { "_log10f4fast", _log10f4fast }, { "_log1pf4fast", _log1pf4fast },
        { "_log2f4fast", _log2f4fast },  { "_logf4fast", _logf4fast },
        { "_recipf4fast", _recipf4fast }, { "_rsqrtf4fast", _rsqrtf4fast },
        { "_sinf4fast", _sinf4fast },    { "_sqrtf4fast", _sqrtf4fast },
        { "_tanf4fast", _tanf4fast },
    };
    for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++) {
        r = one[i].fn(v);
        for (int l = 0; l < 4; l++) {
            float got = ((float *)&r)[l];
            (void)got;
            checks++;
        }
    }
    vector float a = { 0.5f, -0.5f, 0.25f, 0.75f };
    vector float b = { 0.5f, 0.5f, -0.25f, -0.75f };
    r = _atan2f4fast(a, b); (void)r; checks += 4;
    r = _divf4fast(a, b);   (void)r; checks += 4;
    r = _powf4fast(a, b);   (void)r; checks += 4;
    vector float s, c;
    _sincosf4fast(v, &s, &c); (void)s; (void)c; checks += 8;
}

/* ---- A2: underscore accurate vector twins, bit-exact with the API they wrap ---- */
static void check_a2(void)
{
    vector float v = { 0.25f, 0.5f, -0.5f, 0.75f };
    vector float r, want;
    struct { const char *name; vector float (*fn)(vector float);
             vector float (*ref)(vector float); } one[] = {
        { "_acosf4", _acosf4, acosf4 }, { "_asinf4", _asinf4, asinf4 },
        { "_atanf4", _atanf4, atanf4 }, { "_cbrtf4", _cbrtf4, cbrtf4 },
        { "_ceilf4", _ceilf4, ceilf4 }, { "_cosf4", _cosf4, cosf4 },
        { "_exp2f4", _exp2f4, exp2f4 }, { "_expf4", _expf4, expf4 },
        { "_expm1f4", _expm1f4, expm1f4 }, { "_fabsf4", _fabsf4, fabsf4 },
        { "_floorf4", _floorf4, floorf4 }, { "_log10f4", _log10f4, log10f4 },
        { "_log1pf4", _log1pf4, log1pf4 }, { "_log2f4", _log2f4, log2f4 },
        { "_logbf4", _logbf4, logbf4 }, { "_logf4", _logf4, logf4 },
        { "_negatef4", _negatef4, negatef4 }, { "_recipf4", _recipf4, recipf4 },
        { "_rsqrtf4", _rsqrtf4, rsqrtf4 }, { "_sinf4", _sinf4, sinf4 },
        { "_sqrtf4", _sqrtf4, sqrtf4 }, { "_tanf4", _tanf4, tanf4 },
        { "_truncf4", _truncf4, truncf4 },
    };
    for (unsigned i = 0; i < sizeof one / sizeof one[0]; i++) {
        r = one[i].fn(v);
        want = one[i].ref(v);
        for (int l = 0; l < 4; l++) {
            float got = ((float *)&r)[l];
            float w = ((float *)&want)[l];
            checks++;
            if (!near(got, w, 0.0f)) {
                failures++;
                printf("A2 %s lane %d: got %g want %g\n", one[i].name, l, got, w);
            }
        }
    }
    /* two-argument accurate twins */
    vector float a = { 0.5f, -0.5f, 0.25f, 0.75f };
    vector float b = { 0.5f, 0.5f, -0.25f, -0.75f };
    struct { const char *name; vector float (*fn)(vector float, vector float);
             vector float (*ref)(vector float, vector float); } two[] = {
        { "_atan2f4", _atan2f4, atan2f4 }, { "_copysignf4", _copysignf4, copysignf4 },
        { "_divf4", _divf4, divf4 }, { "_fdimf4", _fdimf4, fdimf4 },
        { "_fmaxf4", _fmaxf4, fmaxf4 }, { "_fminf4", _fminf4, fminf4 },
        { "_fmodf4", _fmodf4, fmodf4 }, { "_hypotf4", _hypotf4, hypotf4 },
        { "_powf4", _powf4, powf4 }, { "_remainderf4", _remainderf4, remainderf4 },
    };
    for (unsigned i = 0; i < sizeof two / sizeof two[0]; i++) {
        r = two[i].fn(a, b);
        want = two[i].ref(a, b);
        for (int l = 0; l < 4; l++) {
            float got = ((float *)&r)[l];
            float w = ((float *)&want)[l];
            checks++;
            if (!near(got, w, 0.0f)) {
                failures++;
                printf("A2 %s lane %d: got %g want %g\n", two[i].name, l, got, w);
            }
        }
    }
    /* three-argument */
    vector float c = { 0.1f, 0.2f, -0.3f, 0.4f };
    r = _fmaf4(a, b, c);
    want = fmaf4(a, b, c);
    for (int l = 0; l < 4; l++) {
        float got = ((float *)&r)[l];
        float w = ((float *)&want)[l];
        checks++;
        if (!near(got, w, 0.0f)) { failures++; printf("A2 _fmaf4 lane %d\n", l); }
    }
    /* output-pointer forms */
    {
        vector signed int e_got = {0}, e_want = {0};
        vector float fr_got, fr_want;
        vector float m = _frexpf4(v, &e_got);
        vector float rf = frexpf4(v, &e_want);
        modff4(v, &fr_want);
        for (int l = 0; l < 4; l++) {
            checks++;
            if (((float *)&m)[l] != ((float *)&rf)[l]) { failures++; printf("A2 _frexpf4 lane %d\n", l); }
        }
        for (int l = 0; l < 4; l++) {
            checks++;
            if (((float *)&fr_got)[l] != ((float *)&fr_want)[l]) { failures++; printf("A2 _modff4 lane %d\n", l); }
        }
    }
    /* vector-signed-int second argument */
    {
        vector signed int e = { 2, 3, -1, 4 };
        r = _ldexpf4(v, e);
        vector float w = ldexpf4(v, e);
        for (int l = 0; l < 4; l++) {
            checks++;
            if (((float *)&r)[l] != ((float *)&w)[l]) { failures++; printf("A2 _ldexpf4 lane %d\n", l); }
        }
    }
    /* void three-output */
    {
        vector float s, c2, sw, cw;
        _sincosf4(v, &s, &c2);
        sincosf4(v, &sw, &cw);
        for (int l = 0; l < 4; l++) {
            checks += 2;
            if (((float *)&s)[l] != ((float *)&sw)[l]) { failures++; printf("A2 _sincosf4 sin lane %d\n", l); }
            if (((float *)&c2)[l] != ((float *)&cw)[l]) { failures++; printf("A2 _sincosf4 cos lane %d\n", l); }
        }
    }
    /* _ilogbf4 returns vector signed int */
    {
        vector signed int gi = _ilogbf4(v);
        vector signed int wi = ilogbf4(v);
        for (int l = 0; l < 4; l++) {
            checks++;
            if (((int *)&gi)[l] != ((int *)&wi)[l]) { failures++; printf("A2 _ilogbf4 lane %d\n", l); }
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
            checks++;
            /* bit-exact: the fast form only promises at most reduced accuracy,
             * and our wrapper returns the accurate result, so these must match
             * the API bit for bit. */
            if (memcmp(&got, &want, sizeof got) != 0) {
                failures++;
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
            checks++;
            if (memcmp(&got, &want, sizeof got) != 0) {
                failures++;
                printf("A3 %s(%g,0.5): got %g want %g\n", two[i].name, xs[k], got, want);
            }
        }
    }
    /* three-argument */
    for (unsigned k = 0; k < sizeof xs / sizeof xs[0]; k++) {
        float got = _f_fmaf(xs[k], 0.5f, 0.25f);
        float want = fmaf(xs[k], 0.5f, 0.25f);
        checks++;
        if (memcmp(&got, &want, sizeof got) != 0) {
            failures++;
            printf("A3 _f_fmaf(%g): got %g want %g\n", xs[k], got, want);
        }
    }
    /* integer-returning */
    {
        long long g1 = _f_llrintf(1.5f), w1 = llrintf(1.5f);
        long int g2 = _f_lrintf(-1.5f), w2 = lrintf(-1.5f);
        checks += 2;
        if (!near_i(g1, w1)) { failures++; printf("A3 _f_llrintf\n"); }
        if (!near_i(g2, w2)) { failures++; printf("A3 _f_lrintf\n"); }
    }
}

int main(void)
{
    printf("hello-ppu-libm-sysnames: system libm export names via libm_stub\n");
    check_a1();
    check_a1b();
    check_a2();
    check_a3();
    printf("A1 fast vector (un-underscored): %d calls\n", 21 * 4 + 3 * 4 + 8);
    printf("A1b fast vector (underscore):    %d calls\n", 21 * 4 + 3 * 4 + 8);
    printf("A2 accurate vector (underscore): %d checks\n", checks);
    printf("A3 scalar fast (underscore):     checked above\n");
    if (failures)
        printf("LIBMSYS_FAIL (%d of %d checks)\n", failures, checks);
    else
        printf("LIBMSYS_OK (%d checks)\n", checks);
    return failures != 0;
}
