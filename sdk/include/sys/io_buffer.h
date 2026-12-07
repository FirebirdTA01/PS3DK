/*
 * PS3 Custom Toolchain - sys/io_buffer.h
 *
 * Provisional register interfaces for internal LV2 I/O buffer pool system
 * calls (syscalls 624-627).
 *
 * Pinned public sources:
 *   - Syscall numbers: ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:L243-L246
 *     and RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L667-L670.
 *   - Provisional register lists: RPCS3/rpcs3@ee50b804ac62
 *     rpcs3/Emu/Cell/lv2/sys_io.h:L30-L33 and sys_io.cpp:L11-L78
 *     (all four are TODO stubs in RPCS3, which marks sys_io_buffer_create
 *     allocation semantics uncertain).
 */

#ifndef PS3TC_SYS_IO_BUFFER_H
#define PS3TC_SYS_IO_BUFFER_H

#include <stdint.h>
#include <cell/error.h>         /* CELL_OK */
#include <ppu-types.h>          /* sys_addr_t, u64, s32 */
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 syscall numbers (PSL1GHT@dd4e8c9be744 syscalls.h:L243-L246;
 * RPCS3@ee50b804ac62 lv2.cpp:L667-L670). */
#define SYS_IO_BUFFER_CREATE    624
#define SYS_IO_BUFFER_DESTROY   625
#define SYS_IO_BUFFER_ALLOCATE  626
#define SYS_IO_BUFFER_FREE      627

/* 32-bit LV2 I/O buffer pool handle (RPCS3 sys_io.h:L30-L33 `u32 handle`). */
typedef uint32_t sys_io_buffer_t;

/*
 * sys_io_buffer_create (LV2 syscall 624, provisional register interface).
 * Argument 4 is typed as `uint32_t unk` (matching RPCS3 sys_io.h:L30 `u32 unk1`)
 * and widened to `u64` at the syscall boundary; RPCS3 sys_io.cpp:L11-L26 marks
 * the allocation semantics uncertain (TODO stub).
 * Pinned sources:
 *   - ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:L243
 *   - RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L667,
 *     sys_io.h:L30, sys_io.cpp:L11.
 */
LV2_SYSCALL sys_io_buffer_create(uint32_t block_count,
                                 uint32_t block_size,
                                 uint32_t blocks,
                                 uint32_t unk,
                                 sys_io_buffer_t *handle)
{
    lv2syscall5(SYS_IO_BUFFER_CREATE,
                (u64)block_count,
                (u64)block_size,
                (u64)blocks,
                (u64)unk,
                (u64)(uintptr_t)handle);
    return_to_user_prog(s32);
}

/*
 * sys_io_buffer_destroy (LV2 syscall 625, provisional register interface).
 * Pinned sources:
 *   - ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:L244
 *   - RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L668,
 *     sys_io.h:L31, sys_io.cpp:L29 (TODO stub).
 */
LV2_SYSCALL sys_io_buffer_destroy(sys_io_buffer_t handle)
{
    lv2syscall1(SYS_IO_BUFFER_DESTROY, (u64)handle);
    return_to_user_prog(s32);
}

/*
 * sys_io_buffer_allocate (LV2 syscall 626, provisional register interface).
 * Pinned sources:
 *   - ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:L245
 *   - RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L669,
 *     sys_io.h:L32, sys_io.cpp:L38 (TODO stub).
 */
LV2_SYSCALL sys_io_buffer_allocate(sys_io_buffer_t handle, sys_addr_t *block)
{
    lv2syscall2(SYS_IO_BUFFER_ALLOCATE,
                (u64)handle,
                (u64)(uintptr_t)block);
    return_to_user_prog(s32);
}

/*
 * sys_io_buffer_free (LV2 syscall 627, provisional register interface).
 * Pinned sources:
 *   - ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:L246
 *   - RPCS3/rpcs3@ee50b804ac62 rpcs3/Emu/Cell/lv2/lv2.cpp:L670,
 *     sys_io.h:L33, sys_io.cpp:L65 (TODO stub).
 */
LV2_SYSCALL sys_io_buffer_free(sys_io_buffer_t handle, sys_addr_t block)
{
    lv2syscall2(SYS_IO_BUFFER_FREE, (u64)handle, (u64)block);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_IO_BUFFER_H */
