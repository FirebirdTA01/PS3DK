/* mspace.c - heaps in memory areas of the program, <mspace.h>.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * The firmware's C library module has functions with these names, but nothing
 * loads that module for a program of ours.
 *
 * An area holds the space header, then chunks without gaps, then an empty end
 * chunk.  A chunk has two words in front of the caller's bytes: the size of
 * the chunk before it, which is valid only while that one is free and is
 * otherwise the last word of its bytes, and its own size with two flags.  So
 * a block in use costs one word.  Free chunks stand in lists by size class,
 * eight classes for each power of two; two levels of bit maps find the first
 * class that holds a chunk, so that no operation looks at more than one list.
 */
#include <mspace.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef MSPACE_HOST_TEST
typedef int space_lock;
static int  lock_create(space_lock *l) { *l = 0; return 0; }
static void lock_destroy(space_lock *l) { (void)l; }
static void lock(space_lock *l) { if ((*l)++) abort(); }
static void unlock(space_lock *l) { if (--*l) abort(); }
#else
#include <sys/mutex.h>
typedef sys_lwmutex_t space_lock;
static int lock_create(space_lock *l)
{
	const sys_lwmutex_attr_t attr = {
		SYS_LWMUTEX_ATTR_PROTOCOL, SYS_LWMUTEX_ATTR_RECURSIVE, "mspace"
	};
	return sysLwMutexCreate(l, &attr);
}
static void lock_destroy(space_lock *l) { sysLwMutexDestroy(l); }
static void lock(space_lock *l) { sysLwMutexLock(l, 0); }
static void unlock(space_lock *l) { sysLwMutexUnlock(l); }
#endif

#define WORD		sizeof(size_t)
#define UNIT		((size_t)16)
#define ROUND(n)	(((n) + UNIT - 1) & ~(UNIT - 1))
#define HEAD		(2 * WORD)	/* from a chunk to the caller's bytes */
#define CHUNK_MIN	ROUND(4 * WORD)
#define LARGEST		((size_t)1 << 31)
#define LEVELS_MAX	30

#define USED		((size_t)1)	/* this chunk */
#define PREV_USED	((size_t)2)	/* the chunk before it */
#define FLAGS		(USED | PREV_USED)

struct chunk {
	size_t prev_size;
	size_t size;
	struct chunk *next, *prev;	/* only in a free chunk */
};

struct space {
	space_lock lock;
	size_t capacity;
	size_t used;
	uint32_t levels;		/* bit l: level l has a free chunk */
	uint32_t level_count;
	struct level {
		uint32_t classes;	/* bit c: class c has a free chunk */
		struct chunk *list[8];
	} level[];
};

static size_t chunk_size(const struct chunk *c) { return c->size & ~FLAGS; }
static void *bytes_of(struct chunk *c) { return (char *)c + HEAD; }
static struct chunk *chunk_of(void *p) { return (struct chunk *)((char *)p - HEAD); }
static struct chunk *after(struct chunk *c) { return (struct chunk *)((char *)c + chunk_size(c)); }
static struct chunk *before(struct chunk *c) { return (struct chunk *)((char *)c - c->prev_size); }

static unsigned top_bit(uint32_t n) { return 31 - (unsigned)__builtin_clz(n); }

static void
class_of(size_t size, unsigned *level, unsigned *class)
{
	const uint32_t units = (uint32_t)(size / UNIT);

	if (units < 8) {
		*level = 0;
		*class = units;
	} else {
		const unsigned top = top_bit(units);
		*level = top - 2;
		*class = (units >> (top - 3)) & 7;
	}
}

static void
put_free(struct space *s, struct chunk *c, size_t size)
{
	unsigned l, k;

	c->size = size | PREV_USED;	/* two free chunks never touch */
	after(c)->prev_size = size;
	after(c)->size &= ~PREV_USED;
	class_of(size, &l, &k);
	c->prev = NULL;
	c->next = s->level[l].list[k];
	if (c->next)
		c->next->prev = c;
	s->level[l].list[k] = c;
	s->level[l].classes |= 1u << k;
	s->levels |= 1u << l;
}

static void
take_free(struct space *s, struct chunk *c)
{
	unsigned l, k;

	if (c->next)
		c->next->prev = c->prev;
	if (c->prev) {
		c->prev->next = c->next;
		return;
	}
	class_of(chunk_size(c), &l, &k);
	s->level[l].list[k] = c->next;
	if (!c->next && !(s->level[l].classes &= ~(1u << k)))
		s->levels &= ~(1u << l);
}

/* A free chunk of at least this size, still in its list. */
static struct chunk *
find_free(struct space *s, size_t size)
{
	unsigned l, k;
	size_t up = size;

	/* Round up to the start of a class: each chunk from there on fits. */
	if (size >= 8 * UNIT)
		up += (UNIT << (top_bit((uint32_t)(size / UNIT)) - 3)) - UNIT;
	class_of(up, &l, &k);
	if (l < s->level_count) {
		uint32_t classes = s->level[l].classes & (~0u << k);
		if (!classes) {
			const uint32_t levels = s->levels & (~1u << l);
			if (levels) {
				l = (unsigned)__builtin_ctz(levels);
				classes = s->level[l].classes;
			}
		}
		if (classes)
			return s->level[l].list[__builtin_ctz(classes)];
	}

	/* Nearly full: the class of the size itself may have one that fits. */
	class_of(size, &l, &k);
	if (l < s->level_count)
		for (struct chunk *c = s->level[l].list[k]; c; c = c->next)
			if (chunk_size(c) >= size)
				return c;
	return NULL;
}

/* Keeps the first bytes of a used chunk and frees the others. */
static void
cut(struct space *s, struct chunk *c, size_t size)
{
	size_t rest = chunk_size(c) - size;
	struct chunk *next = after(c);

	if (rest < CHUNK_MIN)
		return;
	c->size = size | (c->size & FLAGS);
	s->used -= rest;
	if (!(next->size & USED)) {
		rest += chunk_size(next);
		take_free(s, next);
	}
	put_free(s, after(c), rest);
}

static size_t
chunk_for(size_t size)
{
	if (size > LARGEST)
		return 0;
	size = ROUND(size + WORD);
	return size < CHUNK_MIN ? CHUNK_MIN : size;
}

static void *
allocate(struct space *s, size_t size, size_t boundary)
{
	const size_t need = chunk_for(size);

	if (!s || !need || boundary > LARGEST || (boundary & (boundary - 1)))
		return NULL;
	/* Room to move forward to the boundary, past a chunk of its own. */
	const size_t extra = boundary > UNIT ? boundary + CHUNK_MIN : 0;
	/* No heap has more; and with 32-bit words the sum could wrap. */
	if (need > LARGEST || extra > LARGEST - need)
		return NULL;
	struct chunk *c = find_free(s, need + extra);
	if (!c)
		return NULL;
	take_free(s, c);
	if (extra) {
		const size_t room = chunk_size(c);
		uintptr_t p = ((uintptr_t)bytes_of(c) + boundary - 1) & ~(uintptr_t)(boundary - 1);
		size_t lead = p - (uintptr_t)bytes_of(c);
		if (lead && lead < CHUNK_MIN)
			lead += boundary;
		if (lead) {
			struct chunk *front = c;
			c = (struct chunk *)((char *)c + lead);
			c->size = room - lead;
			put_free(s, front, lead);
		}
	}
	c->size |= USED;
	after(c)->size |= PREV_USED;
	s->used += chunk_size(c);
	cut(s, c, need);
	return bytes_of(c);
}

static void
release(struct space *s, struct chunk *c)
{
	size_t size = chunk_size(c);
	struct chunk *next = after(c);

	if (!(c->size & USED) || !(next->size & PREV_USED))
		abort();		/* freed twice, or not from here */
	s->used -= size;
	if (!(next->size & USED)) {
		size += chunk_size(next);
		take_free(s, next);
	}
	if (!(c->size & PREV_USED)) {
		c = before(c);
		size += chunk_size(c);
		take_free(s, c);
	}
	put_free(s, c, size);
}

/* Makes a used chunk larger where it is, if the one behind it is free. */
static int
grow(struct space *s, struct chunk *c, size_t need)
{
	struct chunk *next = after(c);
	const size_t more = chunk_size(next);

	if ((next->size & USED) || chunk_size(c) + more < need)
		return 0;
	take_free(s, next);
	c->size += more;
	after(c)->size |= PREV_USED;
	s->used += more;
	cut(s, c, need);
	return 1;
}

mspace
mspace_create(void *base, size_t capacity)
{
	const uintptr_t start = ((uintptr_t)base + UNIT - 1) & ~(uintptr_t)(UNIT - 1);
	const uintptr_t end = ((uintptr_t)base + capacity) & ~(uintptr_t)(UNIT - 1);
	struct space *s = (struct space *)start;
	unsigned l, k;

	if (!base || capacity > LARGEST || end <= start + CHUNK_MIN)
		return NULL;
	class_of(end - start, &l, &k);
	const size_t header = ROUND(sizeof(struct space) + (l + 1) * sizeof(struct level));
	if (l >= LEVELS_MAX || end - start < header + UNIT + 2 * CHUNK_MIN)
		return NULL;

	memset(s, 0, header);
	if (lock_create(&s->lock))
		return NULL;
	s->capacity = capacity;
	s->level_count = l + 1;

	/* The caller's bytes lie on 16 bytes, the chunk in front of them. */
	struct chunk *first = chunk_of((void *)(start + header + UNIT));
	struct chunk *last = chunk_of((void *)end);
	const size_t size = (uintptr_t)last - (uintptr_t)first;
	last->size = USED;
	put_free(s, first, size);
	return s;
}

int
mspace_destroy(mspace msp)
{
	struct space *s = msp;

	if (!s)
		return -1;
	lock_destroy(&s->lock);
	return 0;
}

void *
mspace_memalign(mspace msp, size_t boundary, size_t size)
{
	struct space *s = msp;

	if (!s)
		return NULL;
	lock(&s->lock);
	void *p = allocate(s, size, boundary);
	unlock(&s->lock);
	return p;
}

void *
mspace_malloc(mspace msp, size_t size)
{
	return mspace_memalign(msp, UNIT, size);
}

void *
mspace_calloc(mspace msp, size_t count, size_t size)
{
	size_t all;

	if (__builtin_mul_overflow(count, size, &all))
		return NULL;
	void *p = mspace_malloc(msp, all);
	return p ? memset(p, 0, all) : NULL;
}

void
mspace_free(mspace msp, void *ptr)
{
	struct space *s = msp;

	if (!s || !ptr)
		return;
	lock(&s->lock);
	release(s, chunk_of(ptr));
	unlock(&s->lock);
}

void *
mspace_reallocalign(mspace msp, void *ptr, size_t size, size_t boundary)
{
	struct space *s = msp;
	const size_t need = chunk_for(size);

	if (!ptr)
		return mspace_memalign(msp, boundary, size);
	if (!s || !need || (boundary & (boundary - 1)))
		return NULL;
	lock(&s->lock);
	struct chunk *c = chunk_of(ptr);
	void *p = ptr;
	if (!boundary || !((uintptr_t)ptr & (boundary - 1))) {
		if (chunk_size(c) >= need) {
			cut(s, c, need);
			goto out;
		}
		if (grow(s, c, need))
			goto out;
	}
	p = allocate(s, size, boundary);
	if (p) {
		const size_t have = chunk_size(c) - WORD;
		memcpy(p, ptr, have < size ? have : size);
		release(s, c);
	}
out:
	unlock(&s->lock);
	return p;
}

void *
mspace_realloc(mspace msp, void *ptr, size_t size)
{
	return mspace_reallocalign(msp, ptr, size, UNIT);
}

size_t
mspace_malloc_usable_size(void *ptr)
{
	return ptr ? chunk_size(chunk_of(ptr)) - WORD : 0;
}

int
mspace_is_heap_empty(mspace msp)
{
	const struct space *s = msp;

	return s && !s->used;
}

int
mspace_malloc_stats_fast(mspace msp, struct malloc_managed_size *size)
{
	const struct space *s = msp;

	if (!s || !size)
		return -1;
	size->max_system_size = s->capacity;
	size->current_system_size = s->capacity;
	size->current_inuse_size = s->used;
	return 0;
}

int
mspace_malloc_stats(mspace msp, struct malloc_managed_size *size)
{
	return mspace_malloc_stats_fast(msp, size);
}
