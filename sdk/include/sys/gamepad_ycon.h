/*
 * PS3 Custom Toolchain - sys/gamepad_ycon.h
 *
 * Provisional register interfaces for LV2 syscall 621 (sys_gamepad_ycon_if)
 * and its ten packet-dispatched wrappers (packet IDs 0-9).
 *
 * Pinned public sources:
 *   - RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L664,
 *     sys_gamepad.h:L7, and sys_gamepad.cpp:L9-L93 (TODO stubs citing
 *     psdevwiki Talk:LV2_Functions_and_Syscalls#Syscall_621).
 *
 * Three `_for_libpad` helpers have no published packet IDs in public sources
 * and are intentionally omitted.
 */

#ifndef PS3TC_SYS_GAMEPAD_YCON_H
#define PS3TC_SYS_GAMEPAD_YCON_H

#include <stdint.h>
#include <cell/error.h>         /* CELL_OK */
#include <ppu-types.h>          /* u64, s32 */
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 syscall number (RPCS3@ee50b804ac62 lv2.cpp:L664). */
#define SYS_GAMEPAD_YCON_IF                         621

/* Packet IDs dispatched via syscall 621 (RPCS3@ee50b804ac62 sys_gamepad.cpp:L70-L91). */
#define SYS_GAMEPAD_YCON_PKT_INITIALIZE             0U
#define SYS_GAMEPAD_YCON_PKT_FINALIZE               1U
#define SYS_GAMEPAD_YCON_PKT_HAS_INPUT_OWNERSHIP    2U
#define SYS_GAMEPAD_YCON_PKT_ENUMERATE_DEVICE       3U
#define SYS_GAMEPAD_YCON_PKT_GET_DEVICE_INFO        4U
#define SYS_GAMEPAD_YCON_PKT_READ_RAW_REPORT        5U
#define SYS_GAMEPAD_YCON_PKT_WRITE_RAW_REPORT       6U
#define SYS_GAMEPAD_YCON_PKT_GET_FEATURE            7U
#define SYS_GAMEPAD_YCON_PKT_SET_FEATURE            8U
#define SYS_GAMEPAD_YCON_PKT_IS_GEM                 9U

/* sys_gamepad_ycon_if (621, provisional). RPCS3 sys_gamepad.h:L7, sys_gamepad.cpp:L68. */
LV2_SYSCALL sys_gamepad_ycon_if(uint8_t packet_id, uint8_t *in, uint8_t *out)
{
    lv2syscall3(SYS_GAMEPAD_YCON_IF,
                (u64)packet_id,
                (u64)(uintptr_t)in,
                (u64)(uintptr_t)out);
    return_to_user_prog(s32);
}

LV2_SYSCALL _sys_gamepad_ycon_initialize(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_INITIALIZE, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_finalize(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_FINALIZE, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_has_input_ownership(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_HAS_INPUT_OWNERSHIP, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_enumerate_device(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_ENUMERATE_DEVICE, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_get_device_info(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_GET_DEVICE_INFO, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_read_raw_report(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_READ_RAW_REPORT, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_write_raw_report(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_WRITE_RAW_REPORT, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_get_feature(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_GET_FEATURE, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_set_feature(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_SET_FEATURE, in, out);
}

LV2_SYSCALL _sys_gamepad_ycon_is_gem(uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(SYS_GAMEPAD_YCON_PKT_IS_GEM, in, out);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_GAMEPAD_YCON_H */
