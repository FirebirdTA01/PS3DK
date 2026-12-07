/*
 * Pure C return-code judge for samples/lv2/hello-lv2-internal-1.
 *
 * Compiled on both the PPU target and the host test runner.
 */
#ifndef PS3TC_LV2_INTERNAL_1_JUDGE_H
#define PS3TC_LV2_INTERNAL_1_JUDGE_H

#ifdef __cplusplus
extern "C" {
#endif

#define PS3TC_LV2_OK        0
#define PS3TC_LV2_EINVAL    ((int)0x80010002)
#define PS3TC_LV2_ENOSYS    ((int)0x80010003)
#define PS3TC_LV2_ESRCH     ((int)0x80010005)
#define PS3TC_LV2_EPERM     ((int)0x80010009)

/* sys_process_get_sdk_version(self_pid, &ver): read-only query on own PID. */
static inline int judge_process_get_sdk_version(int rc)
{
    return rc == PS3TC_LV2_OK ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_EPERM ||
           rc == PS3TC_LV2_ESRCH;
}

/* sys_overlay_get_sdk_version(SYS_OVERLAY_ID_INVALID, &ver):
 * On hardware returns ESRCH/EINVAL/ENOSYS/EPERM; on RPCS3 (NULL_FUNC) returns 0. */
static inline int judge_overlay_get_sdk_version_invalid(int rc)
{
    return rc == PS3TC_LV2_OK ||
           rc == PS3TC_LV2_ESRCH ||
           rc == PS3TC_LV2_EINVAL ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_EPERM;
}

/* sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, key):
 * Deliberately invalid port handle and invalid/nonexistent IPC key must fail
 * with an error code (never CELL_OK). */
static inline int judge_event_port_connect_ipc_invalid(int rc)
{
    return rc == PS3TC_LV2_EINVAL ||
           rc == PS3TC_LV2_ESRCH ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_EPERM;
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_LV2_INTERNAL_1_JUDGE_H */
