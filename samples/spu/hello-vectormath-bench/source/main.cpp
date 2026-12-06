/*
 * hello-vectormath-bench - PPU side.
 *
 * Benchmarks five math loops across scalar C++, PPU vectormath/simdmath (VMX),
 * and SPU vectormath/simdmath, timing PPU loops via mftb and SPU loops via the
 * SPU decrementer.  Verifies every PPU VMX and SPU output element against the
 * scalar baseline within stated tolerances and emits one BENCH line per
 * loop+variant followed by VMBENCH_OK or VMBENCH_FAIL.
 */
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <ppu-types.h>
#include <sys/process.h>
#include <sys/spu.h>
#include <sys/systime.h>

#include "hello_vectormath_bench_bin.h"
#include "scalar_kernels.h"

/* Include last: pulls in <altivec.h> which defines vector/bool. */
#include "bench_common.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define EA(p) ((uint64_t)(uintptr_t)(p))

/* ---- Aligned static buffers in main memory ---- */

alignas(128) static Vectormath::Aos::Matrix4 g_mat_a[N_MAT];
alignas(128) static Vectormath::Aos::Matrix4 g_mat_b[N_MAT];
alignas(128) static float g_mat_out_sc[N_MAT * 16];
alignas(128) static Vectormath::Aos::Matrix4 g_mat_out_ppu[N_MAT];
alignas(128) static Vectormath::Aos::Matrix4 g_mat_out_spu[N_MAT];

alignas(128) static Vectormath::Aos::Vector4 g_vec_in[N_MAT];
alignas(128) static float g_vec_out_sc[N_MAT * 4];
alignas(128) static Vectormath::Aos::Vector4 g_vec_out_ppu[N_MAT];
alignas(128) static Vectormath::Aos::Vector4 g_vec_out_spu[N_MAT];

alignas(128) static float g_sph_cx[N_SPHERE];
alignas(128) static float g_sph_cy[N_SPHERE];
alignas(128) static float g_sph_cz[N_SPHERE];
alignas(128) static float g_sph_r[N_SPHERE];
alignas(128) static uint32_t g_sph_vis_sc[N_SPHERE];
alignas(128) static uint32_t g_sph_vis_ppu[N_SPHERE];
alignas(128) static uint32_t g_sph_vis_spu[N_SPHERE];

alignas(128) static float g_part_px0[N_PART], g_part_py0[N_PART], g_part_pz0[N_PART];
alignas(128) static float g_part_vx0[N_PART], g_part_vy0[N_PART], g_part_vz0[N_PART];
alignas(128) static float g_part_px_sc[N_PART],  g_part_py_sc[N_PART],  g_part_pz_sc[N_PART];
alignas(128) static float g_part_vx_sc[N_PART],  g_part_vy_sc[N_PART],  g_part_vz_sc[N_PART];
alignas(128) static float g_part_px_ppu[N_PART], g_part_py_ppu[N_PART], g_part_pz_ppu[N_PART];
alignas(128) static float g_part_vx_ppu[N_PART], g_part_vy_ppu[N_PART], g_part_vz_ppu[N_PART];
alignas(128) static float g_part_px_spu[N_PART], g_part_py_spu[N_PART], g_part_pz_spu[N_PART];
alignas(128) static float g_part_vx_spu[N_PART], g_part_vy_spu[N_PART], g_part_vz_spu[N_PART];

alignas(128) static float g_trig_ang[N_TRIG];
alignas(128) static float g_trig_s_sc[N_TRIG],     g_trig_c_sc[N_TRIG];
alignas(128) static float g_trig_s_ppu[N_TRIG],    g_trig_c_ppu[N_TRIG];
alignas(128) static float g_trig_sf_ppu[N_TRIG],   g_trig_cf_ppu[N_TRIG];
alignas(128) static float g_trig_s_spu[N_TRIG],    g_trig_c_spu[N_TRIG];
alignas(128) static float g_trig_sf_spu[N_TRIG],   g_trig_cf_spu[N_TRIG];

alignas(128) static Vectormath::Aos::Vector3 g_norm_in[N_NORM];
alignas(128) static float g_norm_out_sc[N_NORM * 4];
alignas(128) static Vectormath::Aos::Vector3 g_norm_out_ppu[N_NORM];
alignas(128) static Vectormath::Aos::Vector3 g_norm_out_spu[N_NORM];

static BenchJob   g_job;
static SpuTimings g_spu_timings;

static uint64_t g_rng = 0x564D42454E434831ULL;

static uint64_t rng_next(void)
{
    uint64_t x = g_rng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng = x;
    return x * 0x2545F4914F6CDD1DULL;
}

/* Uniform float in [lo, hi] */
static float rng_float(float lo, float hi)
{
    uint32_t u = (uint32_t)(rng_next() >> 40); /* 24-bit mantissa */
    float t = (float)u * (1.0f / 16777216.0f);
    return lo + (hi - lo) * t;
}

static void init_data(void)
{
    std::memset(&g_job, 0, sizeof(g_job));
    std::memset(&g_spu_timings, 0, sizeof(g_spu_timings));

    /* 1. Matrices and Vector4s */
    float *ma = (float *)g_mat_a;
    float *mb = (float *)g_mat_b;
    float *vi = (float *)g_vec_in;
    for (int i = 0; i < N_MAT * 16; ++i) {
        ma[i] = rng_float(-2.0f, 2.0f);
        mb[i] = rng_float(-2.0f, 2.0f);
    }
    for (int i = 0; i < N_MAT * 4; ++i)
        vi[i] = rng_float(-2.0f, 2.0f);

    /* 2. Frustum planes (6 inward-pointing normalized planes around origin) */
    const float raw_planes[6][4] = {
        {  0.70710678f,  0.0f,         0.70710678f,  10.0f }, /* left */
        { -0.70710678f,  0.0f,         0.70710678f,  10.0f }, /* right */
        {  0.0f,         0.70710678f,  0.70710678f,  10.0f }, /* bottom */
        {  0.0f,        -0.70710678f,  0.70710678f,  10.0f }, /* top */
        {  0.0f,         0.0f,         1.0f,          1.0f }, /* near */
        {  0.0f,         0.0f,        -1.0f,         50.0f }, /* far */
    };
    for (int p = 0; p < 6; ++p) {
        g_job.plane_nx[p] = raw_planes[p][0];
        g_job.plane_ny[p] = raw_planes[p][1];
        g_job.plane_nz[p] = raw_planes[p][2];
        g_job.plane_d[p]  = raw_planes[p][3];
    }
    for (int i = 0; i < N_SPHERE; ++i) {
        float x = rng_float(-30.0f, 30.0f);
        float y = rng_float(-30.0f, 30.0f);
        float z = rng_float(-10.0f, 60.0f);
        float r = rng_float(0.5f, 4.0f);
        /* Keep every sphere well clear of exact zero distance on all 6 planes
         * so FP rounding never flips an edge-straddling sphere. */
        for (int p = 0; p < 6; ++p) {
            float d = g_job.plane_nx[p] * x + g_job.plane_ny[p] * y
                    + g_job.plane_nz[p] * z + g_job.plane_d[p] + r;
            if (std::fabs(d) < 1e-2f)
                r += 0.05f;
        }
        g_sph_cx[i] = x;
        g_sph_cy[i] = y;
        g_sph_cz[i] = z;
        g_sph_r[i]  = r;
    }

    /* 3. Particles */
    g_job.dt = 1.0f / 60.0f;
    g_job.gx = 0.0f;
    g_job.gy = -9.81f;
    g_job.gz = 0.25f;
    for (int i = 0; i < N_PART; ++i) {
        g_part_px0[i] = rng_float(-100.0f, 100.0f);
        g_part_py0[i] = rng_float(-100.0f, 100.0f);
        g_part_pz0[i] = rng_float(-100.0f, 100.0f);
        g_part_vx0[i] = rng_float(-20.0f, 20.0f);
        g_part_vy0[i] = rng_float(-20.0f, 20.0f);
        g_part_vz0[i] = rng_float(-20.0f, 20.0f);
    }

    /* 4. Angles in [-pi/4, pi/4] (documented domain of sincosf4fast) */
    const float quarter_pi = 0.78539816f;
    for (int i = 0; i < N_TRIG; ++i)
        g_trig_ang[i] = rng_float(-quarter_pi, quarter_pi);

    /* 5. Non-zero Vector3s for normalize */
    float *ni = (float *)g_norm_in;
    for (int i = 0; i < N_NORM; ++i) {
        float x, y, z;
        do {
            x = rng_float(-10.0f, 10.0f);
            y = rng_float(-10.0f, 10.0f);
            z = rng_float(-10.0f, 10.0f);
        } while (x * x + y * y + z * z < 0.25f);
        ni[i * 4 + 0] = x;
        ni[i * 4 + 1] = y;
        ni[i * 4 + 2] = z;
        ni[i * 4 + 3] = 0.0f;
    }

    /* Populate SPU DMA addresses */
    g_job.mat_a_ea       = EA(g_mat_a);
    g_job.mat_b_ea       = EA(g_mat_b);
    g_job.mat_out_ea     = EA(g_mat_out_spu);
    g_job.vec_in_ea      = EA(g_vec_in);
    g_job.vec_out_ea     = EA(g_vec_out_spu);
    g_job.sph_cx_ea      = EA(g_sph_cx);
    g_job.sph_cy_ea      = EA(g_sph_cy);
    g_job.sph_cz_ea      = EA(g_sph_cz);
    g_job.sph_r_ea       = EA(g_sph_r);
    g_job.sph_vis_ea     = EA(g_sph_vis_spu);
    g_job.part_px_in_ea  = EA(g_part_px0);
    g_job.part_py_in_ea  = EA(g_part_py0);
    g_job.part_pz_in_ea  = EA(g_part_pz0);
    g_job.part_vx_in_ea  = EA(g_part_vx0);
    g_job.part_vy_in_ea  = EA(g_part_vy0);
    g_job.part_vz_in_ea  = EA(g_part_vz0);
    g_job.part_px_out_ea = EA(g_part_px_spu);
    g_job.part_py_out_ea = EA(g_part_py_spu);
    g_job.part_pz_out_ea = EA(g_part_pz_spu);
    g_job.part_vx_out_ea = EA(g_part_vx_spu);
    g_job.part_vy_out_ea = EA(g_part_vy_spu);
    g_job.part_vz_out_ea = EA(g_part_vz_spu);
    g_job.trig_ang_ea    = EA(g_trig_ang);
    g_job.trig_s4_ea     = EA(g_trig_s_spu);
    g_job.trig_c4_ea     = EA(g_trig_c_spu);
    g_job.trig_sfast_ea  = EA(g_trig_sf_spu);
    g_job.trig_cfast_ea  = EA(g_trig_cf_spu);
    g_job.norm_in_ea     = EA(g_norm_in);
    g_job.norm_out_ea    = EA(g_norm_out_spu);
    g_job.timings_ea     = EA(&g_spu_timings);
}

static float max_abs_diff(const float *a, const float *b, int count)
{
    float mx = 0.0f;
    for (int i = 0; i < count; ++i) {
        float d = std::fabs(a[i] - b[i]);
        if (!(d <= mx)) /* treats NaN as failure */
            mx = d;
    }
    return mx;
}

static float max_abs_diff_vec3(const float *a4, const float *b4, int n)
{
    float mx = 0.0f;
    for (int i = 0; i < n; ++i) {
        for (int c = 0; c < 3; ++c) {
            float d = std::fabs(a4[i * 4 + c] - b4[i * 4 + c]);
            if (!(d <= mx))
                mx = d;
        }
    }
    return mx;
}

static int count_mask_diff(const uint32_t *a, const uint32_t *b, int n)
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

static int g_failed = 0;
static int g_checks = 0;

static void report_bench(const char *loop, const char *variant,
                         int n, int reps, uint64_t ticks,
                         float max_err, float tol)
{
    double cyc = (double)ticks * CORE_CYCLES_PER_TB / ((double)n * (double)reps);
    int ok = (max_err <= tol) ? 1 : 0;
    if (!ok)
        ++g_failed;
    ++g_checks;
    std::printf("BENCH loop=%-9s variant=%-10s n=%-5d reps=%-2d ticks=%-8" PRIu64
                " cyc_per_elem=%7.2f max_err=%.3e tol=%.1e status=%s\n",
                loop, variant, n, reps, ticks, cyc, (double)max_err, (double)tol,
                ok ? "OK" : "FAIL");
}

static int run_spu(void)
{
    sysSpuImage image;
    u32 group = 0, thread = 0, cause = 0, status = 0;
    s32 exit_status = -1;
    int rc;

    rc = sysSpuInitialize(6, 0);
    if (rc != 0) {
        std::printf("VMBENCH_FAIL spu_init rc=0x%08x\n", (unsigned)rc);
        return rc;
    }
    rc = sysSpuImageImport(&image, hello_vectormath_bench_bin, 0);
    if (rc != 0) {
        std::printf("VMBENCH_FAIL spu_image rc=0x%08x\n", (unsigned)rc);
        return rc;
    }

    sysSpuThreadGroupAttribute ga{};
    sysSpuThreadGroupAttributeInitialize(ga);
    sysSpuThreadGroupAttributeName(ga, "vmbenchg");

    sysSpuThreadAttribute ta{};
    sysSpuThreadAttributeInitialize(ta);
    sysSpuThreadAttributeName(ta, "vmbencht");
    sysSpuThreadAttributeOption(ta, SPU_THREAD_ATTR_NONE);

    sysSpuThreadArgument arg{};
    arg.arg0 = EA(&g_job);

    rc = sysSpuThreadGroupCreate(&group, 1, 100, &ga);
    if (rc != 0) {
        sysSpuImageClose(&image);
        std::printf("VMBENCH_FAIL spu_group rc=0x%08x\n", (unsigned)rc);
        return rc;
    }
    rc = sysSpuThreadInitialize(&thread, group, 0, &image, &ta, &arg);
    if (rc != 0 || (rc = sysSpuThreadGroupStart(group)) != 0) {
        sysSpuThreadGroupDestroy(group);
        sysSpuImageClose(&image);
        std::printf("VMBENCH_FAIL spu_start rc=0x%08x\n", (unsigned)rc);
        return rc;
    }

    rc = sysSpuThreadGroupJoin(group, &cause, &status);
    if (rc != 0) {
        if (sysSpuThreadGroupTerminate(group, -1) == 0 &&
            sysSpuThreadGroupJoin(group, &cause, &status) == 0) {
            sysSpuThreadGroupDestroy(group);
            sysSpuImageClose(&image);
        }
        std::printf("VMBENCH_FAIL spu_join rc=0x%08x\n", (unsigned)rc);
        return rc;
    }

    int es_rc = sysSpuThreadGetExitStatus(thread, &exit_status);
    sysSpuThreadGroupDestroy(group);
    sysSpuImageClose(&image);

    if (cause != SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT || es_rc != 0 || exit_status != 0) {
        std::printf("VMBENCH_FAIL spu_exit cause=%u es_rc=0x%08x exit=%d\n",
                    (unsigned)cause, (unsigned)es_rc, (int)exit_status);
        return -1;
    }
    return 0;
}

int main(void)
{
    const uint64_t tb_freq = sysGetTimebaseFrequency();
    std::printf("VMBENCH_INFO tb_freq=%" PRIu64 " core_per_tb=%.0f\n",
                tb_freq, CORE_CYCLES_PER_TB);

    init_data();

    uint64_t t0, t1;

    /* ---- Run SPU suite first (all 7 SPU kernels) ---- */
    if (run_spu() != 0)
        return 1;

    /* ---- 1a. Matrix4 * Matrix4 (1k) ---- */
    const float *ma = (const float *)g_mat_a;
    const float *mb = (const float *)g_mat_b;
    scalar_mat4_mul(ma, mb, g_mat_out_sc, N_MAT);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_MAT; ++rep) {
        scalar_mat4_mul(ma, mb, g_mat_out_sc, N_MAT);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_mat4_sc = t1 - t0;

    vm_mat4_mul(g_mat_a, g_mat_b, g_mat_out_ppu, N_MAT);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_MAT; ++rep) {
        vm_mat4_mul(g_mat_a, g_mat_b, g_mat_out_ppu, N_MAT);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_mat4_ppu = t1 - t0;

    report_bench("mat4_mul", "scalar",  N_MAT, REPS_MAT, ticks_mat4_sc,
                 0.0f, 0.0f);
    report_bench("mat4_mul", "ppu_vmx", N_MAT, REPS_MAT, ticks_mat4_ppu,
                 max_abs_diff(g_mat_out_sc, (const float *)g_mat_out_ppu, N_MAT * 16), 1e-4f);
    report_bench("mat4_mul", "spu",     N_MAT, REPS_MAT, g_spu_timings.mat4_mul_ticks,
                 max_abs_diff(g_mat_out_sc, (const float *)g_mat_out_spu, N_MAT * 16), 1e-4f);

    /* ---- 1b. Matrix4 * Vector4 (1k) ---- */
    const float *vi = (const float *)g_vec_in;
    scalar_mat4_vec4(ma, vi, g_vec_out_sc, N_MAT);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_MAT; ++rep) {
        scalar_mat4_vec4(ma, vi, g_vec_out_sc, N_MAT);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_mv_sc = t1 - t0;

    vm_mat4_vec4(g_mat_a, g_vec_in, g_vec_out_ppu, N_MAT);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_MAT; ++rep) {
        vm_mat4_vec4(g_mat_a, g_vec_in, g_vec_out_ppu, N_MAT);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_mv_ppu = t1 - t0;

    report_bench("mat4_vec4", "scalar",  N_MAT, REPS_MAT, ticks_mv_sc,
                 0.0f, 0.0f);
    report_bench("mat4_vec4", "ppu_vmx", N_MAT, REPS_MAT, ticks_mv_ppu,
                 max_abs_diff(g_vec_out_sc, (const float *)g_vec_out_ppu, N_MAT * 4), 1e-4f);
    report_bench("mat4_vec4", "spu",     N_MAT, REPS_MAT, g_spu_timings.mat4_vec4_ticks,
                 max_abs_diff(g_vec_out_sc, (const float *)g_vec_out_spu, N_MAT * 4), 1e-4f);

    /* ---- 2. Frustum cull of 4k spheres vs 6 planes, SoA ---- */
    scalar_frustum_cull(g_sph_cx, g_sph_cy, g_sph_cz, g_sph_r,
                        g_job.plane_nx, g_job.plane_ny, g_job.plane_nz, g_job.plane_d,
                        g_sph_vis_sc, N_SPHERE);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_FRUSTUM; ++rep) {
        scalar_frustum_cull(g_sph_cx, g_sph_cy, g_sph_cz, g_sph_r,
                            g_job.plane_nx, g_job.plane_ny, g_job.plane_nz, g_job.plane_d,
                            g_sph_vis_sc, N_SPHERE);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_fr_sc = t1 - t0;

    vm_frustum_cull(g_sph_cx, g_sph_cy, g_sph_cz, g_sph_r,
                    g_job.plane_nx, g_job.plane_ny, g_job.plane_nz, g_job.plane_d,
                    g_sph_vis_ppu, N_SPHERE);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_FRUSTUM; ++rep) {
        vm_frustum_cull(g_sph_cx, g_sph_cy, g_sph_cz, g_sph_r,
                        g_job.plane_nx, g_job.plane_ny, g_job.plane_nz, g_job.plane_d,
                        g_sph_vis_ppu, N_SPHERE);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_fr_ppu = t1 - t0;

    report_bench("frustum", "scalar",  N_SPHERE, REPS_FRUSTUM, ticks_fr_sc,
                 0.0f, 0.0f);
    report_bench("frustum", "ppu_vmx", N_SPHERE, REPS_FRUSTUM, ticks_fr_ppu,
                 (float)count_mask_diff(g_sph_vis_sc, g_sph_vis_ppu, N_SPHERE), 0.0f);
    report_bench("frustum", "spu",     N_SPHERE, REPS_FRUSTUM, g_spu_timings.frustum_ticks,
                 (float)count_mask_diff(g_sph_vis_sc, g_sph_vis_spu, N_SPHERE), 0.0f);

    /* ---- 3. Particle integrate over 8k, SoA ---- */
    std::memcpy(g_part_px_sc, g_part_px0, sizeof(g_part_px0));
    std::memcpy(g_part_py_sc, g_part_py0, sizeof(g_part_py0));
    std::memcpy(g_part_pz_sc, g_part_pz0, sizeof(g_part_pz0));
    std::memcpy(g_part_vx_sc, g_part_vx0, sizeof(g_part_vx0));
    std::memcpy(g_part_vy_sc, g_part_vy0, sizeof(g_part_vy0));
    std::memcpy(g_part_vz_sc, g_part_vz0, sizeof(g_part_vz0));

    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_PART; ++rep) {
        scalar_particles_step(g_part_px_sc, g_part_py_sc, g_part_pz_sc,
                              g_part_vx_sc, g_part_vy_sc, g_part_vz_sc,
                              g_job.dt, g_job.gx, g_job.gy, g_job.gz, N_PART);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_pt_sc = t1 - t0;

    std::memcpy(g_part_px_ppu, g_part_px0, sizeof(g_part_px0));
    std::memcpy(g_part_py_ppu, g_part_py0, sizeof(g_part_py0));
    std::memcpy(g_part_pz_ppu, g_part_pz0, sizeof(g_part_pz0));
    std::memcpy(g_part_vx_ppu, g_part_vx0, sizeof(g_part_vx0));
    std::memcpy(g_part_vy_ppu, g_part_vy0, sizeof(g_part_vy0));
    std::memcpy(g_part_vz_ppu, g_part_vz0, sizeof(g_part_vz0));

    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_PART; ++rep) {
        vm_particles_step(g_part_px_ppu, g_part_py_ppu, g_part_pz_ppu,
                          g_part_vx_ppu, g_part_vy_ppu, g_part_vz_ppu,
                          g_job.dt, g_job.gx, g_job.gy, g_job.gz, N_PART);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_pt_ppu = t1 - t0;

    auto part_err = [](const float *px, const float *py, const float *pz,
                       const float *vx, const float *vy, const float *vz) {
        float e = max_abs_diff(g_part_px_sc, px, N_PART);
        float e2 = max_abs_diff(g_part_py_sc, py, N_PART); if (!(e2 <= e)) e = e2;
        e2 = max_abs_diff(g_part_pz_sc, pz, N_PART);       if (!(e2 <= e)) e = e2;
        e2 = max_abs_diff(g_part_vx_sc, vx, N_PART);       if (!(e2 <= e)) e = e2;
        e2 = max_abs_diff(g_part_vy_sc, vy, N_PART);       if (!(e2 <= e)) e = e2;
        e2 = max_abs_diff(g_part_vz_sc, vz, N_PART);       if (!(e2 <= e)) e = e2;
        return e;
    };

    report_bench("particles", "scalar",  N_PART, REPS_PART, ticks_pt_sc,
                 0.0f, 0.0f);
    report_bench("particles", "ppu_vmx", N_PART, REPS_PART, ticks_pt_ppu,
                 part_err(g_part_px_ppu, g_part_py_ppu, g_part_pz_ppu,
                          g_part_vx_ppu, g_part_vy_ppu, g_part_vz_ppu), 5e-4f);
    report_bench("particles", "spu",     N_PART, REPS_PART, g_spu_timings.particles_ticks,
                 part_err(g_part_px_spu, g_part_py_spu, g_part_pz_spu,
                          g_part_vx_spu, g_part_vy_spu, g_part_vz_spu), 5e-4f);

    /* ---- 4. sincosf4 vs sincosf4fast vs scalar sinf/cosf over 16k ---- */
    scalar_sincos(g_trig_ang, g_trig_s_sc, g_trig_c_sc, N_TRIG);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_TRIG; ++rep) {
        scalar_sincos(g_trig_ang, g_trig_s_sc, g_trig_c_sc, N_TRIG);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_sc_sc = t1 - t0;

    vm_sincosf4(g_trig_ang, g_trig_s_ppu, g_trig_c_ppu, N_TRIG);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_TRIG; ++rep) {
        vm_sincosf4(g_trig_ang, g_trig_s_ppu, g_trig_c_ppu, N_TRIG);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_sc_ppu = t1 - t0;

    vm_sincosf4fast(g_trig_ang, g_trig_sf_ppu, g_trig_cf_ppu, N_TRIG);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_TRIG; ++rep) {
        vm_sincosf4fast(g_trig_ang, g_trig_sf_ppu, g_trig_cf_ppu, N_TRIG);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_scf_ppu = t1 - t0;

    auto trig_err = [](const float *s, const float *c) {
        float es = max_abs_diff(g_trig_s_sc, s, N_TRIG);
        float ec = max_abs_diff(g_trig_c_sc, c, N_TRIG);
        return (ec <= es) ? es : ec;
    };

    report_bench("sincos", "scalar",     N_TRIG, REPS_TRIG, ticks_sc_sc,
                 0.0f, 0.0f);
    report_bench("sincos", "ppu_f4",     N_TRIG, REPS_TRIG, ticks_sc_ppu,
                 trig_err(g_trig_s_ppu, g_trig_c_ppu), 2e-6f);
    report_bench("sincos", "ppu_f4fast", N_TRIG, REPS_TRIG, ticks_scf_ppu,
                 trig_err(g_trig_sf_ppu, g_trig_cf_ppu), 1e-5f);
    report_bench("sincos", "spu_f4",     N_TRIG, REPS_TRIG, g_spu_timings.sincosf4_ticks,
                 trig_err(g_trig_s_spu, g_trig_c_spu), 2e-6f);
    report_bench("sincos", "spu_f4fast", N_TRIG, REPS_TRIG, g_spu_timings.sincosf4fast_ticks,
                 trig_err(g_trig_sf_spu, g_trig_cf_spu), 1e-5f);

    /* ---- 5. Normalize 4k Vector3 ---- */
    const float *ni = (const float *)g_norm_in;
    scalar_normalize_vec3(ni, g_norm_out_sc, N_NORM);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_NORM; ++rep) {
        scalar_normalize_vec3(ni, g_norm_out_sc, N_NORM);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_nm_sc = t1 - t0;

    vm_normalize_vec3(g_norm_in, g_norm_out_ppu, N_NORM);
    t0 = ppu_tb_read();
    for (int rep = 0; rep < REPS_NORM; ++rep) {
        vm_normalize_vec3(g_norm_in, g_norm_out_ppu, N_NORM);
        BENCH_BARRIER();
    }
    t1 = ppu_tb_read();
    const uint64_t ticks_nm_ppu = t1 - t0;

    report_bench("normalize", "scalar",  N_NORM, REPS_NORM, ticks_nm_sc,
                 0.0f, 0.0f);
    report_bench("normalize", "ppu_vmx", N_NORM, REPS_NORM, ticks_nm_ppu,
                 max_abs_diff_vec3(g_norm_out_sc, (const float *)g_norm_out_ppu, N_NORM), 2e-5f);
    report_bench("normalize", "spu",     N_NORM, REPS_NORM, g_spu_timings.normalize_ticks,
                 max_abs_diff_vec3(g_norm_out_sc, (const float *)g_norm_out_spu, N_NORM), 2e-5f);

    if (g_failed != 0) {
        std::printf("VMBENCH_FAIL failed=%d checks=%d\n", g_failed, g_checks);
        return 1;
    }

    std::printf("VMBENCH_OK checks=%d\n", g_checks);
    return 0;
}
