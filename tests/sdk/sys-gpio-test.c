/*
 * sys-gpio-test.c - <sys/gpio.h>: the device ids and user-bit masks, and the
 * two wrappers.  Compiled by sys-gpio-test.sh: the asserts are compile-time
 * checks; call_set and call_get are disassembled to find their syscall
 * numbers (630 and 631).
 */
#include <sys/gpio.h>

#if defined(__cplusplus)
#define CHECK(cond, msg) static_assert(cond, msg)
#else
#define CHECK(cond, msg) _Static_assert(cond, msg)
#endif

CHECK(SYS_GPIO_SET == 630 && SYS_GPIO_GET == 631, "syscall numbers");
CHECK(SYS_GPIO_UNKNOWN_DEVICE_ID == 0 && SYS_GPIO_LED_DEVICE_ID == 1 &&
      SYS_GPIO_DIP_SWITCH_DEVICE_ID == 2, "device ids");
CHECK(SYS_GPIO_LED_USER_AVAILABLE_BITS == 0xf &&
      SYS_GPIO_DIP_SWITCH_USER_AVAILABLE_BITS == 0xf, "user bits");
CHECK(sizeof(SYS_GPIO_LED_DEVICE_ID) == 8, "device ids are 64-bit");

#ifdef __cplusplus
extern "C" {
#endif
int call_set(uint64_t v)
{
    return sys_gpio_set(SYS_GPIO_LED_DEVICE_ID, SYS_GPIO_LED_USER_AVAILABLE_BITS, v);
}
int call_get(uint64_t *v)
{
    return sys_gpio_get(SYS_GPIO_DIP_SWITCH_DEVICE_ID, v);
}
#ifdef __cplusplus
}
#endif
