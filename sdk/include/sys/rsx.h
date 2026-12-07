/*
 * PS3 Custom Toolchain - sys/rsx.h
 *
 * Provisional register interfaces for internal LV2 RSX GPU system calls
 * (syscalls 666-677).
 *
 * Pinned public sources:
 *   - Syscall numbers: ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:L254-L265
 *     and RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L707-L718.
 *   - Provisional register lists: RPCS3/rpcs3@ee50b804ac62
 *     rpcs3/Emu/Cell/lv2/sys_rsx.h:L150-L161.
 *
 * Unverified attribute/event enum values are omitted.
 */

#ifndef PS3TC_SYS_RSX_H
#define PS3TC_SYS_RSX_H

#include <stdint.h>
#include <cell/error.h>         /* CELL_OK */
#include <ppu-types.h>          /* u64, s32 */
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 syscall numbers (PSL1GHT@dd4e8c9be744 syscalls.h:L254-L265;
 * RPCS3@ee50b804ac62 lv2.cpp:L707-L718). */
#define SYS_RSX_DEVICE_OPEN         666
#define SYS_RSX_DEVICE_CLOSE        667
#define SYS_RSX_MEMORY_ALLOCATE     668
#define SYS_RSX_MEMORY_FREE         669
#define SYS_RSX_CONTEXT_ALLOCATE    670
#define SYS_RSX_CONTEXT_FREE        671
#define SYS_RSX_CONTEXT_IOMAP       672
#define SYS_RSX_CONTEXT_IOUNMAP     673
#define SYS_RSX_CONTEXT_ATTRIBUTE   674
#define SYS_RSX_DEVICE_MAP          675
#define SYS_RSX_DEVICE_UNMAP        676
#define SYS_RSX_ATTRIBUTE           677

/* sys_rsx_device_open (666, provisional). PSL1GHT syscalls.h:L254; RPCS3 sys_rsx.h:L150. */
LV2_SYSCALL sys_rsx_device_open(void)
{
    lv2syscall0(SYS_RSX_DEVICE_OPEN);
    return_to_user_prog(s32);
}

/* sys_rsx_device_close (667, provisional). PSL1GHT syscalls.h:L255; RPCS3 sys_rsx.h:L151. */
LV2_SYSCALL sys_rsx_device_close(void)
{
    lv2syscall0(SYS_RSX_DEVICE_CLOSE);
    return_to_user_prog(s32);
}

/* sys_rsx_memory_allocate (668, provisional). PSL1GHT syscalls.h:L256; RPCS3 sys_rsx.h:L152. */
LV2_SYSCALL sys_rsx_memory_allocate(uint32_t *mem_handle,
                                    uint64_t *mem_addr,
                                    uint64_t size,
                                    uint64_t flags,
                                    uint64_t a5,
                                    uint64_t a6,
                                    uint64_t a7)
{
    lv2syscall7(SYS_RSX_MEMORY_ALLOCATE,
                (u64)(uintptr_t)mem_handle,
                (u64)(uintptr_t)mem_addr,
                size, flags, a5, a6, a7);
    return_to_user_prog(s32);
}

/*
 * sys_rsx_memory_free (669, provisional).
 * Observed probe for invalid handle 0xffffffffU: retail PS3 returns 0x80010002
 * (EINVAL); RPCS3 returns 0x80010004 (ENOMEM).
 * PSL1GHT syscalls.h:L257; RPCS3 sys_rsx.h:L153.
 */
LV2_SYSCALL sys_rsx_memory_free(uint32_t mem_handle)
{
    lv2syscall1(SYS_RSX_MEMORY_FREE, (u64)mem_handle);
    return_to_user_prog(s32);
}

/* sys_rsx_context_allocate (670, provisional). PSL1GHT syscalls.h:L258; RPCS3 sys_rsx.h:L154. */
LV2_SYSCALL sys_rsx_context_allocate(uint32_t *context_id,
                                     uint64_t *lpar_dma_control,
                                     uint64_t *lpar_driver_info,
                                     uint64_t *lpar_reports,
                                     uint64_t mem_ctx,
                                     uint64_t system_mode)
{
    lv2syscall6(SYS_RSX_CONTEXT_ALLOCATE,
                (u64)(uintptr_t)context_id,
                (u64)(uintptr_t)lpar_dma_control,
                (u64)(uintptr_t)lpar_driver_info,
                (u64)(uintptr_t)lpar_reports,
                mem_ctx, system_mode);
    return_to_user_prog(s32);
}

/* sys_rsx_context_free (671, provisional). PSL1GHT syscalls.h:L259; RPCS3 sys_rsx.h:L155. */
LV2_SYSCALL sys_rsx_context_free(uint32_t context_id)
{
    lv2syscall1(SYS_RSX_CONTEXT_FREE, (u64)context_id);
    return_to_user_prog(s32);
}

/* sys_rsx_context_iomap (672, provisional). PSL1GHT syscalls.h:L260; RPCS3 sys_rsx.h:L156. */
LV2_SYSCALL sys_rsx_context_iomap(uint32_t context_id,
                                  uint64_t io,
                                  uint64_t ea,
                                  uint64_t size,
                                  uint64_t flags)
{
    lv2syscall5(SYS_RSX_CONTEXT_IOMAP,
                (u64)context_id, io, ea, size, flags);
    return_to_user_prog(s32);
}

/* sys_rsx_context_iounmap (673, provisional). PSL1GHT syscalls.h:L261; RPCS3 sys_rsx.h:L157. */
LV2_SYSCALL sys_rsx_context_iounmap(uint32_t context_id,
                                    uint64_t io,
                                    uint64_t size)
{
    lv2syscall3(SYS_RSX_CONTEXT_IOUNMAP, (u64)context_id, io, size);
    return_to_user_prog(s32);
}

/* sys_rsx_context_attribute (674, provisional). PSL1GHT syscalls.h:L262; RPCS3 sys_rsx.h:L158. */
LV2_SYSCALL sys_rsx_context_attribute(uint32_t context_id,
                                      uint32_t package_id,
                                      uint64_t a3,
                                      uint64_t a4,
                                      uint64_t a5,
                                      uint64_t a6)
{
    lv2syscall6(SYS_RSX_CONTEXT_ATTRIBUTE,
                (u64)context_id, (u64)package_id, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/* sys_rsx_device_map (675, provisional). PSL1GHT syscalls.h:L263; RPCS3 sys_rsx.h:L159. */
LV2_SYSCALL sys_rsx_device_map(uint64_t *dev_addr,
                               uint64_t *a2,
                               uint32_t dev_id)
{
    lv2syscall3(SYS_RSX_DEVICE_MAP,
                (u64)(uintptr_t)dev_addr,
                (u64)(uintptr_t)a2,
                (u64)dev_id);
    return_to_user_prog(s32);
}

/* sys_rsx_device_unmap (676, provisional). PSL1GHT syscalls.h:L264; RPCS3 sys_rsx.h:L160. */
LV2_SYSCALL sys_rsx_device_unmap(uint32_t dev_id)
{
    lv2syscall1(SYS_RSX_DEVICE_UNMAP, (u64)dev_id);
    return_to_user_prog(s32);
}

/* sys_rsx_attribute (677, provisional). PSL1GHT syscalls.h:L265; RPCS3 sys_rsx.h:L161. */
LV2_SYSCALL sys_rsx_attribute(uint32_t package_id,
                              uint32_t a2,
                              uint32_t a3,
                              uint32_t a4,
                              uint32_t a5)
{
    lv2syscall5(SYS_RSX_ATTRIBUTE,
                (u64)package_id, (u64)a2, (u64)a3, (u64)a4, (u64)a5);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_RSX_H */
