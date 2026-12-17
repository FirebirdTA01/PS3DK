/* SPDX-License-Identifier: BSD-2-Clause
 * The reserved names of librt's POSIX threads.
 *
 * PSL1GHT has no pthreads, so a program may bring a small set of its own:
 * a pthread_mutex_lock over its own pthread_mutex_t, say.  Code of this SDK
 * that used the public name would then reach the program's function with
 * librt's object.  So librt defines each function as __ps3_NAME, with the
 * public NAME as a weak alias that gives way to the program's, and SDK
 * libraries include this header ahead of <pthread.h>, which makes their
 * types, prototypes and calls librt's own.  On a host it changes nothing.
 *
 * tests/sdk/librt-pthread-names-test.sh checks both sides.
 */
#ifndef PS3_LIBRT_PTHREAD_NAMES_H
#define PS3_LIBRT_PTHREAD_NAMES_H

#ifdef __PPU__
#define pthread_mutex_init            __ps3_pthread_mutex_init
#define pthread_mutex_destroy         __ps3_pthread_mutex_destroy
#define pthread_mutex_lock            __ps3_pthread_mutex_lock
#define pthread_mutex_trylock         __ps3_pthread_mutex_trylock
#define pthread_mutex_unlock          __ps3_pthread_mutex_unlock
#define pthread_mutex_timedlock       __ps3_pthread_mutex_timedlock
#define pthread_mutex_clocklock       __ps3_pthread_mutex_clocklock
#define pthread_mutexattr_init        __ps3_pthread_mutexattr_init
#define pthread_mutexattr_destroy     __ps3_pthread_mutexattr_destroy
#define pthread_mutexattr_settype     __ps3_pthread_mutexattr_settype
#define pthread_mutexattr_gettype     __ps3_pthread_mutexattr_gettype
#define pthread_mutexattr_setpshared  __ps3_pthread_mutexattr_setpshared
#define pthread_mutexattr_getpshared  __ps3_pthread_mutexattr_getpshared
#define pthread_cond_init             __ps3_pthread_cond_init
#define pthread_cond_destroy          __ps3_pthread_cond_destroy
#define pthread_cond_wait             __ps3_pthread_cond_wait
#define pthread_cond_timedwait        __ps3_pthread_cond_timedwait
#define pthread_cond_clockwait        __ps3_pthread_cond_clockwait
#define pthread_cond_signal           __ps3_pthread_cond_signal
#define pthread_cond_broadcast        __ps3_pthread_cond_broadcast
#define pthread_condattr_init         __ps3_pthread_condattr_init
#define pthread_condattr_destroy      __ps3_pthread_condattr_destroy
#define pthread_condattr_setclock     __ps3_pthread_condattr_setclock
#define pthread_condattr_getclock     __ps3_pthread_condattr_getclock
#define pthread_condattr_setpshared   __ps3_pthread_condattr_setpshared
#define pthread_condattr_getpshared   __ps3_pthread_condattr_getpshared
#define pthread_rwlock_init           __ps3_pthread_rwlock_init
#define pthread_rwlock_destroy        __ps3_pthread_rwlock_destroy
#define pthread_rwlock_rdlock         __ps3_pthread_rwlock_rdlock
#define pthread_rwlock_tryrdlock      __ps3_pthread_rwlock_tryrdlock
#define pthread_rwlock_timedrdlock    __ps3_pthread_rwlock_timedrdlock
#define pthread_rwlock_wrlock         __ps3_pthread_rwlock_wrlock
#define pthread_rwlock_trywrlock      __ps3_pthread_rwlock_trywrlock
#define pthread_rwlock_timedwrlock    __ps3_pthread_rwlock_timedwrlock
#define pthread_rwlock_clockrdlock    __ps3_pthread_rwlock_clockrdlock
#define pthread_rwlock_clockwrlock    __ps3_pthread_rwlock_clockwrlock
#define pthread_rwlock_unlock         __ps3_pthread_rwlock_unlock
#define pthread_rwlockattr_init       __ps3_pthread_rwlockattr_init
#define pthread_rwlockattr_destroy    __ps3_pthread_rwlockattr_destroy
#define pthread_rwlockattr_setpshared __ps3_pthread_rwlockattr_setpshared
#define pthread_rwlockattr_getpshared __ps3_pthread_rwlockattr_getpshared
#define pthread_once                  __ps3_pthread_once
#define pthread_key_create            __ps3_pthread_key_create
#define pthread_key_delete            __ps3_pthread_key_delete
#define pthread_setspecific           __ps3_pthread_setspecific
#define pthread_getspecific           __ps3_pthread_getspecific
#define pthread_attr_init             __ps3_pthread_attr_init
#define pthread_attr_destroy          __ps3_pthread_attr_destroy
#define pthread_attr_setdetachstate   __ps3_pthread_attr_setdetachstate
#define pthread_attr_getdetachstate   __ps3_pthread_attr_getdetachstate
#define pthread_attr_setstacksize     __ps3_pthread_attr_setstacksize
#define pthread_attr_getstacksize     __ps3_pthread_attr_getstacksize
#define pthread_attr_setstackaddr     __ps3_pthread_attr_setstackaddr
#define pthread_attr_getstackaddr     __ps3_pthread_attr_getstackaddr
#define pthread_attr_setstack         __ps3_pthread_attr_setstack
#define pthread_attr_getstack         __ps3_pthread_attr_getstack
#define pthread_attr_setguardsize     __ps3_pthread_attr_setguardsize
#define pthread_attr_getguardsize     __ps3_pthread_attr_getguardsize
#define pthread_attr_setschedparam    __ps3_pthread_attr_setschedparam
#define pthread_attr_getschedparam    __ps3_pthread_attr_getschedparam
#define pthread_create                __ps3_pthread_create
#define pthread_join                  __ps3_pthread_join
#define pthread_detach                __ps3_pthread_detach
#define pthread_exit                  __ps3_pthread_exit
#define pthread_self                  __ps3_pthread_self
#define pthread_equal                 __ps3_pthread_equal
#define pthread_yield                 __ps3_pthread_yield
#define sched_yield                   __ps3_sched_yield
#define pthread_attr_setschedpolicy   __ps3_pthread_attr_setschedpolicy
#define pthread_attr_setinheritsched  __ps3_pthread_attr_setinheritsched
#define sched_get_priority_min        __ps3_sched_get_priority_min
#define sched_get_priority_max        __ps3_sched_get_priority_max
#define pthread_cancel                __ps3_pthread_cancel
#define pthread_setcancelstate        __ps3_pthread_setcancelstate
#define pthread_setcanceltype         __ps3_pthread_setcanceltype
#define pthread_testcancel            __ps3_pthread_testcancel
#define pthread_atfork                __ps3_pthread_atfork
#define _pthread_cleanup_push         __ps3__pthread_cleanup_push
#define _pthread_cleanup_pop          __ps3__pthread_cleanup_pop
#define _pthread_cleanup_push_defer   __ps3__pthread_cleanup_push_defer
#define _pthread_cleanup_pop_restore  __ps3__pthread_cleanup_pop_restore

/* In librt only, after an #undef of the name: the weak public alias. */
#define PS3_PUBLIC_NAME(name) \
	extern __typeof__(__ps3_##name) name \
	    __attribute__((weak, alias("__ps3_" #name)))

#endif /* __PPU__ */
#endif
