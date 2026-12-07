/*
 * PS3 Custom Toolchain - sys/overlay.h
 *
 * Overlay modules: code a process loads into, and unloads from, a reserved
 * part of its own address space (LV2 syscalls 450-456).  An overlay module
 * names itself with SYS_OVERLAY_PARAM() in a .sys_proc_param record.
 *
 * The module-information records are written by the kernel, which uses
 * 32-bit pointers and sizes; their pointer members are 32-bit PRX pointers
 * and their size members uint32_t, so the layouts are the same in both PPU
 * data models (tests/sdk/sys-overlay-test.sh).  sys_overlay_get_module_list
 * takes a size_t count as the platform API does and converts it.
 */

#ifndef PS3TC_SYS_OVERLAY_H
#define PS3TC_SYS_OVERLAY_H

#include <stddef.h>
#include <stdint.h>
#include <ppu-types.h>
#include <sys/lv2_syscall.h>
#include <sys/process.h>            /* SYS_PROCESS_PARAM_SECTION */
#include <sys/sys_types.h>          /* off64_t */
#include <sdk_version.h>            /* CELL_SDK_VERSION */
#include <cell/fs/cell_fs_file_api.h> /* CELL_FS_MAX_FS_PATH_LENGTH */

#ifdef __cplusplus
extern "C" {
#endif

/* Syscall numbers. */
#define SYS_OVERLAY_LOAD_MODULE        450
#define SYS_OVERLAY_UNLOAD_MODULE      451
#define SYS_OVERLAY_GET_MODULE_LIST    452
#define SYS_OVERLAY_GET_MODULE_INFO    453
#define SYS_OVERLAY_LOAD_MODULE_BY_FD  454
#define SYS_OVERLAY_GET_MODULE_INFO2   455
#define SYS_OVERLAY_GET_SDK_VERSION    456

#define SYS_OVERLAY_ID_INVALID                 0xffffffffU
#define SYS_OVERLAY_SEGMENT_INFO_INDEX_INVALID 0xffffffffU
#define SYS_OVERLAY_MAX_NUM_OF_SEGMENTS_IN_OVLM 4
#define SYS_OVERLAY_MODULE_FILENAME_SIZE       CELL_FS_MAX_FS_PATH_LENGTH
#define SYS_OVERLAY_MODULE_NAME_SIZE           0x50U

/* The .sys_proc_param record an overlay module carries. */
#define SYS_OVERLAY_PARAM_MAGIC                0x4f564c4dU   /* "OVLM" */
#define SYS_OVERLAY_PARAM_VERSION_170_0        0x00017000U
#define SYS_OVERLAY_PARAM_VERSION_INVALID      0xffffffffU
#define SYS_OVERLAY_PARAM_SDK_VERSION          CELL_SDK_VERSION

typedef uint32_t sys_overlay_t;
typedef char sys_overlay_module_filename_t[SYS_OVERLAY_MODULE_FILENAME_SIZE];
typedef char sys_overlay_module_name_t[SYS_OVERLAY_MODULE_NAME_SIZE];

/* One loaded segment of an overlay module. */
typedef struct sys_overlay_segment_info {
    uint32_t base;
    uint32_t memsz;
    uint32_t index;
    uint32_t reserved;
} sys_overlay_segment_info_t;

/* sys_overlay_get_module_info: set `size` to sizeof the record and point
 * filename/segments at caller buffers of filename_size bytes and
 * segments_num entries before the call. */
typedef struct sys_overlay_module_info {
    uint64_t size;
    sys_overlay_module_filename_t *filename ATTRIBUTE_PRXPTR;
    uint32_t filename_size;
    uint32_t segments_num;
    sys_overlay_segment_info_t *segments ATTRIBUTE_PRXPTR;
} sys_overlay_module_info_t;

/* sys_overlay_get_module_info2: the same, plus the module's own name. */
typedef struct sys_overlay_module_info2 {
    uint64_t size;
    sys_overlay_module_filename_t *filename ATTRIBUTE_PRXPTR;
    uint32_t filename_size;
    uint32_t segments_num;
    sys_overlay_segment_info_t *segments ATTRIBUTE_PRXPTR;
    sys_overlay_module_name_t *modulename ATTRIBUTE_PRXPTR;
    uint32_t modulename_size;
} sys_overlay_module_info2_t;

typedef struct {
    uint32_t size;
    uint32_t magic;
    uint32_t version;
    uint32_t sdk_version;
    char module_name[SYS_OVERLAY_MODULE_NAME_SIZE];
} sys_overlay_param_t;

/* Place in an overlay module's source to name the module. */
#define SYS_OVERLAY_PARAM(module_name)                                      \
    sys_overlay_param_t __sys_proc_param SYS_PROCESS_PARAM_SECTION = {      \
        sizeof(sys_overlay_param_t), SYS_OVERLAY_PARAM_MAGIC,               \
        SYS_OVERLAY_PARAM_VERSION_170_0, SYS_OVERLAY_PARAM_SDK_VERSION,     \
        #module_name };

/* Load the overlay module at `path`; *ovlmid gets its id and *entry its
 * entry address. */
LV2_SYSCALL sys_overlay_load_module(sys_overlay_t *ovlmid, const char *path,
                                    uint64_t flags, sys_addr_t *entry)
{
    lv2syscall4(SYS_OVERLAY_LOAD_MODULE, (u64)(uintptr_t)ovlmid,
                (u64)(uintptr_t)path, flags, (u64)(uintptr_t)entry);
    return_to_user_prog(s32);
}

/* The same, from an open file at `offset`. */
LV2_SYSCALL sys_overlay_load_module_by_fd(sys_overlay_t *ovlmid, int fd,
                                          off64_t offset, uint64_t flags,
                                          sys_addr_t *entry)
{
    lv2syscall5(SYS_OVERLAY_LOAD_MODULE_BY_FD, (u64)(uintptr_t)ovlmid,
                (u64)(s64)fd, (u64)offset, flags, (u64)(uintptr_t)entry);
    return_to_user_prog(s32);
}

LV2_SYSCALL sys_overlay_unload_module(sys_overlay_t ovlmid)
{
    lv2syscall1(SYS_OVERLAY_UNLOAD_MODULE, (u64)ovlmid);
    return_to_user_prog(s32);
}

/* Raw form: the kernel writes the module count as 32 bits. */
LV2_SYSCALL __ps3dk_sys_overlay_get_module_list(sys_pid_t pid,
                                                uint32_t ovlmids_num,
                                                sys_overlay_t *ovlmids,
                                                uint32_t *num_of_modules)
{
    lv2syscall4(SYS_OVERLAY_GET_MODULE_LIST, (u64)pid, (u64)ovlmids_num,
                (u64)(uintptr_t)ovlmids, (u64)(uintptr_t)num_of_modules);
    return_to_user_prog(s32);
}

/* Up to ovlmids_num ids of the overlay modules loaded in `pid` go to
 * ovlmids; *num_of_modules gets how many are loaded. */
static inline int sys_overlay_get_module_list(sys_pid_t pid, size_t ovlmids_num,
                                              sys_overlay_t *ovlmids,
                                              size_t *num_of_modules)
{
    /* num_of_modules is output only: the count lands in a 32-bit local and
     * reaches the caller only when the call succeeds, so a failed call
     * leaves the caller's variable untouched. */
    uint32_t n = 0;
    const int ret = __ps3dk_sys_overlay_get_module_list(
        pid, (uint32_t)ovlmids_num, ovlmids, num_of_modules ? &n : (uint32_t *)0);
    if (ret == 0 && num_of_modules)
        *num_of_modules = n;
    return ret;
}

LV2_SYSCALL sys_overlay_get_module_info(sys_pid_t pid, sys_overlay_t ovlmid,
                                        sys_overlay_module_info_t *info)
{
    lv2syscall3(SYS_OVERLAY_GET_MODULE_INFO, (u64)pid, (u64)ovlmid,
                (u64)(uintptr_t)info);
    return_to_user_prog(s32);
}

LV2_SYSCALL sys_overlay_get_module_info2(sys_pid_t pid, sys_overlay_t ovlmid,
                                         sys_overlay_module_info2_t *info)
{
    lv2syscall3(SYS_OVERLAY_GET_MODULE_INFO2, (u64)pid, (u64)ovlmid,
                (u64)(uintptr_t)info);
    return_to_user_prog(s32);
}

/*
 * sys_overlay_get_sdk_version (LV2 syscall 456).
 * Queries the SDK version associated with a loaded overlay module.  Public
 * sources record the syscall number and 2-parameter arity without formal
 * parameter types, so this wrapper uses the conservative raw uint64_t form.
 * Return codes: CELL_OK (0) or LV2 error (ESRCH / EINVAL / EPERM / ENOSYS).
 * Sources: PSL1GHT <lv2/syscalls.h> (SYSCALL_OVERLAY_GET_SDK_VERSION = 456);
 * RPCS3 Emu/Cell/lv2/sys_overlay.h (2 params, stubbed).
 */
LV2_SYSCALL sys_overlay_get_sdk_version(uint64_t arg1, uint64_t arg2)
{
    lv2syscall2(SYS_OVERLAY_GET_SDK_VERSION, arg1, arg2);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_OVERLAY_H */
