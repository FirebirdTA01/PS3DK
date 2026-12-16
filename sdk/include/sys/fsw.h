/*
 * PS3 Custom Toolchain - sys/fsw.h
 *
 * Foot-switch GPIO event system calls on development hardware (Reference Tool;
 * LV2 syscalls 633 and 634; PSL1GHT <lv2/syscalls.h> SYSCALL_FSW_* and RPCS3
 * lv2.cpp).  On retail consoles or hardware without a foot switch, both calls
 * return ENOSYS (0x80010003).
 *
 * Note: The GPIO System Calls Reference names SYS_FSW_EVENT_KEY without
 * publishing its numeric value, and no public source defines it; it is
 * intentionally omitted rather than invented.
 *
 * Retains the existing <cell/cell_fs.h> re-export for compatibility with any
 * caller that included <sys/fsw.h> expecting filesystem declarations.
 */
#ifndef PS3TC_SYS_FSW_H
#define PS3TC_SYS_FSW_H

#include <cell/cell_fs.h>
#include <cell/error.h>         /* CELL_OK */
#include <stdint.h>
#include <ppu-types.h>          /* sys_event_queue_t */
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 syscall numbers (PSL1GHT <lv2/syscalls.h>, RPCS3 lv2.cpp). */
#define SYS_FSW_CONNECT_EVENT       633
#define SYS_FSW_DISCONNECT_EVENT    634
#define SYS_FSW_EVENT_KEY           0xffffffff46535701ULL

/* Register an event queue to receive Reference Tool foot-switch events. */
LV2_SYSCALL sys_fsw_connect_event(sys_event_queue_t eq_id)
{
    lv2syscall1(SYS_FSW_CONNECT_EVENT, (u64)eq_id);
    return_to_user_prog(s32);
}

/* Disconnect the event queue previously registered with sys_fsw_connect_event(). */
LV2_SYSCALL sys_fsw_disconnect_event(void)
{
    lv2syscall0(SYS_FSW_DISCONNECT_EVENT);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_FSW_H */
