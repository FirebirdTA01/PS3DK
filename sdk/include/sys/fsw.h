/*
 * PS3 Custom Toolchain - sys/fsw.h
 *
 * Foot-switch GPIO event system calls on development hardware (Reference Tool;
 * LV2 syscalls 633 and 634).  On retail consoles or hardware without a foot
 * switch, both calls return ENOSYS (0x80010003).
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

/* LV2 syscall numbers. */
#define SYS_FSW_CONNECT_EVENT       633
#define SYS_FSW_DISCONNECT_EVENT    634

/* Event source port key for foot-switch events (GPIO System Calls Reference
 * names this macro without publishing its numeric value). */
#ifndef SYS_FSW_EVENT_KEY
#define SYS_FSW_EVENT_KEY           0x0000000000000001ULL
#endif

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
