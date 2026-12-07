/*
 * lv2-internal-2-test.c - compile-time and syscall-number checks for Batch 2
 * internal LV2 syscalls:
 *   <sys/io_buffer.h>: syscalls 624, 625, 626, 627
 *   <sys/trace.h>:     syscalls 67, 68, 69, 77
 *
 * Compiled by lv2-internal-2-test.sh in C (gnu99, c11) and C++ (c++17) for
 * both ILP32 and LP64 with -O2 -Wall -Wextra -Werror.  All eight call_*
 * functions are disassembled to confirm each wrapper loads the expected
 * syscall number into r11 before `sc`.
 */
#include <sys/io_buffer.h>
#include <sys/trace.h>

#if defined(__cplusplus)
#define CHECK(cond, msg) static_assert(cond, msg)
#else
#define CHECK(cond, msg) _Static_assert(cond, msg)
#endif

CHECK(SYS_IO_BUFFER_CREATE == 624 &&
      SYS_IO_BUFFER_DESTROY == 625 &&
      SYS_IO_BUFFER_ALLOCATE == 626 &&
      SYS_IO_BUFFER_FREE == 627,
      "io_buffer syscall numbers");
CHECK(SYS_TRACE_ALLOCATE_BUFFER == 67 &&
      SYS_TRACE_FREE_BUFFER == 68 &&
      SYS_TRACE_CREATE2 == 69 &&
      SYS_TRACE_CREATE2_IN_CBEPM == 77,
      "trace syscall numbers");
CHECK(sizeof(sys_io_buffer_t) == 4, "sys_io_buffer_t is 32-bit");
CHECK(sizeof(sys_addr_t) == 4, "sys_addr_t is 32-bit in both ABIs");

/* Pin exact sys_io_buffer_create signature in C and C++ across both ABIs:
 * arg 4 must remain uint32_t (matching RPCS3 sys_io.h:L30 `u32 unk1`); a
 * uint64_t mutant must fail compilation. */
typedef s32 (*sys_io_buffer_create_sig_t)(uint32_t, uint32_t, uint32_t,
                                          uint32_t, sys_io_buffer_t *);
static sys_io_buffer_create_sig_t const pin_sys_io_buffer_create_sig
    __attribute__((unused)) = &sys_io_buffer_create;

#ifdef __cplusplus
extern "C" {
#endif

int call_io_buffer_create(uint32_t bc, uint32_t bs, uint32_t blocks,
                          uint32_t unk, sys_io_buffer_t *handle)
{
    return sys_io_buffer_create(bc, bs, blocks, unk, handle);
}

int call_io_buffer_destroy(sys_io_buffer_t handle)
{
    return sys_io_buffer_destroy(handle);
}

int call_io_buffer_allocate(sys_io_buffer_t handle, sys_addr_t *block)
{
    return sys_io_buffer_allocate(handle, block);
}

int call_io_buffer_free(sys_io_buffer_t handle, sys_addr_t block)
{
    return sys_io_buffer_free(handle, block);
}

int call_trace_allocate_buffer(uint64_t a1, uint64_t a2, uint64_t a3,
                               uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_trace_allocate_buffer(a1, a2, a3, a4, a5, a6);
}

int call_trace_free_buffer(uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_trace_free_buffer(a1, a2, a3, a4, a5, a6);
}

int call_trace_create2(uint64_t a1, uint64_t a2, uint64_t a3,
                       uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_trace_create2(a1, a2, a3, a4, a5, a6);
}

int call_trace_create2_in_cbepm(uint64_t a1, uint64_t a2, uint64_t a3,
                                uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_trace_create2_in_cbepm(a1, a2, a3, a4, a5, a6);
}

#ifdef __cplusplus
}
#endif
