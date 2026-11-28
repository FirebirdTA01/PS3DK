/*
 * spu-codegen-workload — SPU side.
 *
 * Runs six kernels, each RUNS times, and keeps the fastest run, timed with
 * the SPU decrementer (it counts down at the timebase frequency).  Every
 * kernel folds its results into a checksum, so a compiler change that skips
 * work shows up as a wrong sum rather than a faster time.  The results are
 * DMAed back to the PPU-side struct at arg1 (the PPU thread argument arg0);
 * arg2 is a 64 KB main-memory buffer for the DMA kernel.
 */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#define RUNS     5
#define NVEC     1024              /* 16 KB of vectors per array */
#define NKERNEL  6
#define DMA_CHUNK 4096u
#define DMA_TOTAL (64u * 1024u)

typedef struct {
    uint32_t ticks[NKERNEL];
    uint32_t sum[NKERNEL];
    uint32_t text_bytes;
    uint32_t done;
    uint32_t pad[2];
} results_t;

static results_t res __attribute__((aligned(128)));
static vec_float4 fa[NVEC] __attribute__((aligned(128)));
static vec_float4 fb[NVEC] __attribute__((aligned(128)));
static vec_uchar16 ua[NVEC] __attribute__((aligned(128)));
static vec_int4 ia[NVEC] __attribute__((aligned(128)));
static uint32_t dbuf[2][DMA_CHUNK / 4u] __attribute__((aligned(128)));
static uint32_t seed = 0x12345678u;

extern char _etext[], _start[];

static uint32_t rnd(void) { seed = seed * 1664525u + 1013904223u; return seed; }

static inline uint32_t vsum_u(vec_uint4 v)
{
    return spu_extract(v, 0) + spu_extract(v, 1) + spu_extract(v, 2) + spu_extract(v, 3);
}

static inline uint32_t fold_f(vec_float4 v) { return vsum_u((vec_uint4)v); }

/* 0: float multiply-add chain (SIMD math, pipeline latency). */
__attribute__((noinline)) static uint32_t k_madd(void)
{
    vec_float4 acc0 = spu_splats(0.0f), acc1 = acc0, acc2 = acc0, acc3 = acc0;
    for (int r = 0; r < 8; r++)
        for (int i = 0; i < NVEC; i += 4) {
            acc0 = spu_madd(fa[i], fb[i], acc0);
            acc1 = spu_madd(fa[i + 1], fb[i + 1], acc1);
            acc2 = spu_madd(fa[i + 2], fb[i + 2], acc2);
            acc3 = spu_madd(fa[i + 3], fb[i + 3], acc3);
        }
    return fold_f(spu_add(spu_add(acc0, acc1), spu_add(acc2, acc3)));
}

/* 1: byte shuffles and rotates (odd-pipe permute work). */
__attribute__((noinline)) static uint32_t k_shuffle(void)
{
    const vec_uchar16 pat = { 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12 };
    const vec_uchar16 mix = { 0, 17, 2, 19, 4, 21, 6, 23, 8, 25, 10, 27, 12, 29, 14, 31 };
    vec_uchar16 acc = spu_splats((unsigned char)0);
    for (int r = 0; r < 4; r++)
        for (int i = 0; i + 1 < NVEC; i++) {
            vec_uchar16 x = spu_shuffle(ua[i], ua[i], pat);
            x = spu_shuffle(x, ua[i + 1], mix);
            x = spu_rlqwbyte(x, i & 15);
            acc = spu_xor(spu_rlqwbyte(acc, 1), x);   /* order-dependent: repeats do not cancel */
        }
    return vsum_u((vec_uint4)acc);
}

/* 2: branchy scalar code (no dynamic predictor on the SPU). */
__attribute__((noinline)) static uint32_t k_branchy(void)
{
    uint32_t s = 0;
    const uint32_t *w = (const uint32_t *)ia;
    for (int r = 0; r < 2; r++)
        for (int i = 0; i < NVEC * 4; i++) {
            uint32_t v = w[i];
            if (v & 1u) s += v >> 3;
            else if (v & 2u) s ^= v * 3u;
            else if ((v & 12u) == 4u) s -= v;
            else s += 7u;
        }
    return s;
}

/* 3: 4x4 matrix times vertex (the classic transform loop). */
__attribute__((noinline)) static uint32_t k_xform(void)
{
    const vec_float4 m0 = { 1.0f, 0.5f, 0.25f, 0.0f }, m1 = { 0.0f, 1.0f, 0.5f, 0.0f };
    const vec_float4 m2 = { 0.25f, 0.0f, 1.0f, 0.0f }, m3 = { 2.0f, 3.0f, 4.0f, 1.0f };
    vec_float4 acc = spu_splats(0.0f);
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < NVEC; i++) {
            vec_float4 v = fa[i];
            vec_float4 o = spu_mul(spu_splats(spu_extract(v, 0)), m0);
            o = spu_madd(spu_splats(spu_extract(v, 1)), m1, o);
            o = spu_madd(spu_splats(spu_extract(v, 2)), m2, o);
            o = spu_madd(spu_splats(spu_extract(v, 3)), m3, o);
            acc = spu_add(acc, o);
        }
    return fold_f(acc);
}

/* 4: select-based min / max (compare + select, branch-free). */
__attribute__((noinline)) static uint32_t k_select(void)
{
    vec_int4 lo = spu_splats(0x7fffffff), hi = spu_splats((int)0x80000000);
    for (int r = 0; r < 8; r++)
        for (int i = 0; i < NVEC; i++) {
            vec_int4 v = ia[i];
            lo = spu_sel(lo, v, spu_cmpgt(lo, v));
            hi = spu_sel(hi, v, spu_cmpgt(v, hi));
        }
    return vsum_u((vec_uint4)lo) ^ vsum_u((vec_uint4)hi);
}

/* 5: double-buffered DMA get, process, put over 64 KB of main memory. */
__attribute__((noinline)) static uint32_t k_dma(uint64_t ea)
{
    uint32_t s = 0;
    const unsigned n = DMA_TOTAL / DMA_CHUNK;
    mfc_get(dbuf[0], ea, DMA_CHUNK, 0, 0, 0);
    for (unsigned c = 0; c < n; c++) {
        const unsigned b = c & 1u;
        if (c + 1 < n) {
            /* The other buffer's put (tag b^1) must finish before it is refilled. */
            mfc_write_tag_mask(1u << (b ^ 1u));
            mfc_read_tag_status_all();
            mfc_get(dbuf[b ^ 1u], ea + (uint64_t)(c + 1) * DMA_CHUNK, DMA_CHUNK, b ^ 1u, 0, 0);
        }
        mfc_write_tag_mask(1u << b);
        mfc_read_tag_status_all();
        for (unsigned i = 0; i < DMA_CHUNK / 4u; i++) {
            dbuf[b][i] = dbuf[b][i] * 2654435761u + c;
            s += dbuf[b][i];
        }
        mfc_put(dbuf[b], ea + (uint64_t)c * DMA_CHUNK, DMA_CHUNK, b, 0, 0);
    }
    mfc_write_tag_mask(3u);
    mfc_read_tag_status_all();
    return s;
}

static inline uint32_t now(void) { return spu_readch(SPU_RdDec); }

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
    (void)arg3; (void)arg4;
    for (int i = 0; i < NVEC; i++) {
        fa[i] = (vec_float4){ (float)(rnd() & 255) * 0.01f, (float)(rnd() & 255) * 0.01f,
                              (float)(rnd() & 255) * 0.01f, 1.0f };
        fb[i] = (vec_float4){ 0.5f, 0.25f, 0.125f, 1.0f };
        ua[i] = (vec_uchar16)(vec_uint4){ rnd(), rnd(), rnd(), rnd() };
        ia[i] = (vec_int4){ (int)rnd(), (int)rnd(), (int)rnd(), (int)rnd() };
    }
    spu_writech(SPU_WrDec, 0xffffffffu);
    for (int k = 0; k < NKERNEL; k++) res.ticks[k] = 0xffffffffu;
    for (int run = 0; run < RUNS; run++)
        for (int k = 0; k < NKERNEL; k++) {
            const uint32_t t0 = now();
            uint32_t s;
            switch (k) {
            case 0: s = k_madd(); break;
            case 1: s = k_shuffle(); break;
            case 2: s = k_branchy(); break;
            case 3: s = k_xform(); break;
            case 4: s = k_select(); break;
            default: s = k_dma(arg2); break;
            }
            const uint32_t t = t0 - now();        /* the decrementer counts down */
            if (t < res.ticks[k]) res.ticks[k] = t;
            res.sum[k] = s;
        }
    res.text_bytes = (uint32_t)(_etext - _start);
    res.done = 1;
    mfc_put(&res, arg1, sizeof res, 0, 0, 0);
    mfc_write_tag_mask(1u);
    mfc_read_tag_status_all();
    sys_spu_thread_exit(0);
    return 0;
}
