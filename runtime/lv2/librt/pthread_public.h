/* SPDX-License-Identifier: BSD-2-Clause
 * The public names of librt's POSIX threads: weak aliases of the functions
 * that pthread_names.h renames.  Only pthread.c includes this, at its end.
 */
#ifdef __PPU__
#undef pthread_mutex_init
PS3_PUBLIC_NAME(pthread_mutex_init);
#undef pthread_mutex_destroy
PS3_PUBLIC_NAME(pthread_mutex_destroy);
#undef pthread_mutex_lock
PS3_PUBLIC_NAME(pthread_mutex_lock);
#undef pthread_mutex_trylock
PS3_PUBLIC_NAME(pthread_mutex_trylock);
#undef pthread_mutex_unlock
PS3_PUBLIC_NAME(pthread_mutex_unlock);
#undef pthread_mutex_timedlock
PS3_PUBLIC_NAME(pthread_mutex_timedlock);
#undef pthread_mutex_clocklock
PS3_PUBLIC_NAME(pthread_mutex_clocklock);
#undef pthread_mutexattr_init
PS3_PUBLIC_NAME(pthread_mutexattr_init);
#undef pthread_mutexattr_destroy
PS3_PUBLIC_NAME(pthread_mutexattr_destroy);
#undef pthread_mutexattr_settype
PS3_PUBLIC_NAME(pthread_mutexattr_settype);
#undef pthread_mutexattr_gettype
PS3_PUBLIC_NAME(pthread_mutexattr_gettype);
#undef pthread_mutexattr_setpshared
PS3_PUBLIC_NAME(pthread_mutexattr_setpshared);
#undef pthread_mutexattr_getpshared
PS3_PUBLIC_NAME(pthread_mutexattr_getpshared);
#undef pthread_cond_init
PS3_PUBLIC_NAME(pthread_cond_init);
#undef pthread_cond_destroy
PS3_PUBLIC_NAME(pthread_cond_destroy);
#undef pthread_cond_wait
PS3_PUBLIC_NAME(pthread_cond_wait);
#undef pthread_cond_timedwait
PS3_PUBLIC_NAME(pthread_cond_timedwait);
#undef pthread_cond_clockwait
PS3_PUBLIC_NAME(pthread_cond_clockwait);
#undef pthread_cond_signal
PS3_PUBLIC_NAME(pthread_cond_signal);
#undef pthread_cond_broadcast
PS3_PUBLIC_NAME(pthread_cond_broadcast);
#undef pthread_condattr_init
PS3_PUBLIC_NAME(pthread_condattr_init);
#undef pthread_condattr_destroy
PS3_PUBLIC_NAME(pthread_condattr_destroy);
#undef pthread_condattr_setclock
PS3_PUBLIC_NAME(pthread_condattr_setclock);
#undef pthread_condattr_getclock
PS3_PUBLIC_NAME(pthread_condattr_getclock);
#undef pthread_condattr_setpshared
PS3_PUBLIC_NAME(pthread_condattr_setpshared);
#undef pthread_condattr_getpshared
PS3_PUBLIC_NAME(pthread_condattr_getpshared);
#undef pthread_rwlock_init
PS3_PUBLIC_NAME(pthread_rwlock_init);
#undef pthread_rwlock_destroy
PS3_PUBLIC_NAME(pthread_rwlock_destroy);
#undef pthread_rwlock_rdlock
PS3_PUBLIC_NAME(pthread_rwlock_rdlock);
#undef pthread_rwlock_tryrdlock
PS3_PUBLIC_NAME(pthread_rwlock_tryrdlock);
#undef pthread_rwlock_timedrdlock
PS3_PUBLIC_NAME(pthread_rwlock_timedrdlock);
#undef pthread_rwlock_wrlock
PS3_PUBLIC_NAME(pthread_rwlock_wrlock);
#undef pthread_rwlock_trywrlock
PS3_PUBLIC_NAME(pthread_rwlock_trywrlock);
#undef pthread_rwlock_timedwrlock
PS3_PUBLIC_NAME(pthread_rwlock_timedwrlock);
#undef pthread_rwlock_clockrdlock
PS3_PUBLIC_NAME(pthread_rwlock_clockrdlock);
#undef pthread_rwlock_clockwrlock
PS3_PUBLIC_NAME(pthread_rwlock_clockwrlock);
#undef pthread_rwlock_unlock
PS3_PUBLIC_NAME(pthread_rwlock_unlock);
#undef pthread_rwlockattr_init
PS3_PUBLIC_NAME(pthread_rwlockattr_init);
#undef pthread_rwlockattr_destroy
PS3_PUBLIC_NAME(pthread_rwlockattr_destroy);
#undef pthread_rwlockattr_setpshared
PS3_PUBLIC_NAME(pthread_rwlockattr_setpshared);
#undef pthread_rwlockattr_getpshared
PS3_PUBLIC_NAME(pthread_rwlockattr_getpshared);
#undef pthread_once
PS3_PUBLIC_NAME(pthread_once);
#undef pthread_key_create
PS3_PUBLIC_NAME(pthread_key_create);
#undef pthread_key_delete
PS3_PUBLIC_NAME(pthread_key_delete);
#undef pthread_setspecific
PS3_PUBLIC_NAME(pthread_setspecific);
#undef pthread_getspecific
PS3_PUBLIC_NAME(pthread_getspecific);
#undef pthread_attr_init
PS3_PUBLIC_NAME(pthread_attr_init);
#undef pthread_attr_destroy
PS3_PUBLIC_NAME(pthread_attr_destroy);
#undef pthread_attr_setdetachstate
PS3_PUBLIC_NAME(pthread_attr_setdetachstate);
#undef pthread_attr_getdetachstate
PS3_PUBLIC_NAME(pthread_attr_getdetachstate);
#undef pthread_attr_setstacksize
PS3_PUBLIC_NAME(pthread_attr_setstacksize);
#undef pthread_attr_getstacksize
PS3_PUBLIC_NAME(pthread_attr_getstacksize);
#undef pthread_attr_setstackaddr
PS3_PUBLIC_NAME(pthread_attr_setstackaddr);
#undef pthread_attr_getstackaddr
PS3_PUBLIC_NAME(pthread_attr_getstackaddr);
#undef pthread_attr_setstack
PS3_PUBLIC_NAME(pthread_attr_setstack);
#undef pthread_attr_getstack
PS3_PUBLIC_NAME(pthread_attr_getstack);
#undef pthread_attr_setguardsize
PS3_PUBLIC_NAME(pthread_attr_setguardsize);
#undef pthread_attr_getguardsize
PS3_PUBLIC_NAME(pthread_attr_getguardsize);
#undef pthread_attr_setschedparam
PS3_PUBLIC_NAME(pthread_attr_setschedparam);
#undef pthread_attr_getschedparam
PS3_PUBLIC_NAME(pthread_attr_getschedparam);
#undef pthread_create
PS3_PUBLIC_NAME(pthread_create);
#undef pthread_join
PS3_PUBLIC_NAME(pthread_join);
#undef pthread_detach
PS3_PUBLIC_NAME(pthread_detach);
#undef pthread_exit
PS3_PUBLIC_NAME(pthread_exit);
#undef pthread_self
PS3_PUBLIC_NAME(pthread_self);
#undef pthread_equal
PS3_PUBLIC_NAME(pthread_equal);
#undef pthread_yield
PS3_PUBLIC_NAME(pthread_yield);
#undef sched_yield
PS3_PUBLIC_NAME(sched_yield);
#undef pthread_cancel
PS3_PUBLIC_NAME(pthread_cancel);
#undef pthread_setcancelstate
PS3_PUBLIC_NAME(pthread_setcancelstate);
#undef pthread_setcanceltype
PS3_PUBLIC_NAME(pthread_setcanceltype);
#undef pthread_testcancel
PS3_PUBLIC_NAME(pthread_testcancel);
#undef pthread_atfork
PS3_PUBLIC_NAME(pthread_atfork);
#undef _pthread_cleanup_push
PS3_PUBLIC_NAME(_pthread_cleanup_push);
#undef _pthread_cleanup_pop
PS3_PUBLIC_NAME(_pthread_cleanup_pop);
#undef _pthread_cleanup_push_defer
PS3_PUBLIC_NAME(_pthread_cleanup_push_defer);
#undef _pthread_cleanup_pop_restore
PS3_PUBLIC_NAME(_pthread_cleanup_pop_restore);
#endif
