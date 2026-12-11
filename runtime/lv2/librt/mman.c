/*
 * mman.c - POSIX memory mapping over lv2 user memory (sys/mman.h).
 *
 * Anonymous mappings only: each mmap is one sys_memory_allocate of 64 KiB pages, zero-filled, and
 * recorded in a small table so munmap, mprotect, msync and madvise can check that a range is ours.
 * lv2 cannot map files and does not offer per-page protection of user memory, so file mappings,
 * MAP_FIXED, PROT_NONE, PROT_EXEC and any protection change other than "read and write" are
 * refused rather than silently ignored.  See docs/sdk/posix-mman.md.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 PS3 Custom Toolchain Contributors
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>
/* The installed TTY header still imports legacy ppu-lv2 macros. Import it
 * first so sys/lv2_syscall.h's first-include-wins guard avoids redefinitions. */
#include <sys/tty.h>
#include <sys/memory.h>
#include <sys/mman.h>

#define MM_PAGE UINT64_C(65536)

typedef struct {
	uintptr_t addr;   /* 0: free slot */
	uint64_t len;     /* rounded to MM_PAGE */
} mm_map;

static mm_map mm_maps[MAP_MAX_MAPPINGS];
static volatile int mm_lock_word;

static void mm_lock(void)
{
	while (__atomic_exchange_n(&mm_lock_word, 1, __ATOMIC_ACQUIRE))
		while (__atomic_load_n(&mm_lock_word, __ATOMIC_RELAXED))
			;
}

static void mm_unlock(void) { __atomic_store_n(&mm_lock_word, 0, __ATOMIC_RELEASE); }

/* len rounded up to whole pages; 0 when len is 0 or the rounding overflows the 32-bit lv2 size */
static uint64_t mm_round(size_t len)
{
	uint64_t r = ((uint64_t)len + MM_PAGE - 1) & ~(MM_PAGE - 1);
	return (len == 0 || r < len || r > UINT32_MAX) ? 0 : r;
}

/* With the lock held: the mapping that contains [addr, addr + len), or NULL. */
static mm_map *mm_find(uintptr_t addr, uint64_t len)
{
	for (unsigned i = 0; i < MAP_MAX_MAPPINGS; i++) {
		mm_map *m = &mm_maps[i];
		if (m->addr && addr >= m->addr && addr - m->addr <= m->len && len <= m->len - (addr - m->addr))
			return m;
	}
	return NULL;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
	(void)addr;   /* a hint only; lv2 chooses the address */
	(void)off;
	const int share = flags & (MAP_SHARED | MAP_PRIVATE);
	if (share != MAP_SHARED && share != MAP_PRIVATE) { errno = EINVAL; return MAP_FAILED; }
	if (flags & ~(MAP_SHARED | MAP_PRIVATE | MAP_FIXED | MAP_ANON)) { errno = EINVAL; return MAP_FAILED; }
	if (!(flags & MAP_ANON)) { errno = ENODEV; return MAP_FAILED; }   /* no file mappings on lv2 */
	if (fd != -1) { errno = EINVAL; return MAP_FAILED; }
	if (flags & MAP_FIXED) { errno = ENOTSUP; return MAP_FAILED; }
	if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) { errno = EINVAL; return MAP_FAILED; }
	if (prot == PROT_NONE || (prot & PROT_EXEC)) { errno = ENOTSUP; return MAP_FAILED; }
	const uint64_t size = mm_round(len);
	if (!size) { errno = len ? ENOMEM : EINVAL; return MAP_FAILED; }

	mm_lock();
	unsigned slot = MAP_MAX_MAPPINGS;
	for (unsigned i = 0; i < MAP_MAX_MAPPINGS; i++)
		if (!mm_maps[i].addr) { slot = i; break; }
	if (slot == MAP_MAX_MAPPINGS) { mm_unlock(); errno = ENOMEM; return MAP_FAILED; }
	mm_maps[slot].addr = 1;   /* reserved while lv2 allocates */
	mm_unlock();

	sys_addr_t a = 0;
	if (sys_memory_allocate((uint32_t)size, SYS_MEMORY_PAGE_SIZE_64K, &a) != 0 || a == 0) {
		mm_lock();
		mm_maps[slot].addr = 0;
		mm_unlock();
		errno = ENOMEM;
		return MAP_FAILED;
	}
	memset((void *)(uintptr_t)a, 0, (size_t)size);   /* POSIX: anonymous memory reads as zero */
	mm_lock();
	mm_maps[slot].len = size;
	mm_maps[slot].addr = (uintptr_t)a;
	mm_unlock();
	return (void *)(uintptr_t)a;
}

int munmap(void *addr, size_t len)
{
	const uint64_t size = mm_round(len);
	mm_lock();
	mm_map *m = NULL;
	for (unsigned i = 0; i < MAP_MAX_MAPPINGS; i++)
		if (mm_maps[i].addr > 1 && mm_maps[i].addr == (uintptr_t)addr) { m = &mm_maps[i]; break; }
	if (!m || !size || size != m->len) { mm_unlock(); errno = EINVAL; return -1; }   /* whole mappings only */
	const uintptr_t a = m->addr;
	m->addr = 1;   /* keep the slot until lv2 has freed the pages */
	mm_unlock();
	const int r = sys_memory_free((sys_addr_t)a);
	mm_lock();
	if (r != 0) {
		m->addr = a;   /* still mapped */
		mm_unlock();
		errno = EINVAL;
		return -1;
	}
	m->addr = 0;
	m->len = 0;
	mm_unlock();
	return 0;
}

/* 0 when [addr, addr + len) lies inside one mapping, else -1 with errno ENOMEM */
static int mm_check(const void *addr, size_t len)
{
	mm_lock();
	const mm_map *m = len ? mm_find((uintptr_t)addr, len) : NULL;
	const int ok = m && m->addr > 1;
	mm_unlock();
	if (!ok) { errno = ENOMEM; return -1; }
	return 0;
}

int mprotect(void *addr, size_t len, int prot)
{
	if (((uintptr_t)addr & (MM_PAGE - 1)) != 0) { errno = EINVAL; return -1; }
	if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) { errno = EINVAL; return -1; }
	if (mm_check(addr, len) != 0) return -1;
	if (prot != (PROT_READ | PROT_WRITE)) { errno = ENOTSUP; return -1; }   /* cannot be enforced */
	return 0;
}

int msync(void *addr, size_t len, int flags)
{
	if (flags & ~(MS_ASYNC | MS_INVALIDATE | MS_SYNC) || (flags & MS_ASYNC && flags & MS_SYNC)) {
		errno = EINVAL;
		return -1;
	}
	if (((uintptr_t)addr & (MM_PAGE - 1)) != 0) { errno = EINVAL; return -1; }
	return mm_check(addr, len);   /* nothing to write back */
}

int madvise(void *addr, size_t len, int advice)
{
	if (advice < MADV_NORMAL || advice > MADV_DONTNEED) { errno = EINVAL; return -1; }
	return mm_check(addr, len);   /* advice is not acted on */
}

int posix_madvise(void *addr, size_t len, int advice)
{
	/* posix_madvise returns the error number instead of setting errno */
	if (advice < POSIX_MADV_NORMAL || advice > POSIX_MADV_DONTNEED) return EINVAL;
	const int saved = errno;
	const int r = mm_check(addr, len);
	const int e = errno;
	errno = saved;
	return r ? e : 0;
}

/* lv2 never pages user memory out: everything is always locked */
int mlock(const void *addr, size_t len) { (void)addr; (void)len; return 0; }
int munlock(const void *addr, size_t len) { (void)addr; (void)len; return 0; }

int mlockall(int flags)
{
	if (!flags || (flags & ~(MCL_CURRENT | MCL_FUTURE))) { errno = EINVAL; return -1; }
	return 0;
}

int munlockall(void) { return 0; }
