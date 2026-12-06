/*
 * spu2vmx_check.h - shared PPU (<spu2vmx.h>) and SPU (<spu_intrinsics.h>)
 * test vectors and evaluation kernel for hello-spu2vmx-check.
 *
 * Both targets compile run_all_checks() over the exact same CheckInputs
 * block so PPU VMX emulation is checked lane-for-lane against real SPU
 * execution.
 */
#ifndef HELLO_SPU2VMX_CHECK_H
#define HELLO_SPU2VMX_CHECK_H

#include <cstdint>
#include <cstring>

#ifdef __SPU__
#include <spu_intrinsics.h>
#else
#include <altivec.h>
#include <spu2vmx.h>
#endif

static constexpr int NUM_CASES = 16;

struct alignas(128) CheckInputs {
    uint8_t  absd_a[NUM_CASES][16];
    uint8_t  absd_b[NUM_CASES][16];

    uint8_t  avg_a[NUM_CASES][16];
    uint8_t  avg_b[NUM_CASES][16];

    uint32_t cmpf_a[NUM_CASES][4];   /* IEEE-754 normal float bit patterns */
    uint32_t cmpf_b[NUM_CASES][4];

    uint64_t cmpd_a[NUM_CASES][2];   /* IEEE-754 double bit patterns */
    uint64_t cmpd_b[NUM_CASES][2];

    uint32_t eqv_a[NUM_CASES][4];
    uint32_t eqv_b[NUM_CASES][4];

    uint32_t genbx_a[NUM_CASES][4];
    uint32_t genbx_b[NUM_CASES][4];
    uint32_t genbx_c[NUM_CASES][4];

    int32_t  genbxs_a[NUM_CASES][4];
    int32_t  genbxs_b[NUM_CASES][4];
    int32_t  genbxs_c[NUM_CASES][4];

    uint32_t gencx_a[NUM_CASES][4];
    uint32_t gencx_b[NUM_CASES][4];
    uint32_t gencx_c[NUM_CASES][4];

    int32_t  gencxs_a[NUM_CASES][4];
    int32_t  gencxs_b[NUM_CASES][4];
    int32_t  gencxs_c[NUM_CASES][4];

    int32_t  maskh_in[NUM_CASES];
    int32_t  maskw_in[NUM_CASES];

    int16_t  mhhadds_a[NUM_CASES][8];
    int16_t  mhhadds_b[NUM_CASES][8];
    int32_t  mhhadds_c[NUM_CASES][4];

    uint16_t mhhaddu_a[NUM_CASES][8];
    uint16_t mhhaddu_b[NUM_CASES][8];
    uint32_t mhhaddu_c[NUM_CASES][4];

    int16_t  mulsr_a[NUM_CASES][8];
    int16_t  mulsr_b[NUM_CASES][8];

    uint64_t nmadd_a[NUM_CASES][2];
    uint64_t nmadd_b[NUM_CASES][2];
    uint64_t nmadd_c[NUM_CASES][2];

    uint32_t orx_a[NUM_CASES][4];

    uint32_t rlqw_a[NUM_CASES][4];
    int32_t  rlqw_cnt[NUM_CASES];

    uint32_t rlqwb_a[NUM_CASES][4];
    int32_t  rlqwb_cnt[NUM_CASES];

    uint8_t  sumb_a[NUM_CASES][16];
    uint8_t  sumb_b[NUM_CASES][16];
};

struct alignas(128) CheckOutputs {
    uint8_t  absd[NUM_CASES][16];
    uint8_t  avg[NUM_CASES][16];
    uint32_t cmpabseq_f[NUM_CASES][4];
    uint64_t cmpabseq_d[NUM_CASES][2];
    uint32_t eqv[NUM_CASES][4];
    uint32_t genbx_u[NUM_CASES][4];
    uint32_t genbx_s[NUM_CASES][4];
    uint32_t gencx_u[NUM_CASES][4];
    uint32_t gencx_s[NUM_CASES][4];
    uint16_t maskh[NUM_CASES][8];
    uint32_t maskw[NUM_CASES][4];
    uint32_t mhhadd_s[NUM_CASES][4];
    uint32_t mhhadd_u[NUM_CASES][4];
    uint32_t mulsr[NUM_CASES][4];
    uint64_t madd_d[NUM_CASES][2];
    uint64_t msub_d[NUM_CASES][2];
    uint64_t nmadd[NUM_CASES][2];
    uint64_t nmsub_d[NUM_CASES][2];
    uint32_t orx[NUM_CASES][4];
    uint32_t rlqw[NUM_CASES][4];
    uint32_t rlqwbytebc[NUM_CASES][4];
    uint16_t sumb[NUM_CASES][8];
};

static_assert(sizeof(CheckInputs) % 16 == 0 && sizeof(CheckInputs) <= 16384,
              "CheckInputs must fit in a single 16 KiB SPU MFC DMA");
static_assert(sizeof(CheckOutputs) % 16 == 0 && sizeof(CheckOutputs) <= 16384,
              "CheckOutputs must fit in a single 16 KiB SPU MFC DMA");

template <typename VecT, typename SrcT>
static inline VecT load_vec(const SrcT *src)
{
    VecT v;
    std::memcpy(&v, src, 16);
    return v;
}

template <typename DstT, typename VecT>
static inline void store_vec(DstT *dst, VecT v)
{
    std::memcpy(dst, &v, 16);
}

static inline void run_all_checks(const CheckInputs &in, CheckOutputs &out)
{
    for (int k = 0; k < NUM_CASES; ++k) {
        /* 1. spu_absd */
        store_vec(out.absd[k],
                  spu_absd(load_vec<vec_uchar16>(in.absd_a[k]),
                           load_vec<vec_uchar16>(in.absd_b[k])));

        /* 2. spu_avg */
        store_vec(out.avg[k],
                  spu_avg(load_vec<vec_uchar16>(in.avg_a[k]),
                          load_vec<vec_uchar16>(in.avg_b[k])));

        /* 3. spu_cmpabseq (float4 and double2) */
        store_vec(out.cmpabseq_f[k],
                  spu_cmpabseq(load_vec<vec_float4>(in.cmpf_a[k]),
                               load_vec<vec_float4>(in.cmpf_b[k])));
        store_vec(out.cmpabseq_d[k],
                  spu_cmpabseq(load_vec<vec_double2>(in.cmpd_a[k]),
                               load_vec<vec_double2>(in.cmpd_b[k])));

        /* 4. spu_eqv */
        store_vec(out.eqv[k],
                  spu_eqv(load_vec<vec_uint4>(in.eqv_a[k]),
                          load_vec<vec_uint4>(in.eqv_b[k])));

        /* 5. spu_genbx (uint4 and int4) */
        store_vec(out.genbx_u[k],
                  spu_genbx(load_vec<vec_uint4>(in.genbx_a[k]),
                            load_vec<vec_uint4>(in.genbx_b[k]),
                            load_vec<vec_uint4>(in.genbx_c[k])));
        store_vec(out.genbx_s[k],
                  spu_genbx(load_vec<vec_int4>(in.genbxs_a[k]),
                            load_vec<vec_int4>(in.genbxs_b[k]),
                            load_vec<vec_int4>(in.genbxs_c[k])));

        /* 6. spu_gencx (uint4 and int4) */
        store_vec(out.gencx_u[k],
                  spu_gencx(load_vec<vec_uint4>(in.gencx_a[k]),
                            load_vec<vec_uint4>(in.gencx_b[k]),
                            load_vec<vec_uint4>(in.gencx_c[k])));
        store_vec(out.gencx_s[k],
                  spu_gencx(load_vec<vec_int4>(in.gencxs_a[k]),
                            load_vec<vec_int4>(in.gencxs_b[k]),
                            load_vec<vec_int4>(in.gencxs_c[k])));

        /* 7. spu_maskh */
        store_vec(out.maskh[k], spu_maskh(in.maskh_in[k]));

        /* 8. spu_maskw */
        store_vec(out.maskw[k], spu_maskw(in.maskw_in[k]));

        /* 9. spu_mhhadd (short8+int4 and ushort8+uint4) */
        store_vec(out.mhhadd_s[k],
                  spu_mhhadd(load_vec<vec_short8>(in.mhhadds_a[k]),
                             load_vec<vec_short8>(in.mhhadds_b[k]),
                             load_vec<vec_int4>(in.mhhadds_c[k])));
        store_vec(out.mhhadd_u[k],
                  spu_mhhadd(load_vec<vec_ushort8>(in.mhhaddu_a[k]),
                             load_vec<vec_ushort8>(in.mhhaddu_b[k]),
                             load_vec<vec_uint4>(in.mhhaddu_c[k])));

        /* 10. spu_mulsr */
        store_vec(out.mulsr[k],
                  spu_mulsr(load_vec<vec_short8>(in.mulsr_a[k]),
                            load_vec<vec_short8>(in.mulsr_b[k])));

        /* 11. double FMA family: spu_madd, spu_msub, spu_nmadd, spu_nmsub */
        {
            vec_double2 da = load_vec<vec_double2>(in.nmadd_a[k]);
            vec_double2 db = load_vec<vec_double2>(in.nmadd_b[k]);
            vec_double2 dc = load_vec<vec_double2>(in.nmadd_c[k]);
            store_vec(out.madd_d[k],  spu_madd(da, db, dc));
            store_vec(out.msub_d[k],  spu_msub(da, db, dc));
            store_vec(out.nmadd[k],   spu_nmadd(da, db, dc));
            store_vec(out.nmsub_d[k], spu_nmsub(da, db, dc));
        }

        /* 12. spu_orx */
        store_vec(out.orx[k], spu_orx(load_vec<vec_uint4>(in.orx_a[k])));

        /* 13. spu_rlqw */
        store_vec(out.rlqw[k],
                  spu_rlqw(load_vec<vec_uint4>(in.rlqw_a[k]), in.rlqw_cnt[k]));

        /* 14. spu_rlqwbytebc */
        store_vec(out.rlqwbytebc[k],
                  spu_rlqwbytebc(load_vec<vec_uint4>(in.rlqwb_a[k]),
                                 in.rlqwb_cnt[k]));

        /* 15. spu_sumb */
        store_vec(out.sumb[k],
                  spu_sumb(load_vec<vec_uchar16>(in.sumb_a[k]),
                           load_vec<vec_uchar16>(in.sumb_b[k])));
    }
}

#endif /* HELLO_SPU2VMX_CHECK_H */
