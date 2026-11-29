/* spu-mem-patterns (SPU side): correctness and timing of the copy, move and
 * clear loops in loops.inc, compiled twice in this image (off_* with
 * -ftree-loop-distribute-patterns forced off, on_* forced on).
 *
 * Correctness: every case fills a source pattern and a guard pattern, runs
 * the loop at a source/destination offset and length, and checks EVERY byte
 * of the destination buffer window, guards included, against a value
 * derived independently by formula (not by running the loop again).  All
 * harness accesses go through volatile pointers, and this file is built with
 * the pass off, so the harness itself never becomes a library call.
 *   bytes:  lengths 0, 1, 15, 16, 17, 31, 32, 33, 64 at every offset pair
 *           mod 16; 256, 1024, 4096, 16384 at offsets {0, 1, 15} squared;
 *           move also at both overlap directions, distances 1, 4, 15, 16,
 *           17, 64 (forward element copy semantics, as the C loop says)
 *   u32:    the same lengths in elements of 4 bytes, offsets 0..3 elements
 *   qword:  the same lengths in elements of 16 bytes, aligned
 * Typed loops only ever see objects of their own type, correctly aligned.
 *
 * Every case also counts in res.ncases_by[kind][arm], which the PPU checks
 * against its own expected table (check.h).
 *
 * Timing (SPU decrementer, RAW wrap-safe unsigned differences; the measured
 * timer overhead is reported, never subtracted): per configuration and
 * length, the two arms interleaved MP_REPS times, alternating which goes
 * first.  The first measured run of each arm is reported alone ("first": it
 * runs after the whole correctness sweep, so it is NOT a cold start); min and
 * median are over the other MP_REPS - 1 warm runs; sat counts the runs that
 * were <= the overhead.  The checksum reads the destination each timed run
 * actually wrote, so no run is dead.  The results go to PPU memory in one
 * DMA; the exit status is the failure mask.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "../results.h"

typedef vector unsigned int mp_qword;

#define DECL(p) \
    void p##_copy_u8(uint8_t *restrict, const uint8_t *restrict, size_t); \
    void p##_move_u8(uint8_t *, const uint8_t *, size_t); \
    void p##_clear_u8(uint8_t *, size_t); \
    void p##_fill_u8(uint8_t *, int, size_t); \
    void p##_copy_u32(uint32_t *restrict, const uint32_t *restrict, size_t); \
    void p##_clear_u32(uint32_t *, size_t); \
    void p##_copy_qw(mp_qword *restrict, const mp_qword *restrict, size_t); \
    void p##_clear_qw(mp_qword *, size_t);
DECL(off)
DECL(on)

#define MAXB  16384u            /* the longest case, bytes */
#define G     32u               /* guard bytes before and after (>= 16 + 15) */
#define WIN8  (MAXB + 16 + 2 * G)   /* G + max offset 15 (+1) + MAXB + G: the byte and u32 windows */
#define OVL8  (MAXB + 64 + 2 * G)

static uint8_t  src8[WIN8] __attribute__((aligned(128)));
static uint8_t  dst8[WIN8] __attribute__((aligned(128)));
static uint8_t  ovl8[OVL8] __attribute__((aligned(128)));
static uint32_t src32[WIN8 / 4] __attribute__((aligned(128)));
static uint32_t dst32[WIN8 / 4] __attribute__((aligned(128)));
static mp_qword srcq[WIN8 / 16] __attribute__((aligned(128)));
static mp_qword dstq[WIN8 / 16] __attribute__((aligned(128)));
static mp_results_t res __attribute__((aligned(128)));

static const uint32_t lens[] = {0, 1, 15, 16, 17, 31, 32, 33, 64, 256, 1024, 4096, 16384};
#define NLENS (sizeof lens / sizeof lens[0])
static const uint32_t big_offs[] = {0, 1, 15};

static inline uint8_t pat(uint32_t i) { return (uint8_t)((i * 167u + 13u) ^ (i >> 8)); }
static inline uint32_t pat32(uint32_t i) { return i * 2654435761u + 0x9e3779b9u; }
#define GUARD8  0xa5u
#define GUARD32 0xa5a5a5a5u
#define FILLC   0x5c

static void fail(uint32_t kind, uint32_t arm, uint32_t len, uint32_t sa, uint32_t da, int32_t ovl,
                 uint32_t index, uint32_t got, uint32_t want)
{
    res.failmask |= 1u << (kind * 2 + arm);
    if (res.nfailed++ == 0) {
        res.ff_kind = kind; res.ff_arm = arm; res.ff_len = len; res.ff_sa = sa; res.ff_da = da;
        res.ff_overlap = ovl; res.ff_index = index; res.ff_got = got; res.ff_want = want;
    }
}

/* ---- bytes: copy / move (separate buffers) / clear / fill ---- */
static void byte_case(uint32_t kind, uint32_t arm, uint32_t n, uint32_t sa, uint32_t da)
{
    volatile uint8_t *vs = src8, *vd = dst8;
    uint32_t span = G + 16 + n + G;              /* the window that is set up and checked */
    for (uint32_t j = 0; j < span; j++) { vs[j] = pat(j); vd[j] = GUARD8; }
    uint8_t *d = dst8 + G + da;
    const uint8_t *s = src8 + G + sa;
    switch (kind) {
    case MP_COPY_U8:  (arm ? on_copy_u8 : off_copy_u8)(d, s, n); break;
    case MP_MOVE_U8:  (arm ? on_move_u8 : off_move_u8)(d, s, n); break;
    case MP_CLEAR_U8: (arm ? on_clear_u8 : off_clear_u8)(d, n); break;
    default:          (arm ? on_fill_u8 : off_fill_u8)(d, FILLC, n); break;
    }
    res.ncases++;
    res.ncases_by[kind][arm]++;
    for (uint32_t j = 0; j < span; j++) {
        uint32_t want = GUARD8;
        if (j >= G + da && j < G + da + n) {
            uint32_t i = j - (G + da);
            want = kind == MP_CLEAR_U8 ? 0u : kind == MP_FILL_U8 ? (uint32_t)FILLC : pat(G + sa + i);
        }
        if (vd[j] != want) { fail(kind, arm, n, sa, da, 0, j, vd[j], want); return; }
    }
}

/* ---- bytes: move within one buffer; dist > 0: destination ahead of the source by dist, dist < 0: source ahead ---- */
static void overlap_case(uint32_t arm, uint32_t n, int32_t dist)
{
    volatile uint8_t *vo = ovl8;
    uint32_t k = (uint32_t)(dist < 0 ? -dist : dist);
    uint32_t s_off = G + (dist < 0 ? k : 0), d_off = G + (dist > 0 ? k : 0);
    uint32_t span = G + k + n + G;
    for (uint32_t j = 0; j < span; j++) vo[j] = pat(j);
    (arm ? on_move_u8 : off_move_u8)(ovl8 + d_off, ovl8 + s_off, n);
    res.ncases++;
    res.ncases_by[MP_MOVE_U8][arm]++;
    for (uint32_t j = 0; j < span; j++) {
        uint32_t want = pat(j);
        if (j >= d_off && j < d_off + n) {
            uint32_t i = j - d_off;
            /* forward copy: with the destination ahead, d[i] reads what d[i - k] already wrote */
            want = dist > 0 ? pat(s_off + i % k) : pat(s_off + i);
        }
        if (vo[j] != want) { fail(MP_MOVE_U8, arm, n, 0, 0, dist, j, vo[j], want); return; }
    }
}

/* ---- u32 elements: offsets in elements 0..3 (0, 4, 8, 12 bytes mod 16) ---- */
static void u32_case(uint32_t kind, uint32_t arm, uint32_t ne, uint32_t sa, uint32_t da)
{
    volatile uint32_t *vs = src32, *vd = dst32;
    uint32_t span = G / 4 + 4 + ne + G / 4;
    for (uint32_t j = 0; j < span; j++) { vs[j] = pat32(j); vd[j] = GUARD32; }
    if (kind == MP_COPY_U32) (arm ? on_copy_u32 : off_copy_u32)(dst32 + G / 4 + da, src32 + G / 4 + sa, ne);
    else (arm ? on_clear_u32 : off_clear_u32)(dst32 + G / 4 + da, ne);
    res.ncases++;
    res.ncases_by[kind][arm]++;
    for (uint32_t j = 0; j < span; j++) {
        uint32_t want = GUARD32;
        if (j >= G / 4 + da && j < G / 4 + da + ne)
            want = kind == MP_CLEAR_U32 ? 0u : pat32(G / 4 + sa + (j - (G / 4 + da)));
        if (vd[j] != want) { fail(kind, arm, ne * 4, sa * 4, da * 4, 0, j, vd[j], want); return; }
    }
}

/* ---- qword elements, aligned; checked word by word through volatile words of the qword objects ---- */
static void qw_case(uint32_t kind, uint32_t arm, uint32_t ne)
{
    uint32_t span = G / 16 + ne + G / 16;
    for (uint32_t j = 0; j < span; j++) {
        volatile mp_qword *vs = &srcq[j], *vd = &dstq[j];
        *vs = (mp_qword){pat32(4 * j), pat32(4 * j + 1), pat32(4 * j + 2), pat32(4 * j + 3)};
        *vd = (mp_qword){GUARD32, GUARD32, GUARD32, GUARD32};
    }
    if (kind == MP_COPY_QW) (arm ? on_copy_qw : off_copy_qw)(dstq + G / 16, srcq + G / 16, ne);
    else (arm ? on_clear_qw : off_clear_qw)(dstq + G / 16, ne);
    res.ncases++;
    res.ncases_by[kind][arm]++;
    for (uint32_t j = 0; j < span; j++) {
        volatile mp_qword *vd = &dstq[j];
        mp_qword got = *vd;
        for (uint32_t w = 0; w < 4; w++) {
            uint32_t want = GUARD32;
            if (j >= G / 16 && j < G / 16 + ne)
                want = kind == MP_CLEAR_QW ? 0u : pat32(4 * j + w);
            if (spu_extract(got, w) != want) { fail(kind, arm, ne * 16, 0, 0, 0, 4 * j + w, spu_extract(got, w), want); return; }
        }
    }
}

static void correctness(void)
{
    static const int32_t dists[] = {1, 4, 15, 16, 17, 64, -1, -4, -15, -16, -17, -64};
    for (uint32_t arm = 0; arm < 2; arm++)
        for (uint32_t li = 0; li < NLENS; li++) {
            uint32_t n = lens[li];
            for (uint32_t kind = MP_COPY_U8; kind <= MP_FILL_U8; kind++) {
                if (n <= 64) {
                    for (uint32_t sa = 0; sa < 16; sa++)
                        for (uint32_t da = 0; da < 16; da++)
                            if ((kind != MP_CLEAR_U8 && kind != MP_FILL_U8) || sa == 0)
                                byte_case(kind, arm, n, sa, da);
                } else {
                    for (uint32_t a = 0; a < 3; a++)
                        for (uint32_t b = 0; b < 3; b++)
                            if ((kind != MP_CLEAR_U8 && kind != MP_FILL_U8) || a == 0)
                                byte_case(kind, arm, n, big_offs[a], big_offs[b]);
                }
            }
            for (uint32_t di = 0; di < sizeof dists / sizeof dists[0]; di++)
                overlap_case(arm, n, dists[di]);
            uint32_t ne32 = n / 4, neq = n / 16;
            if (n == 1) ne32 = neq = 1;            /* one element */
            if (n == 0 || n == 1 || n % 4 == 0)
                for (uint32_t sa = 0; sa < 4; sa++)
                    for (uint32_t da = 0; da < 4; da++) {
                        u32_case(MP_COPY_U32, arm, ne32, sa, da);
                        if (sa == 0) u32_case(MP_CLEAR_U32, arm, ne32, 0, da);
                    }
            if (n == 0 || n == 1 || n % 16 == 0) {
                qw_case(MP_COPY_QW, arm, neq);
                qw_case(MP_CLEAR_QW, arm, neq);
            }
        }
}

/* ---- timing ---- */
static uint32_t overhead(void)
{
    uint32_t best = 0xffffffffu;
    for (int r = 0; r < 64; r++) {
        uint32_t t0 = spu_read_decrementer();
        uint32_t t1 = spu_read_decrementer();
        if (t0 - t1 < best) best = t0 - t1;
    }
    return best;
}

static uint32_t timed(uint32_t kind, uint32_t arm, uint32_t len, uint32_t sa, uint32_t da)
{
    uint32_t t0 = spu_read_decrementer(), t1;
    switch (kind) {
    case MP_COPY_U8:   (arm ? on_copy_u8 : off_copy_u8)(dst8 + G + da, src8 + G + sa, len); break;
    case MP_MOVE_U8:   (arm ? on_move_u8 : off_move_u8)(dst8 + G + da, src8 + G + sa, len); break;
    case MP_CLEAR_U8:  (arm ? on_clear_u8 : off_clear_u8)(dst8 + G + da, len); break;
    case MP_FILL_U8:   (arm ? on_fill_u8 : off_fill_u8)(dst8 + G + da, FILLC, len); break;
    case MP_COPY_U32:  (arm ? on_copy_u32 : off_copy_u32)(dst32 + G / 4 + da / 4, src32 + G / 4 + sa / 4, len / 4); break;
    case MP_CLEAR_U32: (arm ? on_clear_u32 : off_clear_u32)(dst32 + G / 4 + da / 4, len / 4); break;
    case MP_COPY_QW:   (arm ? on_copy_qw : off_copy_qw)(dstq + G / 16, srcq + G / 16, len / 16); break;
    default:           (arm ? on_clear_qw : off_clear_qw)(dstq + G / 16, len / 16); break;
    }
    t1 = spu_read_decrementer();
    /* keep the stores observable: read the first and last element this run wrote, in the buffer it wrote */
    uint32_t a = 0, b = 0;
    if (len) {
        switch (kind) {
        case MP_COPY_U8: case MP_MOVE_U8: case MP_CLEAR_U8: case MP_FILL_U8: {
            volatile uint8_t *v8 = dst8;
            a = v8[G + da]; b = v8[G + da + len - 1];
            break;
        }
        case MP_COPY_U32: case MP_CLEAR_U32: {
            volatile uint32_t *v32 = dst32;
            a = v32[G / 4 + da / 4]; b = v32[G / 4 + da / 4 + len / 4 - 1];
            break;
        }
        default: {
            volatile mp_qword *vq = dstq;
            mp_qword fq = vq[G / 16], lq = vq[G / 16 + len / 16 - 1];
            a = spu_extract(fq, 0); b = spu_extract(lq, 3);
            break;
        }
        }
    }
    res.checksum = res.checksum * 31u + a + 7u * b;
    return t0 - t1;                              /* RAW ticks: the decrementer counts down; unsigned difference survives a wrap */
}

static uint32_t median(uint32_t *v, int n)
{
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && v[j - 1] > v[j]; j--) { uint32_t t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
    return v[n / 2];
}

static void timing(void)
{
    static const struct { uint32_t kind, sa, da; } cfg[] = {
        {MP_COPY_U8, 0, 0}, {MP_COPY_U8, 0, 1}, {MP_COPY_U8, 3, 7}, {MP_MOVE_U8, 0, 0},
        {MP_CLEAR_U8, 0, 0}, {MP_CLEAR_U8, 0, 1}, {MP_FILL_U8, 0, 0}, {MP_COPY_U32, 0, 0},
        {MP_COPY_U32, 0, 4}, {MP_CLEAR_U32, 0, 0}, {MP_COPY_QW, 0, 0}, {MP_CLEAR_QW, 0, 0},
    };
    static const uint32_t tlens[] = {16, 64, 256, 1024, 4096, 16384};
    res.overhead = overhead();
    res.reps = MP_REPS;
    for (uint32_t c = 0; c < sizeof cfg / sizeof cfg[0]; c++)
        for (uint32_t l = 0; l < sizeof tlens / sizeof tlens[0]; l++) {
            if (res.ntimes >= MP_MAX_TIMES) return;
            mp_time_t *t = &res.times[res.ntimes++];
            uint32_t v[2][MP_REPS];
            for (int r = 0; r < MP_REPS; r++)
                for (int k = 0; k < 2; k++) {
                    uint32_t arm = (uint32_t)((r + k) & 1);   /* alternate which arm goes first */
                    v[arm][r] = timed(cfg[c].kind, arm, tlens[l], cfg[c].sa, cfg[c].da);
                }
            t->kind = cfg[c].kind; t->len = tlens[l]; t->sa = cfg[c].sa; t->da = cfg[c].da;
            t->first_off = v[0][0]; t->first_on = v[1][0];
            t->sat_off = t->sat_on = 0;
            for (int r = 0; r < MP_REPS; r++) { t->sat_off += v[0][r] <= res.overhead; t->sat_on += v[1][r] <= res.overhead; }
            /* warm: runs 1 .. MP_REPS - 1 (15 values; the median is the middle one) */
            uint32_t mn0 = v[0][1], mn1 = v[1][1];
            for (int r = 2; r < MP_REPS; r++) { if (v[0][r] < mn0) mn0 = v[0][r]; if (v[1][r] < mn1) mn1 = v[1][r]; }
            t->min_off = mn0; t->min_on = mn1;
            t->med_off = median(v[0] + 1, MP_REPS - 1); t->med_on = median(v[1] + 1, MP_REPS - 1);
        }
}

int main(uint64_t results_ea, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
    (void)arg2; (void)arg3; (void)arg4;
    res.magic = MP_MAGIC;
    res.version = MP_VERSION;
    res.memcpy_addr = (uint32_t)(uintptr_t)&memcpy;
    res.memmove_addr = (uint32_t)(uintptr_t)&memmove;
    res.memset_addr = (uint32_t)(uintptr_t)&memset;
    spu_write_decrementer(0x7fffffffu);
    correctness();
    timing();
    mfc_put(&res, results_ea, sizeof res, 1, 0, 0);
    mfc_write_tag_mask(1u << 1);
    mfc_read_tag_status_all();
    /* Returning from main ends in the crt's stop 0x2000, which LV2 does not
       know; the exit status reaches the PPU only through sys_spu_thread_exit. */
    sys_spu_thread_exit((int)res.failmask);
    return 0;
}
