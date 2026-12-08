/*
 * Pure C judge for samples/lv2/hello-lv2-internal-4.
 *
 * Separates functional invalid-query rejection (retail PS3: get_device_info(0)
 * = EINVAL, report_devices(0,0,0) = ENOMEM; RPCS3: report_devices = EINVAL)
 * with untouched sentinel buffers from unavailable (ENOSYS/EPERM) and
 * emulator-stub (rc == 0 on invalid/zero query) outcomes.
 *
 * Compiled on both the PPU target and the host test runner.
 */
#ifndef PS3TC_LV2_INTERNAL_4_JUDGE_H
#define PS3TC_LV2_INTERNAL_4_JUDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS3TC_LV2_OK        0
#define PS3TC_LV2_EINVAL    ((int)0x80010002)
#define PS3TC_LV2_ENOSYS    ((int)0x80010003)
#define PS3TC_LV2_ENOMEM    ((int)0x80010004)
#define PS3TC_LV2_ESRCH     ((int)0x80010005)
#define PS3TC_LV2_ENOENT    ((int)0x80010006)
#define PS3TC_LV2_EPERM     ((int)0x80010009)
#define PS3TC_LV2_EFAULT    ((int)0x8001000d)
#define PS3TC_LV2_ENODEV    ((int)0x80010019)

#define PS3TC_LV2_INT4_INFO_SENTINEL ((uint8_t)0xA5U)
#define PS3TC_LV2_INT4_DEV_SENTINEL  ((uint64_t)0x5a5a5a5a5a5a5a5aULL)

typedef enum Ps3tcLv2Int4Outcome {
    PS3TC_INT4_VALIDATED   = 0,
    PS3TC_INT4_UNAVAILABLE = 1,
    PS3TC_INT4_STUB        = 2,
    PS3TC_INT4_FAIL        = 3
} Ps3tcLv2Int4Outcome;

typedef enum Ps3tcLv2Int4Verdict {
    PS3TC_INT4_VERDICT_OK          = 0,
    PS3TC_INT4_VERDICT_UNAVAILABLE = 1,
    PS3TC_INT4_VERDICT_FAIL        = 2
} Ps3tcLv2Int4Verdict;

typedef struct Ps3tcLv2Int4Run {
    int info_rc;
    int info_sentinel_intact;
    int report_rc;
    int report_sentinel_intact;
} Ps3tcLv2Int4Run;

typedef struct Ps3tcLv2Int4Result {
    Ps3tcLv2Int4Outcome info_probe;
    Ps3tcLv2Int4Outcome report_probe;
    int                 validated;
    int                 unavailable;
    int                 stub;
    int                 fails;
    Ps3tcLv2Int4Verdict verdict;
} Ps3tcLv2Int4Result;

static inline void ps3tc_int4_tally(Ps3tcLv2Int4Result *out, Ps3tcLv2Int4Outcome oc)
{
    if (oc == PS3TC_INT4_VALIDATED) ++out->validated;
    else if (oc == PS3TC_INT4_UNAVAILABLE) ++out->unavailable;
    else if (oc == PS3TC_INT4_STUB) ++out->stub;
    else ++out->fails;
}

/* sys_storage_get_device_info(0ULL, info_buf):
 *   - EINVAL (retail PS3) / ESRCH / ENOENT / ENODEV with buffer intact -> VALIDATED
 *   - ENOSYS / EPERM with buffer intact -> UNAVAILABLE
 *   - CELL_OK (RPCS3 permissive stub on device 0) -> STUB (never VALIDATED)
 *   - EFAULT, unexpected rc, or buffer clobbered on error -> FAIL */
static inline Ps3tcLv2Int4Outcome judge_storage_get_device_info_zero(
    int rc, int sentinel_intact)
{
    if (rc == PS3TC_LV2_OK)
        return PS3TC_INT4_STUB;
    if (!sentinel_intact)
        return PS3TC_INT4_FAIL;
    if (rc == PS3TC_LV2_EINVAL ||
        rc == PS3TC_LV2_ESRCH ||
        rc == PS3TC_LV2_ENOENT ||
        rc == PS3TC_LV2_ENODEV)
        return PS3TC_INT4_VALIDATED;
    if (rc == PS3TC_LV2_ENOSYS || rc == PS3TC_LV2_EPERM)
        return PS3TC_INT4_UNAVAILABLE;
    return PS3TC_INT4_FAIL;
}

/* sys_storage_report_devices(0, 0, 0, dev_ids):
 *   - ENOMEM (retail PS3) / EINVAL (RPCS3) / ESRCH / ENOENT / ENODEV with
 *     sentinel intact -> VALIDATED
 *   - ENOSYS / EPERM with sentinel intact -> UNAVAILABLE
 *   - CELL_OK with sentinel intact -> STUB
 *   - EFAULT, unexpected rc, or sentinel clobbered -> FAIL */
static inline Ps3tcLv2Int4Outcome judge_storage_report_devices_zero(
    int rc, int sentinel_intact)
{
    if (!sentinel_intact)
        return PS3TC_INT4_FAIL;
    if (rc == PS3TC_LV2_ENOMEM ||
        rc == PS3TC_LV2_EINVAL ||
        rc == PS3TC_LV2_ESRCH ||
        rc == PS3TC_LV2_ENOENT ||
        rc == PS3TC_LV2_ENODEV)
        return PS3TC_INT4_VALIDATED;
    if (rc == PS3TC_LV2_ENOSYS || rc == PS3TC_LV2_EPERM)
        return PS3TC_INT4_UNAVAILABLE;
    if (rc == PS3TC_LV2_OK)
        return PS3TC_INT4_STUB;
    return PS3TC_INT4_FAIL;
}

static inline void ps3tc_eval_lv2_int4(const Ps3tcLv2Int4Run *in,
                                       Ps3tcLv2Int4Result *out)
{
    out->validated   = 0;
    out->unavailable = 0;
    out->stub        = 0;
    out->fails       = 0;

    out->info_probe   = judge_storage_get_device_info_zero(
        in->info_rc, in->info_sentinel_intact);
    out->report_probe = judge_storage_report_devices_zero(
        in->report_rc, in->report_sentinel_intact);

    ps3tc_int4_tally(out, out->info_probe);
    ps3tc_int4_tally(out, out->report_probe);

    if (out->fails != 0)
        out->verdict = PS3TC_INT4_VERDICT_FAIL;
    else if (out->unavailable != 0 || out->stub != 0)
        out->verdict = PS3TC_INT4_VERDICT_UNAVAILABLE;
    else
        out->verdict = PS3TC_INT4_VERDICT_OK;
}

static inline const char *ps3tc_int4_outcome_str(Ps3tcLv2Int4Outcome oc)
{
    if (oc == PS3TC_INT4_VALIDATED) return "ok";
    if (oc == PS3TC_INT4_UNAVAILABLE) return "unavail";
    if (oc == PS3TC_INT4_STUB) return "stub";
    return "FAIL";
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_LV2_INTERNAL_4_JUDGE_H */
