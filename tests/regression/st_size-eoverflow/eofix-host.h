/* St_size-eoverflow host test: PPU-shaped stubs for the real
   runtime/lv2/librt/fstat.c.

   What must be preserved from the PPU target:
     - off_t is 32-bit signed (typedef long _off_t in newlib machine/_types.h).
       On a 64-bit host long is 8 bytes, so fix it here at 32 bits.
     - sysFSStat.st_size is 64-bit (uint64_t).

   This is the single source of truth for all the one-line sys/*.h proxies. */
#ifndef PS3TC_ST_SIZE_EOFIXTURE_H
#define PS3TC_ST_SIZE_EOFIXTURE_H

#include <stdint.h>

typedef int32_t  s32;
typedef uint32_t u32;
typedef uint64_t u64;

/* PPU: off_t is a 32-bit signed long. (This fixture is the first -I on the
   path, so our <sys/types.h> shadow wins before any host definition.) */
typedef int32_t off_t;

#ifndef EOVERFLOW
#define EOVERFLOW 75    /* POSIX: value too large for defined data type */
#endif

/* newlib/PPU struct stat (st_size is off_t). */
struct stat {
	unsigned int st_mode;
	off_t        st_uid;
	off_t        st_gid;
	struct { off_t tv_sec; long tv_nsec; } st_atim;
	struct { off_t tv_sec; long tv_nsec; } st_mtim;
	struct { off_t tv_sec; long tv_nsec; } st_ctim;
	off_t        st_size;
	off_t        st_blksize;
};

/* LV2 kernel stat struct (fields our fstat.c reads); st_size is 64-bit. */
typedef struct _sys_fs_stat {
	s32  st_mode;
	u32  st_uid;
	u32  st_gid;
	s32  st_atime;
	s32  st_mtime;
	s32  st_ctime;
	u64  st_ino;
	u64  st_dev;
	u64  st_size;       /* 64-bit: the value we overflow off_t with  */
	u64  st_blksize;
} sysFSStat;

/* LV2 syscall boundary (defined by the test driver). */
int sysLv2FsFStat(int fd, sysFSStat *sb);
int sysLv2FsStat(const char *path, sysFSStat *sb);

/* reent + errno mapping (defined by the test driver). */
struct _reent { int _errno; };
int lv2errno_r(struct _reent *r, s32 error);

#endif /* PS3TC_ST_SIZE_EOFIXTURE_H */
