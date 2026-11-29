/* spu-mem-patterns: PPU-side validation of the SPU result block (header only, so a host test can include it).
 *
 * The expected per-kind/arm case counts and the timing schedule are written out here on purpose, independently
 * of the SPU schedule in spu/main.c: a result block that ran fewer cases, other cases or another timing schedule
 * is INVALID, not OK.  The counts were enumerated from the documented schedule (13 lengths; every offset pair
 * mod 16 up to 64 bytes, {0,1,15} squared above; clear/fill at source offset 0 only; move also 12 overlap
 * distances; u32 lengths 0, 1 and multiples of 4, 4x4 offsets (clear 1x4); qword lengths 0, 1 and multiples of 16).
 */
#ifndef SPU_MEM_PATTERNS_CHECK_H
#define SPU_MEM_PATTERNS_CHECK_H

#include <stdint.h>
#include <stdio.h>

#include "results.h"

static const uint32_t mp_expect_cases[MP_KINDS] = {
    2340,  /* copy_u8 */
    2496,  /* move_u8: 2340 + 13 lengths x 12 overlap distances */
    156,   /* clear_u8 */
    156,   /* fill_u8 */
    144,   /* copy_u32 */
    36,    /* clear_u32 */
    9,     /* copy_qw */
    9,     /* clear_qw */
};
#define MP_EXPECT_TOTAL 10692u          /* 2 arms x the sum above */

static const struct { uint32_t kind, sa, da; } mp_expect_cfg[] = {
    {MP_COPY_U8, 0, 0}, {MP_COPY_U8, 0, 1}, {MP_COPY_U8, 3, 7}, {MP_MOVE_U8, 0, 0},
    {MP_CLEAR_U8, 0, 0}, {MP_CLEAR_U8, 0, 1}, {MP_FILL_U8, 0, 0}, {MP_COPY_U32, 0, 0},
    {MP_COPY_U32, 0, 4}, {MP_CLEAR_U32, 0, 0}, {MP_COPY_QW, 0, 0}, {MP_CLEAR_QW, 0, 0},
};
static const uint32_t mp_expect_tlens[] = {16, 64, 256, 1024, 4096, 16384};
#define MP_EXPECT_NTIMES 72u            /* 12 configurations x 6 lengths */

/* Returns 0 when the block is complete and self-consistent; otherwise 1 with a reason in why. */
static int mp_validate(const mp_results_t *r, int32_t exit_status, char *why, size_t n)
{
    uint32_t total = 0;
    if (r->magic != MP_MAGIC) { snprintf(why, n, "magic %llx", (unsigned long long)r->magic); return 1; }
    if (r->version != MP_VERSION) { snprintf(why, n, "version %u", r->version); return 1; }
    if ((int32_t)r->failmask != exit_status) { snprintf(why, n, "mask 0x%x but exit 0x%x", r->failmask, (unsigned)exit_status); return 1; }
    if (r->failmask >> (2 * MP_KINDS)) { snprintf(why, n, "illegal mask bits 0x%x", r->failmask); return 1; }
    for (int k = 0; k < MP_KINDS; k++)
        for (int a = 0; a < 2; a++) {
            if (r->ncases_by[k][a] != mp_expect_cases[k]) {
                snprintf(why, n, "kind %d arm %d ran %u cases, expected %u", k, a, r->ncases_by[k][a], mp_expect_cases[k]);
                return 1;
            }
            total += r->ncases_by[k][a];
        }
    if (total != MP_EXPECT_TOTAL || r->ncases != MP_EXPECT_TOTAL) { snprintf(why, n, "ncases %u (sum %u), expected %u", r->ncases, total, MP_EXPECT_TOTAL); return 1; }
    if ((r->failmask == 0) != (r->nfailed == 0)) { snprintf(why, n, "mask 0x%x with %u failed cases", r->failmask, r->nfailed); return 1; }
    if (r->nfailed > r->ncases) { snprintf(why, n, "nfailed %u > ncases %u", r->nfailed, r->ncases); return 1; }
    if (r->nfailed) {
        if (r->ff_kind >= MP_KINDS || r->ff_arm > 1 || !(r->failmask & (1u << (r->ff_kind * 2 + r->ff_arm)))) {
            snprintf(why, n, "first failure kind %u arm %u not in mask 0x%x", r->ff_kind, r->ff_arm, r->failmask);
            return 1;
        }
    }
    if (r->reps != MP_REPS) { snprintf(why, n, "reps %u, expected %u", r->reps, MP_REPS); return 1; }
    if (r->ntimes != MP_EXPECT_NTIMES) { snprintf(why, n, "ntimes %u, expected %u", r->ntimes, MP_EXPECT_NTIMES); return 1; }
    for (uint32_t i = 0; i < MP_EXPECT_NTIMES; i++) {
        const mp_time_t *t = &r->times[i];
        uint32_t c = i / 6, l = i % 6;
        if (t->kind != mp_expect_cfg[c].kind || t->sa != mp_expect_cfg[c].sa || t->da != mp_expect_cfg[c].da
                || t->len != mp_expect_tlens[l]) {
            snprintf(why, n, "timing record %u is kind %u len %u sa %u da %u, not the schedule's", i, t->kind, t->len, t->sa, t->da);
            return 1;
        }
        if (t->sat_off > MP_REPS || t->sat_on > MP_REPS || t->min_off > t->med_off || t->min_on > t->med_on) {
            snprintf(why, n, "timing record %u has inconsistent statistics", i);
            return 1;
        }
    }
    return 0;
}

#endif
