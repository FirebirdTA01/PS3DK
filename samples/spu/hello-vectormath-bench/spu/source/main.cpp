/*
 * hello-vectormath-bench - SPU side.
 *
 * Streams each benchmark's input arrays through a shared 40 KiB Local Store
 * union using 16 KiB-bounded MFC DMAs, accumulates compute decrementer ticks
 * (SPU_RdDec) over the same repetition counts as the PPU, DMAs every output
 * element back to main memory for PPU accuracy verification, and writes
 * SpuTimings before exiting through LV2.
 */
#include <cstdint>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "bench_common.h"

static BenchJob   g_job;
static SpuTimings g_timings;

union alignas(128) SpuScratch {
    SpuScratch() {}
    struct {
        Vectormath::Aos::Matrix4 a[CHUNK_MAT];
        Vectormath::Aos::Matrix4 b[CHUNK_MAT];
        Vectormath::Aos::Matrix4 out[CHUNK_MAT];
        Vectormath::Aos::Vector4 vin[CHUNK_MAT];
        Vectormath::Aos::Vector4 vout[CHUNK_MAT];
    } mat;
    struct {
        float    cx[CHUNK_SPHERE];
        float    cy[CHUNK_SPHERE];
        float    cz[CHUNK_SPHERE];
        float    r[CHUNK_SPHERE];
        uint32_t vis[CHUNK_SPHERE];
    } sph;
    struct {
        float px[CHUNK_PART];
        float py[CHUNK_PART];
        float pz[CHUNK_PART];
        float vx[CHUNK_PART];
        float vy[CHUNK_PART];
        float vz[CHUNK_PART];
    } part;
    struct {
        float ang[CHUNK_TRIG];
        float s4[CHUNK_TRIG];
        float c4[CHUNK_TRIG];
        float sfast[CHUNK_TRIG];
        float cfast[CHUNK_TRIG];
    } trig;
    struct {
        Vectormath::Aos::Vector3 in[CHUNK_NORM];
        Vectormath::Aos::Vector3 out[CHUNK_NORM];
    } norm;
};

static SpuScratch g_ls;

static inline void dma_wait(void)
{
    mfc_write_tag_mask(1u << 0);
    mfc_read_tag_status_all();
}

static inline void dma_get(void *ls, uint64_t ea, uint32_t bytes)
{
    mfc_get(ls, ea, bytes, 0, 0, 0);
}

static inline void dma_put(void *ls, uint64_t ea, uint32_t bytes)
{
    mfc_put(ls, ea, bytes, 0, 0, 0);
}

extern "C" int main(uint64_t job_ea, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
    (void)arg2;
    (void)arg3;
    (void)arg4;

    dma_get(&g_job, job_ea, sizeof(g_job));
    dma_wait();

    g_timings = SpuTimings{};

    /* 1. Matrix4*Matrix4 and Matrix4*Vector4 over N_MAT */
    for (int off = 0; off < N_MAT; off += CHUNK_MAT) {
        const uint64_t m_off = (uint64_t)off * 64ULL;
        const uint64_t v_off = (uint64_t)off * 16ULL;
        dma_get(g_ls.mat.a,   g_job.mat_a_ea  + m_off, CHUNK_MAT * 64u);
        dma_get(g_ls.mat.b,   g_job.mat_b_ea  + m_off, CHUNK_MAT * 64u);
        dma_get(g_ls.mat.vin, g_job.vec_in_ea + v_off, CHUNK_MAT * 16u);
        dma_wait();

        /* Warm up once */
        vm_mat4_mul(g_ls.mat.a, g_ls.mat.b, g_ls.mat.out, CHUNK_MAT);
        spu_dec_reset();
        uint32_t t0 = spu_dec_read();
        for (int rep = 0; rep < REPS_MAT; ++rep) {
            vm_mat4_mul(g_ls.mat.a, g_ls.mat.b, g_ls.mat.out, CHUNK_MAT);
            BENCH_BARRIER();
        }
        uint32_t t1 = spu_dec_read();
        g_timings.mat4_mul_ticks += (uint64_t)(t0 - t1);

        vm_mat4_vec4(g_ls.mat.a, g_ls.mat.vin, g_ls.mat.vout, CHUNK_MAT);
        spu_dec_reset();
        t0 = spu_dec_read();
        for (int rep = 0; rep < REPS_MAT; ++rep) {
            vm_mat4_vec4(g_ls.mat.a, g_ls.mat.vin, g_ls.mat.vout, CHUNK_MAT);
            BENCH_BARRIER();
        }
        t1 = spu_dec_read();
        g_timings.mat4_vec4_ticks += (uint64_t)(t0 - t1);

        dma_put(g_ls.mat.out,  g_job.mat_out_ea + m_off, CHUNK_MAT * 64u);
        dma_put(g_ls.mat.vout, g_job.vec_out_ea + v_off, CHUNK_MAT * 16u);
        dma_wait();
    }

    /* 2. Frustum cull of N_SPHERE spheres vs 6 planes, SoA */
    for (int off = 0; off < N_SPHERE; off += CHUNK_SPHERE) {
        const uint64_t boff = (uint64_t)off * 4ULL;
        const uint32_t bsz  = CHUNK_SPHERE * 4u;
        dma_get(g_ls.sph.cx, g_job.sph_cx_ea + boff, bsz);
        dma_get(g_ls.sph.cy, g_job.sph_cy_ea + boff, bsz);
        dma_get(g_ls.sph.cz, g_job.sph_cz_ea + boff, bsz);
        dma_get(g_ls.sph.r,  g_job.sph_r_ea  + boff, bsz);
        dma_wait();

        vm_frustum_cull(g_ls.sph.cx, g_ls.sph.cy, g_ls.sph.cz, g_ls.sph.r,
                        g_job.plane_nx, g_job.plane_ny, g_job.plane_nz, g_job.plane_d,
                        g_ls.sph.vis, CHUNK_SPHERE);
        spu_dec_reset();
        uint32_t t0 = spu_dec_read();
        for (int rep = 0; rep < REPS_FRUSTUM; ++rep) {
            vm_frustum_cull(g_ls.sph.cx, g_ls.sph.cy, g_ls.sph.cz, g_ls.sph.r,
                            g_job.plane_nx, g_job.plane_ny, g_job.plane_nz, g_job.plane_d,
                            g_ls.sph.vis, CHUNK_SPHERE);
            BENCH_BARRIER();
        }
        uint32_t t1 = spu_dec_read();
        g_timings.frustum_ticks += (uint64_t)(t0 - t1);

        dma_put(g_ls.sph.vis, g_job.sph_vis_ea + boff, bsz);
        dma_wait();
    }

    /* 3. Particle integrate pos += vel*dt, vel += g*dt over N_PART, SoA */
    for (int off = 0; off < N_PART; off += CHUNK_PART) {
        const uint64_t boff = (uint64_t)off * 4ULL;
        const uint32_t bsz  = CHUNK_PART * 4u;
        dma_get(g_ls.part.px, g_job.part_px_in_ea + boff, bsz);
        dma_get(g_ls.part.py, g_job.part_py_in_ea + boff, bsz);
        dma_get(g_ls.part.pz, g_job.part_pz_in_ea + boff, bsz);
        dma_get(g_ls.part.vx, g_job.part_vx_in_ea + boff, bsz);
        dma_get(g_ls.part.vy, g_job.part_vy_in_ea + boff, bsz);
        dma_get(g_ls.part.vz, g_job.part_vz_in_ea + boff, bsz);
        dma_wait();

        spu_dec_reset();
        uint32_t t0 = spu_dec_read();
        for (int rep = 0; rep < REPS_PART; ++rep) {
            vm_particles_step(g_ls.part.px, g_ls.part.py, g_ls.part.pz,
                              g_ls.part.vx, g_ls.part.vy, g_ls.part.vz,
                              g_job.dt, g_job.gx, g_job.gy, g_job.gz, CHUNK_PART);
            BENCH_BARRIER();
        }
        uint32_t t1 = spu_dec_read();
        g_timings.particles_ticks += (uint64_t)(t0 - t1);

        dma_put(g_ls.part.px, g_job.part_px_out_ea + boff, bsz);
        dma_put(g_ls.part.py, g_job.part_py_out_ea + boff, bsz);
        dma_put(g_ls.part.pz, g_job.part_pz_out_ea + boff, bsz);
        dma_put(g_ls.part.vx, g_job.part_vx_out_ea + boff, bsz);
        dma_put(g_ls.part.vy, g_job.part_vy_out_ea + boff, bsz);
        dma_put(g_ls.part.vz, g_job.part_vz_out_ea + boff, bsz);
        dma_wait();
    }

    /* 4. sincosf4 and sincosf4fast over N_TRIG angles */
    for (int off = 0; off < N_TRIG; off += CHUNK_TRIG) {
        const uint64_t boff = (uint64_t)off * 4ULL;
        const uint32_t bsz  = CHUNK_TRIG * 4u;
        dma_get(g_ls.trig.ang, g_job.trig_ang_ea + boff, bsz);
        dma_wait();

        vm_sincosf4(g_ls.trig.ang, g_ls.trig.s4, g_ls.trig.c4, CHUNK_TRIG);
        spu_dec_reset();
        uint32_t t0 = spu_dec_read();
        for (int rep = 0; rep < REPS_TRIG; ++rep) {
            vm_sincosf4(g_ls.trig.ang, g_ls.trig.s4, g_ls.trig.c4, CHUNK_TRIG);
            BENCH_BARRIER();
        }
        uint32_t t1 = spu_dec_read();
        g_timings.sincosf4_ticks += (uint64_t)(t0 - t1);

        vm_sincosf4fast(g_ls.trig.ang, g_ls.trig.sfast, g_ls.trig.cfast, CHUNK_TRIG);
        spu_dec_reset();
        t0 = spu_dec_read();
        for (int rep = 0; rep < REPS_TRIG; ++rep) {
            vm_sincosf4fast(g_ls.trig.ang, g_ls.trig.sfast, g_ls.trig.cfast, CHUNK_TRIG);
            BENCH_BARRIER();
        }
        t1 = spu_dec_read();
        g_timings.sincosf4fast_ticks += (uint64_t)(t0 - t1);

        dma_put(g_ls.trig.s4,    g_job.trig_s4_ea    + boff, bsz);
        dma_put(g_ls.trig.c4,    g_job.trig_c4_ea    + boff, bsz);
        dma_put(g_ls.trig.sfast, g_job.trig_sfast_ea + boff, bsz);
        dma_put(g_ls.trig.cfast, g_job.trig_cfast_ea + boff, bsz);
        dma_wait();
    }

    /* 5. Normalize N_NORM Vector3 */
    for (int off = 0; off < N_NORM; off += CHUNK_NORM) {
        const uint64_t boff = (uint64_t)off * 16ULL;
        const uint32_t bsz  = CHUNK_NORM * 16u;
        dma_get(g_ls.norm.in, g_job.norm_in_ea + boff, bsz);
        dma_wait();

        vm_normalize_vec3(g_ls.norm.in, g_ls.norm.out, CHUNK_NORM);
        spu_dec_reset();
        uint32_t t0 = spu_dec_read();
        for (int rep = 0; rep < REPS_NORM; ++rep) {
            vm_normalize_vec3(g_ls.norm.in, g_ls.norm.out, CHUNK_NORM);
            BENCH_BARRIER();
        }
        uint32_t t1 = spu_dec_read();
        g_timings.normalize_ticks += (uint64_t)(t0 - t1);

        dma_put(g_ls.norm.out, g_job.norm_out_ea + boff, bsz);
        dma_wait();
    }

    dma_put(&g_timings, g_job.timings_ea, sizeof(g_timings));
    dma_wait();

    sys_spu_thread_exit(0);
    return 0;
}
