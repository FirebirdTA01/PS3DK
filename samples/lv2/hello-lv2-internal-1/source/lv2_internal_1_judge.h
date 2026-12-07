/*
 * Pure C judge for samples/lv2/hello-lv2-internal-1.
 *
 * Requires sys_process_get_sdk_version(self_pid, &ver) to succeed AND write a
 * consistent value overwriting two distinct initial sentinels; separates
 * unavailable (ENOSYS/EPERM) and emulator-stub outcomes from functional
 * validation.
 *
 * Compiled on both the PPU target and the host test runner.
 */
#ifndef PS3TC_LV2_INTERNAL_1_JUDGE_H
#define PS3TC_LV2_INTERNAL_1_JUDGE_H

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

#define PS3TC_LV2_INT1_VER_SENTINEL_A  ((int32_t)0x5a5a5a5a)
#define PS3TC_LV2_INT1_VER_SENTINEL_B  ((int32_t)0xa5a5a5a5u)
#define PS3TC_LV2_INT1_OVLM_SENTINEL   ((uint64_t)0x5a5a5a5a5a5a5a5aULL)

typedef enum Ps3tcLv2Int1Outcome {
    PS3TC_INT1_VALIDATED   = 0,
    PS3TC_INT1_UNAVAILABLE = 1,
    PS3TC_INT1_STUB        = 2,
    PS3TC_INT1_FAIL        = 3
} Ps3tcLv2Int1Outcome;

typedef enum Ps3tcLv2Int1Verdict {
    PS3TC_INT1_VERDICT_OK          = 0, /* all checks functionally validated */
    PS3TC_INT1_VERDICT_UNAVAILABLE = 1, /* 0 fails, >=1 unavailable or stub */
    PS3TC_INT1_VERDICT_FAIL        = 2  /* >=1 failure */
} Ps3tcLv2Int1Verdict;

typedef struct Ps3tcLv2Int1Run {
    int      self_rc_a;
    int32_t  self_ver_a;
    int      self_rc_b;
    int32_t  self_ver_b;
    int      ovlm_rc;
    uint64_t ovlm_ver;
    int      ep_zero_rc;
    int      ep_key_rc;
} Ps3tcLv2Int1Run;

typedef struct Ps3tcLv2Int1Result {
    Ps3tcLv2Int1Outcome self_sdk;
    Ps3tcLv2Int1Outcome ovlm_inv;
    Ps3tcLv2Int1Outcome ep_zero;
    Ps3tcLv2Int1Outcome ep_key;
    int                 validated;
    int                 unavailable;
    int                 stub;
    int                 fails;
    Ps3tcLv2Int1Verdict verdict;
} Ps3tcLv2Int1Result;

static inline void ps3tc_int1_tally(Ps3tcLv2Int1Result *out, Ps3tcLv2Int1Outcome oc)
{
    if (oc == PS3TC_INT1_VALIDATED)
        ++out->validated;
    else if (oc == PS3TC_INT1_UNAVAILABLE)
        ++out->unavailable;
    else if (oc == PS3TC_INT1_STUB)
        ++out->stub;
    else
        ++out->fails;
}

/* sys_process_get_sdk_version(self_pid, &ver) called twice with two distinct
 * initial sentinels.  Must return CELL_OK on both calls AND overwrite both
 * sentinels with the same value.  ESRCH on self, rc==0 without writing ver,
 * or mismatched outputs FAIL. */
static inline Ps3tcLv2Int1Outcome judge_process_get_sdk_version_self(
    int rc_a, int32_t ver_a, int rc_b, int32_t ver_b)
{
    if ((rc_a == PS3TC_LV2_ENOSYS || rc_a == PS3TC_LV2_EPERM) &&
        rc_b == rc_a &&
        ver_a == PS3TC_LV2_INT1_VER_SENTINEL_A &&
        ver_b == PS3TC_LV2_INT1_VER_SENTINEL_B)
        return PS3TC_INT1_UNAVAILABLE;

    if (rc_a != PS3TC_LV2_OK || rc_b != PS3TC_LV2_OK)
        return PS3TC_INT1_FAIL;

    if (ver_a == PS3TC_LV2_INT1_VER_SENTINEL_A ||
        ver_b == PS3TC_LV2_INT1_VER_SENTINEL_B ||
        ver_a != ver_b)
        return PS3TC_INT1_FAIL;

    return PS3TC_INT1_VALIDATED;
}

/* sys_overlay_get_sdk_version(SYS_OVERLAY_ID_INVALID, &ver):
 *   - ESRCH/EINVAL with sentinel untouched -> VALIDATED
 *   - ENOSYS/EPERM with sentinel untouched -> UNAVAILABLE
 *   - rc==0 with sentinel untouched (RPCS3 NULL_FUNC) -> STUB
 *   - rc==0 with sentinel written for invalid ID, or unexpected error -> FAIL */
static inline Ps3tcLv2Int1Outcome judge_overlay_get_sdk_version_invalid(
    int rc, uint64_t ver_after)
{
    if (ver_after != PS3TC_LV2_INT1_OVLM_SENTINEL)
        return PS3TC_INT1_FAIL;
    if (rc == PS3TC_LV2_ESRCH || rc == PS3TC_LV2_EINVAL)
        return PS3TC_INT1_VALIDATED;
    if (rc == PS3TC_LV2_ENOSYS || rc == PS3TC_LV2_EPERM)
        return PS3TC_INT1_UNAVAILABLE;
    if (rc == PS3TC_LV2_OK)
        return PS3TC_INT1_STUB;
    return PS3TC_INT1_FAIL;
}

/* sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, key):
 *   - EINVAL/ESRCH -> VALIDATED
 *   - ENOSYS/EPERM -> UNAVAILABLE
 *   - CELL_OK or unexpected error (e.g. EFAULT) -> FAIL */
static inline Ps3tcLv2Int1Outcome judge_event_port_connect_ipc_invalid(int rc)
{
    if (rc == PS3TC_LV2_EINVAL || rc == PS3TC_LV2_ESRCH)
        return PS3TC_INT1_VALIDATED;
    if (rc == PS3TC_LV2_ENOSYS || rc == PS3TC_LV2_EPERM)
        return PS3TC_INT1_UNAVAILABLE;
    return PS3TC_INT1_FAIL;
}

static inline void ps3tc_eval_lv2_int1(const Ps3tcLv2Int1Run *in,
                                       Ps3tcLv2Int1Result *out)
{
    out->validated   = 0;
    out->unavailable = 0;
    out->stub        = 0;
    out->fails       = 0;

    out->self_sdk = judge_process_get_sdk_version_self(
        in->self_rc_a, in->self_ver_a, in->self_rc_b, in->self_ver_b);
    out->ovlm_inv = judge_overlay_get_sdk_version_invalid(
        in->ovlm_rc, in->ovlm_ver);
    out->ep_zero  = judge_event_port_connect_ipc_invalid(in->ep_zero_rc);
    out->ep_key   = judge_event_port_connect_ipc_invalid(in->ep_key_rc);

    ps3tc_int1_tally(out, out->self_sdk);
    ps3tc_int1_tally(out, out->ovlm_inv);
    ps3tc_int1_tally(out, out->ep_zero);
    ps3tc_int1_tally(out, out->ep_key);

    if (out->fails != 0)
        out->verdict = PS3TC_INT1_VERDICT_FAIL;
    else if (out->unavailable != 0 || out->stub != 0)
        out->verdict = PS3TC_INT1_VERDICT_UNAVAILABLE;
    else
        out->verdict = PS3TC_INT1_VERDICT_OK;
}

static inline const char *ps3tc_int1_outcome_str(Ps3tcLv2Int1Outcome oc)
{
    if (oc == PS3TC_INT1_VALIDATED) return "ok";
    if (oc == PS3TC_INT1_UNAVAILABLE) return "unavail";
    if (oc == PS3TC_INT1_STUB) return "stub";
    return "FAIL";
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_LV2_INTERNAL_1_JUDGE_H */
