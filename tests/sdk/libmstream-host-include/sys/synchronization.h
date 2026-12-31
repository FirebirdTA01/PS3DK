/* Host-only stand-in for <sys/synchronization.h>: the mutex calls of sdk/libmstream/ms_lock.c over
 * pthread.  The attributes have to be the ones that the lock is meant to have. */
#ifndef LIBMSTREAM_HOST_SYNCHRONIZATION_H
#define LIBMSTREAM_HOST_SYNCHRONIZATION_H
#ifndef _GNU_SOURCE
#define _GNU_SOURCE   /* the recursive mutex, also with -std=c11 */
#endif
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
enum { SYS_SYNC_PRIORITY = 2, SYS_SYNC_PRIORITY_INHERIT = 3, SYS_SYNC_RECURSIVE = 0x10, SYS_SYNC_NOT_RECURSIVE = 0x20 };
/* for the tests: how often this thread has the lock now, and how often it was taken at all */
__attribute__((weak)) __thread int host_lock_depth;
__attribute__((weak)) __thread long host_lock_taken;
typedef pthread_mutex_t *sys_mutex_t;
typedef struct { uint32_t attr_protocol, attr_recursive; } sys_mutex_attribute_t;
#define sys_mutex_attribute_initialize(a) ((a).attr_protocol = SYS_SYNC_PRIORITY, (a).attr_recursive = SYS_SYNC_NOT_RECURSIVE)
static inline int sys_mutex_create(sys_mutex_t *m, const sys_mutex_attribute_t *a)
{
	if (a->attr_protocol != SYS_SYNC_PRIORITY_INHERIT || a->attr_recursive != SYS_SYNC_RECURSIVE || getenv("MSTREAM_NO_MUTEX")) return -1;
	pthread_mutexattr_t k; pthread_mutexattr_init(&k); pthread_mutexattr_settype(&k, PTHREAD_MUTEX_RECURSIVE);
	*m = malloc(sizeof **m); return *m && pthread_mutex_init(*m, &k) == 0 ? 0 : -1;
}
static inline int sys_mutex_destroy(sys_mutex_t m) { if (pthread_mutex_destroy(m) != 0) return -1; free(m); return 0; }
static inline int sys_mutex_lock(sys_mutex_t m, uint64_t wait) { (void)wait; const int rc = pthread_mutex_lock(m); host_lock_depth++; host_lock_taken++; return rc; }
static inline int sys_mutex_unlock(sys_mutex_t m) { host_lock_depth--; return pthread_mutex_unlock(m); }
#endif
