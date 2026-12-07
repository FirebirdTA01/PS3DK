/*
 * PS3 Custom Toolchain - sys/trace.h
 *
 * Provisional register interfaces for internal LV2 kernel trace system calls
 * (syscalls 67, 68, 69, 77).
 *
 * Pinned public sources:
 *   - Syscall numbers: RPCS3/rpcs3@ee50b804ac62
 *     rpcs3/Emu/Cell/lv2/lv2.cpp:L198-L200,L208 and sys_trace.h:L13-L15.
 *   - Parameter lists: RPCS3 declares zero-argument stubs (or NULL_FUNC for
 *     77) and does not publish parameter counts or types.  All four wrappers
 *     therefore use a project-chosen raw six-register uint64_t interface
 *     (not a sourced argument count; pass 0 for unused trailing registers).
 */

#ifndef PS3TC_SYS_TRACE_H
#define PS3TC_SYS_TRACE_H

#include <stdint.h>
#include <cell/error.h>         /* CELL_OK */
#include <ppu-types.h>          /* u64, s32 */
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 syscall numbers (RPCS3@ee50b804ac62 lv2.cpp:L198-L200,L208). */
#define SYS_TRACE_ALLOCATE_BUFFER       67
#define SYS_TRACE_FREE_BUFFER           68
#define SYS_TRACE_CREATE2               69
#define SYS_TRACE_CREATE2_IN_CBEPM      77

/*
 * sys_trace_allocate_buffer (LV2 syscall 67, provisional register interface).
 * Project-chosen raw six-register form (not a sourced argument count).
 * Pinned sources: RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L198,
 * sys_trace.h:L13.
 */
LV2_SYSCALL sys_trace_allocate_buffer(uint64_t a1, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_TRACE_ALLOCATE_BUFFER, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * sys_trace_free_buffer (LV2 syscall 68, provisional register interface).
 * Project-chosen raw six-register form (not a sourced argument count).
 * Pinned sources: RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L199,
 * sys_trace.h:L14.
 */
LV2_SYSCALL sys_trace_free_buffer(uint64_t a1, uint64_t a2, uint64_t a3,
                                  uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_TRACE_FREE_BUFFER, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * sys_trace_create2 (LV2 syscall 69, provisional register interface).
 * Project-chosen raw six-register form (not a sourced argument count).
 * Pinned sources: RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L200,
 * sys_trace.h:L15.
 */
LV2_SYSCALL sys_trace_create2(uint64_t a1, uint64_t a2, uint64_t a3,
                              uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_TRACE_CREATE2, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * sys_trace_create2_in_cbepm (LV2 syscall 77, provisional register interface).
 * Project-chosen raw six-register form (not a sourced argument count).
 * Pinned source: RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L208
 * (NULL_FUNC).
 */
LV2_SYSCALL sys_trace_create2_in_cbepm(uint64_t a1, uint64_t a2, uint64_t a3,
                                       uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_TRACE_CREATE2_IN_CBEPM, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_TRACE_H */
