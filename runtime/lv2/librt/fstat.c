/*
 * fstat.c — POSIX stat() / fstat() wrappers for Lv-2 filesystem.
 *
 * Replaces the libsysbase syscall wrappers previously provided by the
 * upstream prefix.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 PS3 Custom Toolchain Contributors
 */

#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/reent.h>
#include <sys/errno.h>
#include <sys/types.h>
#include <sys/lv2errno.h>
#include <sys/file.h>

#undef st_atime
#undef st_mtime
#undef st_ctime

/*
 * off_t is a signed long: 32 bits under this target (typedef long _off_t;
 * in newlib machine/_types.h) and wider where the target is wider.  LV2's
 * sysFSStat.st_size is uint64_t.  POSIX says stat() / fstat() MUST fail with
 * EOVERFLOW when the size does not fit the off_t field, so compare against
 * the largest value representable in off_t on whatever target this compiles
 * for (INT32_MAX on PPU, INT64_MAX on a 64-bit host).
 */
#define MAX_OFF_T ((off_t)(~(size_t)0 >> 1))

/* Returns 0 on success, 1 if st_size overflowed off_t. */
static int
convert_lv2stat(struct stat *dst, sysFSStat *src)
{
	if (src->st_size > (uint64_t)MAX_OFF_T)
		return 1;

	memset(dst, 0, sizeof(struct stat));
	dst->st_mode        = src->st_mode;
	dst->st_uid         = src->st_uid;
	dst->st_gid         = src->st_gid;
	dst->st_atim.tv_sec = src->st_atime;
	dst->st_mtim.tv_sec = src->st_mtime;
	dst->st_ctim.tv_sec = src->st_ctime;
	dst->st_size        = (off_t)src->st_size;
	dst->st_blksize     = src->st_blksize;
	return 0;
}

int
__librt_fstat_r(struct _reent *r, int fd, struct stat *st)
{
	s32 ret;
	sysFSStat stat;

	ret = sysLv2FsFStat(fd, &stat);
	if (!ret && st) {
		ret = convert_lv2stat(st, &stat);
		if (ret) {
			r->_errno = EOVERFLOW;
			return -1;
		}
	}

	return lv2errno_r(r, ret);
}

int
__librt_fstat64_r(struct _reent *r, int fd, struct stat *st)
{
	return __librt_fstat_r(r, fd, st);
}

int
__librt_stat_r(struct _reent *r, const char *path, struct stat *st)
{
	s32 ret;
	sysFSStat stat;

	ret = sysLv2FsStat(path, &stat);
	if (!ret && st) {
		ret = convert_lv2stat(st, &stat);
		if (ret) {
			r->_errno = EOVERFLOW;
			return -1;
		}
	}

	return lv2errno_r(r, ret);
}

int
__librt_stat64_r(struct _reent *r, const char *path, struct stat *st)
{
	return __librt_stat_r(r, path, st);
}
