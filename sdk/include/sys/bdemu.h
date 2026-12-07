/*
 * PS3 Custom Toolchain - sys/bdemu.h
 *
 * Provisional register interface for LV2 syscall 699 (sys_bdemu_send_command).
 *
 * Pinned public sources:
 *   - ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:L267
 *   - RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L740,
 *     sys_bdemu.h:L8.
 */

#ifndef PS3TC_SYS_BDEMU_H
#define PS3TC_SYS_BDEMU_H

#include <stdint.h>
#include <cell/error.h>         /* CELL_OK */
#include <ppu-types.h>          /* u64, s32 */
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 syscall number (PSL1GHT@dd4e8c9be744 syscalls.h:L267;
 * RPCS3@ee50b804ac62 lv2.cpp:L740). */
#define SYS_BDEMU_SEND_COMMAND  699

/* sys_bdemu_send_command (699, provisional). PSL1GHT syscalls.h:L267; RPCS3 sys_bdemu.h:L8. */
LV2_SYSCALL sys_bdemu_send_command(uint64_t cmd, uint64_t a2, uint64_t a3,
                                   void *buf, uint64_t buf_len)
{
    lv2syscall5(SYS_BDEMU_SEND_COMMAND,
                cmd, a2, a3, (u64)(uintptr_t)buf, buf_len);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_BDEMU_H */
