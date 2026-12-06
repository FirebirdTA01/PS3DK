/*
 * vmbench_judge.h - NaN- and Inf-sticky numeric accuracy judges for
 * hello-vectormath-bench.
 *
 * Shared between the PS3 sample (PPU C++17) and the host unit test
 * (tests/sdk/vectormath-bench-judge-test.sh, C11).  Any non-finite input
 * (NaN, +Inf, -Inf) or non-finite difference immediately marks the result
 * as non-finite, and aggregation preserves that flag rather than letting
 * later finite values overwrite it.
 */
#ifndef VMBENCH_JUDGE_H
#define VMBENCH_JUDGE_H

#ifdef __cplusplus
#include <cmath>
#include <cstdint>
#else
#include <math.h>
#include <stdint.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VmBenchErr {
    float max_err;    /* max finite |a - b|, or NAN when non_finite != 0 */
    int   non_finite; /* sticky: non-zero if any input or difference was NaN / +-Inf */
} VmBenchErr;

static inline int vmbench_isfinite(float x)
{
#ifdef __cplusplus
    return std::isfinite(x) ? 1 : 0;
#else
    return isfinite(x) ? 1 : 0;
#endif
}

static inline float vmbench_fabsf(float x)
{
#ifdef __cplusplus
    return std::fabs(x);
#else
    return fabsf(x);
#endif
}

static inline VmBenchErr vmbench_err_zero(void)
{
    VmBenchErr e;
    e.max_err    = 0.0f;
    e.non_finite = 0;
    return e;
}

static inline VmBenchErr vmbench_err_nonfinite(void)
{
    VmBenchErr e;
    e.max_err    = (float)NAN;
    e.non_finite = 1;
    return e;
}

static inline VmBenchErr vmbench_err_from_count(int mismatches)
{
    VmBenchErr e;
    e.max_err    = (float)mismatches;
    e.non_finite = 0;
    return e;
}

static inline VmBenchErr vmbench_err_combine(VmBenchErr x, VmBenchErr y)
{
    if (x.non_finite || y.non_finite || !vmbench_isfinite(x.max_err) || !vmbench_isfinite(y.max_err))
        return vmbench_err_nonfinite();
    return (x.max_err >= y.max_err) ? x : y;
}

static inline int vmbench_err_pass(VmBenchErr e, float tol)
{
    if (e.non_finite || !vmbench_isfinite(e.max_err) || !vmbench_isfinite(tol))
        return 0;
    return (e.max_err <= tol) ? 1 : 0;
}

static inline VmBenchErr vmbench_max_abs_diff(const float *a, const float *b, int count)
{
    float mx = 0.0f;
    for (int i = 0; i < count; ++i) {
        if (!vmbench_isfinite(a[i]) || !vmbench_isfinite(b[i]))
            return vmbench_err_nonfinite();
        float d = vmbench_fabsf(a[i] - b[i]);
        if (!vmbench_isfinite(d))
            return vmbench_err_nonfinite();
        if (d > mx)
            mx = d;
    }
    VmBenchErr e;
    e.max_err    = mx;
    e.non_finite = 0;
    return e;
}

/* Vector3 elements are stored 16-byte padded (x, y, z, pad); check only x, y, z. */
static inline VmBenchErr vmbench_max_abs_diff_vec3(const float *a4, const float *b4, int n)
{
    float mx = 0.0f;
    for (int i = 0; i < n; ++i) {
        for (int c = 0; c < 3; ++c) {
            float va = a4[i * 4 + c];
            float vb = b4[i * 4 + c];
            if (!vmbench_isfinite(va) || !vmbench_isfinite(vb))
                return vmbench_err_nonfinite();
            float d = vmbench_fabsf(va - vb);
            if (!vmbench_isfinite(d))
                return vmbench_err_nonfinite();
            if (d > mx)
                mx = d;
        }
    }
    VmBenchErr e;
    e.max_err    = mx;
    e.non_finite = 0;
    return e;
}

static inline VmBenchErr vmbench_particle_err(
    const float *ref_px, const float *ref_py, const float *ref_pz,
    const float *ref_vx, const float *ref_vy, const float *ref_vz,
    const float *got_px, const float *got_py, const float *got_pz,
    const float *got_vx, const float *got_vy, const float *got_vz,
    int n)
{
    VmBenchErr e = vmbench_max_abs_diff(ref_px, got_px, n);
    e = vmbench_err_combine(e, vmbench_max_abs_diff(ref_py, got_py, n));
    e = vmbench_err_combine(e, vmbench_max_abs_diff(ref_pz, got_pz, n));
    e = vmbench_err_combine(e, vmbench_max_abs_diff(ref_vx, got_vx, n));
    e = vmbench_err_combine(e, vmbench_max_abs_diff(ref_vy, got_vy, n));
    e = vmbench_err_combine(e, vmbench_max_abs_diff(ref_vz, got_vz, n));
    return e;
}

static inline VmBenchErr vmbench_trig_err(
    const float *ref_s, const float *ref_c,
    const float *got_s, const float *got_c,
    int n)
{
    return vmbench_err_combine(vmbench_max_abs_diff(ref_s, got_s, n),
                               vmbench_max_abs_diff(ref_c, got_c, n));
}

static inline int vmbench_count_mask_diff(const uint32_t *a, const uint32_t *b, int n)
{
    int diff = 0;
    for (int i = 0; i < n; ++i) {
        int va = (a[i] != 0u) ? 1 : 0;
        int vb = (b[i] != 0u) ? 1 : 0;
        if (va != vb)
            ++diff;
    }
    return diff;
}

#ifdef __cplusplus
}
#endif

#endif /* VMBENCH_JUDGE_H */
