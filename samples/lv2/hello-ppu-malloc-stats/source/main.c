/* hello-ppu-malloc-stats - how much memory malloc and an mspace have.
 *
 * Takes the numbers before, with and after a large allocation, and checks
 * that each field follows it: the memory in use goes up and down again, the
 * maximum stays. */

#include <malloc.h>
#include <mspace.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK (256 * 1024)

static uint8_t area[1024 * 1024] __attribute__((aligned(4096)));
static int failures;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("malloc-stats: FAIL: %s\n", what);
        failures++;
    }
}

static void show(const char *name, const struct malloc_managed_size *s)
{
    printf("  %-14s max %7lu, system %7lu, in use %7lu\n", name,
           (unsigned long)s->max_system_size, (unsigned long)s->current_system_size,
           (unsigned long)s->current_inuse_size);
}

/* The rules hold for malloc and for an mspace. */
static void check_three(const struct malloc_managed_size *before,
                        const struct malloc_managed_size *with,
                        const struct malloc_managed_size *after)
{
    show("before", before);
    show("with 256 KB", with);
    show("after free", after);
    check(with->current_inuse_size >= before->current_inuse_size + BLOCK &&
          with->current_inuse_size < before->current_inuse_size + BLOCK + 4096,
          "the memory in use grows by the block");
    check(after->current_inuse_size < before->current_inuse_size + 4096,
          "free gives it back");
    check(with->max_system_size >= with->current_system_size &&
          with->current_system_size >= with->current_inuse_size, "max >= system >= in use");
    check(after->max_system_size >= with->max_system_size, "the maximum stays");
}

int main(void)
{
    struct malloc_managed_size before, with, after, fast;

    printf("malloc-stats: start\n");

    printf("malloc:\n");
    free(malloc(16));
    check(malloc_stats(&before) == 0, "malloc_stats");
    void *block = malloc(BLOCK);
    check(block != NULL, "malloc");
    malloc_stats(&with);
    check(malloc_stats_fast(&fast) == 0 && !memcmp(&fast, &with, sizeof fast),
          "malloc_stats_fast gives the same");
    check(malloc_usable_size(block) >= BLOCK, "malloc_usable_size");
    free(block);
    malloc_stats(&after);
    check_three(&before, &with, &after);

    printf("mspace of 1 MB:\n");
    mspace space = mspace_create(area, sizeof area);
    check(space != NULL, "mspace_create");
    if (space) {
        check(mspace_malloc_stats(space, &before) == 0, "mspace_malloc_stats");
        block = mspace_malloc(space, BLOCK);
        check(block != NULL, "mspace_malloc");
        mspace_malloc_stats(space, &with);
        check(mspace_malloc_stats_fast(space, &fast) == 0, "mspace_malloc_stats_fast");
        show("fast", &fast);
        mspace_free(space, block);
        mspace_malloc_stats(space, &after);
        check_three(&before, &with, &after);
        check(with.max_system_size <= sizeof area, "an mspace stays in its area");
        mspace_destroy(space);
    }

    /* A block that keeps its bytes and gets a new alignment. */
    uint8_t *p = reallocalign(NULL, 100, 128);
    check(p && !((uintptr_t)p & 127), "reallocalign from nothing");
    for (int i = 0; p && i < 100; i++)
        p[i] = (uint8_t)(i * 7);
    p = reallocalign(p, 100000, 4096);
    check(p && !((uintptr_t)p & 4095), "reallocalign to 4096");
    int wrong = 0;
    for (int i = 0; p && i < 100; i++)
        wrong += p[i] != (uint8_t)(i * 7);
    check(!wrong, "reallocalign keeps the bytes");
    free(p);

    printf("%s\n", failures ? "malloc-stats: FAIL" : "malloc-stats: PASS");
    return failures != 0;
}
