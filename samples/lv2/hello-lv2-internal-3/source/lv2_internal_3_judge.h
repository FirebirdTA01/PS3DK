/*
 * Pure C judge for samples/lv2/hello-lv2-internal-3.
 *
 * Separates functional rejection errors (EINVAL on retail PS3, ENOMEM on
 * RPCS3, ESRCH/EBUSY) from unavailable (ENOSYS/EPERM) and fails CELL_OK or
 * unexpected errors (e.g. EFAULT).
 *
 * Compiled on both the PPU target and the host test runner.
 */
#ifndef PS3TC_LV2_INTERNAL_3_JUDGE_H
#define PS3TC_LV2_INTERNAL_3_JUDGE_H

#ifdef __cplusplus
extern "C" {
#endif

#define PS3TC_LV2_OK        0
#define PS3TC_LV2_EINVAL    ((int)0x80010002)
#define PS3TC_LV2_ENOSYS    ((int)0x80010003)
#define PS3TC_LV2_ENOMEM    ((int)0x80010004)
#define PS3TC_LV2_ESRCH     ((int)0x80010005)
#define PS3TC_LV2_EPERM     ((int)0x80010009)
#define PS3TC_LV2_EBUSY     ((int)0x8001000a)
#define PS3TC_LV2_EFAULT    ((int)0x8001000d)

typedef enum Ps3tcLv2Int3Outcome {
    PS3TC_INT3_VALIDATED   = 0,
    PS3TC_INT3_UNAVAILABLE = 1,
    PS3TC_INT3_FAIL        = 2
} Ps3tcLv2Int3Outcome;

typedef enum Ps3tcLv2Int3Verdict {
    PS3TC_INT3_VERDICT_OK          = 0,
    PS3TC_INT3_VERDICT_UNAVAILABLE = 1,
    PS3TC_INT3_VERDICT_FAIL        = 2
} Ps3tcLv2Int3Verdict;

typedef struct Ps3tcLv2Int3Result {
    Ps3tcLv2Int3Outcome rsx_mem_free;
    int                 validated;
    int                 unavailable;
    int                 fails;
    Ps3tcLv2Int3Verdict verdict;
} Ps3tcLv2Int3Result;

static inline Ps3tcLv2Int3Outcome judge_rsx_memory_free_invalid(int rc)
{
    if (rc == PS3TC_LV2_EINVAL ||
        rc == PS3TC_LV2_ENOMEM ||
        rc == PS3TC_LV2_ESRCH ||
        rc == PS3TC_LV2_EBUSY)
        return PS3TC_INT3_VALIDATED;
    if (rc == PS3TC_LV2_ENOSYS || rc == PS3TC_LV2_EPERM)
        return PS3TC_INT3_UNAVAILABLE;
    return PS3TC_INT3_FAIL;
}

static inline void ps3tc_eval_lv2_int3(int rsx_mem_free_rc,
                                       Ps3tcLv2Int3Result *out)
{
    out->validated    = 0;
    out->unavailable  = 0;
    out->fails        = 0;
    out->rsx_mem_free = judge_rsx_memory_free_invalid(rsx_mem_free_rc);

    if (out->rsx_mem_free == PS3TC_INT3_VALIDATED) {
        ++out->validated;
        out->verdict = PS3TC_INT3_VERDICT_OK;
    } else if (out->rsx_mem_free == PS3TC_INT3_UNAVAILABLE) {
        ++out->unavailable;
        out->verdict = PS3TC_INT3_VERDICT_UNAVAILABLE;
    } else {
        ++out->fails;
        out->verdict = PS3TC_INT3_VERDICT_FAIL;
    }
}

static inline const char *ps3tc_int3_outcome_str(Ps3tcLv2Int3Outcome oc)
{
    if (oc == PS3TC_INT3_VALIDATED) return "ok";
    if (oc == PS3TC_INT3_UNAVAILABLE) return "unavail";
    return "FAIL";
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_LV2_INTERNAL_3_JUDGE_H */
