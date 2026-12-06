/*
 * bench_common.h - shared constants, DMA job descriptor, timers, and
 * PPU/SPU vectormath + simdmath kernels for hello-vectormath-bench.
 */
#ifndef HELLO_VECTORMATH_BENCH_COMMON_H
#define HELLO_VECTORMATH_BENCH_COMMON_H

#include <cstdint>
#include <cstring>

#include <simdmath.h>
#include <vectormath/cpp/vectormath_soa.h>

static constexpr int N_MAT    = 1024;
static constexpr int N_SPHERE = 4096;
static constexpr int N_PART   = 8192;
static constexpr int N_TRIG   = 16384;
static constexpr int N_NORM   = 4096;

static constexpr int REPS_MAT     = 16;
static constexpr int REPS_FRUSTUM = 32;
static constexpr int REPS_PART    = 16;
static constexpr int REPS_TRIG    = 8;
static constexpr int REPS_NORM    = 32;

static constexpr int CHUNK_MAT    = 128;   /* 128 * 64B =  8 KiB */
static constexpr int CHUNK_SPHERE = 1024;  /* 1024 * 4B =  4 KiB per SoA stream */
static constexpr int CHUNK_PART   = 1024;  /* 1024 * 4B =  4 KiB per SoA stream */
static constexpr int CHUNK_TRIG   = 2048;  /* 2048 * 4B =  8 KiB per stream */
static constexpr int CHUNK_NORM   = 1024;  /* 1024 * 16B = 16 KiB */

static constexpr double CORE_CYCLES_PER_TB = 40.0; /* 3.192 GHz / 79.8 MHz */

static_assert(sizeof(Vectormath::Aos::Matrix4) == 64, "Matrix4 size");
static_assert(sizeof(Vectormath::Aos::Vector4) == 16, "Vector4 size");
static_assert(sizeof(Vectormath::Aos::Vector3) == 16, "Vector3 size");

struct alignas(128) BenchJob {
    /* Loop 1: mat4_mul and mat4_vec4 */
    uint64_t mat_a_ea;
    uint64_t mat_b_ea;
    uint64_t mat_out_ea;
    uint64_t vec_in_ea;
    uint64_t vec_out_ea;

    /* Loop 2: frustum cull SoA */
    uint64_t sph_cx_ea;
    uint64_t sph_cy_ea;
    uint64_t sph_cz_ea;
    uint64_t sph_r_ea;
    uint64_t sph_vis_ea;

    /* Loop 3: particles SoA */
    uint64_t part_px_in_ea;
    uint64_t part_py_in_ea;
    uint64_t part_pz_in_ea;
    uint64_t part_vx_in_ea;
    uint64_t part_vy_in_ea;
    uint64_t part_vz_in_ea;
    uint64_t part_px_out_ea;
    uint64_t part_py_out_ea;
    uint64_t part_pz_out_ea;
    uint64_t part_vx_out_ea;
    uint64_t part_vy_out_ea;
    uint64_t part_vz_out_ea;

    /* Loop 4: sincos */
    uint64_t trig_ang_ea;
    uint64_t trig_s4_ea;
    uint64_t trig_c4_ea;
    uint64_t trig_sfast_ea;
    uint64_t trig_cfast_ea;

    /* Loop 5: normalize Vector3 */
    uint64_t norm_in_ea;
    uint64_t norm_out_ea;

    /* Timing output EA */
    uint64_t timings_ea;

    /* Constants */
    float plane_nx[6];
    float plane_ny[6];
    float plane_nz[6];
    float plane_d[6];
    float dt;
    float gx;
    float gy;
    float gz;
};

struct alignas(128) SpuTimings {
    uint64_t mat4_mul_ticks;
    uint64_t mat4_vec4_ticks;
    uint64_t frustum_ticks;
    uint64_t particles_ticks;
    uint64_t sincosf4_ticks;
    uint64_t sincosf4fast_ticks;
    uint64_t normalize_ticks;
    uint64_t reserved;
};

static_assert(sizeof(BenchJob) % 16 == 0 && sizeof(BenchJob) <= 16384, "BenchJob DMA");
static_assert(sizeof(SpuTimings) % 16 == 0 && sizeof(SpuTimings) <= 16384, "SpuTimings DMA");

#define BENCH_BARRIER() __asm__ __volatile__("" ::: "memory")

#if defined(__SPU__)
static inline __attribute__((always_inline)) void spu_dec_reset(void)
{
    BENCH_BARRIER();
    spu_writech(SPU_WrDec, 0xFFFFFFFFu);
}
static inline __attribute__((always_inline)) uint32_t spu_dec_read(void)
{
    BENCH_BARRIER();
    return spu_readch(SPU_RdDec);
}
#else
static inline __attribute__((always_inline)) uint64_t ppu_tb_read(void)
{
    uint64_t v;
    BENCH_BARRIER();
    __asm__ __volatile__("isync\n\tmftb %0\n\tisync" : "=r"(v) : : "memory");
    return v;
}
#endif

static inline vec_float4 vm_splat_f4(float x)
{
#ifdef __SPU__
    return spu_splats(x);
#else
    return (vec_float4){ x, x, x, x };
#endif
}

static inline vec_uint4 vm_cmpge_f4(vec_float4 a, vec_float4 b)
{
#ifdef __SPU__
    vec_uint4 lt = spu_cmpgt(b, a);
    return spu_nor(lt, lt);
#else
    return (vec_uint4)vec_cmpge(a, b);
#endif
}

static inline vec_uint4 vm_and_u4(vec_uint4 a, vec_uint4 b)
{
#ifdef __SPU__
    return spu_and(a, b);
#else
    return vec_and(a, b);
#endif
}

static inline vec_float4 vm_load_f4(const float *p)
{
    vec_float4 v;
    std::memcpy(&v, __builtin_assume_aligned(p, 16), 16);
    return v;
}

static inline void vm_store_f4(float *p, vec_float4 v)
{
    std::memcpy(__builtin_assume_aligned(p, 16), &v, 16);
}

static inline void vm_store_u4(uint32_t *p, vec_uint4 v)
{
    std::memcpy(__builtin_assume_aligned(p, 16), &v, 16);
}

/* ---- Shared PPU VMX + SPU vectormath / simdmath kernels ---- */

static inline void vm_mat4_mul(const Vectormath::Aos::Matrix4 *a,
                               const Vectormath::Aos::Matrix4 *b,
                               Vectormath::Aos::Matrix4 *out,
                               int n)
{
    for (int i = 0; i < n; ++i)
        out[i] = a[i] * b[i];
}

static inline void vm_mat4_vec4(const Vectormath::Aos::Matrix4 *m,
                                const Vectormath::Aos::Vector4 *v,
                                Vectormath::Aos::Vector4 *out,
                                int n)
{
    for (int i = 0; i < n; ++i)
        out[i] = m[i] * v[i];
}

static inline void vm_frustum_cull(const float *cx, const float *cy,
                                   const float *cz, const float *r,
                                   const float plane_nx[6],
                                   const float plane_ny[6],
                                   const float plane_nz[6],
                                   const float plane_d[6],
                                   uint32_t *vis_out,
                                   int n)
{
    using Vectormath::Soa::Vector3;
    Vector3 pn[6];
    vec_float4 pd[6];
    for (int p = 0; p < 6; ++p) {
        pn[p] = Vector3(vm_splat_f4(plane_nx[p]),
                        vm_splat_f4(plane_ny[p]),
                        vm_splat_f4(plane_nz[p]));
        pd[p] = vm_splat_f4(plane_d[p]);
    }
    const vec_float4 zero = vm_splat_f4(0.0f);

    for (int i = 0; i < n; i += 4) {
        Vector3 center(vm_load_f4(cx + i), vm_load_f4(cy + i), vm_load_f4(cz + i));
        vec_float4 rad = vm_load_f4(r + i);

        vec_float4 d0 = dot(pn[0], center) + pd[0] + rad;
        vec_uint4 mask = vm_cmpge_f4(d0, zero);

        for (int p = 1; p < 6; ++p) {
            vec_float4 dp = dot(pn[p], center) + pd[p] + rad;
            mask = vm_and_u4(mask, vm_cmpge_f4(dp, zero));
        }
        vm_store_u4(vis_out + i, mask);
    }
}

static inline void vm_particles_step(float *px, float *py, float *pz,
                                     float *vx, float *vy, float *vz,
                                     float dt, float gx, float gy, float gz,
                                     int n)
{
    using Vectormath::Soa::Vector3;
    const vec_float4 vdt = vm_splat_f4(dt);
    const Vector3 vgdt(vm_splat_f4(gx * dt),
                       vm_splat_f4(gy * dt),
                       vm_splat_f4(gz * dt));

    for (int i = 0; i < n; i += 4) {
        Vector3 pos(vm_load_f4(px + i), vm_load_f4(py + i), vm_load_f4(pz + i));
        Vector3 vel(vm_load_f4(vx + i), vm_load_f4(vy + i), vm_load_f4(vz + i));
        pos += vel * vdt;
        vel += vgdt;
        vm_store_f4(px + i, pos.getX());
        vm_store_f4(py + i, pos.getY());
        vm_store_f4(pz + i, pos.getZ());
        vm_store_f4(vx + i, vel.getX());
        vm_store_f4(vy + i, vel.getY());
        vm_store_f4(vz + i, vel.getZ());
    }
}

static inline void vm_sincosf4(const float *ang, float *s_out, float *c_out, int n)
{
    for (int i = 0; i < n; i += 4) {
        vec_float4 s, c;
        sincosf4(vm_load_f4(ang + i), &s, &c);
        vm_store_f4(s_out + i, s);
        vm_store_f4(c_out + i, c);
    }
}

static inline void vm_sincosf4fast(const float *ang, float *s_out, float *c_out, int n)
{
    for (int i = 0; i < n; i += 4) {
        vec_float4 s, c;
        sincosf4fast(vm_load_f4(ang + i), &s, &c);
        vm_store_f4(s_out + i, s);
        vm_store_f4(c_out + i, c);
    }
}

static inline void vm_normalize_vec3(const Vectormath::Aos::Vector3 *in,
                                     Vectormath::Aos::Vector3 *out,
                                     int n)
{
    for (int i = 0; i < n; ++i)
        out[i] = Vectormath::Aos::normalize(in[i]);
}

#endif /* HELLO_VECTORMATH_BENCH_COMMON_H */
