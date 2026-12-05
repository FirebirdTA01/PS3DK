/* gcm_debug_internal.h - counters the host tests read from the checker.
 * Not installed; internal to libgcm_cmddbg.a and its tests. */
#ifndef PS3TC_GCM_DEBUG_INTERNAL_H
#define PS3TC_GCM_DEBUG_INTERNAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ps3tc_gcm_debug_stats {
    uint32_t packets;       /* packets (or texture descriptions) checked */
    uint32_t failures;      /* rules that failed (each reported once) */
    uint32_t unsupported;   /* packets on unmodelled subchannels/methods, or header-only */
    uint32_t malformed;     /* scans ended by a bad count, reserved bits or a bad context */
    uint32_t control;       /* scans ended by a jump, call or return */
    uint32_t finishes;      /* cellGcmDebugFinish calls that ran */
} ps3tc_gcm_debug_stats;

void ps3tc_gcm_debug_get_stats(ps3tc_gcm_debug_stats *out);
void ps3tc_gcm_debug_reset_stats(void);

#ifdef __cplusplus
}
#endif

#endif
