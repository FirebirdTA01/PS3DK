/*
 * Host unit test for samples/spu/hello-vectormath-bench/source/vmbench_judge.h.
 *
 * Verifies that every numeric judge and aggregation helper is NaN- and
 * Inf-sticky: first, middle, and last non-finite elements in either input
 * always fail, +-Inf (including equal infinities and finite overflow) always
 * fails, particle (6-array) and trig (sin/cos) aggregation never drops a
 * non-finite error, and finite controls pass/fail strictly against tolerance.
 */
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "vmbench_judge.h"

static int g_fails = 0;

static void check(int cond, const char *label)
{
    if (!cond) {
        printf("FAIL: %s\n", label);
        ++g_fails;
    }
}

static void expect_nonfinite(VmBenchErr e, const char *label)
{
    check(e.non_finite != 0, label);
    check(!isfinite(e.max_err), label);
    check(vmbench_err_pass(e, 1e30f) == 0, label);
    check(vmbench_err_pass(e, (float)INFINITY) == 0, label);
}

static void expect_finite_pass(VmBenchErr e, float tol, const char *label)
{
    check(e.non_finite == 0, label);
    check(isfinite(e.max_err), label);
    check(vmbench_err_pass(e, tol) == 1, label);
}

static void expect_finite_fail(VmBenchErr e, float tol, const char *label)
{
    check(e.non_finite == 0, label);
    check(isfinite(e.max_err), label);
    check(vmbench_err_pass(e, tol) == 0, label);
}

static void test_max_abs_diff(void)
{
    const float nan_v  = (float)NAN;
    const float pinf_v = (float)INFINITY;
    const float ninf_v = -(float)INFINITY;
    const float nonfin[3] = { nan_v, pinf_v, ninf_v };
    const int   positions[3] = { 0, 3, 7 };

    /* Finite controls */
    {
        float a[8] = { 0.0f, 1.0f, -2.5f, 3.25f, 4.0f, -5.0f, 6.0f, 7.0f };
        float b[8] = { 0.0f, 1.0f, -2.5f, 3.25f, 4.0f, -5.0f, 6.0f, 7.0f };
        VmBenchErr e = vmbench_max_abs_diff(a, b, 8);
        expect_finite_pass(e, 0.0f, "max_abs_diff exact zero");
        check(e.max_err == 0.0f, "max_abs_diff exact zero value");

        b[5] = -5.0f + 5e-5f;
        e = vmbench_max_abs_diff(a, b, 8);
        expect_finite_pass(e, 1e-4f, "max_abs_diff finite within tol");
        expect_finite_fail(e, 1e-5f, "max_abs_diff finite exceeds tol");
    }

    /* Classic regression: {NaN, 0} vs {0, 0} and {0, 0} vs {NaN, 0} */
    {
        float a[2] = { nan_v, 0.0f };
        float b[2] = { 0.0f,  0.0f };
        expect_nonfinite(vmbench_max_abs_diff(a, b, 2), "max_abs_diff {NaN,0} vs {0,0}");
        expect_nonfinite(vmbench_max_abs_diff(b, a, 2), "max_abs_diff {0,0} vs {NaN,0}");
    }

    /* First / middle / last NaN, +Inf, -Inf in either input */
    for (int k = 0; k < 3; ++k) {
        for (int p = 0; p < 3; ++p) {
            float a[8], b[8];
            for (int i = 0; i < 8; ++i) { a[i] = (float)i; b[i] = (float)i; }
            a[positions[p]] = nonfin[k];
            expect_nonfinite(vmbench_max_abs_diff(a, b, 8), "max_abs_diff non-finite in a");

            a[positions[p]] = (float)positions[p];
            b[positions[p]] = nonfin[k];
            expect_nonfinite(vmbench_max_abs_diff(a, b, 8), "max_abs_diff non-finite in b");

            a[positions[p]] = nonfin[k];
            expect_nonfinite(vmbench_max_abs_diff(a, b, 8), "max_abs_diff non-finite in both");
        }
    }

    /* Finite inputs whose difference overflows to +Inf */
    {
        float a[2] = { FLT_MAX, 0.0f };
        float b[2] = { -FLT_MAX, 0.0f };
        expect_nonfinite(vmbench_max_abs_diff(a, b, 2), "max_abs_diff overflow to +Inf");
    }
}

static void test_max_abs_diff_vec3(void)
{
    const float nan_v  = (float)NAN;
    const float pinf_v = (float)INFINITY;
    const float ninf_v = -(float)INFINITY;
    const float nonfin[3] = { nan_v, pinf_v, ninf_v };
    const int   positions[3] = { 0, 2, 4 };

    /* Finite control: padding lane 3 may hold NaN/Inf without tainting x,y,z */
    {
        float a[5 * 4], b[5 * 4];
        for (int i = 0; i < 5; ++i) {
            a[i * 4 + 0] = (float)i;       b[i * 4 + 0] = (float)i + 1e-6f;
            a[i * 4 + 1] = -(float)i;      b[i * 4 + 1] = -(float)i;
            a[i * 4 + 2] = 0.5f * (float)i; b[i * 4 + 2] = 0.5f * (float)i;
            a[i * 4 + 3] = nan_v;          b[i * 4 + 3] = pinf_v;
        }
        VmBenchErr e = vmbench_max_abs_diff_vec3(a, b, 5);
        expect_finite_pass(e, 2e-5f, "vec3 finite control with non-finite pad lane");
        b[2 * 4 + 1] += 1e-3f;
        e = vmbench_max_abs_diff_vec3(a, b, 5);
        expect_finite_fail(e, 2e-5f, "vec3 finite exceeds tol");
    }

    /* NaN / +Inf / -Inf in x, y, z at first, middle, last in either input */
    for (int k = 0; k < 3; ++k) {
        for (int p = 0; p < 3; ++p) {
            for (int c = 0; c < 3; ++c) {
                float a[5 * 4], b[5 * 4];
                memset(a, 0, sizeof(a));
                memset(b, 0, sizeof(b));
                a[positions[p] * 4 + c] = nonfin[k];
                expect_nonfinite(vmbench_max_abs_diff_vec3(a, b, 5), "vec3 non-finite in a");
                a[positions[p] * 4 + c] = 0.0f;
                b[positions[p] * 4 + c] = nonfin[k];
                expect_nonfinite(vmbench_max_abs_diff_vec3(a, b, 5), "vec3 non-finite in b");
            }
        }
    }
}

static void test_particle_aggregation(void)
{
    const float nan_v  = (float)NAN;
    const float pinf_v = (float)INFINITY;
    const float ninf_v = -(float)INFINITY;
    const float nonfin[3] = { nan_v, pinf_v, ninf_v };
    const int   positions[3] = { 0, 2, 4 };

    float ref[6][5], got[6][5];
    for (int a = 0; a < 6; ++a) {
        for (int i = 0; i < 5; ++i) {
            ref[a][i] = (float)(a * 10 + i);
            got[a][i] = ref[a][i];
        }
    }

    /* Finite controls */
    got[4][2] += 1e-4f;
    VmBenchErr e = vmbench_particle_err(
        ref[0], ref[1], ref[2], ref[3], ref[4], ref[5],
        got[0], got[1], got[2], got[3], got[4], got[5], 5);
    expect_finite_pass(e, 5e-4f, "particle finite pass");
    expect_finite_fail(e, 5e-5f, "particle finite fail");
    got[4][2] = ref[4][2];

    /* Non-finite in each of the 6 arrays (px..vz) at first/middle/last in ref or got */
    for (int a = 0; a < 6; ++a) {
        for (int k = 0; k < 3; ++k) {
            for (int p = 0; p < 3; ++p) {
                float saved = got[a][positions[p]];
                got[a][positions[p]] = nonfin[k];
                e = vmbench_particle_err(
                    ref[0], ref[1], ref[2], ref[3], ref[4], ref[5],
                    got[0], got[1], got[2], got[3], got[4], got[5], 5);
                expect_nonfinite(e, "particle non-finite in got");
                got[a][positions[p]] = saved;

                saved = ref[a][positions[p]];
                ref[a][positions[p]] = nonfin[k];
                e = vmbench_particle_err(
                    ref[0], ref[1], ref[2], ref[3], ref[4], ref[5],
                    got[0], got[1], got[2], got[3], got[4], got[5], 5);
                expect_nonfinite(e, "particle non-finite in ref");
                ref[a][positions[p]] = saved;
            }
        }
    }
}

static void test_trig_aggregation(void)
{
    const float nan_v  = (float)NAN;
    const float pinf_v = (float)INFINITY;
    const float ninf_v = -(float)INFINITY;
    const float nonfin[3] = { nan_v, pinf_v, ninf_v };
    const int   positions[3] = { 0, 2, 4 };

    float rs[5] = { 0.0f, 0.2f, 0.4f, 0.6f, 0.7f };
    float rc[5] = { 1.0f, 0.98f, 0.92f, 0.8f, 0.71f };
    float gs[5], gc[5];
    memcpy(gs, rs, sizeof(rs));
    memcpy(gc, rc, sizeof(rc));

    /* Finite controls */
    gs[1] += 1e-6f;
    gc[3] += 1.5e-6f;
    VmBenchErr e = vmbench_trig_err(rs, rc, gs, gc, 5);
    expect_finite_pass(e, 2e-6f, "trig finite pass");
    expect_finite_fail(e, 1e-6f, "trig finite fail");
    memcpy(gs, rs, sizeof(rs));
    memcpy(gc, rc, sizeof(rc));

    /* Explicit regression: NaN in sin with finite cos (both 0 and nonzero err) */
    gs[0] = nan_v;
    expect_nonfinite(vmbench_trig_err(rs, rc, gs, gc, 5), "trig NaN in sin, zero cos err");
    gc[0] = rc[0] + 1e-7f;
    expect_nonfinite(vmbench_trig_err(rs, rc, gs, gc, 5), "trig NaN in sin, finite cos err");
    memcpy(gs, rs, sizeof(rs));
    memcpy(gc, rc, sizeof(rc));

    /* All combinations: NaN, +Inf, -Inf at first/middle/last in rs, rc, gs, gc */
    for (int k = 0; k < 3; ++k) {
        for (int p = 0; p < 3; ++p) {
            int idx = positions[p];
            float sv;

            sv = gs[idx]; gs[idx] = nonfin[k];
            expect_nonfinite(vmbench_trig_err(rs, rc, gs, gc, 5), "trig non-finite in got sin");
            gs[idx] = sv;

            sv = gc[idx]; gc[idx] = nonfin[k];
            expect_nonfinite(vmbench_trig_err(rs, rc, gs, gc, 5), "trig non-finite in got cos");
            gc[idx] = sv;

            sv = rs[idx]; rs[idx] = nonfin[k];
            expect_nonfinite(vmbench_trig_err(rs, rc, gs, gc, 5), "trig non-finite in ref sin");
            rs[idx] = sv;

            sv = rc[idx]; rc[idx] = nonfin[k];
            expect_nonfinite(vmbench_trig_err(rs, rc, gs, gc, 5), "trig non-finite in ref cos");
            rc[idx] = sv;
        }
    }
}

static void test_combine_and_pass(void)
{
    VmBenchErr ok_a = { 1e-5f, 0 };
    VmBenchErr ok_b = { 2e-5f, 0 };
    VmBenchErr nf   = vmbench_err_nonfinite();
    VmBenchErr raw_nan = { (float)NAN, 0 };
    VmBenchErr raw_inf = { (float)INFINITY, 0 };

    VmBenchErr c = vmbench_err_combine(ok_a, ok_b);
    expect_finite_pass(c, 2e-5f, "combine finite max");
    check(c.max_err == 2e-5f, "combine picks larger finite error");

    expect_nonfinite(vmbench_err_combine(nf, ok_a), "combine sticky left");
    expect_nonfinite(vmbench_err_combine(ok_a, nf), "combine sticky right");
    expect_nonfinite(vmbench_err_combine(raw_nan, ok_a), "combine raw NaN");
    expect_nonfinite(vmbench_err_combine(ok_a, raw_inf), "combine raw Inf");
    check(vmbench_err_pass(ok_a, (float)NAN) == 0, "pass rejects NaN tol");
    check(vmbench_err_pass(ok_a, (float)INFINITY) == 0, "pass rejects Inf tol");
}

int main(void)
{
    test_max_abs_diff();
    test_max_abs_diff_vec3();
    test_particle_aggregation();
    test_trig_aggregation();
    test_combine_and_pass();

    if (g_fails != 0) {
        printf("vectormath-bench-judge-test: FAIL (%d failures)\n", g_fails);
        return 1;
    }
    printf("vectormath-bench-judge-test: OK\n");
    return 0;
}
