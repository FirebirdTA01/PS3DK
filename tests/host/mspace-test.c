/* runtime/lv2/librt/mspace.c on the host: random calls against a model.
 *
 * The model holds every block's place, size and fill byte.  After each call
 * the blocks must keep their bytes, stay apart and lie on their boundary, and
 * the chunks must cover the area without gaps and with correct lists. */
#include <stdio.h>
#include <stdlib.h>

#ifndef __PPU__			/* also built as a PS3 program, for 32-bit words */
struct malloc_managed_size {
	size_t max_system_size, current_system_size, current_inuse_size;
};
#endif
#define MSPACE_HOST_TEST
#include "mspace.c"

#define CHECK(x) do { if (!(x)) { \
	printf("mspace-test: FAIL line %d: %s (step %lu)\n", __LINE__, #x, step); exit(1); } } while (0)

#define BLOCKS 400
static unsigned long step;
static struct { unsigned char *p; size_t size, boundary; unsigned char fill; } block[BLOCKS];
static unsigned long long seed = 1;

static uint32_t
rnd(uint32_t n)
{
	seed = seed * 6364136223846793005ull + 1442695040888963407ull;
	return (uint32_t)(seed >> 33) % n;
}

static size_t
random_size(void)
{
	static const uint32_t limit[] = { 1, 40, 40, 300, 300, 3000, 60000 };
	return rnd(limit[rnd(7)] + 1);
}

static void
check_space(struct space *s, size_t area)
{
	size_t used = 0, listed = 0, free_chunks = 0;
	struct chunk *c = (struct chunk *)((char *)s +
		ROUND(sizeof(struct space) + s->level_count * sizeof(struct level)) + UNIT - HEAD);
	int before_used = 1;

	for (; chunk_size(c); c = after(c)) {
		CHECK((char *)c < (char *)s + area && !((uintptr_t)bytes_of(c) & 15));
		CHECK(chunk_size(c) >= CHUNK_MIN && !!(c->size & PREV_USED) == before_used);
		if (c->size & USED) {
			used += chunk_size(c);
		} else {
			CHECK(before_used && after(c)->prev_size == chunk_size(c));
			free_chunks++;
		}
		before_used = !!(c->size & USED);
	}
	CHECK((char *)bytes_of(c) <= (char *)s + area && (char *)bytes_of(c) + 2 * UNIT > (char *)s + area);
	CHECK(used == s->used);
	for (unsigned l = 0; l < s->level_count; l++) {
		CHECK(!!(s->levels >> l & 1) == !!s->level[l].classes);
		for (unsigned k = 0; k < 8; k++) {
			struct chunk *prev = NULL;
			CHECK(!!(s->level[l].classes >> k & 1) == !!s->level[l].list[k]);
			for (c = s->level[l].list[k]; c; prev = c, c = c->next, listed++) {
				unsigned cl, ck;
				class_of(chunk_size(c), &cl, &ck);
				CHECK(cl == l && ck == k && c->prev == prev && !(c->size & USED));
			}
		}
	}
	CHECK(listed == free_chunks);
}

static void
check_block(int i)
{
	for (size_t n = 0; n < block[i].size; n++)
		CHECK(block[i].p[n] == block[i].fill);
}

static void
fill_block(int i, unsigned char *p, size_t size, size_t boundary)
{
	block[i].p = p;
	block[i].size = size;
	block[i].boundary = boundary;
	block[i].fill = (unsigned char)(1 + rnd(255));
	CHECK(!((uintptr_t)p & ((boundary > 16 ? boundary : 16) - 1)));
	CHECK(mspace_malloc_usable_size(p) >= size);
	memset(p, block[i].fill, mspace_malloc_usable_size(p));
}

static unsigned long
random_run(unsigned char *area, size_t size, unsigned long steps)
{
	mspace m = mspace_create(area, size);
	struct space *s = m;
	unsigned long refused = 0;

	CHECK(m && mspace_is_heap_empty(m));
	memset(block, 0, sizeof block);
	for (step = 1; step <= steps; step++) {
		const int i = (int)rnd(BLOCKS);
		const size_t n = random_size(), boundary = rnd(4) ? 16 : (size_t)16 << rnd(8);
		if (!block[i].p) {
			const int zero = !rnd(4);
			unsigned char *p = zero ? mspace_calloc(m, 1, n) : mspace_memalign(m, boundary, n);
			for (size_t k = 0; zero && p && k < n; k++)
				CHECK(!p[k]);
			if (p)
				fill_block(i, p, n, zero ? 16 : boundary);
			else
				refused++;
		} else if (rnd(3)) {
			check_block(i);
			mspace_free(m, block[i].p);
			block[i].p = NULL;
		} else {
			const size_t keep = n < block[i].size ? n : block[i].size;
			unsigned char *p = mspace_reallocalign(m, block[i].p, n, boundary);
			if (p) {
				for (size_t k = 0; k < keep; k++)
					CHECK(p[k] == block[i].fill);
				fill_block(i, p, n, boundary);
			} else {
				refused++;
				check_block(i);
			}
		}
		check_space(s, size);
		if (!(step % 64))
			for (int k = 0; k < BLOCKS; k++)
				if (block[k].p)
					check_block(k);
	}
	for (int i = 0; i < BLOCKS; i++)
		if (block[i].p)
			mspace_free(m, block[i].p);
	check_space(s, size);
	CHECK(mspace_is_heap_empty(m));
	struct malloc_managed_size stats;
	CHECK(!mspace_malloc_stats(m, &stats) && stats.current_inuse_size == 0 &&
	      stats.current_system_size == size && stats.max_system_size == size);
	/* Everything has joined again: one block can have nearly all of it. */
	void *all = mspace_malloc(m, size - size / 8 - 1024);
	CHECK(all);
	mspace_free(m, all);
	CHECK(!mspace_destroy(m));
	return refused;
}

int
main(void)
{
	static unsigned char memory[1 << 20] __attribute__((aligned(4096)));
	unsigned long refused = 0;

	for (unsigned k = 0; k < 24; k++) {
		const size_t size = k % 3 == 0 ? 8192 + rnd(4096) : k % 3 == 1 ? 65536 + rnd(999) : 900000;
		seed = k + 1;
		refused += random_run(memory + rnd(64), size, 6000);
	}
	step = 0;
	CHECK(refused > 100);			/* the full case was reached */

	/* Edges. */
	CHECK(!mspace_create(NULL, 4096) && !mspace_create(memory, 64));
	mspace m = mspace_create(memory, 4096);
	CHECK(m && !mspace_malloc(m, 4096) && !mspace_malloc(m, (size_t)-1));
	CHECK(!mspace_malloc(m, (size_t)-8) && !mspace_calloc(m, (size_t)-1 / 2, 4));
	CHECK(!mspace_memalign(m, 48, 16));	/* no power of two */
	/* size and boundary each in range, their sum more than 32 bits */
	for (size_t less = 0; less <= 256; less += 8) {
		CHECK(!mspace_memalign(m, (size_t)1 << 31, ((size_t)1 << 31) - less));
		CHECK(!mspace_reallocalign(m, NULL, ((size_t)1 << 31) - less, (size_t)1 << 31));
	}
	void *p = mspace_malloc(m, 0);
	CHECK(p && !mspace_is_heap_empty(m));
	mspace_free(m, NULL);
	mspace_free(m, p);
	CHECK(mspace_is_heap_empty(m));
	/* A block of 8 bytes less than a multiple of 16 costs one word more. */
	unsigned count = 0;
	while (mspace_malloc(m, 32 - WORD))
		count++;
	printf("mspace-test: 4096 bytes hold %u blocks of %u bytes\n", count, (unsigned)(32 - WORD));
	CHECK(count >= 4096 / 32 - 24);
	printf("mspace-test: PASS\n");
	return 0;
}
