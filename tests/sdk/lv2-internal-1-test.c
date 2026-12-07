/*
 * lv2-internal-1-test.c - compile-time and syscall-number checks for Batch 1
 * internal LV2 syscalls:
 *   <sys/process.h>: syscalls 2, 4, 5, 19, 23, 25
 *   <sys/overlay.h>: syscall 456
 *   <sys/event.h>:   syscall 140
 *
 * Compiled by lv2-internal-1-test.sh in C (gnu99, c11) and C++ (c++17) for
 * both ILP32 and LP64 with -O2 -Wall -Wextra -Werror.  All eight call_*
 * functions are disassembled to confirm each wrapper loads the expected
 * syscall number into r11 before `sc`.
 */
#include <sys/process.h>
#include <sys/overlay.h>
#include <sys/event.h>

#if defined(__cplusplus)
#define CHECK(cond, msg) static_assert(cond, msg)
#else
#define CHECK(cond, msg) _Static_assert(cond, msg)
#endif

CHECK(SYSCALL_PROCESS_WAIT_FOR_CHILD == 2 &&
      SYSCALL_PROCESS_GET_STATUS == 4 &&
      SYSCALL_PROCESS_DETACH_CHILD == 5 &&
      SYSCALL_PROCESS_KILL == 19 &&
      SYSCALL_PROCESS_WAIT_FOR_CHILD2 == 23 &&
      SYSCALL_PROCESS_GET_SDK_VERSION == 25,
      "process internal syscall numbers");
CHECK(SYS_OVERLAY_GET_SDK_VERSION == 456, "overlay get_sdk_version syscall number");
CHECK(SYS_EVENT_PORT_CONNECT_IPC == 140, "event_port_connect_ipc syscall number");

#ifdef __cplusplus
extern "C" {
#endif

int call_process_wait_for_child(sys_pid_t pid, uint32_t *status, uint64_t flags)
{
    return sys_process_wait_for_child(pid, status, flags);
}

int call_process_get_status(uint64_t arg)
{
    return sys_process_get_status(arg);
}

int call_process_detach_child(uint64_t arg)
{
    return sys_process_detach_child(arg);
}

int call_process_kill(sys_pid_t pid)
{
    return sys_process_kill(pid);
}

int call_process_wait_for_child2(uint64_t a1, uint64_t a2, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_process_wait_for_child2(a1, a2, a3, a4, a5, a6);
}

int call_process_get_sdk_version(sys_pid_t pid, int32_t *ver)
{
    return sys_process_get_sdk_version(pid, ver);
}

int call_overlay_get_sdk_version(uint64_t a1, uint64_t a2)
{
    return sys_overlay_get_sdk_version(a1, a2);
}

int call_event_port_connect_ipc(sys_event_port_t port, sys_ipc_key_t key)
{
    return sys_event_port_connect_ipc(port, key);
}

#ifdef __cplusplus
}
#endif
