/* libmstream: the lock of the system (see ms_lock.h).
 *
 * A mutex that lends its priority: a thread of low priority inside a call of ours must not be
 * kept from finishing by one in between, while the thread of cellMSSystemSignalSPU waits. */
#include <sys/synchronization.h>
#include <sys/timer.h>
#include "ms_lock.h"

static sys_mutex_t mutex;
static int made;

int ms_lock_make(void)
{
	if (made) return 0;
	sys_mutex_attribute_t a;
	sys_mutex_attribute_initialize(a);
	a.attr_protocol = SYS_SYNC_PRIORITY_INHERIT;
	a.attr_recursive = SYS_SYNC_RECURSIVE;
	if (sys_mutex_create(&mutex, &a) != 0) return -1;
	made = 1;
	return 0;
}

void ms_lock_end(void)
{
	if (made && sys_mutex_destroy(mutex) == 0) made = 0;
}

void ms_lock(void) { if (made) (void)sys_mutex_lock(mutex, 0); }
void ms_unlock(void) { if (made) (void)sys_mutex_unlock(mutex); }

/* It sleeps: a yield would let only threads of the same priority run, and the one that we wait for may have a lower one. */
void ms_lock_when_free(const volatile int32_t *busy)
{
	for (ms_lock(); *busy; ms_lock()) {
		ms_unlock();
		sys_timer_usleep(100);
	}
}
