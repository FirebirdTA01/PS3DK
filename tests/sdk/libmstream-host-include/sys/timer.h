#pragma once
#include <unistd.h>
/* how often somebody has slept: a test can wait until another thread is really waiting */
__attribute__((weak)) int host_sleeps;
#define sys_timer_usleep(us) (__atomic_add_fetch(&host_sleeps, 1, __ATOMIC_RELEASE), (void)usleep(us))
