/*
 * ipc.c - System V IPC on lv2 (sys/ipc.h, sys/shm.h).
 *
 * lv2 has no System V IPC, so the shared-memory calls report ENOSYS.  ftok needs no kernel
 * support: it checks that the file exists and makes the key from the path and id (lv2's stat
 * reports no inode number to use instead).  See docs/sdk/posix-ipc-shm.md.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 PS3 Custom Toolchain Contributors
 */

#include <errno.h>
#include <stdint.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/stat.h>

key_t ftok(const char *path, int id)
{
	struct stat st;
	if (!path) { errno = EINVAL; return (key_t)-1; }
	if (stat(path, &st) != 0) return (key_t)-1;   /* errno from stat */
	/* FNV-1a over the path: the key's low 24 bits; id's low 8 bits on top, as ftok conventionally
	 * places them.  Never IPC_PRIVATE (0) and never -1. */
	uint32_t h = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
		h ^= *p;
		h *= 16777619u;
	}
	uint32_t key = ((uint32_t)(id & 0xff) << 24) | (h & 0xffffffu);
	if (key == 0) key = 1;
	if (key == 0xffffffffu) key = 0xfffffffeu;   /* a 32-bit key_t would read it as -1 */
	return (key_t)key;
}

int shmget(key_t key, size_t size, int shmflg)
{
	(void)key; (void)size; (void)shmflg;
	errno = ENOSYS;
	return -1;
}

void *shmat(int shmid, const void *shmaddr, int shmflg)
{
	(void)shmid; (void)shmaddr; (void)shmflg;
	errno = ENOSYS;
	return (void *)-1;
}

int shmdt(const void *shmaddr)
{
	(void)shmaddr;
	errno = ENOSYS;
	return -1;
}

int shmctl(int shmid, int cmd, struct shmid_ds *buf)
{
	(void)shmid; (void)cmd; (void)buf;
	errno = ENOSYS;
	return -1;
}
