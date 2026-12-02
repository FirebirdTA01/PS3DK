/*
 * sys-overlay-test.c - <sys/overlay.h>: the module-information records the
 * kernel writes must have the system layout in both PPU data models (32-bit
 * pointers and sizes), and each wrapper must issue its syscall.
 *
 * Compiled by sys-overlay-test.sh: the asserts are compile-time checks; the
 * call_* functions are disassembled to find each syscall number.
 */
#include <stddef.h>
#include <sys/overlay.h>

#if defined(__cplusplus)
#define LAYOUT_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define LAYOUT_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define SIZE(T, n)   LAYOUT_ASSERT(sizeof(T) == (n), #T " size")
#define AT(T, f, n)  LAYOUT_ASSERT(offsetof(T, f) == (n), #T "." #f " offset")
#define W(T, f, n)   LAYOUT_ASSERT(sizeof(((T *)0)->f) == (n), #T "." #f " width")

SIZE(sys_overlay_segment_info_t, 16);
AT(sys_overlay_segment_info_t, base, 0);
AT(sys_overlay_segment_info_t, memsz, 4);
AT(sys_overlay_segment_info_t, index, 8);
AT(sys_overlay_segment_info_t, reserved, 12);

SIZE(sys_overlay_module_info_t, 24);
AT(sys_overlay_module_info_t, size, 0);
AT(sys_overlay_module_info_t, filename, 8);
AT(sys_overlay_module_info_t, filename_size, 12);
AT(sys_overlay_module_info_t, segments_num, 16);
AT(sys_overlay_module_info_t, segments, 20);
W(sys_overlay_module_info_t, filename, 4);
W(sys_overlay_module_info_t, segments_num, 4);
W(sys_overlay_module_info_t, segments, 4);

SIZE(sys_overlay_module_info2_t, 32);
AT(sys_overlay_module_info2_t, filename, 8);
AT(sys_overlay_module_info2_t, filename_size, 12);
AT(sys_overlay_module_info2_t, segments_num, 16);
AT(sys_overlay_module_info2_t, segments, 20);
AT(sys_overlay_module_info2_t, modulename, 24);
AT(sys_overlay_module_info2_t, modulename_size, 28);
W(sys_overlay_module_info2_t, modulename, 4);
W(sys_overlay_module_info2_t, modulename_size, 4);

SIZE(sys_overlay_param_t, 96);
AT(sys_overlay_param_t, magic, 4);
AT(sys_overlay_param_t, version, 8);
AT(sys_overlay_param_t, sdk_version, 12);
AT(sys_overlay_param_t, module_name, 16);

LAYOUT_ASSERT(sizeof(sys_overlay_module_filename_t) == 1024, "filename buffer");
LAYOUT_ASSERT(sizeof(sys_overlay_module_name_t) == 0x50, "module name buffer");
LAYOUT_ASSERT(SYS_OVERLAY_PARAM_MAGIC == 0x4f564c4dU, "param magic");

#ifdef __cplusplus
extern "C" {
#endif
int call_load(sys_overlay_t *id, sys_addr_t *e) { return sys_overlay_load_module(id, "/dev_hdd0/x", 0, e); }
int call_unload(sys_overlay_t id) { return sys_overlay_unload_module(id); }
int call_list(size_t *n, sys_overlay_t *ids) { return sys_overlay_get_module_list(1, 4, ids, n); }
/* The ordinary caller: the count is an uninitialised output variable, read
 * only after success.  Must compile under -O2 -Wall -Wextra -Werror. */
int call_list_fresh(sys_overlay_t *ids)
{
    size_t count;
    const int ret = sys_overlay_get_module_list(1, 4, ids, &count);
    return ret != 0 ? ret : (int)count;
}
int call_info(sys_overlay_module_info_t *i) { return sys_overlay_get_module_info(1, 2, i); }
int call_load_fd(sys_overlay_t *id, sys_addr_t *e) { return sys_overlay_load_module_by_fd(id, 3, 0, 0, e); }
int call_info2(sys_overlay_module_info2_t *i) { return sys_overlay_get_module_info2(1, 2, i); }
#ifdef __cplusplus
}
#endif
