/* Execute the production allocator with only the Lv-2 boundary replaced.
 * Suppress target constructor registration and PPC-only .fini assembly;
 * sbrk_init itself, weak symbol resolution and allocator logic stay real.
 *
 * The mocks model an address reservation at `arena` and memory objects that
 * fail once AVAILABLE bytes are in use; map_memory checks that each object is
 * mapped at the top of the heap's mapped region (the heap stays contiguous). */
#include <errno.h>
#include <inttypes.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "heap-host.h"
#define constructor(priority) unused
#define asm(...)
#include SBRK_SOURCE
#undef asm
#undef constructor

#define MIB UINT64_C(1048576)
static unsigned char arena[16];          /* only its address is used */
#define AT(offset) ((caddr_t)((uintptr_t)arena + (uintptr_t)(offset)))
static uint64_t reserve_size, reserve_flags, memory_in_use, memory_flags;
static unsigned reserve_calls, memory_calls, map_calls, free_calls, tty_calls;
static uintptr_t next_map;
static char diagnostic[512];
static jmp_buf startup_exit;
static int startup_rc;
static int failures;
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "heap: FAIL line %d: %s\n", __LINE__, #x); ++failures; \
} } while (0)

int sys_mmapper_allocate_address(uint32_t size, uint64_t flags, uint32_t alignment, sys_addr_t *addr)
{
    ++reserve_calls;
    CHECK(alignment == 0);
    reserve_size = size;
    reserve_flags = flags;
    *addr = (uintptr_t)arena;
    next_map = (uintptr_t)arena;
    return ADDR_ERROR;
}
int sys_mmapper_allocate_memory(size_t size, uint64_t flags, sys_memory_t *id)
{
    ++memory_calls;
    memory_flags = flags;
    if (memory_in_use + size > (uint64_t)AVAILABLE) return (int)0x80010004;   /* ENOMEM */
    memory_in_use += size;
    *id = memory_calls;
    return 0;
}
int sys_mmapper_map_memory(sys_addr_t addr, sys_memory_t id, uint64_t flags)
{
    (void)id;
    ++map_calls;
    CHECK(flags == SYS_MEMORY_PROT_READ_WRITE);
    CHECK(addr == next_map);
    if (MAP_ERROR) return MAP_ERROR;
    return 0;
}
int sys_mmapper_free_memory(sys_memory_t id) { (void)id; ++free_calls; return 0; }
int sysTtyWrite(int channel, const void *text, uint32_t len, uint32_t *written)
{
    CHECK(channel == 2);
    CHECK(len < sizeof(diagnostic));
    ++tty_calls;
    if (len >= sizeof(diagnostic)) len = sizeof(diagnostic) - 1;
    memcpy(diagnostic, text, len);
    diagnostic[len] = '\0';
    *written = len;
    return 0;
}
void sysProcessExit(int code)
{
    startup_rc = code;
    longjmp(startup_exit, 1);
}

/* sbrk(incr) and, when it succeeds, account the pages it maps */
static caddr_t grow(struct _reent *r, ptrdiff_t incr)
{
    uint64_t before = memory_in_use;
    caddr_t p = __librt_sbrk_r(r, incr);
    if (p != (caddr_t)-1) next_map += (uintptr_t)(memory_in_use - before);
    return p;
}

int main(void)
{
    struct _reent r = {0};
    const uint64_t page = PAGE;
    int terminated = setjmp(startup_exit);
    /* The query exists and reports 0 until the heap is ready. */
    CHECK(&__ps3tc_heap_capacity != NULL);
    CHECK(__ps3tc_heap_capacity() == 0);
    if (!terminated) sbrk_init();
    if (EXPECT_FAILURE) {
        CHECK(terminated && startup_rc == 1);
        CHECK(tty_calls == 1);
        CHECK(strstr(diagnostic, "PS3TC heap: startup failure") != NULL);
        CHECK(strstr(diagnostic, "requested=") != NULL);
        CHECK(strstr(diagnostic, "reason=" EXPECT_REASON) != NULL);
        CHECK(reserve_calls == EXPECT_RESERVE_CALLS);
        CHECK(memory_calls == 0);
        CHECK(__ps3tc_heap_capacity() == 0);
    } else {
        CHECK(!terminated);
        CHECK(__ps3tc_heap_capacity() == (uint64_t)EXPECT_CAPACITY);
        /* address space reserved, no memory taken at start */
        CHECK(reserve_calls == 1 && reserve_size == (uint64_t)EXPECT_RESERVE);
        CHECK(reserve_flags == ((page == 0x10000 ? SYS_MEMORY_PAGE_SIZE_64K : SYS_MEMORY_PAGE_SIZE_1M) | SYS_MEMORY_ACCESS_RIGHT_ANY));
        CHECK(memory_calls == 0 && memory_in_use == 0);
        CHECK(tty_calls == 0);
        CHECK(__librt_sbrk_r(&r, 0) == (caddr_t)arena);
        CHECK(memory_calls == 0);
        if (MAP_ERROR) {
            /* a refused mapping frees its memory object and reports once */
            CHECK(grow(&r, 100) == (caddr_t)-1);
            CHECK(r._errno == ENOMEM && free_calls == 1 && tty_calls == 1);
            CHECK(strstr(diagnostic, "reason=memory error=") != NULL);
        } else {
            /* the first byte maps one page; growth inside it maps nothing */
            CHECK(grow(&r, 100) == (caddr_t)arena);
            CHECK(memory_calls == 1 && map_calls == 1 && memory_in_use == page);
            CHECK(memory_flags == (page == 0x10000 ? SYS_MEMORY_PAGE_SIZE_64K : SYS_MEMORY_PAGE_SIZE_1M));
            CHECK(grow(&r, (ptrdiff_t)page - 100) == AT(100));
            CHECK(memory_calls == 1);
            /* a large step maps whole pages in one object */
            CHECK(grow(&r, (ptrdiff_t)(3 * page + 1)) == AT(page));
            CHECK(memory_calls == 2 && memory_in_use == 5 * page);
            /* a lower break keeps its pages; growing back maps nothing */
            CHECK(__librt_sbrk_r(&r, -(ptrdiff_t)(4 * page + 1)) == (caddr_t)arena);
            CHECK(memory_in_use == 5 * page);
            CHECK(grow(&r, (ptrdiff_t)(5 * page)) == (caddr_t)arena);
            CHECK(memory_calls == 2);
            CHECK(tty_calls == 0);
            /* run out: the limit, or the system's memory, whichever comes first */
            uint64_t room = (uint64_t)EXPECT_CAPACITY - 5 * page;
            int limit_first = (uint64_t)AVAILABLE >= (uint64_t)EXPECT_CAPACITY;
            /* past the limit, or within it but past the memory left */
            uint64_t ask = limit_first ? room + 1 : (uint64_t)AVAILABLE - 5 * page + 1;
            CHECK(grow(&r, (ptrdiff_t)ask) == (caddr_t)-1);
            CHECK(r._errno == ENOMEM && tty_calls == 1);
            CHECK(strstr(diagnostic, "PS3TC heap: exhausted") != NULL);
            if (limit_first) {
                char expected[160];
                snprintf(expected, sizeof(expected), "break=%" PRIu64 " mapped=%" PRIu64 " capacity=%" PRIu64 " reason=limit",
                         5 * page, 5 * page, (uint64_t)EXPECT_CAPACITY);
                CHECK(strstr(diagnostic, expected) != NULL);
                /* up to the limit exactly still works */
                CHECK(grow(&r, (ptrdiff_t)room) == AT(5 * page));
                CHECK(grow(&r, 1) == (caddr_t)-1 && tty_calls == 1);
            } else {
                CHECK(strstr(diagnostic, "reason=memory error=0x80010004") != NULL);
                CHECK(memory_in_use == 5 * page);
            }
            CHECK(__librt_sbrk_r(&r, PTRDIFF_MIN) == (caddr_t)arena);
            CHECK(__librt_sbrk_r(&r, PTRDIFF_MAX) == (caddr_t)-1);
            CHECK(tty_calls == 1);
        }
        CHECK(__ps3tc_heap_capacity() == (uint64_t)EXPECT_CAPACITY);
    }
    if (!failures) puts("librt-heap: PASS");
    return failures ? 1 : 0;
}
