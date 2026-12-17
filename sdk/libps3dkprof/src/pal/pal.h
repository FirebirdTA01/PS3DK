/* The ps3dk-prof platform layer: everything the portable core needs from the OS.  Every call that can fail returns
 * 0 on success or a negative value, and the core checks it.  Two implementations: pal_host.c (POSIX, for the host B
 * tests) and pal_lv2.c (LV2, the step 3 target half: written for review, not yet built or in any SDK library). */
#ifndef PS3DK_PROF_PAL_H
#define PS3DK_PROF_PAL_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include "../rolling/roll_retention_inspect.h"

/* The PAL keeps short names in the source; the archive exports them only under the reserved ps3dk_prof__ prefix. */
#define pal_alloc ps3dk_prof__pal_alloc
#define pal_free ps3dk_prof__pal_free
#define pal_mutex_init ps3dk_prof__pal_mutex_init
#define pal_mutex_destroy ps3dk_prof__pal_mutex_destroy
#define pal_mutex_lock ps3dk_prof__pal_mutex_lock
#define pal_mutex_unlock ps3dk_prof__pal_mutex_unlock
#define pal_owner_get ps3dk_prof__pal_owner_get
#define pal_owner_is_self ps3dk_prof__pal_owner_is_self
#define pal_thread_create ps3dk_prof__pal_thread_create
#define pal_thread_join ps3dk_prof__pal_thread_join
#define pal_tb ps3dk_prof__pal_tb
#define pal_tb_freq ps3dk_prof__pal_tb_freq
#define pal_mono_now_us ps3dk_prof__pal_mono_now_us
#define pal_sleep_us ps3dk_prof__pal_sleep_us
#define pal_os_thread_id ps3dk_prof__pal_os_thread_id
#define pal_open_excl ps3dk_prof__pal_open_excl
#define pal_write ps3dk_prof__pal_write
#define pal_close ps3dk_prof__pal_close
#define pal_open_rw_excl ps3dk_prof__pal_open_rw_excl
#define pal_read ps3dk_prof__pal_read
#define pal_rewind ps3dk_prof__pal_rewind
#define pal_sync ps3dk_prof__pal_sync

/* Exactly one PAL per build, enforced here in the SHARED header so every translation unit (core, drain and PAL) checks
 * the same contract (review 2026-10-22 03:21).  The LV2 PAL is hook-free: test hooks are a host-only build. */
#if defined(PS3DK_PROF_PAL_HOST) && defined(PS3DK_PROF_PAL_LV2)
#error "ps3dk prof: define exactly one of PS3DK_PROF_PAL_HOST and PS3DK_PROF_PAL_LV2, not both"
#endif
#if !defined(PS3DK_PROF_PAL_HOST) && !defined(PS3DK_PROF_PAL_LV2)
#error "ps3dk prof: define exactly one of PS3DK_PROF_PAL_HOST and PS3DK_PROF_PAL_LV2"
#endif
#if defined(PS3DK_PROF_PAL_LV2) && defined(PS3DK_PROF_TEST_HOOKS)
#error "ps3dk prof: PS3DK_PROF_TEST_HOOKS is host-only; the LV2 PAL build is hook-free"
#endif

#if defined(PS3DK_PROF_PAL_HOST)
#include <pthread.h>
typedef pthread_mutex_t pal_mutex;
typedef pthread_t pal_thread;
typedef struct pal_owner {
    pthread_t t;   /* opaque: compared only with pthread_equal */
} pal_owner;
#define PAL_DEFAULT_SINK_DIR "."   /* the capture directory when no sink is set */
#elif defined(PS3DK_PROF_PAL_LV2)
#include "../../../../runtime/lv2/librt/pthread_names.h"
#include <pthread.h>
/* librt mutexes, always created with a checked pthread_mutex_init (TARGET-PLAN-r2 R5). */
typedef pthread_mutex_t pal_mutex;
typedef pthread_t pal_thread;
typedef struct pal_owner {
    uint64_t id;   /* a sys_ppu_thread_t, u64 in both ABIs */
    int valid;     /* set only by a successful pal_owner_get: an unset owner is never the caller */
} pal_owner;
#define PAL_DEFAULT_SINK_DIR "/dev_hdd0/tmp"   /* accepted (review 03:21); exclusive create and the configurable sink kept */
#endif

/* Memory: one 128-byte-aligned block at init; pal_free only unwinds a failed init. */
void *pal_alloc(size_t bytes);
void pal_free(void *p);

/* Cold-path mutexes. */
int pal_mutex_init(pal_mutex *m);
int pal_mutex_destroy(pal_mutex *m);
int pal_mutex_lock(pal_mutex *m);
int pal_mutex_unlock(pal_mutex *m);
#define pal_mutex_trylock ps3dk_prof__pal_mutex_trylock
int pal_mutex_trylock(pal_mutex *m); /* 0 when acquired without waiting (the quick_exit drain's bounded waits) */

/* Thread identity.  pal_owner_is_self returns 1 only when the current identity is read successfully AND equals o. */
int pal_owner_get(pal_owner *o);
int pal_owner_is_self(const pal_owner *o);

/* The drain thread (THREAD mode). */
int pal_thread_create(pal_thread *t, void *(*fn)(void *), void *arg, size_t stack_bytes);
int pal_thread_join(pal_thread t);

/* Clocks. */
uint64_t pal_tb(void);          /* the raw timebase */
uint64_t pal_tb_freq(void);     /* 0 means unavailable */
int pal_mono_now_us(uint64_t *us);
void pal_sleep_us(uint64_t us);

/* The OS thread id recorded in THREADS (informational).  0 and *out set on success; a negative value on failure,
 * with *out untouched: no placeholder id is ever invented, and the core refuses the registration (ETHREAD). */
int pal_os_thread_id(uint64_t *out);

/* File sink.  Each returns 0 or a negative value and sets *err to the errno-class code on failure. */
int pal_open_excl(const char *path, int *fd, int *err);
long pal_write(int fd, const void *buf, unsigned long n, int *err);   /* bytes written, or -1 */
int pal_close(int fd, int *err);
/* Candidate spool IO; existing write-only timing sink remains unchanged.
 * No retries here. Failed open transfers no ownership. Rewind is to zero only. */
int pal_open_rw_excl(const char *path, int *fd, int *err);
long pal_read(int fd, void *buf, unsigned long n, int *err);
int pal_rewind(int fd, int *err);
int pal_sync(int fd, int *err);
#define pal_retain_complete ps3dk_prof__pal_retain_complete
#define pal_retain_complete_kind ps3dk_prof__pal_retain_complete_kind
/* Cold path after successful FILE close; an error keeps the current capture.
 * Only files this opt-in protocol recorded as completed can be removed. */
int pal_retain_complete(const char *path, const char *app, uint64_t session, unsigned keep);
/* One completion order across PROF=1 and PROFR=2. Runtime semantic completion,
 * successful close/join and result OK remain caller preconditions. Rolling
 * inspection needs explicit limits, including when pruning an older PROFR. */
int pal_retain_complete_kind(const char *path, const char *app, uint64_t session,
                             unsigned keep, uint32_t format, const pfi_limits *limits);
/* The errno-class codes the core compares *err against come from the platform's own errno.h, in every build, so
 * the host and LV2 builds each compare against their own values (review 2026-10-22 02:49, O2). */
#define PAL_EINTR EINTR
#define PAL_EEXIST EEXIST

#endif /* PS3DK_PROF_PAL_H */
