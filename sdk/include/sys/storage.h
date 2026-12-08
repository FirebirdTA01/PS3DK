/*
 * PS3 Custom Toolchain - sys/storage.h
 *
 * Provisional register interfaces for internal LV2 block-storage system calls
 * (syscalls 600-619, 622-623).
 *
 * Pinned public sources:
 *   - Syscall numbers: ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:L220-L241
 *     and RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L643-L662,L665-L666.
 *   - Provisional register lists: RPCS3/rpcs3@ee50b804ac62
 *     rpcs3/Emu/Cell/lv2/sys_storage.h:L61-L82.  The ten calls declared as
 *     0-arg stubs in RPCS3 use project-chosen raw six-register uint64_t forms
 *     (not a sourced argument count).
 *
 * Device ID constants and unverified kernel struct layouts are omitted.
 */

#ifndef PS3TC_SYS_STORAGE_H
#define PS3TC_SYS_STORAGE_H

#include <stdint.h>
#include <cell/error.h>         /* CELL_OK */
#include <ppu-types.h>          /* u64, s32 */
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 syscall numbers (PSL1GHT@dd4e8c9be744 syscalls.h:L220-L241;
 * RPCS3@ee50b804ac62 lv2.cpp:L643-L662,L665-L666). */
#define SYS_STORAGE_OPEN                        600
#define SYS_STORAGE_CLOSE                       601
#define SYS_STORAGE_READ                        602
#define SYS_STORAGE_WRITE                       603
#define SYS_STORAGE_SEND_DEVICE_COMMAND         604
#define SYS_STORAGE_ASYNC_CONFIGURE             605
#define SYS_STORAGE_ASYNC_READ                  606
#define SYS_STORAGE_ASYNC_WRITE                 607
#define SYS_STORAGE_ASYNC_CANCEL                608
#define SYS_STORAGE_GET_DEVICE_INFO             609
#define SYS_STORAGE_GET_DEVICE_CONFIG           610
#define SYS_STORAGE_REPORT_DEVICES              611
#define SYS_STORAGE_CONFIGURE_MEDIUM_EVENT      612
#define SYS_STORAGE_SET_MEDIUM_POLLING_INTERVAL 613
#define SYS_STORAGE_CREATE_REGION               614
#define SYS_STORAGE_DELETE_REGION               615
#define SYS_STORAGE_EXECUTE_DEVICE_COMMAND      616
#define SYS_STORAGE_GET_REGION_ACL              617
#define SYS_STORAGE_SET_REGION_ACL              618
#define SYS_STORAGE_ASYNC_SEND_DEVICE_COMMAND   619
#define SYS_STORAGE_GET_REGION_OFFSET           622
#define SYS_STORAGE_SET_EMULATED_SPEED          623

/* sys_storage_open (600, provisional). PSL1GHT syscalls.h:L220; RPCS3 sys_storage.h:L61. */
LV2_SYSCALL sys_storage_open(uint64_t device, uint64_t mode,
                             uint32_t *fd, uint64_t flags)
{
    lv2syscall4(SYS_STORAGE_OPEN, device, mode, (u64)(uintptr_t)fd, flags);
    return_to_user_prog(s32);
}

/* sys_storage_close (601, provisional). PSL1GHT syscalls.h:L221; RPCS3 sys_storage.h:L62. */
LV2_SYSCALL sys_storage_close(uint32_t fd)
{
    lv2syscall1(SYS_STORAGE_CLOSE, (u64)fd);
    return_to_user_prog(s32);
}

/* sys_storage_read (602, provisional). PSL1GHT syscalls.h:L222; RPCS3 sys_storage.h:L63. */
LV2_SYSCALL sys_storage_read(uint32_t fd, uint32_t mode,
                             uint32_t start_sector, uint32_t num_sectors,
                             void *bounce_buf, uint32_t *sectors_read,
                             uint64_t flags)
{
    lv2syscall7(SYS_STORAGE_READ,
                (u64)fd, (u64)mode, (u64)start_sector, (u64)num_sectors,
                (u64)(uintptr_t)bounce_buf, (u64)(uintptr_t)sectors_read,
                flags);
    return_to_user_prog(s32);
}

/* sys_storage_write (603, provisional). PSL1GHT syscalls.h:L223; RPCS3 sys_storage.h:L64. */
LV2_SYSCALL sys_storage_write(uint32_t fd, uint32_t mode,
                              uint32_t start_sector, uint32_t num_sectors,
                              const void *data, uint32_t *sectors_wrote,
                              uint64_t flags)
{
    lv2syscall7(SYS_STORAGE_WRITE,
                (u64)fd, (u64)mode, (u64)start_sector, (u64)num_sectors,
                (u64)(uintptr_t)data, (u64)(uintptr_t)sectors_wrote,
                flags);
    return_to_user_prog(s32);
}

/* sys_storage_send_device_command (604, provisional). PSL1GHT syscalls.h:L224; RPCS3 sys_storage.h:L65. */
LV2_SYSCALL sys_storage_send_device_command(uint32_t dev_handle, uint64_t cmd,
                                            void *in, uint64_t inlen,
                                            void *out, uint64_t outlen)
{
    lv2syscall6(SYS_STORAGE_SEND_DEVICE_COMMAND,
                (u64)dev_handle, cmd,
                (u64)(uintptr_t)in, inlen,
                (u64)(uintptr_t)out, outlen);
    return_to_user_prog(s32);
}

/* sys_storage_async_configure (605, provisional; arg 4 unknown).
 * PSL1GHT syscalls.h:L225; RPCS3 sys_storage.h:L66 (u32 fd, u32 io_buf, u32 equeue_id, u32 unk). */
LV2_SYSCALL sys_storage_async_configure(uint32_t fd, uint32_t io_buf,
                                        uint32_t equeue_id, uint32_t unk)
{
    lv2syscall4(SYS_STORAGE_ASYNC_CONFIGURE,
                (u64)fd, (u64)io_buf, (u64)equeue_id, (u64)unk);
    return_to_user_prog(s32);
}

/* sys_storage_async_read (606, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L226; RPCS3 sys_storage.h:L67 (0-arg stub). */
LV2_SYSCALL sys_storage_async_read(uint64_t a1, uint64_t a2, uint64_t a3,
                                   uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_ASYNC_READ, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_storage_async_write (607, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L227; RPCS3 sys_storage.h:L68 (0-arg stub). */
LV2_SYSCALL sys_storage_async_write(uint64_t a1, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_ASYNC_WRITE, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_storage_async_cancel (608, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L228; RPCS3 sys_storage.h:L69 (0-arg stub). */
LV2_SYSCALL sys_storage_async_cancel(uint64_t a1, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_ASYNC_CANCEL, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * sys_storage_get_device_info (609, provisional).
 * Observed probe for (0ULL, info_buf[128]): retail PS3 returns 0x80010002
 * (EINVAL); RPCS3 returns 0x00000000.
 * PSL1GHT syscalls.h:L229; RPCS3 sys_storage.h:L70.
 */
LV2_SYSCALL sys_storage_get_device_info(uint64_t device, void *buffer)
{
    lv2syscall2(SYS_STORAGE_GET_DEVICE_INFO, device, (u64)(uintptr_t)buffer);
    return_to_user_prog(s32);
}

/* sys_storage_get_device_config (610, provisional). PSL1GHT syscalls.h:L230; RPCS3 sys_storage.h:L71. */
LV2_SYSCALL sys_storage_get_device_config(uint32_t *storages, uint32_t *devices)
{
    lv2syscall2(SYS_STORAGE_GET_DEVICE_CONFIG,
                (u64)(uintptr_t)storages, (u64)(uintptr_t)devices);
    return_to_user_prog(s32);
}

/*
 * sys_storage_report_devices (611, provisional).
 * Observed probe for (0, 0, 0, dev_ids): retail PS3 returns 0x80010004
 * (ENOMEM); RPCS3 returns 0x80010002 (EINVAL).
 * PSL1GHT syscalls.h:L231; RPCS3 sys_storage.h:L72.
 */
LV2_SYSCALL sys_storage_report_devices(uint32_t storages, uint32_t start,
                                       uint32_t devices, uint64_t *device_ids)
{
    lv2syscall4(SYS_STORAGE_REPORT_DEVICES,
                (u64)storages, (u64)start, (u64)devices,
                (u64)(uintptr_t)device_ids);
    return_to_user_prog(s32);
}

/* sys_storage_configure_medium_event (612, provisional; arg 3 unknown).
 * PSL1GHT syscalls.h:L232; RPCS3 sys_storage.h:L73 (u32 fd, u32 equeue_id, u32 c). */
LV2_SYSCALL sys_storage_configure_medium_event(uint32_t fd, uint32_t equeue_id,
                                               uint32_t unk)
{
    lv2syscall3(SYS_STORAGE_CONFIGURE_MEDIUM_EVENT,
                (u64)fd, (u64)equeue_id, (u64)unk);
    return_to_user_prog(s32);
}

/* sys_storage_set_medium_polling_interval (613, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L233; RPCS3 sys_storage.h:L74 (0-arg stub). */
LV2_SYSCALL sys_storage_set_medium_polling_interval(uint64_t a1, uint64_t a2,
                                                    uint64_t a3, uint64_t a4,
                                                    uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_SET_MEDIUM_POLLING_INTERVAL,
                a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_storage_create_region (614, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L234; RPCS3 sys_storage.h:L75 (0-arg stub). */
LV2_SYSCALL sys_storage_create_region(uint64_t a1, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_CREATE_REGION, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_storage_delete_region (615, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L235; RPCS3 sys_storage.h:L76 (0-arg stub). */
LV2_SYSCALL sys_storage_delete_region(uint64_t a1, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_DELETE_REGION, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_storage_execute_device_command (616, provisional).
 * PSL1GHT syscalls.h:L236; RPCS3 sys_storage.h:L77. */
LV2_SYSCALL sys_storage_execute_device_command(uint32_t fd, uint64_t cmd,
                                               void *cmdbuf,
                                               uint64_t cmdbuf_size,
                                               void *databuf,
                                               uint64_t databuf_size,
                                               uint32_t *driver_status)
{
    lv2syscall7(SYS_STORAGE_EXECUTE_DEVICE_COMMAND,
                (u64)fd, cmd,
                (u64)(uintptr_t)cmdbuf, cmdbuf_size,
                (u64)(uintptr_t)databuf, databuf_size,
                (u64)(uintptr_t)driver_status);
    return_to_user_prog(s32);
}

/* sys_storage_get_region_acl (617, provisional project-chosen raw 6-register form;
 * named sys_storage_check_region_acl in RPCS3).
 * PSL1GHT syscalls.h:L237; RPCS3 sys_storage.h:L78 (0-arg stub). */
LV2_SYSCALL sys_storage_get_region_acl(uint64_t a1, uint64_t a2, uint64_t a3,
                                       uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_GET_REGION_ACL, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_storage_set_region_acl (618, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L238; RPCS3 sys_storage.h:L79 (0-arg stub). */
LV2_SYSCALL sys_storage_set_region_acl(uint64_t a1, uint64_t a2, uint64_t a3,
                                       uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_SET_REGION_ACL, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_storage_async_send_device_command (619, provisional; arg 7 unknown).
 * PSL1GHT syscalls.h:L239; RPCS3 sys_storage.h:L80. */
LV2_SYSCALL sys_storage_async_send_device_command(uint32_t dev_handle,
                                                  uint64_t cmd,
                                                  void *in, uint64_t inlen,
                                                  void *out, uint64_t outlen,
                                                  uint64_t unk)
{
    lv2syscall7(SYS_STORAGE_ASYNC_SEND_DEVICE_COMMAND,
                (u64)dev_handle, cmd,
                (u64)(uintptr_t)in, inlen,
                (u64)(uintptr_t)out, outlen,
                unk);
    return_to_user_prog(s32);
}

/* sys_storage_get_region_offset (622, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L240; RPCS3 sys_storage.h:L81 (0-arg stub). */
LV2_SYSCALL sys_storage_get_region_offset(uint64_t a1, uint64_t a2, uint64_t a3,
                                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_GET_REGION_OFFSET, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_storage_set_emulated_speed (623, provisional project-chosen raw 6-register form).
 * PSL1GHT syscalls.h:L241; RPCS3 sys_storage.h:L82 (0-arg stub). */
LV2_SYSCALL sys_storage_set_emulated_speed(uint64_t a1, uint64_t a2,
                                           uint64_t a3, uint64_t a4,
                                           uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_STORAGE_SET_EMULATED_SPEED, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_STORAGE_H */
