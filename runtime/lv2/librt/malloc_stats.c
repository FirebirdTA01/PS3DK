/* malloc_stats, malloc_stats_fast and reallocalign of <stdlib.h>.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * libc has a malloc_stats() of its own without an argument, which prints, and
 * libc_stub has the firmware's reallocalign, which knows nothing of our heap.
 * <stdlib.h> therefore gives these functions other linker names.  Weak: a
 * program that replaces malloc brings its own. */
#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The most that malloc ever got from the system; mallinfo does not tell it. */
extern unsigned long __malloc_max_sbrked_mem;

__attribute__((weak)) int
malloc_stats(struct malloc_managed_size *size)
{
	const struct mallinfo info = mallinfo();

	size->max_system_size = __malloc_max_sbrked_mem;
	size->current_system_size = info.arena;
	size->current_inuse_size = info.uordblks;
	return 0;
}

__attribute__((weak)) int
malloc_stats_fast(struct malloc_managed_size *size)
{
	return malloc_stats(size);
}

__attribute__((weak)) void *
reallocalign(void *old, size_t size, size_t boundary)
{
	if (!old)
		return memalign(boundary, size);

	const size_t room = malloc_usable_size(old);
	if (!((uintptr_t)old & (boundary - 1)) && size <= room && size >= room / 2)
		return old;

	void *p = memalign(boundary, size);
	if (!p)
		return NULL;	/* the old block stays, as with realloc */
	memcpy(p, old, size < room ? size : room);
	free(old);
	return p;
}
