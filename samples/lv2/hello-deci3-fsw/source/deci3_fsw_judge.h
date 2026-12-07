/*
 * Pure C state-aware judge for samples/lv2/hello-deci3-fsw.
 *
 * Separates:
 *   - PS3TC_SYSDEV_VALIDATED   : functional call succeeded (including output written)
 *   - PS3TC_SYSDEV_UNAVAILABLE : devkit/hardware/syscall unavailable (e.g. ENOSYS/ENXIO/EPERM)
 *   - PS3TC_SYSDEV_STUB        : emulator TODO stub returned 0 without writing sid
 *   - PS3TC_SYSDEV_FAIL        : unexpected error on valid inputs (EFAULT/EINVAL) or state mismatch
 *
 * Compiled on both the PPU target and the host test runner.
 */
#ifndef PS3TC_DECI3_FSW_JUDGE_H
#define PS3TC_DECI3_FSW_JUDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 return codes. */
#define PS3TC_LV2_OK        0
#define PS3TC_LV2_EINVAL    ((int)0x80010002)
#define PS3TC_LV2_ENOSYS    ((int)0x80010003)
#define PS3TC_LV2_ESRCH     ((int)0x80010005)
#define PS3TC_LV2_EPERM     ((int)0x80010009)
#define PS3TC_LV2_EBUSY     ((int)0x8001000a)
#define PS3TC_LV2_EFAULT    ((int)0x8001000d)

/* DECI3 return codes. */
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

#define PS3TC_DECI3_SID_SENTINEL ((uint32_t)0xffffffffu)

typedef enum Ps3tcSysdevOutcome {
    PS3TC_SYSDEV_VALIDATED   = 0, /* functional call succeeded */
    PS3TC_SYSDEV_UNAVAILABLE = 1, /* devkit/hardware/syscall unavailable */
    PS3TC_SYSDEV_STUB        = 2, /* emulator TODO stub (rc=0, sid untouched) */
    PS3TC_SYSDEV_FAIL        = 3  /* unexpected error or state mismatch */
} Ps3tcSysdevOutcome;

typedef enum Ps3tcSysdevVerdict {
    PS3TC_SYSDEV_VERDICT_OK          = 0, /* all 7 checks functionally validated */
    PS3TC_SYSDEV_VERDICT_UNAVAILABLE = 1, /* 0 failures, >=1 unavailable/ENOSYS/stub */
    PS3TC_SYSDEV_VERDICT_FAIL        = 2  /* >=1 unexpected failure or mismatch */
} Ps3tcSysdevVerdict;

typedef struct Ps3tcSysdevRun {
    int      fsw_connect_rc;
    int      fsw_disconnect_rc;
    int      deci3_open_rc;
    uint32_t sid_after_open;
    int      deci3_cep_rc;
    int      deci3_send_rc;
    int      deci3_recv_rc;
    int      deci3_close_rc;
    int      eq_destroy_rc;
} Ps3tcSysdevRun;

typedef struct Ps3tcSysdevResult {
    Ps3tcSysdevOutcome fsw_connect;
    Ps3tcSysdevOutcome fsw_disconnect;
    Ps3tcSysdevOutcome deci3_open;
    Ps3tcSysdevOutcome deci3_cep;
    Ps3tcSysdevOutcome deci3_send;
    Ps3tcSysdevOutcome deci3_recv;
    Ps3tcSysdevOutcome deci3_close;
    int                validated;
    int                unavailable;
    int                enosys;
    int                stub;
    int                fails;
    Ps3tcSysdevVerdict verdict;
} Ps3tcSysdevResult;

static inline void ps3tc_sysdev_tally(Ps3tcSysdevResult *out,
                                      Ps3tcSysdevOutcome oc,
                                      int rc)
{
    if (oc == PS3TC_SYSDEV_VALIDATED) {
        ++out->validated;
    } else if (oc == PS3TC_SYSDEV_UNAVAILABLE) {
        ++out->unavailable;
        if (rc == PS3TC_LV2_ENOSYS)
            ++out->enosys;
    } else if (oc == PS3TC_SYSDEV_STUB) {
        ++out->stub;
    } else {
        ++out->fails;
    }
}

static inline Ps3tcSysdevOutcome judge_fsw_connect(int rc)
{
    if (rc == PS3TC_LV2_OK)
        return PS3TC_SYSDEV_VALIDATED;
    if (rc == PS3TC_LV2_ENOSYS ||
        rc == PS3TC_LV2_ESRCH ||
        rc == PS3TC_LV2_EBUSY ||
        rc == PS3TC_LV2_EPERM)
        return PS3TC_SYSDEV_UNAVAILABLE;
    return PS3TC_SYSDEV_FAIL;
}

static inline Ps3tcSysdevOutcome judge_fsw_disconnect(int rc,
                                                      Ps3tcSysdevOutcome connect_oc,
                                                      int connect_rc)
{
    if (connect_oc == PS3TC_SYSDEV_VALIDATED)
        return (rc == PS3TC_LV2_OK) ? PS3TC_SYSDEV_VALIDATED : PS3TC_SYSDEV_FAIL;
    if (connect_oc == PS3TC_SYSDEV_FAIL)
        return PS3TC_SYSDEV_FAIL;
    if (connect_rc == PS3TC_LV2_ENOSYS)
        return (rc == PS3TC_LV2_ENOSYS) ? PS3TC_SYSDEV_UNAVAILABLE : PS3TC_SYSDEV_FAIL;
    if (rc == PS3TC_LV2_ENOSYS ||
        rc == PS3TC_LV2_ESRCH ||
        rc == PS3TC_LV2_EPERM)
        return PS3TC_SYSDEV_UNAVAILABLE;
    return PS3TC_SYSDEV_FAIL;
}

static inline Ps3tcSysdevOutcome judge_deci3_open(int rc, uint32_t sid_after_open)
{
    if (rc == PS3TC_DECI3_OK) {
        return (sid_after_open != PS3TC_DECI3_SID_SENTINEL)
                   ? PS3TC_SYSDEV_VALIDATED
                   : PS3TC_SYSDEV_STUB;
    }
    if (rc == PS3TC_LV2_ENOSYS ||
        rc == PS3TC_LV2_EPERM ||
        rc == PS3TC_DECI3_ENXIO ||
        rc == PS3TC_DECI3_EPERM ||
        rc == PS3TC_DECI3_EALREADYUSE ||
        rc == PS3TC_DECI3_EMFILE)
        return PS3TC_SYSDEV_UNAVAILABLE;
    /* EFAULT, EINVAL, EBADF, etc. on valid arguments fail. */
    return PS3TC_SYSDEV_FAIL;
}

static inline Ps3tcSysdevOutcome judge_deci3_dep_when_unavailable(int rc, int open_rc)
{
    if (open_rc == PS3TC_LV2_ENOSYS)
        return (rc == PS3TC_LV2_ENOSYS) ? PS3TC_SYSDEV_UNAVAILABLE : PS3TC_SYSDEV_FAIL;
    if (rc == PS3TC_DECI3_EBADF ||
        rc == PS3TC_DECI3_ENXIO ||
        rc == PS3TC_DECI3_EPERM ||
        rc == PS3TC_LV2_ENOSYS ||
        rc == PS3TC_LV2_EPERM)
        return PS3TC_SYSDEV_UNAVAILABLE;
    return PS3TC_SYSDEV_FAIL;
}

static inline Ps3tcSysdevOutcome judge_deci3_create_event_path(int rc,
                                                               Ps3tcSysdevOutcome open_oc,
                                                               int open_rc)
{
    if (open_oc == PS3TC_SYSDEV_VALIDATED) {
        if (rc == PS3TC_DECI3_OK)
            return PS3TC_SYSDEV_VALIDATED;
        if (rc == PS3TC_DECI3_ENOMEM)
            return PS3TC_SYSDEV_UNAVAILABLE;
        return PS3TC_SYSDEV_FAIL;
    }
    if (open_oc == PS3TC_SYSDEV_STUB)
        return (rc == PS3TC_DECI3_OK) ? PS3TC_SYSDEV_STUB : PS3TC_SYSDEV_FAIL;
    if (open_oc == PS3TC_SYSDEV_UNAVAILABLE)
        return judge_deci3_dep_when_unavailable(rc, open_rc);
    return PS3TC_SYSDEV_FAIL;
}

static inline Ps3tcSysdevOutcome judge_deci3_send(int rc,
                                                  Ps3tcSysdevOutcome open_oc,
                                                  int open_rc)
{
    if (open_oc == PS3TC_SYSDEV_VALIDATED) {
        if (rc == PS3TC_DECI3_OK)
            return PS3TC_SYSDEV_VALIDATED;
        if (rc == PS3TC_DECI3_ENOHOSTIF || rc == PS3TC_DECI3_ENOSPACE)
            return PS3TC_SYSDEV_UNAVAILABLE;
        return PS3TC_SYSDEV_FAIL;
    }
    if (open_oc == PS3TC_SYSDEV_STUB)
        return (rc == PS3TC_DECI3_OK) ? PS3TC_SYSDEV_STUB : PS3TC_SYSDEV_FAIL;
    if (open_oc == PS3TC_SYSDEV_UNAVAILABLE)
        return judge_deci3_dep_when_unavailable(rc, open_rc);
    return PS3TC_SYSDEV_FAIL;
}

static inline Ps3tcSysdevOutcome judge_deci3_receive(int rc,
                                                     Ps3tcSysdevOutcome open_oc,
                                                     int open_rc)
{
    if (open_oc == PS3TC_SYSDEV_VALIDATED) {
        if (rc == PS3TC_DECI3_OK)
            return PS3TC_SYSDEV_VALIDATED;
        if (rc == PS3TC_DECI3_ENOHOSTIF)
            return PS3TC_SYSDEV_UNAVAILABLE;
        return PS3TC_SYSDEV_FAIL;
    }
    if (open_oc == PS3TC_SYSDEV_STUB)
        return (rc == PS3TC_DECI3_OK) ? PS3TC_SYSDEV_STUB : PS3TC_SYSDEV_FAIL;
    if (open_oc == PS3TC_SYSDEV_UNAVAILABLE)
        return judge_deci3_dep_when_unavailable(rc, open_rc);
    return PS3TC_SYSDEV_FAIL;
}

static inline Ps3tcSysdevOutcome judge_deci3_close(int rc,
                                                   Ps3tcSysdevOutcome open_oc,
                                                   int open_rc)
{
    if (open_oc == PS3TC_SYSDEV_VALIDATED)
        return (rc == PS3TC_DECI3_OK) ? PS3TC_SYSDEV_VALIDATED : PS3TC_SYSDEV_FAIL;
    if (open_oc == PS3TC_SYSDEV_STUB)
        return (rc == PS3TC_DECI3_OK) ? PS3TC_SYSDEV_STUB : PS3TC_SYSDEV_FAIL;
    if (open_oc == PS3TC_SYSDEV_UNAVAILABLE)
        return judge_deci3_dep_when_unavailable(rc, open_rc);
    return PS3TC_SYSDEV_FAIL;
}

static inline void ps3tc_eval_sysdev(const Ps3tcSysdevRun *in,
                                     Ps3tcSysdevResult *out)
{
    out->validated   = 0;
    out->unavailable = 0;
    out->enosys      = 0;
    out->stub        = 0;
    out->fails       = 0;

    out->fsw_connect    = judge_fsw_connect(in->fsw_connect_rc);
    out->fsw_disconnect = judge_fsw_disconnect(in->fsw_disconnect_rc,
                                               out->fsw_connect,
                                               in->fsw_connect_rc);
    out->deci3_open     = judge_deci3_open(in->deci3_open_rc, in->sid_after_open);
    out->deci3_cep      = judge_deci3_create_event_path(in->deci3_cep_rc,
                                                        out->deci3_open,
                                                        in->deci3_open_rc);
    out->deci3_send     = judge_deci3_send(in->deci3_send_rc,
                                           out->deci3_open,
                                           in->deci3_open_rc);
    out->deci3_recv     = judge_deci3_receive(in->deci3_recv_rc,
                                              out->deci3_open,
                                              in->deci3_open_rc);
    out->deci3_close    = judge_deci3_close(in->deci3_close_rc,
                                            out->deci3_open,
                                            in->deci3_open_rc);

    ps3tc_sysdev_tally(out, out->fsw_connect,    in->fsw_connect_rc);
    ps3tc_sysdev_tally(out, out->fsw_disconnect, in->fsw_disconnect_rc);
    ps3tc_sysdev_tally(out, out->deci3_open,     in->deci3_open_rc);
    ps3tc_sysdev_tally(out, out->deci3_cep,      in->deci3_cep_rc);
    ps3tc_sysdev_tally(out, out->deci3_send,     in->deci3_send_rc);
    ps3tc_sysdev_tally(out, out->deci3_recv,     in->deci3_recv_rc);
    ps3tc_sysdev_tally(out, out->deci3_close,    in->deci3_close_rc);

    if (in->eq_destroy_rc != PS3TC_LV2_OK)
        ++out->fails;

    if (out->fails != 0)
        out->verdict = PS3TC_SYSDEV_VERDICT_FAIL;
    else if (out->unavailable != 0 || out->stub != 0)
        out->verdict = PS3TC_SYSDEV_VERDICT_UNAVAILABLE;
    else
        out->verdict = PS3TC_SYSDEV_VERDICT_OK;
}

static inline const char *ps3tc_sysdev_outcome_str(Ps3tcSysdevOutcome oc)
{
    if (oc == PS3TC_SYSDEV_VALIDATED)
        return "ok";
    if (oc == PS3TC_SYSDEV_UNAVAILABLE)
        return "unavail";
    if (oc == PS3TC_SYSDEV_STUB)
        return "stub";
    return "FAIL";
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_DECI3_FSW_JUDGE_H */
