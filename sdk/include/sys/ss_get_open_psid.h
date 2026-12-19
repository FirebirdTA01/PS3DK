/*
 * PS3 Custom Toolchain - sys/ss_get_open_psid.h
 *
 * The console's open PSID: a 128-bit per-console identifier a title may
 * read, for example to bind data to one console (LV2 syscall 872).
 */

#ifndef PS3TC_SYS_SS_GET_OPEN_PSID_H
#define PS3TC_SYS_SS_GET_OPEN_PSID_H

#include <errno.h>
#include <stdio.h>
#include <time.h>

#include <stdint.h>
#include <cell/error.h>     /* CELL_OK, as the system header provides */
#include <ppu-types.h>
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SYS_SS_GET_OPEN_PSID 872

typedef struct CellSsOpenPSID {
    uint64_t high;
    uint64_t low;
} CellSsOpenPSID;

/* Fill *ptr with the open PSID. */
LV2_SYSCALL sys_ss_get_open_psid(CellSsOpenPSID *ptr)
{
    lv2syscall1(SYS_SS_GET_OPEN_PSID, (u64)(uintptr_t)ptr);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_SS_GET_OPEN_PSID_H */
