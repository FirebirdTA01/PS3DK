/* libmstream: the one lock of the system.  Every call that reads or changes the system holds it,
 * and so does cellMSSystemSignalSPU while it plans a batch.  It is free while the SPU works, while
 * a call waits for the audio port and while the application's callbacks run.
 *
 * What kind of lock it is, only ms_lock.c knows. */
#ifndef MS_LOCK_H
#define MS_LOCK_H
#include <stdint.h>
#include "ms_names.h"

/* Made before the worker starts, gone after it has ended.  Returns 0, or -1 when there is none to be had.
 * Making it twice is fine.  While there is none, taking it does nothing. */
int ms_lock_make(void);
void ms_lock_end(void);

void ms_lock(void);     /* the same thread may take it again */
void ms_unlock(void);

/* Takes it when *busy is 0, and lets go of it while waiting for that. */
void ms_lock_when_free(const volatile int32_t *busy);

static inline void ms_unlock_scope(const int *held) { (void)held; ms_unlock(); }
/* Holds the lock until the function is left, on whatever way. */
#define MS_LOCKED() __attribute__((cleanup(ms_unlock_scope), unused)) const int ms_held = (ms_lock(), 1)
#define MS_LOCKED_WHEN_FREE(busy) __attribute__((cleanup(ms_unlock_scope), unused)) const int ms_held = (ms_lock_when_free(busy), 1)

#endif
