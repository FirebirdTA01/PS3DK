/*
 * PS3 Custom Toolchain - sys/gpio.h
 *
 * General-purpose I/O on development hardware: the front-panel LEDs and the
 * DIP switches (LV2 syscalls 630 and 631).  Only the low four bits of each
 * device are available to applications.  On a retail console the calls
 * return an error.
 */

#ifndef PS3TC_SYS_GPIO_H
#define PS3TC_SYS_GPIO_H

#include <stdint.h>
#include <cell/error.h>     /* CELL_OK, as the system header provides */
#include <ppu-types.h>
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SYS_GPIO_SET 630
#define SYS_GPIO_GET 631

#define SYS_GPIO_UNKNOWN_DEVICE_ID              0x0000000000000000ULL
#define SYS_GPIO_LED_DEVICE_ID                  0x0000000000000001ULL
#define SYS_GPIO_DIP_SWITCH_DEVICE_ID           0x0000000000000002ULL
#define SYS_GPIO_LED_USER_AVAILABLE_BITS        0x000000000000000FULL
#define SYS_GPIO_DIP_SWITCH_USER_AVAILABLE_BITS 0x000000000000000FULL

/* Set the bits of `value` selected by `mask` on device `device_id`. */
LV2_SYSCALL sys_gpio_set(uint64_t device_id, uint64_t mask, uint64_t value)
{
    lv2syscall3(SYS_GPIO_SET, device_id, mask, value);
    return_to_user_prog(s32);
}

/* Read device `device_id` into *value. */
LV2_SYSCALL sys_gpio_get(uint64_t device_id, uint64_t *value)
{
    lv2syscall2(SYS_GPIO_GET, device_id, (u64)(uintptr_t)value);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_GPIO_H */
