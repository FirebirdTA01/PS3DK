/*
 * stat-time-macros-test.c - <sys/stat.h> keeps the POSIX st_atime /
 * st_mtime / st_ctime macros (POSIX.1-2008 and later require them), and
 * the platform records that use those names as members still read the
 * same field through both spellings.
 *
 * Compiled (not run) by stat-time-macros-test.sh; every check is a
 * compile-time one.  CASE selects the part:
 *   1  portable code: sb.st_mtime on struct stat
 *   2  platform records, declared before and after <sys/stat.h>
 *   3  PS3DK_NO_POSIX_STAT_TIME_MACROS removes the macros
 */
#if CASE == 3
#define PS3DK_NO_POSIX_STAT_TIME_MACROS
#endif

#if CASE == 2
#include <cell/fs/cell_fs_file_api.h>   /* before <sys/stat.h> */
#endif
#include <sys/stat.h>
#if CASE == 2
#include <cell/sysutil_savedata.h>       /* after <sys/stat.h> */
#include <sys/file.h>                    /* sysFSStat */
#endif
#include <stddef.h>

#if defined(__cplusplus) && __cplusplus >= 201103L
#define CHECK(cond, msg) static_assert(cond, msg)
#elif !defined(__cplusplus)
#define CHECK(cond, msg) __extension__ _Static_assert(cond, msg)
#else
#define CHECK(cond, msg) typedef char check_##__LINE__[(cond) ? 1 : -1]
#endif

#if CASE == 1
#ifndef st_mtime
#error "st_mtime is not a macro"
#endif
long posix_times(const struct stat *sb)
{
	return (long)(sb->st_atime + sb->st_mtime + sb->st_ctime);
}
#endif

#if CASE == 2
#define SAME(T, f, ts, n)                                                     \
	CHECK(offsetof(T, f) == (n), #T "." #f " offset");                     \
	CHECK(offsetof(T, ts.tv_sec) == (n), #T "." #ts ".tv_sec offset")

/* With the macros in effect, offsetof(T, st_mtime) is offsetof(T,
 * st_mtim.tv_sec): both resolve to the Cell member's offset. */
SAME(CellFsStat, st_atime, st_atim, 12);
SAME(CellFsStat, st_mtime, st_mtim, 20);
SAME(CellFsStat, st_ctime, st_ctim, 28);
CHECK(sizeof(CellFsStat) == 52, "CellFsStat size");
SAME(sysFSStat, st_atime, st_atim, 12);
SAME(sysFSStat, st_mtime, st_mtim, 20);
SAME(sysFSStat, st_ctime, st_ctim, 28);
CHECK(sizeof(sysFSStat) == 52, "sysFSStat size");
SAME(CellSaveDataDirStat, st_atime, st_atim, 0);
SAME(CellSaveDataDirStat, st_mtime, st_mtim, 8);
SAME(CellSaveDataDirStat, st_ctime, st_ctim, 16);
SAME(CellSaveDataFileStat, st_atime, st_atim, 16);
SAME(CellSaveDataFileStat, st_mtime, st_mtim, 24);
SAME(CellSaveDataFileStat, st_ctime, st_ctim, 32);

long platform_times(CellFsStat *c, sysFSStat *s, const CellSaveDataDirStat *d,
                    const CellSaveDataFileStat *f, const struct stat *sb)
{
	c->st_mtime = 1;
	s->st_atime = 2;
	return (long)(c->st_mtime + c->st_atime + s->st_ctime + d->st_mtime +
	              f->st_atime + sb->st_mtime);
}
#endif

#if CASE == 3
#if defined(st_atime) || defined(st_mtime) || defined(st_ctime)
#error "PS3DK_NO_POSIX_STAT_TIME_MACROS left a macro defined"
#endif
long timespec_times(const struct stat *sb)
{
	return (long)sb->st_mtim.tv_sec;
}
#endif
