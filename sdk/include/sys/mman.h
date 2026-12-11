/* sys/mman.h - POSIX memory mapping for the PPU (implemented in librt, runtime/lv2/librt/mman.c).
 *
 * lv2 has no file mapping and no per-page protection for user memory, so this is the portable
 * subset that it can honour:
 *
 *   mmap      anonymous mappings only (MAP_ANON with MAP_PRIVATE or MAP_SHARED, fd -1).  Memory comes
 *             from lv2 in 64 KiB pages, zero-filled, and is always readable and writable.  Read and/or
 *             write protection is accepted; PROT_NONE and PROT_EXEC are refused (ENOTSUP).  File
 *             mappings fail with ENODEV, MAP_FIXED with ENOTSUP.  At most MAP_MAX_MAPPINGS live at once.
 *   munmap    whole mappings only: the address mmap returned and the length it was given (rounded to
 *             64 KiB the same way).  Anything else is EINVAL.
 *   mprotect  a no-op for PROT_READ | PROT_WRITE on mapped memory; any other protection is ENOTSUP
 *             (it could not be enforced).
 *   msync, madvise, posix_madvise, mlock, munlock, mlockall, munlockall
 *             succeed: anonymous memory has no backing file and lv2 never pages user memory out.
 *             msync, madvise and posix_madvise check that the range is mapped (ENOMEM otherwise).
 *
 * See docs/sdk/posix-mman.md. */
#ifndef __PS3DK_SYS_MMAN_H__
#define __PS3DK_SYS_MMAN_H__

#ifdef __SPU__
#error "sys/mman.h is PPU-only"
#endif

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROT_NONE  0x0
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4

#define MAP_SHARED    0x0001
#define MAP_PRIVATE   0x0002
#define MAP_FIXED     0x0010
#define MAP_ANON      0x1000
#define MAP_ANONYMOUS MAP_ANON

#define MAP_FAILED ((void *)-1)

/* how many mappings may be live at once */
#define MAP_MAX_MAPPINGS 256

#define MS_ASYNC      0x1
#define MS_INVALIDATE 0x2
#define MS_SYNC       0x4

#define MADV_NORMAL     0
#define MADV_RANDOM     1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED   3
#define MADV_DONTNEED   4

#define POSIX_MADV_NORMAL     MADV_NORMAL
#define POSIX_MADV_RANDOM     MADV_RANDOM
#define POSIX_MADV_SEQUENTIAL MADV_SEQUENTIAL
#define POSIX_MADV_WILLNEED   MADV_WILLNEED
#define POSIX_MADV_DONTNEED   MADV_DONTNEED

#define MCL_CURRENT 0x1
#define MCL_FUTURE  0x2

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off);
int munmap(void *addr, size_t len);
int mprotect(void *addr, size_t len, int prot);
int msync(void *addr, size_t len, int flags);
int madvise(void *addr, size_t len, int advice);
int posix_madvise(void *addr, size_t len, int advice);
int mlock(const void *addr, size_t len);
int munlock(const void *addr, size_t len);
int mlockall(int flags);
int munlockall(void);

#ifdef __cplusplus
}
#endif

#endif
