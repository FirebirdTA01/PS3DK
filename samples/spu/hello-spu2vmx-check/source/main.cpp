/*
 * hello-spu2vmx-check - PPU side.
 *
 * Populates CheckInputs with edge-case and deterministic pseudo-random
 * vectors for 18 computable SPU intrinsics, runs run_all_checks() on the
 * PPU through GCC's C++ <spu2vmx.h> and on an embedded SPU thread through
 * real <spu_intrinsics.h>, and compares every output lane.
 *
 * Prints SPU2VMX_OK on full agreement, or SPU2VMX_FAIL <name> <lane> (with
 * the failing inputs) on any mismatch.
 */
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <ppu-types.h>
#include <sys/process.h>
#include <sys/spu.h>

#include "hello_spu2vmx_check_bin.h"
#include "spu_finish.h"

/* Include last: <spu2vmx.h> pulls in <altivec.h> which defines vector/bool. */
#include "spu2vmx_check.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define EA(p) ((uint64_t)(uintptr_t)(p))
static_assert((int)SPU_FINISH_ALL_THREADS_EXIT == (int)SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT,
              "join cause");

static CheckInputs  g_in;
static CheckOutputs g_ppu_out;
static CheckOutputs g_spu_out;

static uint64_t g_rng = 0x5053335350553256ULL;

static uint64_t rng_next(void)
{
    uint64_t x = g_rng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static uint32_t rng_u32(void) { return (uint32_t)(rng_next() >> 32); }
static uint8_t  rng_u8(void)  { return (uint8_t)(rng_next() >> 56); }

/* Normal finite IEEE-754 float (exponent in 1..254; SPU single-precision does
 * not implement IEEE NaN/Inf/subnormals). */
static uint32_t rng_normal_f32_bits(void)
{
    uint32_t r = rng_u32();
    uint32_t sign = r & 0x80000000u;
    uint32_t exp  = 1u + ((r >> 23) % 254u);
    uint32_t frac = r & 0x007FFFFFu;
    return sign | (exp << 23) | frac;
}

/* Moderate finite IEEE-754 double (exponent in [1023-20, 1023+20]). */
static uint64_t rng_finite_f64_bits(void)
{
    uint64_t r = rng_next();
    uint64_t sign = r & (1ULL << 63);
    uint64_t exp  = 1003ULL + ((r >> 52) % 41ULL);
    uint64_t frac = r & 0x000FFFFFFFFFFFFFULL;
    return sign | (exp << 52) | frac;
}

static uint64_t f64_to_bits(double d)
{
    uint64_t b = 0;
    std::memcpy(&b, &d, sizeof(b));
    return b;
}

static uint32_t f32_to_bits(float f)
{
    uint32_t b = 0;
    std::memcpy(&b, &f, sizeof(b));
    return b;
}

static void fill_inputs(CheckInputs &in)
{
    std::memset(&in, 0, sizeof(in));

    /* 1. spu_absd + 2. spu_avg + 15. spu_sumb */
    for (int k = 0; k < NUM_CASES; ++k) {
        for (int i = 0; i < 16; ++i) {
            in.absd_a[k][i] = rng_u8();
            in.absd_b[k][i] = rng_u8();
            in.avg_a[k][i]  = rng_u8();
            in.avg_b[k][i]  = rng_u8();
            in.sumb_a[k][i] = rng_u8();
            in.sumb_b[k][i] = rng_u8();
        }
    }
    const uint8_t edge_a[16] = { 0, 0, 255, 255, 1, 127, 128, 254, 42, 42, 0x80, 0x7f, 10, 200, 17, 99 };
    const uint8_t edge_b[16] = { 0, 255, 0, 255, 0, 128, 127, 255, 42, 43, 0x7f, 0x80, 200, 10, 17, 100 };
    std::memcpy(in.absd_a[0], edge_a, 16);
    std::memcpy(in.absd_b[0], edge_b, 16);
    std::memcpy(in.avg_a[0],  edge_a, 16);
    std::memcpy(in.avg_b[0],  edge_b, 16);
    std::memset(in.sumb_a[0], 0x00, 16);
    std::memset(in.sumb_b[0], 0xFF, 16);
    std::memset(in.sumb_a[1], 0xFF, 16);
    std::memset(in.sumb_b[1], 0x00, 16);
    std::memcpy(in.sumb_a[2], edge_a, 16);
    std::memcpy(in.sumb_b[2], edge_b, 16);

    /* 3a. spu_cmpabseq (float4) */
    in.cmpf_a[0][0] = f32_to_bits(+0.0f);  in.cmpf_b[0][0] = f32_to_bits(-0.0f);
    in.cmpf_a[0][1] = f32_to_bits(+1.5f);  in.cmpf_b[0][1] = f32_to_bits(-1.5f);
    in.cmpf_a[0][2] = f32_to_bits(-42.25f);in.cmpf_b[0][2] = f32_to_bits(-42.25f);
    in.cmpf_a[0][3] = f32_to_bits(+3.0f);  in.cmpf_b[0][3] = f32_to_bits(-3.5f);
    in.cmpf_a[1][0] = f32_to_bits(-0.0f);  in.cmpf_b[1][0] = f32_to_bits(-0.0f);
    in.cmpf_a[1][1] = f32_to_bits(+0.0f);  in.cmpf_b[1][1] = f32_to_bits(+1.0f);
    in.cmpf_a[1][2] = 0x7F7FFFFFu;         in.cmpf_b[1][2] = 0xFF7FFFFFu; /* +-FLT_MAX */
    in.cmpf_a[1][3] = 0x00800000u;         in.cmpf_b[1][3] = 0x80800000u; /* +-FLT_MIN */
    for (int k = 2; k < NUM_CASES; ++k) {
        for (int i = 0; i < 4; ++i) {
            uint32_t a = rng_normal_f32_bits();
            uint32_t pick = rng_u32() & 3u;
            uint32_t b = (pick == 0) ? a
                       : (pick == 1) ? (a ^ 0x80000000u)
                       : rng_normal_f32_bits();
            in.cmpf_a[k][i] = a;
            in.cmpf_b[k][i] = b;
        }
    }

    /* 3b. spu_cmpabseq (double2) */
    in.cmpd_a[0][0] = f64_to_bits(+0.0);    in.cmpd_b[0][0] = f64_to_bits(-0.0);
    in.cmpd_a[0][1] = f64_to_bits(+1.5);    in.cmpd_b[0][1] = f64_to_bits(-1.5);
    in.cmpd_a[1][0] = 0x7FF0000000000000ULL;in.cmpd_b[1][0] = 0xFFF0000000000000ULL; /* +-Inf */
    in.cmpd_a[1][1] = 0x7FF8000000000001ULL;in.cmpd_b[1][1] = 0x7FF8000000000001ULL; /* qNaN */
    in.cmpd_a[2][0] = 0x0000000000000001ULL;in.cmpd_b[2][0] = 0x8000000000000001ULL; /* +-min subnorm */
    in.cmpd_a[2][1] = f64_to_bits(-9.25);   in.cmpd_b[2][1] = f64_to_bits(+9.5);
    in.cmpd_a[3][0] = 0x7FF8000000000000ULL;in.cmpd_b[3][0] = f64_to_bits(0.0);      /* qNaN vs 0 */
    in.cmpd_a[3][1] = 0x7FEFFFFFFFFFFFFFULL;in.cmpd_b[3][1] = 0xFFEFFFFFFFFFFFFFULL; /* +-DBL_MAX */
    for (int k = 4; k < NUM_CASES; ++k) {
        for (int i = 0; i < 2; ++i) {
            uint64_t a = rng_finite_f64_bits();
            uint32_t pick = rng_u32() & 3u;
            uint64_t b = (pick == 0) ? a
                       : (pick == 1) ? (a ^ (1ULL << 63))
                       : rng_finite_f64_bits();
            in.cmpd_a[k][i] = a;
            in.cmpd_b[k][i] = b;
        }
    }

    /* 4. spu_eqv */
    const uint32_t eqv0_a[4] = { 0x00000000u, 0xFFFFFFFFu, 0x55555555u, 0x12345678u };
    const uint32_t eqv0_b[4] = { 0x00000000u, 0x00000000u, 0xAAAAAAAAu, 0x12345678u };
    std::memcpy(in.eqv_a[0], eqv0_a, 16);
    std::memcpy(in.eqv_b[0], eqv0_b, 16);
    for (int k = 1; k < NUM_CASES; ++k) {
        for (int i = 0; i < 4; ++i) {
            in.eqv_a[k][i] = rng_u32();
            in.eqv_b[k][i] = rng_u32();
        }
    }

    /* 5. spu_genbx + 6. spu_gencx (uint4 and int4) */
    const uint32_t b_edge_a[4] = { 0u, 10u, 10u, 0xFFFFFFFFu };
    const uint32_t b_edge_b[4] = { 0u, 10u, 10u, 0x00000000u };
    const uint32_t b_edge_c[4] = { 0u, 0u,  1u,  0xFFFFFFFEu };
    std::memcpy(in.genbx_a[0], b_edge_a, 16);
    std::memcpy(in.genbx_b[0], b_edge_b, 16);
    std::memcpy(in.genbx_c[0], b_edge_c, 16);
    const uint32_t b_edge2_a[4] = { 5u, 6u, 0x80000000u, 0x7FFFFFFFu };
    const uint32_t b_edge2_b[4] = { 6u, 5u, 0x7FFFFFFFu, 0x80000000u };
    const uint32_t b_edge2_c[4] = { 0u, 1u, 0xFFFFFFFFu, 0x00000002u };
    std::memcpy(in.genbx_a[1], b_edge2_a, 16);
    std::memcpy(in.genbx_b[1], b_edge2_b, 16);
    std::memcpy(in.genbx_c[1], b_edge2_c, 16);
    std::memcpy(in.genbxs_a[0], b_edge_a, 16);
    std::memcpy(in.genbxs_b[0], b_edge_b, 16);
    std::memcpy(in.genbxs_c[0], b_edge_c, 16);
    std::memcpy(in.genbxs_a[1], b_edge2_a, 16);
    std::memcpy(in.genbxs_b[1], b_edge2_b, 16);
    std::memcpy(in.genbxs_c[1], b_edge2_c, 16);

    const uint32_t c_edge_a[4] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0x80000000u };
    const uint32_t c_edge_b[4] = { 0x00000000u, 0x00000000u, 0x00000001u, 0x80000000u };
    const uint32_t c_edge_c[4] = { 0x00000000u, 0x00000001u, 0xFFFFFFFEu, 0x00000000u };
    std::memcpy(in.gencx_a[0], c_edge_a, 16);
    std::memcpy(in.gencx_b[0], c_edge_b, 16);
    std::memcpy(in.gencx_c[0], c_edge_c, 16);
    std::memcpy(in.gencxs_a[0], c_edge_a, 16);
    std::memcpy(in.gencxs_b[0], c_edge_b, 16);
    std::memcpy(in.gencxs_c[0], c_edge_c, 16);

    for (int k = 0; k < NUM_CASES; ++k) {
        for (int i = 0; i < 4; ++i) {
            if (k >= 2) {
                in.genbx_a[k][i]  = rng_u32();
                in.genbx_b[k][i]  = (rng_u32() & 3u) == 0 ? in.genbx_a[k][i] : rng_u32();
                in.genbx_c[k][i]  = rng_u32();
                in.genbxs_a[k][i] = (int32_t)rng_u32();
                in.genbxs_b[k][i] = (rng_u32() & 3u) == 0 ? in.genbxs_a[k][i] : (int32_t)rng_u32();
                in.genbxs_c[k][i] = (int32_t)rng_u32();
            }
            if (k >= 1) {
                in.gencx_a[k][i]  = rng_u32();
                in.gencx_b[k][i]  = rng_u32();
                in.gencx_c[k][i]  = rng_u32();
                in.gencxs_a[k][i] = (int32_t)rng_u32();
                in.gencxs_b[k][i] = (int32_t)rng_u32();
                in.gencxs_c[k][i] = (int32_t)rng_u32();
            }
        }
    }

    /* 7. spu_maskh + 8. spu_maskw */
    const int32_t maskh_cases[NUM_CASES] = {
        0x00, 0xFF, 0xAA, 0x55, 0x01, 0x80, 0x0F, 0xF0,
        0x100, 0x155, -1, -2, 0x3C, 0xC3, 0x12345678, (int32_t)0xDEADBEEFu
    };
    const int32_t maskw_cases[NUM_CASES] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0x1E, -1
    };
    for (int k = 0; k < NUM_CASES; ++k) {
        in.maskh_in[k] = maskh_cases[k];
        in.maskw_in[k] = maskw_cases[k];
    }

    /* 9. spu_mhhadd (signed & unsigned) + 10. spu_mulsr */
    const int16_t ms_a[8] = { -32768, 12345, 32767, -1, -1, 32767, 0, -32768 };
    const int16_t ms_b[8] = { -32768, -5432, 32767, -1,  1, -32768, 777, 32767 };
    const int32_t ms_c[4] = { 0, 0x7FFFFFFF, -1, (int32_t)0x80000000u };
    std::memcpy(in.mhhadds_a[0], ms_a, 16);
    std::memcpy(in.mhhadds_b[0], ms_b, 16);
    std::memcpy(in.mhhadds_c[0], ms_c, 16);
    std::memcpy(in.mulsr_a[0],   ms_a, 16);
    std::memcpy(in.mulsr_b[0],   ms_b, 16);

    const uint16_t mu_a[8] = { 0xFFFFu, 0x1234u, 0x8000u, 0xABCDu, 0x0000u, 0xFFFFu, 0xFFFFu, 0x0001u };
    const uint16_t mu_b[8] = { 0xFFFFu, 0x5678u, 0x8000u, 0xEFEFu, 0xFFFFu, 0x0000u, 0x0001u, 0xFFFFu };
    const uint32_t mu_c[4] = { 0xFFFFFFFFu, 0x00000001u, 0x80000000u, 0x00000000u };
    std::memcpy(in.mhhaddu_a[0], mu_a, 16);
    std::memcpy(in.mhhaddu_b[0], mu_b, 16);
    std::memcpy(in.mhhaddu_c[0], mu_c, 16);

    for (int k = 1; k < NUM_CASES; ++k) {
        for (int i = 0; i < 8; ++i) {
            in.mhhadds_a[k][i] = (int16_t)rng_u32();
            in.mhhadds_b[k][i] = (int16_t)rng_u32();
            in.mhhaddu_a[k][i] = (uint16_t)rng_u32();
            in.mhhaddu_b[k][i] = (uint16_t)rng_u32();
            in.mulsr_a[k][i]   = (int16_t)rng_u32();
            in.mulsr_b[k][i]   = (int16_t)rng_u32();
        }
        for (int i = 0; i < 4; ++i) {
            in.mhhadds_c[k][i] = (int32_t)rng_u32();
            in.mhhaddu_c[k][i] = rng_u32();
        }
    }

    /* 11. double FMA family: spu_madd, spu_msub, spu_nmadd, spu_nmsub.
     * Include a*b == -c (case 0.1) and a*b == c (case 1.0, 1.1) plus +-0.0
     * to exercise signed-zero results across all four instructions. */
    in.nmadd_a[0][0] = f64_to_bits(1.5);   in.nmadd_b[0][0] = f64_to_bits(2.5);   in.nmadd_c[0][0] = f64_to_bits(0.25);
    in.nmadd_a[0][1] = f64_to_bits(-3.0);  in.nmadd_b[0][1] = f64_to_bits(4.0);   in.nmadd_c[0][1] = f64_to_bits(12.0);
    in.nmadd_a[1][0] = f64_to_bits(3.0);   in.nmadd_b[1][0] = f64_to_bits(4.0);   in.nmadd_c[1][0] = f64_to_bits(12.0);
    in.nmadd_a[1][1] = f64_to_bits(-3.0);  in.nmadd_b[1][1] = f64_to_bits(-4.0);  in.nmadd_c[1][1] = f64_to_bits(12.0);
    in.nmadd_a[2][0] = f64_to_bits(0.0);   in.nmadd_b[2][0] = f64_to_bits(5.0);   in.nmadd_c[2][0] = f64_to_bits(0.0);
    in.nmadd_a[2][1] = f64_to_bits(-0.0);  in.nmadd_b[2][1] = f64_to_bits(1.0);   in.nmadd_c[2][1] = f64_to_bits(-0.0);
    in.nmadd_a[3][0] = f64_to_bits(1e6);   in.nmadd_b[3][0] = f64_to_bits(-1e-3); in.nmadd_c[3][0] = f64_to_bits(500.5);
    in.nmadd_a[3][1] = f64_to_bits(-7.25); in.nmadd_b[3][1] = f64_to_bits(-0.5);  in.nmadd_c[3][1] = f64_to_bits(-1.125);
    for (int k = 4; k < NUM_CASES; ++k) {
        for (int i = 0; i < 2; ++i) {
            in.nmadd_a[k][i] = rng_finite_f64_bits();
            in.nmadd_b[k][i] = rng_finite_f64_bits();
            in.nmadd_c[k][i] = rng_finite_f64_bits();
        }
    }

    /* 12. spu_orx */
    const uint32_t orx_edges[6][4] = {
        { 0u, 0u, 0u, 0u },
        { 0x11111111u, 0u, 0u, 0u },
        { 0u, 0x22222222u, 0u, 0u },
        { 0u, 0u, 0x44444444u, 0u },
        { 0u, 0u, 0u, 0x88888888u },
        { 0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0xFF000000u }
    };
    for (int k = 0; k < 6; ++k)
        std::memcpy(in.orx_a[k], orx_edges[k], 16);
    for (int k = 6; k < NUM_CASES; ++k)
        for (int i = 0; i < 4; ++i)
            in.orx_a[k][i] = rng_u32();

    /* 13. spu_rlqw + 14. spu_rlqwbytebc */
    const int32_t rlqw_counts[NUM_CASES] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 31, -1, -7, 127, -8
    };
    const int32_t rlqwb_counts[NUM_CASES] = {
        0, 1, 7, 8, 9, 15, 16, 24, 56, 63, 64, 120, 127, 128, -8, -1
    };
    for (int k = 0; k < NUM_CASES; ++k) {
        in.rlqw_cnt[k]  = rlqw_counts[k];
        in.rlqwb_cnt[k] = rlqwb_counts[k];
        for (int i = 0; i < 4; ++i) {
            in.rlqw_a[k][i]  = rng_u32();
            in.rlqwb_a[k][i] = rng_u32();
        }
    }
    const uint32_t rot0[4] = { 0x01234567u, 0x89ABCDEFu, 0xFEDCBA98u, 0x76543210u };
    std::memcpy(in.rlqw_a[0],  rot0, 16);
    std::memcpy(in.rlqw_a[1],  rot0, 16);
    std::memcpy(in.rlqwb_a[0], rot0, 16);
    std::memcpy(in.rlqwb_a[3], rot0, 16);
}

static int g_total_fails = 0;

template <typename T, int LANES>
static int compare_group(const char *name,
                         const T (&ppu)[NUM_CASES][LANES],
                         const T (&spu)[NUM_CASES][LANES])
{
    int fails = 0;
    for (int k = 0; k < NUM_CASES; ++k) {
        for (int lane = 0; lane < LANES; ++lane) {
            if (ppu[k][lane] != spu[k][lane]) {
                if (fails < 4) {
                    std::printf("SPU2VMX_FAIL %s %d case=%d ppu=0x%" PRIx64 " spu=0x%" PRIx64 "\n",
                                name, lane, k,
                                (uint64_t)ppu[k][lane], (uint64_t)spu[k][lane]);
                }
                ++fails;
            }
        }
    }
    if (fails > 4)
        std::printf("SPU2VMX_FAIL %s ... (%d total lane mismatches)\n", name, fails);
    g_total_fails += fails;
    return fails;
}

static void dump_dfma_failed_inputs(const char *name,
                                    const CheckInputs &in,
                                    const uint64_t (&ppu)[NUM_CASES][2],
                                    const uint64_t (&spu)[NUM_CASES][2])
{
    int shown = 0;
    for (int k = 0; k < NUM_CASES && shown < 4; ++k) {
        for (int l = 0; l < 2 && shown < 4; ++l) {
            if (ppu[k][l] != spu[k][l]) {
                std::printf("  %s input case=%d lane=%d a=0x%016" PRIx64 " b=0x%016" PRIx64 " c=0x%016" PRIx64 "\n",
                            name, k, l, in.nmadd_a[k][l], in.nmadd_b[k][l], in.nmadd_c[k][l]);
                ++shown;
            }
        }
    }
}

static void dump_failed_inputs(const CheckInputs &in,
                               const CheckOutputs &ppu,
                               const CheckOutputs &spu)
{
    dump_dfma_failed_inputs("madd_d",  in, ppu.madd_d,  spu.madd_d);
    dump_dfma_failed_inputs("msub_d",  in, ppu.msub_d,  spu.msub_d);
    dump_dfma_failed_inputs("nmadd",   in, ppu.nmadd,   spu.nmadd);
    dump_dfma_failed_inputs("nmsub_d", in, ppu.nmsub_d, spu.nmsub_d);

    for (int k = 0; k < NUM_CASES; ++k) {
        if (std::memcmp(ppu.cmpabseq_f[k], spu.cmpabseq_f[k], 16) != 0) {
            for (int l = 0; l < 4; ++l) {
                if (ppu.cmpabseq_f[k][l] != spu.cmpabseq_f[k][l]) {
                    std::printf("  cmpabseq_f input case=%d lane=%d a=0x%08" PRIx32 " b=0x%08" PRIx32 "\n",
                                k, l, in.cmpf_a[k][l], in.cmpf_b[k][l]);
                }
            }
        }
        if (std::memcmp(ppu.cmpabseq_d[k], spu.cmpabseq_d[k], 16) != 0) {
            for (int l = 0; l < 2; ++l) {
                if (ppu.cmpabseq_d[k][l] != spu.cmpabseq_d[k][l]) {
                    std::printf("  cmpabseq_d input case=%d lane=%d a=0x%016" PRIx64 " b=0x%016" PRIx64 "\n",
                                k, l, in.cmpd_a[k][l], in.cmpd_b[k][l]);
                }
            }
        }
        if (std::memcmp(ppu.rlqw[k], spu.rlqw[k], 16) != 0) {
            std::printf("  rlqw input case=%d cnt=%d a={0x%08" PRIx32 ",0x%08" PRIx32 ",0x%08" PRIx32 ",0x%08" PRIx32 "}\n",
                        k, (int)in.rlqw_cnt[k],
                        in.rlqw_a[k][0], in.rlqw_a[k][1], in.rlqw_a[k][2], in.rlqw_a[k][3]);
        }
        if (std::memcmp(ppu.rlqwbytebc[k], spu.rlqwbytebc[k], 16) != 0) {
            std::printf("  rlqwbytebc input case=%d cnt=%d a={0x%08" PRIx32 ",0x%08" PRIx32 ",0x%08" PRIx32 ",0x%08" PRIx32 "}\n",
                        k, (int)in.rlqwb_cnt[k],
                        in.rlqwb_a[k][0], in.rlqwb_a[k][1], in.rlqwb_a[k][2], in.rlqwb_a[k][3]);
        }
    }
}

struct SpuRunCtx {
    sysSpuImage *image;
    u32          group;
    u32          thread;
};

static int spu_op_join(void *ctx, uint32_t *cause, uint32_t *status)
{
    SpuRunCtx *c = static_cast<SpuRunCtx *>(ctx);
    return sysSpuThreadGroupJoin(c->group, cause, status);
}

static int spu_op_exit_status(void *ctx, int32_t *status)
{
    SpuRunCtx *c = static_cast<SpuRunCtx *>(ctx);
    return sysSpuThreadGetExitStatus(c->thread, status);
}

static int spu_op_terminate(void *ctx)
{
    SpuRunCtx *c = static_cast<SpuRunCtx *>(ctx);
    return sysSpuThreadGroupTerminate(c->group, -1);
}

static int spu_op_destroy(void *ctx)
{
    SpuRunCtx *c = static_cast<SpuRunCtx *>(ctx);
    return sysSpuThreadGroupDestroy(c->group);
}

static int spu_op_image_close(void *ctx)
{
    SpuRunCtx *c = static_cast<SpuRunCtx *>(ctx);
    return sysSpuImageClose(c->image);
}

static int run_spu(void)
{
    sysSpuImage image;
    u32 group = 0, thread = 0;
    int rc;

    std::memset(&g_spu_out, 0xA5, sizeof(g_spu_out));

    rc = sysSpuInitialize(6, 0);
    if (rc != 0) {
        std::printf("SPU2VMX_FAIL spu_init -1 rc=0x%08x\n", (unsigned)rc);
        return rc;
    }
    rc = sysSpuImageImport(&image, hello_spu2vmx_check_bin, 0);
    if (rc != 0) {
        std::printf("SPU2VMX_FAIL spu_image -1 rc=0x%08x\n", (unsigned)rc);
        return rc;
    }

    sysSpuThreadGroupAttribute ga{};
    sysSpuThreadGroupAttributeInitialize(ga);
    sysSpuThreadGroupAttributeName(ga, "spu2vmxg");

    sysSpuThreadAttribute ta{};
    sysSpuThreadAttributeInitialize(ta);
    sysSpuThreadAttributeName(ta, "spu2vmxt");
    sysSpuThreadAttributeOption(ta, SPU_THREAD_ATTR_NONE);

    sysSpuThreadArgument arg{};
    arg.arg0 = EA(&g_in);
    arg.arg1 = EA(&g_spu_out);

    rc = sysSpuThreadGroupCreate(&group, 1, 100, &ga);
    if (rc != 0) {
        sysSpuImageClose(&image);
        std::printf("SPU2VMX_FAIL spu_group -1 rc=0x%08x\n", (unsigned)rc);
        return rc;
    }
    rc = sysSpuThreadInitialize(&thread, group, 0, &image, &ta, &arg);
    if (rc != 0 || (rc = sysSpuThreadGroupStart(group)) != 0) {
        sysSpuThreadGroupDestroy(group);
        sysSpuImageClose(&image);
        std::printf("SPU2VMX_FAIL spu_start -1 rc=0x%08x\n", (unsigned)rc);
        return rc;
    }

    SpuRunCtx ctx{ &image, group, thread };
    const SpuFinishOps ops = {
        &ctx,
        spu_op_join,
        spu_op_exit_status,
        spu_op_terminate,
        spu_op_destroy,
        spu_op_image_close,
    };
    const SpuFinish fin = spu_finish(&ops);
    if (fin.rc != 0) {
        std::printf("SPU2VMX_FAIL spu_finish -1 rc=0x%08x cause=%u exit=%d released=%d\n",
                    (unsigned)fin.rc, (unsigned)fin.cause, (int)fin.exit_status, fin.released);
        return fin.rc;
    }
    return 0;
}

int main(void)
{
    fill_inputs(g_in);
    run_all_checks(g_in, g_ppu_out);

    if (run_spu() != 0)
        return 1;

    compare_group("spu_absd",        g_ppu_out.absd,       g_spu_out.absd);
    compare_group("spu_avg",         g_ppu_out.avg,        g_spu_out.avg);
    compare_group("spu_cmpabseq_f",  g_ppu_out.cmpabseq_f, g_spu_out.cmpabseq_f);
    compare_group("spu_cmpabseq_d",  g_ppu_out.cmpabseq_d, g_spu_out.cmpabseq_d);
    compare_group("spu_eqv",         g_ppu_out.eqv,        g_spu_out.eqv);
    compare_group("spu_genbx_u",     g_ppu_out.genbx_u,    g_spu_out.genbx_u);
    compare_group("spu_genbx_s",     g_ppu_out.genbx_s,    g_spu_out.genbx_s);
    compare_group("spu_gencx_u",     g_ppu_out.gencx_u,    g_spu_out.gencx_u);
    compare_group("spu_gencx_s",     g_ppu_out.gencx_s,    g_spu_out.gencx_s);
    compare_group("spu_maskh",       g_ppu_out.maskh,      g_spu_out.maskh);
    compare_group("spu_maskw",       g_ppu_out.maskw,      g_spu_out.maskw);
    compare_group("spu_mhhadd_s",    g_ppu_out.mhhadd_s,   g_spu_out.mhhadd_s);
    compare_group("spu_mhhadd_u",    g_ppu_out.mhhadd_u,   g_spu_out.mhhadd_u);
    compare_group("spu_mulsr",       g_ppu_out.mulsr,      g_spu_out.mulsr);
    compare_group("spu_madd_d",      g_ppu_out.madd_d,     g_spu_out.madd_d);
    compare_group("spu_msub_d",      g_ppu_out.msub_d,     g_spu_out.msub_d);
    compare_group("spu_nmadd",       g_ppu_out.nmadd,      g_spu_out.nmadd);
    compare_group("spu_nmsub_d",     g_ppu_out.nmsub_d,    g_spu_out.nmsub_d);
    compare_group("spu_orx",         g_ppu_out.orx,        g_spu_out.orx);
    compare_group("spu_rlqw",        g_ppu_out.rlqw,       g_spu_out.rlqw);
    compare_group("spu_rlqwbytebc",  g_ppu_out.rlqwbytebc, g_spu_out.rlqwbytebc);
    compare_group("spu_sumb",        g_ppu_out.sumb,       g_spu_out.sumb);

    if (g_total_fails != 0) {
        dump_failed_inputs(g_in, g_ppu_out, g_spu_out);
        std::printf("SPU2VMX_FAIL total -1 mismatches=%d\n", g_total_fails);
        return 1;
    }

    std::printf("SPU2VMX_OK intrinsics=18 groups=22 cases=%d\n", NUM_CASES);
    return 0;
}
