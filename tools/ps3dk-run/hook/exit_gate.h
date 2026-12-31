/* One caller reports the exit. Other threads may leave only when the
 * system quit or a failed relaunch has handed exit back to the system. */
#ifndef PS3DK_RUN_EXIT_GATE_H
#define PS3DK_RUN_EXIT_GATE_H

#include <unistd.h>

enum { PRN_INACTIVE, PRN_ACTIVE, PRN_EXITING };

static inline void prn_exit_once(int *state, int status, void (*finish)(int))
{
    int expected = PRN_ACTIVE;
    if (__atomic_compare_exchange_n(state, &expected, PRN_EXITING, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        finish(status);
        __atomic_store_n(state, PRN_INACTIVE, __ATOMIC_RELEASE);
    } else {
        while (expected == PRN_EXITING) {
            usleep(10000);
            expected = __atomic_load_n(state, __ATOMIC_ACQUIRE);
        }
    }
}

#endif
