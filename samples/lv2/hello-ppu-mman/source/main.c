/* hello-ppu-mman - POSIX anonymous memory mapping (sys/mman.h) on lv2.
 *
 * Maps memory with mmap, checks it reads as zero and keeps what is written, and gives it back
 * with munmap: lv2's free user memory drops by the rounded size and comes back.  Then the
 * refusals: a file mapping (ENODEV), MAP_FIXED and PROT_EXEC (ENOTSUP), a partial munmap
 * (EINVAL), and mprotect to read-only (ENOTSUP, it could not be enforced).  The calls that have
 * nothing to do on lv2 (msync, madvise, mlock) succeed on mapped memory.
 * Prints MMAN_OK, or MMAN_FAIL with the first problems. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/memory.h>
#include <sys/mman.h>

static int failures;

#define EXPECT(cond, ...) do { if (!(cond)) { if (failures++ < 8) { printf("MMAN_FAIL "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t avail(void)
{
	sys_memory_info_t mi;
	return sys_memory_get_user_memory_size(&mi) == 0 ? mi.available_user_memory : 0;
}

int main(void)
{
	printf("hello-ppu-mman: start, %u bytes of user memory free\n", (unsigned)avail());

	/* 1 MiB + 1 byte: rounded up to 17 pages of 64 KiB */
	const size_t len = (1u << 20) + 1u;
	const uint32_t before = avail();
	uint8_t *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	EXPECT(p != MAP_FAILED, "mmap anonymous: errno %d", errno);
	if (p != MAP_FAILED) {
		const uint32_t during = avail();
		printf("hello-ppu-mman: mapped %zu bytes at %p, free memory %u -> %u\n", len, (void *)p,
		       (unsigned)before, (unsigned)during);
		EXPECT(before - during == 17u * 65536u, "free memory fell by %u, expected %u",
		       (unsigned)(before - during), 17u * 65536u);
		EXPECT(((uintptr_t)p & 0xffffu) == 0, "mapping is not 64 KiB aligned (%p)", (void *)p);
		size_t nonzero = 0;
		for (size_t i = 0; i < 17u * 65536u; i++) nonzero += p[i] != 0;
		EXPECT(nonzero == 0, "%zu bytes of a fresh mapping are not zero", nonzero);
		for (size_t i = 0; i < len; i++) p[i] = (uint8_t)(i * 13u + 7u);
		size_t bad = 0;
		for (size_t i = 0; i < len; i++) bad += p[i] != (uint8_t)(i * 13u + 7u);
		EXPECT(bad == 0, "%zu bytes did not keep what was written", bad);

		/* the calls with nothing to do on lv2 */
		EXPECT(msync(p, len, MS_SYNC) == 0, "msync: errno %d", errno);
		EXPECT(madvise(p, len, MADV_SEQUENTIAL) == 0, "madvise: errno %d", errno);
		EXPECT(posix_madvise(p, len, POSIX_MADV_WILLNEED) == 0, "posix_madvise");
		EXPECT(mlock(p, len) == 0 && munlock(p, len) == 0, "mlock/munlock");
		EXPECT(mprotect(p, len, PROT_READ | PROT_WRITE) == 0, "mprotect read+write: errno %d", errno);

		/* refusals on a live mapping */
		errno = 0;
		EXPECT(mprotect(p, len, PROT_READ) == -1 && errno == ENOTSUP, "mprotect read-only: errno %d", errno);
		errno = 0;
		EXPECT(munmap(p, 65536) == -1 && errno == EINVAL, "partial munmap: errno %d", errno);
		errno = 0;
		EXPECT(munmap(p + 65536, len - 65536) == -1 && errno == EINVAL, "munmap from the middle: errno %d", errno);
		errno = 0;
		EXPECT(msync(p + 65536, 17u * 65536u, MS_ASYNC) == -1 && errno == ENOMEM,
		       "msync past the end: errno %d", errno);

		EXPECT(munmap(p, len) == 0, "munmap: errno %d", errno);
		EXPECT(avail() == before, "free memory after munmap %u, expected %u", (unsigned)avail(), (unsigned)before);
		errno = 0;
		EXPECT(munmap(p, len) == -1 && errno == EINVAL, "second munmap: errno %d", errno);
		errno = 0;
		EXPECT(madvise(p, len, MADV_NORMAL) == -1 && errno == ENOMEM, "madvise after munmap: errno %d", errno);
	}

	/* refusals before any memory is taken */
	errno = 0;
	EXPECT(mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, 3, 0) == MAP_FAILED && errno == ENODEV, "file mapping: errno %d", errno);
	errno = 0;
	EXPECT(mmap((void *)0x40000000, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == MAP_FAILED &&
	       errno == ENOTSUP, "MAP_FIXED: errno %d", errno);
	errno = 0;
	EXPECT(mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANON, -1, 0) == MAP_FAILED && errno == ENOTSUP,
	       "PROT_EXEC: errno %d", errno);
	errno = 0;
	EXPECT(mmap(NULL, 0, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0) == MAP_FAILED && errno == EINVAL, "zero length: errno %d", errno);
	errno = 0;
	EXPECT(mmap(NULL, 4096, PROT_READ, MAP_ANON, -1, 0) == MAP_FAILED && errno == EINVAL,
	       "neither shared nor private: errno %d", errno);

	/* several mappings at once, freed out of order */
	void *m[8];
	const uint32_t base = avail();
	for (int i = 0; i < 8; i++) {
		m[i] = mmap(NULL, 65536u * (size_t)(i + 1), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
		EXPECT(m[i] != MAP_FAILED, "mapping %d: errno %d", i, errno);
	}
	for (int i = 0; i < 8; i += 2) if (m[i] != MAP_FAILED) EXPECT(munmap(m[i], 65536u * (size_t)(i + 1)) == 0, "munmap %d", i);
	for (int i = 1; i < 8; i += 2) if (m[i] != MAP_FAILED) EXPECT(munmap(m[i], 65536u * (size_t)(i + 1)) == 0, "munmap %d", i);
	EXPECT(avail() == base, "free memory after eight mappings %u, expected %u", (unsigned)avail(), (unsigned)base);

	printf(failures ? "MMAN_FAIL %d\n" : "MMAN_OK\n", failures);
	return failures != 0;
}
