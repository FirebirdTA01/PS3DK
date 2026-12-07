/*
 * PS3 Custom Toolchain — <sys/process.h>
 *
 * Process-level SDK surface: spawn/exit primitives, `.sys_proc_param`
 * emitter, per-object-class count constants, and PID accessors.  The
 * constant values below are part of the PS3 LV2 ABI (what the loader
 * reads out of the .sys_proc_param section, what SYSCALL_PROCESS_*
 * syscalls accept).  Function wrappers forward to the numbered LV2
 * syscalls declared in <lv2/syscalls.h>.
 *
 * Cell OS-name aliases (SYS_PROCESS_PRIMARY_STACK_SIZE_*, exitspawn)
 * are threaded in alongside the long-standing PSL1GHT spellings so code
 * authored against either surface builds unchanged.
 */

#ifndef PS3TC_SYS_PROCESS_H
#define PS3TC_SYS_PROCESS_H
#include <cell/error.h>   /* CELL_OK */

#include <stdint.h>
#include <sys/lv2_syscall.h>
#include <ppu-types.h>
#include <lv2/process.h>
#include <lv2/syscalls.h>

/* Older <lv2/syscalls.h> copies may omit some process syscall numbers.
 * Numbers match PSL1GHT <lv2/syscalls.h> and the public PS3 LV2 syscall table. */
#ifndef SYSCALL_PROCESS_WAIT_FOR_CHILD
#define SYSCALL_PROCESS_WAIT_FOR_CHILD 2
#endif
#ifndef SYSCALL_PROCESS_GET_STATUS
#define SYSCALL_PROCESS_GET_STATUS 4
#endif
#ifndef SYSCALL_PROCESS_DETACH_CHILD
#define SYSCALL_PROCESS_DETACH_CHILD 5
#endif
#ifndef SYSCALL_PROCESS_GET_ID
#define SYSCALL_PROCESS_GET_ID 13
#endif
#ifndef SYSCALL_PROCESS_KILL
#define SYSCALL_PROCESS_KILL 19
#endif
#ifndef SYSCALL_PROCESS_WAIT_FOR_CHILD2
#define SYSCALL_PROCESS_WAIT_FOR_CHILD2 23
#endif
#ifndef SYSCALL_PROCESS_GET_SDK_VERSION
#define SYSCALL_PROCESS_GET_SDK_VERSION 25
#endif

/* ---- .sys_proc_param header layout constants ------------------------ */

#define SYS_PROCESS_SPAWN_MAGIC                  0x13bcc5f6

#define SYS_PROCESS_SPAWN_VERSION_1              0x00000001
#define SYS_PROCESS_SPAWN_VERSION_084            0x00008400
#define SYS_PROCESS_SPAWN_VERSION_090            0x00009000
#define SYS_PROCESS_SPAWN_VERSION_330            0x00330000
#define SYS_PROCESS_SPAWN_VERSION_INVALID        0xffffffff

#define SYS_PROCESS_SPAWN_MALLOC_PAGE_SIZE_NONE  0x00000000
#define SYS_PROCESS_SPAWN_MALLOC_PAGE_SIZE_64K   0x00010000
#define SYS_PROCESS_SPAWN_MALLOC_PAGE_SIZE_1M    0x00100000

#define SYS_PROCESS_SPAWN_FW_VERSION_192         0x00192001
#define SYS_PROCESS_SPAWN_FW_VERSION_330         0x00330000
#define SYS_PROCESS_SPAWN_FW_VERSION_UNKNOWN     0xffffffff
#define SYS_PROCESS_SPAWN_SDK_VERSION_UNKNOWN    0xffffffff

#define SYS_PROCESS_SPAWN_PPC_SEG_DEFAULT        0x00000000
#define SYS_PROCESS_SPAWN_PPC_SEG_OVLM           0x00000001
#define SYS_PROCESS_SPAWN_PPC_SEG_PRX            0x00000002

/* Primary-thread stack-size tags written into the .sys_proc_param
 * header.  These are byte-values the loader interprets as 32K … 1M
 * requests.  Both PSL1GHT's long-standing SPAWN_STACK_SIZE_* names
 * and the platform ABI PRIMARY_STACK_SIZE_* names resolve to the same
 * underlying constants. */
#define SYS_PROCESS_SPAWN_STACK_SIZE_32K         0x10
#define SYS_PROCESS_SPAWN_STACK_SIZE_64K         0x20
#define SYS_PROCESS_SPAWN_STACK_SIZE_96K         0x30
#define SYS_PROCESS_SPAWN_STACK_SIZE_128K        0x40
#define SYS_PROCESS_SPAWN_STACK_SIZE_256K        0x50
#define SYS_PROCESS_SPAWN_STACK_SIZE_512K        0x60
#define SYS_PROCESS_SPAWN_STACK_SIZE_1M          0x70

#define SYS_PROCESS_PRIMARY_STACK_SIZE_32K       SYS_PROCESS_SPAWN_STACK_SIZE_32K
#define SYS_PROCESS_PRIMARY_STACK_SIZE_64K       SYS_PROCESS_SPAWN_STACK_SIZE_64K
#define SYS_PROCESS_PRIMARY_STACK_SIZE_96K       SYS_PROCESS_SPAWN_STACK_SIZE_96K
#define SYS_PROCESS_PRIMARY_STACK_SIZE_128K      SYS_PROCESS_SPAWN_STACK_SIZE_128K
#define SYS_PROCESS_PRIMARY_STACK_SIZE_256K      SYS_PROCESS_SPAWN_STACK_SIZE_256K
#define SYS_PROCESS_PRIMARY_STACK_SIZE_512K      SYS_PROCESS_SPAWN_STACK_SIZE_512K
#define SYS_PROCESS_PRIMARY_STACK_SIZE_1M        SYS_PROCESS_SPAWN_STACK_SIZE_1M

/* ---- .sys_proc_param section emitter -------------------------------- */
/* Optional process malloc-arena size: PS3TC_HEAP_SIZE(bytes), once per app. */
#include <sys/heap_config.h>

/*
 * We build the 36-byte .sys_proc_param record via inline asm so the
 * trailing crash_dump_param_addr word can be an R_PPC64_ADDR32
 * relocation against __sys_process_crash_dump_param.  A plain C
 * struct initializer can't express that — (uint32_t)(uintptr_t)&func
 * isn't a constant expression under ELFv1 PPC64, where function
 * descriptors resolve at link time.  Declaring the weak extern inside
 * the macro (via __asm__(".weak …")) keeps the pseudo-symbol at file
 * scope without dragging a typed C declaration into every TU.  If no
 * user crash-dump callback is linked in, the relocation resolves to
 * zero and the loader skips the hook.
 */
#define PS3TC_PROC_PARAM_STRINGIFY_EXPAND(x) #x
#define PS3TC_PROC_PARAM_STRINGIFY(x) PS3TC_PROC_PARAM_STRINGIFY_EXPAND(x)

#define PS3TC_SYS_PROCESS_PARAM_EMIT(prio, stacksize, ppc_seg)               \
    __asm__ (                                                                \
        ".weak __sys_process_crash_dump_param\n"                             \
        ".section \".sys_proc_param\",\"a\",@progbits\n"                     \
        ".balign 8\n"                                                        \
        ".globl __sys_process_param\n"                                       \
        ".type __sys_process_param, @object\n"                               \
        ".size __sys_process_param, 36\n"                                    \
        "__sys_process_param:\n"                                             \
        ".long 36\n"                                                         \
        ".long " PS3TC_PROC_PARAM_STRINGIFY(SYS_PROCESS_SPAWN_MAGIC) "\n"    \
        ".long " PS3TC_PROC_PARAM_STRINGIFY(SYS_PROCESS_SPAWN_VERSION_330) "\n" \
        ".long " PS3TC_PROC_PARAM_STRINGIFY(SYS_PROCESS_SPAWN_SDK_VERSION_UNKNOWN) "\n" \
        ".long " PS3TC_PROC_PARAM_STRINGIFY(prio) "\n"                       \
        ".long " PS3TC_PROC_PARAM_STRINGIFY(stacksize) "\n"                  \
        ".long " PS3TC_PROC_PARAM_STRINGIFY(SYS_PROCESS_SPAWN_MALLOC_PAGE_SIZE_1M) "\n" \
        ".long " PS3TC_PROC_PARAM_STRINGIFY(ppc_seg) "\n"                    \
        ".long __sys_process_crash_dump_param\n"                             \
    )

/* Trailing `;` inside the macro lets callers use either convention at
 * file scope: `SYS_PROCESS_PARAM(...)` (existing-sample style)
 * or `SYS_PROCESS_PARAM(...);` (our own samples).  The second `;` at
 * file scope is a GCC-accepted empty declaration. */
#define SYS_PROCESS_PARAM(prio, stacksize) \
    PS3TC_SYS_PROCESS_PARAM_EMIT(prio, stacksize, SYS_PROCESS_SPAWN_PPC_SEG_DEFAULT);

#define SYS_PROCESS_PARAM_OVLM(prio, stacksize) \
    PS3TC_SYS_PROCESS_PARAM_EMIT(prio, stacksize, SYS_PROCESS_SPAWN_PPC_SEG_OVLM);

#define SYS_PROCESS_PARAM_FIXED(prio, stacksize) \
    PS3TC_SYS_PROCESS_PARAM_EMIT(prio, stacksize, SYS_PROCESS_SPAWN_PPC_SEG_PRX);

/* ---- object-class identifiers (SYS_OBJECT_*) ------------------------ */
/* sysProcessGetNumberOfObject reports population per class. */
#define SYS_OBJECT_MEM                   (0x08UL)
#define SYS_OBJECT_MUTEX                 (0x85UL)
#define SYS_OBJECT_COND                  (0x86UL)
#define SYS_OBJECT_RWLOCK                (0x88UL)
#define SYS_OBJECT_INTR_TAG              (0x0AUL)
#define SYS_OBJECT_INTR_SERVICE_HANDLE   (0x0BUL)
#define SYS_OBJECT_EVENT_QUEUE           (0x8DUL)
#define SYS_OBJECT_EVENT_PORT            (0x0EUL)
#define SYS_OBJECT_TRACE                 (0x21UL)
#define SYS_OBJECT_SPUIMAGE              (0x22UL)
#define SYS_OBJECT_PRX                   (0x23UL)
#define SYS_OBJECT_SPUPORT               (0x24UL)
#define SYS_OBJECT_LWMUTEX               (0x95UL)
#define SYS_OBJECT_TIMER                 (0x11UL)
#define SYS_OBJECT_SEMAPHORE             (0x96UL)
#define SYS_OBJECT_FS_FD                 (0x73UL)
#define SYS_OBJECT_LWCOND                (0x97UL)
#define SYS_OBJECT_EVENT_FLAG            (0x98UL)

#ifdef __cplusplus
extern "C" {
#endif

/* ---- parsed representation of the .sys_proc_param record ----------- */
typedef struct _sys_process_param
{
    u32 size;
    u32 magic;
    u32 version;
    u32 sdk_version;
    s32 prio;
    u32 stacksize;
    u32 malloc_pagesize;
    u32 ppc_seg;
    u32 crash_dump_param_addr;
} sys_process_param_t;

/* ---- syscall wrappers ---------------------------------------------- */

LV2_SYSCALL sysProcessGetPid(void)
{
    lv2syscall0(SYSCALL_PROCESS_GETPID);
    return_to_user_prog(sys_pid_t);
}

LV2_SYSCALL sysProcessGetPpid(void)
{
    lv2syscall0(SYSCALL_PROCESS_GETPPID);
    return_to_user_prog(sys_pid_t);
}

LV2_SYSCALL sysProcessGetNumberOfObject(u32 object, size_t *count_out)
{
    lv2syscall2(SYSCALL_PROCESS_GET_NUMBER_OF_OBJECT,
                (u32)object, (u64)(uintptr_t)count_out);
    return_to_user_prog(s32);
}

LV2_SYSCALL sysProcessIsSpuLockLinkReservation(u32 addr, u64 flags)
{
    lv2syscall2(SYSCALL_PROCESS_IS_SPU_LOCK_LINE_RESERVATION_ADDRESS,
                (u32)addr, flags);
    return_to_user_prog(s32);
}

LV2_SYSCALL sysProcessGetPpuGuid(void)
{
    lv2syscall0(SYSCALL_PROCESS_GET_PPU_GUID);
    return_to_user_prog(sys_addr_t);
}

/* ---- reference names ------------------------------------------------ */

static inline sys_pid_t sys_process_getpid(void)
{
    return sysProcessGetPid();
}

static inline sys_pid_t sys_process_getppid(void)
{
    return sysProcessGetPpid();
}

static inline int sys_process_get_number_of_object(uint32_t object, size_t *nump)
{
    return sysProcessGetNumberOfObject(object, nump);
}

/* Ids of the process's objects of one class (SYS_*_OBJECT) into buff[size];
 * *set_size is how many were written. */
LV2_SYSCALL sys_process_get_id(uint32_t object, uint32_t *buff, size_t size, size_t *set_size)
{
    lv2syscall4(SYSCALL_PROCESS_GET_ID, (u32)object, (u64)(uintptr_t)buff,
                (u64)size, (u64)(uintptr_t)set_size);
    return_to_user_prog(s32);
}

static inline int sys_process_is_spu_lock_line_reservation_address(sys_addr_t addr, uint64_t flags)
{
    return sysProcessIsSpuLockLinkReservation(addr, flags);
}

/* Whether p points into the calling thread's stack (system library). */
int sys_process_is_stack(const void *p);

/* ---- internal / privileged LV2 process syscalls -------------------- */

/*
 * sys_process_wait_for_child (LV2 syscall 2, ROOT privilege).
 * Suspends the calling process until child process `pid` terminates or
 * changes state, optionally storing its status in `*status`.
 * Return codes: CELL_OK (0) on success, or LV2 error (EPERM / ESRCH / ENOSYS).
 * Sources: PSL1GHT <lv2/syscalls.h> (SYSCALL_PROCESS_WAIT_FOR_CHILD = 2);
 * RPCS3 Emu/Cell/lv2/sys_process.h (u32 pid, vm::ptr<u32> status, u64 unk).
 */
LV2_SYSCALL sys_process_wait_for_child(sys_pid_t pid, uint32_t *status,
                                       uint64_t flags)
{
    lv2syscall3(SYSCALL_PROCESS_WAIT_FOR_CHILD,
                (u64)pid, (u64)(uintptr_t)status, flags);
    return_to_user_prog(s32);
}

/*
 * sys_process_get_status (LV2 syscall 4, DBG privilege).
 * Queries lifecycle status for a target process.  Public sources do not
 * publish a full typed parameter list (RPCS3 models one raw u64 argument),
 * so this wrapper uses the conservative raw uint64_t form.
 * Return codes: status/CELL_OK or LV2 error (EPERM / ESRCH / ENOSYS).
 * Sources: PSL1GHT <lv2/syscalls.h> (SYSCALL_PROCESS_GET_STATUS = 4);
 * RPCS3 Emu/Cell/lv2/sys_process.h (u64 unk).
 */
LV2_SYSCALL sys_process_get_status(uint64_t arg)
{
    lv2syscall1(SYSCALL_PROCESS_GET_STATUS, arg);
    return_to_user_prog(s32);
}

/*
 * sys_process_detach_child (LV2 syscall 5, DBG privilege).
 * Detaches a child process from its parent so the parent no longer reaps it.
 * Public sources do not publish typed parameters (RPCS3 models one raw u64
 * argument), so this wrapper uses the conservative raw uint64_t form.
 * Return codes: CELL_OK (0) or LV2 error (EPERM / ESRCH / ENOSYS).
 * Sources: PSL1GHT <lv2/syscalls.h> (SYSCALL_PROCESS_DETACH_CHILD = 5);
 * RPCS3 Emu/Cell/lv2/sys_process.h (u64 unk).
 */
LV2_SYSCALL sys_process_detach_child(uint64_t arg)
{
    lv2syscall1(SYSCALL_PROCESS_DETACH_CHILD, arg);
    return_to_user_prog(s32);
}

/*
 * sys_process_kill (LV2 syscall 19).
 * Requests forced termination of target process `pid`.
 * Return codes: CELL_OK (0) or LV2 error (EPERM / ESRCH / ENOSYS).
 * Sources: PSL1GHT <lv2/syscalls.h> (SYSCALL_PROCESS_KILL = 19);
 * RPCS3 Emu/Cell/lv2/sys_process.h (u32 pid).
 */
LV2_SYSCALL sys_process_kill(sys_pid_t pid)
{
    lv2syscall1(SYSCALL_PROCESS_KILL, (u64)pid);
    return_to_user_prog(s32);
}

/*
 * sys_process_wait_for_child2 (LV2 syscall 23, DBG privilege).
 * Extended child-process wait variant taking six register arguments.
 * Public sources do not publish typed parameters (RPCS3 models six raw u64
 * arguments), so this wrapper uses the conservative raw uint64_t form.
 * Return codes: CELL_OK (0) or LV2 error (EPERM / ESRCH / ENOSYS).
 * Sources: PSL1GHT <lv2/syscalls.h> (SYSCALL_PROCESS_WAIT_FOR_CHILD2 = 23);
 * RPCS3 Emu/Cell/lv2/sys_process.h (six u64 args).
 */
LV2_SYSCALL sys_process_wait_for_child2(uint64_t a1, uint64_t a2, uint64_t a3,
                                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYSCALL_PROCESS_WAIT_FOR_CHILD2, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * sys_process_get_sdk_version (LV2 syscall 25).
 * Reads the SDK version recorded in the `.sys_proc_param` header of process
 * `pid` and stores it into `*version`.
 * Return codes: CELL_OK (0), ESRCH (invalid pid), EFAULT (invalid pointer),
 * or EPERM.
 * Sources: PSL1GHT <lv2/syscalls.h> (SYSCALL_PROCESS_GET_SDK_VERSION = 25);
 * RPCS3 Emu/Cell/lv2/sys_process.h (u32 pid, vm::ptr<s32> version).
 */
LV2_SYSCALL sys_process_get_sdk_version(sys_pid_t pid, int32_t *version)
{
    lv2syscall2(SYSCALL_PROCESS_GET_SDK_VERSION,
                (u64)pid, (u64)(uintptr_t)version);
    return_to_user_prog(s32);
}

/* ---- exit / spawn -------------------------------------------------- */
/* Replace the current process with a new one loaded from `path`,
 * passing `argv` and `envp` through and seeding an optional data
 * buffer (a user-space address — sys_addr_t — not a native pointer)
 * for the target.  Mirrors the sys_process_exitspawn2 LV2 syscall;
 * `priority` and `flags` are forwarded verbatim. */
static inline void exitspawn(const char *path,
                             const char *argv[],
                             const char *envp[],
                             sys_addr_t data, size_t size,
                             int priority, u64 flags)
{
    sysProcessExitSpawn2(path, argv, envp,
                         (void *)(uintptr_t)data, size,
                         priority, flags);
}

/* sys_process_exit — Cell OS snake_case spelling for the
 * sysProcessExit syscall already declared via <lv2/process.h>. */
static inline __attribute__((noreturn)) void sys_process_exit(int status)
{
    sysProcessExit(status);
    __builtin_unreachable();
}

#ifdef __cplusplus
}
#endif

/* Process parameter limits and versions, and other process constants. */
#define SYS_PROCESS_PARAM_SECTION_NAME               ".sys_proc_param"
#define SYS_PROCESS_PARAM_INVALID_PRIO               -32768
#define SYS_PROCESS_PARAM_INVALID_STACK_SIZE         0xffffffffUL
#define SYS_PROCESS_PARAM_STACK_SIZE_MIN             0x1000
#define SYS_PROCESS_PARAM_STACK_SIZE_MAX             0x100000
#define SYS_PROCESS_PARAM_VERSION_INVALID            0xffffffff
#define SYS_PROCESS_PARAM_VERSION_1                  0x00000001
#define SYS_PROCESS_PARAM_VERSION_084_0              0x00008400
#define SYS_PROCESS_PARAM_VERSION_090_0              0x00009000
#define SYS_PROCESS_PARAM_VERSION_330_0              0x00330000
#define SYS_PROCESS_PARAM_MAGIC                      0x13bcc5f6
#define SYS_PROCESS_PARAM_MALLOC_PAGE_SIZE_NONE      0x00000000
#define SYS_PROCESS_PARAM_MALLOC_PAGE_SIZE_64K       0x00010000
#define SYS_PROCESS_PARAM_MALLOC_PAGE_SIZE_1M        0x00100000
#define SYS_PROCESS_PARAM_PPC_SEG_DEFAULT            0x00000000
#define SYS_PROCESS_PARAM_PPC_SEG_OVLM               0x00000001
#define SYS_PROCESS_PARAM_PPC_SEG_FIXEDADDR_PRX      0x00000002
#define SYS_PROCESS_PARAM_SDK_VERSION_UNKNOWN        0xffffffff
#define SYS_MEM_OBJECT                               (0x08UL)
#define SYS_MUTEX_OBJECT                             (0x85UL)
#define SYS_COND_OBJECT                              (0x86UL)
#define SYS_RWLOCK_OBJECT                            (0x88UL)
#define SYS_INTR_TAG_OBJECT                          (0x0AUL)
#define SYS_INTR_SERVICE_HANDLE_OBJECT               (0x0BUL)
#define SYS_EVENT_QUEUE_OBJECT                       (0x8DUL)
#define SYS_EVENT_PORT_OBJECT                        (0x0EUL)
#define SYS_TRACE_OBJECT                             (0x21UL)
#define SYS_SPUIMAGE_OBJECT                          (0x22UL)
#define SYS_PRX_OBJECT                               (0x23UL)
#define SYS_SPUPORT_OBJECT                           (0x24UL)
#define SYS_LWMUTEX_OBJECT                           (0x95UL)
#define SYS_TIMER_OBJECT                             (0x11UL)
#define SYS_SEMAPHORE_OBJECT                         (0x96UL)
#define SYS_FS_FD_OBJECT                             (0x73UL)
#define SYS_LWCOND_OBJECT                            (0x97UL)
#define SYS_EVENT_FLAG_OBJECT                        (0x98UL)
#define SYS_PROCESS_PARAM_SECTION                    __attribute__((aligned(8), section(SYS_PROCESS_PARAM_SECTION_NAME), unused))
#define _PPU_PRIVATE_DATA_                           __attribute__((section (".ppu_data")))
#define _PPU_PRIVATE_CONST_                          __attribute__((section (".ppu_rodata")))
#define _RSX_IMAGE_                                  __attribute__((section (".rsx_image")))

#endif  /* PS3TC_SYS_PROCESS_H */
