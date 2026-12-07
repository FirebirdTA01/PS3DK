/*
 * Pure C return-code judge for samples/lv2/hello-deci3-fsw.
 *
 * Accepts CELL_OK / SYS_DECI3_OK or the documented devkit/not-available errors
 * for each of the seven DECI3 and FSW system calls (and requires CELL_OK when
 * tearing down a handle that actually opened/connected).  Compiled on both the
 * PPU target and the host test runner.
 */
#ifndef PS3TC_DECI3_FSW_JUDGE_H
#define PS3TC_DECI3_FSW_JUDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 return codes documented by GPIO System Calls Reference / CellOS LV2. */
#define PS3TC_LV2_OK        0
#define PS3TC_LV2_EINVAL    ((int)0x80010002)
#define PS3TC_LV2_ENOSYS    ((int)0x80010003)
#define PS3TC_LV2_ESRCH     ((int)0x80010005)
#define PS3TC_LV2_EPERM     ((int)0x80010009)
#define PS3TC_LV2_EBUSY     ((int)0x8001000a)

/* DECI3 return codes documented by libdeci3 Reference. */
#define PS3TC_DECI3_OK          0
#define PS3TC_DECI3_EINVAL      ((int)0x80510201)
#define PS3TC_DECI3_EBADF       ((int)0x80510202)
#define PS3TC_DECI3_EALREADYUSE ((int)0x80510203)
#define PS3TC_DECI3_EMFILE      ((int)0x80510204)
#define PS3TC_DECI3_EPKTSIZE    ((int)0x80510205)
#define PS3TC_DECI3_ENOHOSTIF   ((int)0x80510206)
#define PS3TC_DECI3_ENOSPACE    ((int)0x80510207)
#define PS3TC_DECI3_EPERM       ((int)0x80510208)
#define PS3TC_DECI3_ENOMEM      ((int)0x80510209)
#define PS3TC_DECI3_ENXIO       ((int)0x8051020b)
#define PS3TC_DECI3_EFAULT      ((int)0x8051020c)

static inline int judge_fsw_connect(int rc)
{
    return rc == PS3TC_LV2_OK ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_ESRCH ||
           rc == PS3TC_LV2_EBUSY ||
           rc == PS3TC_LV2_EPERM;
}

static inline int judge_fsw_disconnect(int rc, int was_connected)
{
    if (was_connected)
        return rc == PS3TC_LV2_OK;
    return rc == PS3TC_LV2_OK ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_ESRCH ||
           rc == PS3TC_LV2_EPERM;
}

static inline int judge_deci3_open(int rc)
{
    return rc == PS3TC_DECI3_OK ||
           rc == PS3TC_DECI3_ENXIO ||
           rc == PS3TC_DECI3_EPERM ||
           rc == PS3TC_DECI3_EALREADYUSE ||
           rc == PS3TC_DECI3_EMFILE ||
           rc == PS3TC_DECI3_EFAULT ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_EPERM;
}

static inline int judge_deci3_create_event_path(int rc)
{
    return rc == PS3TC_DECI3_OK ||
           rc == PS3TC_DECI3_EINVAL ||
           rc == PS3TC_DECI3_EBADF ||
           rc == PS3TC_DECI3_EPERM ||
           rc == PS3TC_DECI3_ENOMEM ||
           rc == PS3TC_DECI3_ENXIO ||
           rc == PS3TC_DECI3_EFAULT ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_EPERM;
}

static inline int judge_deci3_send(int rc)
{
    return rc == PS3TC_DECI3_OK ||
           rc == PS3TC_DECI3_EINVAL ||
           rc == PS3TC_DECI3_EBADF ||
           rc == PS3TC_DECI3_EPKTSIZE ||
           rc == PS3TC_DECI3_ENOHOSTIF ||
           rc == PS3TC_DECI3_ENOSPACE ||
           rc == PS3TC_DECI3_EPERM ||
           rc == PS3TC_DECI3_ENXIO ||
           rc == PS3TC_DECI3_EFAULT ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_EPERM;
}

static inline int judge_deci3_receive(int rc)
{
    return rc == PS3TC_DECI3_OK ||
           rc == PS3TC_DECI3_EINVAL ||
           rc == PS3TC_DECI3_EBADF ||
           rc == PS3TC_DECI3_ENOHOSTIF ||
           rc == PS3TC_DECI3_EPERM ||
           rc == PS3TC_DECI3_ENXIO ||
           rc == PS3TC_DECI3_EFAULT ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_EPERM;
}

static inline int judge_deci3_close(int rc, int was_opened)
{
    if (was_opened)
        return rc == PS3TC_DECI3_OK;
    return rc == PS3TC_DECI3_OK ||
           rc == PS3TC_DECI3_EBADF ||
           rc == PS3TC_DECI3_EPERM ||
           rc == PS3TC_DECI3_ENXIO ||
           rc == PS3TC_DECI3_EFAULT ||
           rc == PS3TC_LV2_ENOSYS ||
           rc == PS3TC_LV2_EPERM;
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_DECI3_FSW_JUDGE_H */
