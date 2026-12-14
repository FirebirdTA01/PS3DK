/* sys/ipc.h - System V IPC keys and permissions (librt, runtime/lv2/librt/ipc.c).
 *
 * lv2 has no System V IPC: the shared-memory calls of sys/shm.h are declared so ported code builds,
 * and fail with ENOSYS.  ftok works: it needs only the file to exist.  lv2 reports no inode numbers,
 * so the key is made from the path itself (and id); the same path and id always give the same key,
 * but two different paths to one file give different keys.  See docs/sdk/posix-ipc-shm.md. */
#ifndef __PS3DK_SYS_IPC_H__
#define __PS3DK_SYS_IPC_H__

#ifdef __SPU__
#error "sys/ipc.h is PPU-only"
#endif

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef __PS3DK_KEY_T_DEFINED
#define __PS3DK_KEY_T_DEFINED
typedef long key_t;
#endif

struct ipc_perm {
	uid_t uid;
	gid_t gid;
	uid_t cuid;
	gid_t cgid;
	mode_t mode;
};

#define IPC_CREAT  0001000
#define IPC_EXCL   0002000
#define IPC_NOWAIT 0004000

#define IPC_PRIVATE ((key_t)0)

#define IPC_RMID 0
#define IPC_SET  1
#define IPC_STAT 2

key_t ftok(const char *path, int id);

#ifdef __cplusplus
}
#endif

#endif
