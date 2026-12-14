/* sys/shm.h - System V shared memory (librt, runtime/lv2/librt/ipc.c).
 *
 * lv2 has no System V shared memory.  These are declared so ported code builds; every call fails
 * with errno ENOSYS (shmat returns (void *)-1).  Memory shared between threads of one process needs
 * nothing special; anonymous memory comes from mmap (sys/mman.h).  See docs/sdk/posix-ipc-shm.md. */
#ifndef __PS3DK_SYS_SHM_H__
#define __PS3DK_SYS_SHM_H__

#ifdef __SPU__
#error "sys/shm.h is PPU-only"
#endif

#include <stddef.h>
#include <sys/ipc.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHM_RDONLY 0010000
#define SHM_RND    0020000
#define SHMLBA     65536

typedef unsigned long shmatt_t;

struct shmid_ds {
	struct ipc_perm shm_perm;
	size_t shm_segsz;
	pid_t shm_lpid;
	pid_t shm_cpid;
	shmatt_t shm_nattch;
	time_t shm_atime;
	time_t shm_dtime;
	time_t shm_ctime;
};

int shmget(key_t key, size_t size, int shmflg);
void *shmat(int shmid, const void *shmaddr, int shmflg);
int shmdt(const void *shmaddr);
int shmctl(int shmid, int cmd, struct shmid_ds *buf);

#ifdef __cplusplus
}
#endif

#endif
