/*
 * lv2-internal-4-test.c - compile-time and syscall-number checks for Batch 4
 * internal LV2 syscalls:
 *   <sys/storage.h>:      syscalls 600-619, 622-623 (22 calls)
 *   <sys/gamepad_ycon.h>: syscall 621 + packet IDs 0-9 (11 functions)
 *   <sys/bdemu.h>:        syscall 699 (1 call)
 *
 * Compiled by lv2-internal-4-test.sh in C (gnu99, c11) and C++ (c++17) for
 * both ILP32 and LP64 with -O2 -Wall -Wextra -Werror.  All 34 call_* functions
 * are disassembled to confirm each wrapper loads the expected syscall number
 * into r11 before `sc`.
 */
#include <sys/storage.h>
#include <sys/gamepad_ycon.h>
#include <sys/bdemu.h>

#if defined(__cplusplus)
#define CHECK(cond, msg) static_assert(cond, msg)
#else
#define CHECK(cond, msg) _Static_assert(cond, msg)
#endif

CHECK(SYS_STORAGE_OPEN == 600 &&
      SYS_STORAGE_CLOSE == 601 &&
      SYS_STORAGE_READ == 602 &&
      SYS_STORAGE_WRITE == 603 &&
      SYS_STORAGE_SEND_DEVICE_COMMAND == 604 &&
      SYS_STORAGE_ASYNC_CONFIGURE == 605 &&
      SYS_STORAGE_ASYNC_READ == 606 &&
      SYS_STORAGE_ASYNC_WRITE == 607 &&
      SYS_STORAGE_ASYNC_CANCEL == 608 &&
      SYS_STORAGE_GET_DEVICE_INFO == 609 &&
      SYS_STORAGE_GET_DEVICE_CONFIG == 610 &&
      SYS_STORAGE_REPORT_DEVICES == 611 &&
      SYS_STORAGE_CONFIGURE_MEDIUM_EVENT == 612 &&
      SYS_STORAGE_SET_MEDIUM_POLLING_INTERVAL == 613 &&
      SYS_STORAGE_CREATE_REGION == 614 &&
      SYS_STORAGE_DELETE_REGION == 615 &&
      SYS_STORAGE_EXECUTE_DEVICE_COMMAND == 616 &&
      SYS_STORAGE_GET_REGION_ACL == 617 &&
      SYS_STORAGE_SET_REGION_ACL == 618 &&
      SYS_STORAGE_ASYNC_SEND_DEVICE_COMMAND == 619 &&
      SYS_STORAGE_GET_REGION_OFFSET == 622 &&
      SYS_STORAGE_SET_EMULATED_SPEED == 623,
      "storage syscall numbers");

CHECK(SYS_GAMEPAD_YCON_IF == 621 &&
      SYS_GAMEPAD_YCON_PKT_INITIALIZE == 0U &&
      SYS_GAMEPAD_YCON_PKT_FINALIZE == 1U &&
      SYS_GAMEPAD_YCON_PKT_HAS_INPUT_OWNERSHIP == 2U &&
      SYS_GAMEPAD_YCON_PKT_ENUMERATE_DEVICE == 3U &&
      SYS_GAMEPAD_YCON_PKT_GET_DEVICE_INFO == 4U &&
      SYS_GAMEPAD_YCON_PKT_READ_RAW_REPORT == 5U &&
      SYS_GAMEPAD_YCON_PKT_WRITE_RAW_REPORT == 6U &&
      SYS_GAMEPAD_YCON_PKT_GET_FEATURE == 7U &&
      SYS_GAMEPAD_YCON_PKT_SET_FEATURE == 8U &&
      SYS_GAMEPAD_YCON_PKT_IS_GEM == 9U,
      "gamepad ycon syscall and packet numbers");

CHECK(SYS_BDEMU_SEND_COMMAND == 699, "bdemu syscall number");

#ifdef __cplusplus
extern "C" {
#endif

int call_storage_open(uint64_t dev, uint64_t mode, uint32_t *fd, uint64_t flags)
{
    return sys_storage_open(dev, mode, fd, flags);
}

int call_storage_close(uint32_t fd)
{
    return sys_storage_close(fd);
}

int call_storage_read(uint32_t fd, uint32_t mode, uint32_t s, uint32_t n,
                      void *buf, uint32_t *rd, uint64_t fl)
{
    return sys_storage_read(fd, mode, s, n, buf, rd, fl);
}

int call_storage_write(uint32_t fd, uint32_t mode, uint32_t s, uint32_t n,
                       const void *buf, uint32_t *wr, uint64_t fl)
{
    return sys_storage_write(fd, mode, s, n, buf, wr, fl);
}

int call_storage_send_device_command(uint32_t h, uint64_t cmd, void *in,
                                     uint64_t inlen, void *out, uint64_t outlen)
{
    return sys_storage_send_device_command(h, cmd, in, inlen, out, outlen);
}

int call_storage_async_configure(uint32_t fd, uint32_t iob, uint32_t eq, uint32_t fl)
{
    return sys_storage_async_configure(fd, iob, eq, fl);
}

int call_storage_async_read(uint64_t a1, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_async_read(a1, a2, a3, a4, a5, a6);
}

int call_storage_async_write(uint64_t a1, uint64_t a2, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_async_write(a1, a2, a3, a4, a5, a6);
}

int call_storage_async_cancel(uint64_t a1, uint64_t a2, uint64_t a3,
                              uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_async_cancel(a1, a2, a3, a4, a5, a6);
}

int call_storage_get_device_info(uint64_t dev, void *buf)
{
    return sys_storage_get_device_info(dev, buf);
}

int call_storage_get_device_config(uint32_t *st, uint32_t *dv)
{
    return sys_storage_get_device_config(st, dv);
}

int call_storage_report_devices(uint32_t st, uint32_t start, uint32_t dv,
                                uint64_t *ids)
{
    return sys_storage_report_devices(st, start, dv, ids);
}

int call_storage_configure_medium_event(uint32_t fd, uint32_t eq, uint32_t fl)
{
    return sys_storage_configure_medium_event(fd, eq, fl);
}

int call_storage_set_medium_polling_interval(uint64_t a1, uint64_t a2,
                                             uint64_t a3, uint64_t a4,
                                             uint64_t a5, uint64_t a6)
{
    return sys_storage_set_medium_polling_interval(a1, a2, a3, a4, a5, a6);
}

int call_storage_create_region(uint64_t a1, uint64_t a2, uint64_t a3,
                               uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_create_region(a1, a2, a3, a4, a5, a6);
}

int call_storage_delete_region(uint64_t a1, uint64_t a2, uint64_t a3,
                               uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_delete_region(a1, a2, a3, a4, a5, a6);
}

int call_storage_execute_device_command(uint32_t fd, uint64_t cmd, void *cb,
                                        uint64_t cs, void *db, uint64_t ds,
                                        uint32_t *st)
{
    return sys_storage_execute_device_command(fd, cmd, cb, cs, db, ds, st);
}

int call_storage_get_region_acl(uint64_t a1, uint64_t a2, uint64_t a3,
                                uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_get_region_acl(a1, a2, a3, a4, a5, a6);
}

int call_storage_set_region_acl(uint64_t a1, uint64_t a2, uint64_t a3,
                                uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_set_region_acl(a1, a2, a3, a4, a5, a6);
}

int call_storage_async_send_device_command(uint32_t h, uint64_t cmd, void *in,
                                           uint64_t il, void *out, uint64_t ol,
                                           uint64_t tag)
{
    return sys_storage_async_send_device_command(h, cmd, in, il, out, ol, tag);
}

int call_storage_get_region_offset(uint64_t a1, uint64_t a2, uint64_t a3,
                                   uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_get_region_offset(a1, a2, a3, a4, a5, a6);
}

int call_storage_set_emulated_speed(uint64_t a1, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_storage_set_emulated_speed(a1, a2, a3, a4, a5, a6);
}

int call_ycon_if(uint8_t pkt, uint8_t *in, uint8_t *out)
{
    return sys_gamepad_ycon_if(pkt, in, out);
}

int call_ycon_initialize(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_initialize(in, out);
}

int call_ycon_finalize(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_finalize(in, out);
}

int call_ycon_has_input_ownership(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_has_input_ownership(in, out);
}

int call_ycon_enumerate_device(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_enumerate_device(in, out);
}

int call_ycon_get_device_info(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_get_device_info(in, out);
}

int call_ycon_read_raw_report(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_read_raw_report(in, out);
}

int call_ycon_write_raw_report(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_write_raw_report(in, out);
}

int call_ycon_get_feature(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_get_feature(in, out);
}

int call_ycon_set_feature(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_set_feature(in, out);
}

int call_ycon_is_gem(uint8_t *in, uint8_t *out)
{
    return _sys_gamepad_ycon_is_gem(in, out);
}

int call_bdemu_send_command(uint64_t cmd, uint64_t a2, uint64_t a3,
                            void *buf, uint64_t len)
{
    return sys_bdemu_send_command(cmd, a2, a3, buf, len);
}

#ifdef __cplusplus
}
#endif
