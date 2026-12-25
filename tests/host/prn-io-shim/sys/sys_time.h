/* Host test shim for <sys/sys_time.h>: prn_net does not use sys_time on main
 * (it uses select() with PRN_STOP_SLICE_MS slices), but the shim is kept for
 * forward compatibility and symmetry with the branch test. */
#ifndef PRN_SHIM_SYS_TIME_H
#define PRN_SHIM_SYS_TIME_H

#include <stdint.h>
#include <time.h>

static inline long long sys_time_get_system_time(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return -1;
    return (long long)ts.tv_sec * 1000000LL + (long long)ts.tv_nsec / 1000L;
}

#endif