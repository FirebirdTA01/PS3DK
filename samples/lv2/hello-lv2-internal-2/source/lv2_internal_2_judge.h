/*
 * Pure C judge for samples/lv2/hello-lv2-internal-2.
 *
 * Requires invalid-handle probes to return a rejection error (ESRCH/EINVAL)
 * without clobbering the sentinel output pointer; separates ENOSYS/EPERM
 * (unavailable) from functional validation and fails CELL_OK, EFAULT, or
 * sentinel corruption.
 *
 * Compiled on both the PPU target and the host test runner.
 */
#ifndef PS3TC_LV2_INTERNAL_2_JUDGE_H
#define PS3TC_LV2_INTERNAL_2_JUDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS3TC_LV2_OK        0
#define PS3TC_LV2_EINVAL    ((int)0x80010002)
#define PS3TC_LV2_ENOSYS    ((int)0x80010003)
#define PS3TC_LV2_ESRCH     ((int)0x80010005)
#define PS3TC_LV2_EPERM     ((int)0x80010009)
#define PS3TC_LV2_EFAULT    ((int)0x8001000d)

#define PS3TC_LV2_INT2_BLOCK_SENTINEL ((uint32_t)0x5a5a5a5aU)

typedef enum Ps3tcLv2Int2Outcome {
    PS3TC_INT2_VALIDATED   = 0,
    PS3TC_INT2_UNAVAILABLE = 1,
    PS3TC_INT2_FAIL        = 2
} Ps3tcLv2Int2Outcome;

typedef enum Ps3tcLv2Int2Verdict {
    PS3TC_INT2_VERDICT_OK          = 0,
    PS3TC_INT2_VERDICT_UNAVAILABLE = 1,
    PS3TC_INT2_VERDICT_FAIL        = 2
} Ps3tcLv2Int2Verdict;

typedef struct Ps3tcLv2Int2Run {
    int      alloc_rc;
    uint32_t block_after;
    int      free_rc;
} Ps3tcLv2Int2Run;

typedef struct Ps3tcLv2Int2Result {
    Ps3tcLv2Int2Outcome alloc_inv;
    Ps3tcLv2Int2Outcome free_inv;
    int                 validated;
    int                 unavailable;
    int                 fails;
    Ps3tcLv2Int2Verdict verdict;
} Ps3tcLv2Int2Result;

static inline Ps3tcLv2Int2Outcome judge_io_buffer_alloc_invalid(
    int rc, uint32_t block_after)
{
    if (block_after != PS3TC_LV2_INT2_BLOCK_SENTINEL)
        return PS3TC_INT2_FAIL;
    if (rc == PS3TC_LV2_ESRCH || rc == PS3TC_LV2_EINVAL)
        return PS3TC_INT2_VALIDATED;
    if (rc == PS3TC_LV2_ENOSYS || rc == PS3TC_LV2_EPERM)
        return PS3TC_INT2_UNAVAILABLE;
    return PS3TC_INT2_FAIL;
}

static inline Ps3tcLv2Int2Outcome judge_io_buffer_free_invalid(int rc)
{
    if (rc == PS3TC_LV2_ESRCH || rc == PS3TC_LV2_EINVAL)
        return PS3TC_INT2_VALIDATED;
    if (rc == PS3TC_LV2_ENOSYS || rc == PS3TC_LV2_EPERM)
        return PS3TC_INT2_UNAVAILABLE;
    return PS3TC_INT2_FAIL;
}

static inline void ps3tc_eval_lv2_int2(const Ps3tcLv2Int2Run *in,
                                       Ps3tcLv2Int2Result *out)
{
    out->validated   = 0;
    out->unavailable = 0;
    out->fails       = 0;

    out->alloc_inv = judge_io_buffer_alloc_invalid(in->alloc_rc, in->block_after);
    out->free_inv  = judge_io_buffer_free_invalid(in->free_rc);

    if (out->alloc_inv == PS3TC_INT2_VALIDATED) ++out->validated;
    else if (out->alloc_inv == PS3TC_INT2_UNAVAILABLE) ++out->unavailable;
    else ++out->fails;

    if (out->free_inv == PS3TC_INT2_VALIDATED) ++out->validated;
    else if (out->free_inv == PS3TC_INT2_UNAVAILABLE) ++out->unavailable;
    else ++out->fails;

    if (out->fails != 0)
        out->verdict = PS3TC_INT2_VERDICT_FAIL;
    else if (out->unavailable != 0)
        out->verdict = PS3TC_INT2_VERDICT_UNAVAILABLE;
    else
        out->verdict = PS3TC_INT2_VERDICT_OK;
}

static inline const char *ps3tc_int2_outcome_str(Ps3tcLv2Int2Outcome oc)
{
    if (oc == PS3TC_INT2_VALIDATED) return "ok";
    if (oc == PS3TC_INT2_UNAVAILABLE) return "unavail";
    return "FAIL";
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_LV2_INTERNAL_2_JUDGE_H */
