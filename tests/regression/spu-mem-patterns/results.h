/* spu-mem-patterns: the result block the SPU puts into PPU memory (one DMA). */
#ifndef SPU_MEM_PATTERNS_RESULTS_H
#define SPU_MEM_PATTERNS_RESULTS_H

#include <stdint.h>

#define MP_MAGIC   0x4d50415455ull   /* "MPATU" */
#define MP_VERSION 2u                /* 2: per-kind/arm counts, raw ticks, first/warm split, saturation counts */
#define MP_MAX_TIMES 96
#define MP_REPS 16                   /* timed runs per arm: the first is reported alone, the other 15 are "warm" */

/* Loop kinds, in the order of the failure-mask bits (bit = kind * 2 + arm, arm 0 = off, 1 = on). */
enum { MP_COPY_U8, MP_MOVE_U8, MP_CLEAR_U8, MP_FILL_U8, MP_COPY_U32, MP_CLEAR_U32, MP_COPY_QW, MP_CLEAR_QW, MP_KINDS };

/* All tick values are RAW decrementer differences (no overhead subtracted); `overhead` in the block is the
 * measured cost of two back-to-back decrementer reads.  first = the first measured run of that arm in this
 * configuration (after the whole correctness sweep, so NOT a cold-start measurement); min/med = over the
 * remaining MP_REPS - 1 warm runs (med = the middle of 15).  sat = how many of the MP_REPS runs were <= overhead,
 * i.e. would saturate to zero if the overhead were subtracted. */
typedef struct {
    uint32_t kind, len, sa, da;              /* len in BYTES; sa/da = source/destination offset in BYTES */
    uint32_t first_off, min_off, med_off;
    uint32_t first_on, min_on, med_on;
    uint32_t sat_off, sat_on;
} mp_time_t;                                 /* 48 bytes */

typedef struct __attribute__((aligned(128))) {
    uint64_t magic;
    uint32_t version, failmask, ncases, nfailed;
    /* the first failing case: kind, arm, len, sa, da, overlap (signed distance or 0), index, got, want */
    uint32_t ff_kind, ff_arm, ff_len, ff_sa, ff_da, ff_index, ff_got, ff_want;
    int32_t  ff_overlap;
    uint32_t overhead, reps, ntimes, checksum;
    uint32_t memcpy_addr, memmove_addr, memset_addr;   /* the providers actually linked (0 = not referenced) */
    uint32_t ncases_by[MP_KINDS][2];         /* cases run per kind and arm */
    uint32_t pad[7];
    mp_time_t times[MP_MAX_TIMES];
} mp_results_t;

#endif
