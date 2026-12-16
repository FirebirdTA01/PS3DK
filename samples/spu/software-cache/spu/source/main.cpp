// software-cache - SPU side.  Nothing here starts a DMA transfer for the data:
// the classes of <cell/swcache.h> do.

#include <stdint.h>
#include <string.h>

#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include <cell/swcache.h>

#include "shared.h"

using namespace cell::swcache;

typedef DefaultCache<DefaultHeap> Cache;

static Job job;
static Result result;
static uint8_t heap[24 * 1024] __attribute__((aligned(128)));

#define CHECK(condition) check((condition), __LINE__)
static void check(bool ok, unsigned int line)
{
    result.checks++;
    if (!ok && !result.failures++)
        result.firstLine = line;
}

static void read(void *ls, uint32_t ea, uint32_t size)
{
    mfc_get(ls, ea, (size + 15) & ~15u, 0, 0, 0);
    cellDmaWaitTagStatusAll(1);
}

static bool same(const void *a, uint32_t ea, uint32_t size)
{
    static uint8_t copy[64] __attribute__((aligned(16)));
    read(copy, ea & ~15u, size + (ea & 15));
    return !memcmp(a, copy + (ea & 15), size);
}

// ---------------------------------------------------------------- Pointer
static void testPointer()
{
    Pointer<Node, RW_MODE> node((Node *)job.nodes);
    int count = 0, sum = 0;
    while (node) {
        sum += node->value;
        node->visits++;
        count++;
        Pointer<Node, RW_MODE> next = node->next;
        if (!next)
            break;
        node = next;
    }
    CHECK(count == NODES);
    CHECK(sum == 3 * (NODES - 1) * NODES / 2 + NODES);

    // Two Pointers to one object see one copy; the read-only one becomes
    // writable with it.
    Pointer<Node> alias(node);
    CHECK(&*alias == &*node);
    node->visits += 10;
    CHECK(alias->visits == node->visits);
    CHECK(alias == node && !(alias != node));

    Pointer<Node> nothing;
    CHECK(!nothing);
    nothing = (Node *)job.nodes;
    CHECK(nothing->value == 1);
    Pointer<Node> second = nothing + 1;
    CHECK(second->value == 4 && second > nothing && second - 1 == nothing);
    ++nothing;
    CHECK(nothing == second && (nothing++)->value == 4 && nothing->value == 7);

    // A member that came with the structure has to be grabbed.
    Pointer<Node> first((Node *)job.nodes);
    {
        Pointer<Node>::Grab hold(first->next);
        CHECK(first->next->value == 7 * 3 + 1);
    }

    // An object of this program stays where it is.
    static Node local;
    local.value = 77;
    Pointer<Node, RW_MODE> inner(&local);
    CHECK(&*inner == &local && inner->value == 77);
}

// The program changes the links of objects while they are in the cache.  An
// assignment to a link stores the main memory address and holds no reference.
static void testRelink()
{
    uint32_t last = 0;
    {
        Pointer<Link, RW_MODE> link((Link *)job.links);
        while (link) {
            Pointer<Link, RW_MODE> next = link->next;
            link->next = link->prev;
            link->prev = next;
            last = link.__ea();
            link = next;
        }
    }

    // A header of this program in front of the list, and out again.
    Link head;
    head.next = (Link *)last;
    {
        Pointer<Link> first(&head);
        Pointer<Link>::Grab hold(head.next, 1);
        CHECK(head.next->value == LINKS && head.next->prev == 0);
        head.next->prev = first;
        CHECK(head.next->prev == &head);
        head.next->prev = (Link *)0;
    }

    // The local address of a cached object turns into its main memory address.
    {
        Pointer<Link, RW_MODE> a((Link *)last);
        Pointer<Link, RW_MODE> b = a->next;
        a->next = &*b;
        CHECK((uint32_t)&*b < 0x40000 && a->next == b && a->next.__ea() > 0x3ffff);
    }

    PlainLink *link = (PlainLink *)job.plainLinks;
    CELL_SWCACHE_PATCH_OBJECT_AND_BLOCK(PlainLink, link);
    for (;;) {
        PlainLink *next = link->next;
        link->next = link->prev;
        if (next) {
            CELL_SWCACHE_PATCH_OBJECT_AND_BLOCK(PlainLink, next);
            link->prev = next;      // a local address, until the block ends
            PlainLink *&field = link->prev;
            CELL_SWCACHE_PATCH_CONST_OBJECT_AND_BLOCK(PlainLink, field);
            CHECK(field == next && field->value == link->value + 1);
        } else {
            link->prev = 0;
            break;
        }
        CHECK((uint32_t)link->prev > 0x3ffff && link->prev == next);
        link = next;
        CELL_SWCACHE_REPATCH_AND_BLOCK(link);
    }
    CHECK(link->value == LINKS);
}

// Writes go to main memory only with the write attribute.
static void testWriteModes()
{
    Pointer<uint32_t> value((uint32_t *)job.readOnly);
    *value = 5;
    value.flush();
    static const uint32_t old = 201;
    CHECK(same(&old, job.readOnly, 4));
    value.setWritable();
    *value = 6;
    value.flush();
    static const uint32_t changed = 6;
    CHECK(same(&changed, job.readOnly, 4));
    *value = 201;
}

// An object at an odd address with an odd size: its neighbours stay.
static void testOdd()
{
    OddBody *body = (OddBody *)job.odd;
    CELL_SWCACHE_PATCH_OBJECT_AND_BLOCK(OddBody, body);
    CHECK((uint32_t)body < 0x40000 && (((uint32_t)body ^ job.odd) & 15) == 0);
    for (int i = 0; i < 37; i++) {
        CHECK(body->byte[i] == i + 1);
        body->byte[i] = (uint8_t)(body->byte[i] * 2);
    }
    // Somebody else changes the bytes on both sides while the object is here.
    // (The low four address bits of both ends of a transfer have to agree.)
    static uint8_t other[64] __attribute__((aligned(16)));
    const uint32_t before = job.odd - 1, after = job.odd + 37;
    uint8_t *const b = other + (before & 15), *const a = other + 32 + (after & 15);
    *b = 0xb1;
    *a = 0xa1;
    mfc_put(b, before, 1, 0, 0, 0);
    mfc_put(a, after, 1, 0, 0, 0);
    cellDmaWaitTagStatusAll(1);
    CELL_SWCACHE_FLUSH(body);
    CHECK(same(body, job.odd, 37));
    CHECK(same(b, before, 1) && same(a, after, 1));
}

// ------------------------------------------------------------ PatchObject
static void testPatch()
{
    PlainNode *node = (PlainNode *)job.plainNodes;
    int count = 0, sum = 0;
    {
        CELL_SWCACHE_PATCH_OBJECT_AND_BLOCK(PlainNode, node);
        for (;;) {
            sum += node->value;
            node->visits++;
            count++;
            if (!node->next)
                break;
            node = node->next;
            CELL_SWCACHE_REPATCH_AND_BLOCK(node);
        }
    }
    // Behind the block the pointer is a main memory address again.
    CHECK((uint32_t)node == job.plainNodes + (PLAIN_NODES - 1) * sizeof(PlainNode));
    CHECK(count == PLAIN_NODES);
    CHECK(sum == PLAIN_NODES * 10 + PLAIN_NODES * (PLAIN_NODES - 1) / 2);

    PlainNode *none = 0;
    CELL_SWCACHE_PATCH_CONST_OBJECT_AND_BLOCK(PlainNode, none);
    CHECK(none == 0);
}

// Many more objects than the heap can hold: unused ones are written back.
static void testReplacement()
{
    // This one is in use all the time, so it stays.
    Pointer<Node, RW_MODE> held((Node *)job.nodes);
    Node *const where = &*held;
    const int visits = held->visits;
    held->visits = 1234;
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < BLOCKS; i++) {
            Block *block = (Block *)job.blocks + (i * 37) % BLOCKS;
            const uint32_t base = ((i * 37) % BLOCKS) * 1000;
            CELL_SWCACHE_PATCH_OBJECT_AND_BLOCK(Block, block);
            CHECK(block->word[0] == base && block->word[30] == base + 30);
            CHECK(block->word[5] == base + 5 + round);
            if (!round)
                block->word[5]++;
        }
    CHECK(&*held == where && where->value == 1 && where->visits == 1234);
    where->visits = visits;
    for (int i = 0; i < BLOCKS; i += 3) {
        Pointer<Block, RW_MODE> block((Block *)job.blocks + i);
        block->word[31] += 2;
    }
}

// ---------------------------------------------------------------- Variable
static void testVariable()
{
    {
        Variable<uint32_t, RW_MODE> one((uint32_t *)job.variable);
        CHECK(one && *one == 101);
        *one += 1000;
        one.flush();
        static const uint32_t changed = 1101;
        CHECK(same(&changed, job.variable, 4));
    }
    {
        Variable<uint32_t, RW_MODE> two((uint32_t *)job.variable + 1);
        *two += 1000;
        Variable<uint32_t> three((uint32_t *)job.variable + 2);
        CHECK(*three == 103);
        *three = 9;             // a read-only copy is not written back
    }
}

// ------------------------------------------------------- virtual functions
int Shape::area()    { return 1000 + number; }
int Shape::corners() { return 0; }
int Square::area()   { return side * side; }
int Box::area()      { return fill[0] + fill[9] - 14 + width * height; }
int Box::corners()   { return 8; }

static Vtab *makeTable(uint16_t id, Vtab *ppuTable)
{
    switch (id) {
    case ID_SHAPE:
        return ClassIdTabHeader::buildVtable(id, ppuTable, sizeof(Shape),
                                             CELL_SWCACHE_VFUNC(Shape::area),
                                             CELL_SWCACHE_VFUNC(Shape::corners), 0);
    case ID_SQUARE:
        return ClassIdTabHeader::buildVtable(id, ppuTable, sizeof(Square),
                                             CELL_SWCACHE_VFUNC(Square::area),
                                             CELL_SWCACHE_VFUNC(Shape::corners), 0);
    case ID_BOX:
        return ClassIdTabHeader::buildVtable(id, ppuTable, sizeof(Box),
                                             CELL_SWCACHE_VFUNC(Box::corners),
                                             CELL_SWCACHE_VFUNC(Box::area), 0);
    }
    return 0;
}

static void testVirtual()
{
    if (!job.shapeTable)
        return;
    static union {
        vec_uint4 line[1];
        char bytes[sizeof(ShapeTable) + 15];
    } table;
    read(&table, job.shapeTable, job.shapeTableSize);
    ClassIdTabHeader::setClassIdTabOnSPU((ClassIdTabHeader *)(void *)&table);
    ClassIdTabHeader::setFpBuildVtable(makeTable);

    static const int areas[SHAPES] = { 1001, 81, 42 };
    static const int corners[SHAPES] = { 0, 0, 8 };
    for (int i = 0; i < SHAPES; i++) {
        {
            Pointer<Shape, RW_MODE, HAS_VTABLE> shape((Shape *)job.shapes[i]);
            CHECK(shape->area() == areas[i]);
            CHECK(shape->corners() == corners[i]);
            shape->calls++;
            shape.flush();
            CHECK(shape->area() == areas[i]);
        }
        Shape *shape = (Shape *)job.shapes[i];
        CELL_SWCACHE_PATCH_VCLASS(Shape, shape);
        CHECK(shape->area() == areas[i]);
        shape->calls += 2;
    }
}

// ------------------------------------------------- the cache and the heap
static void testCache()
{
    unsigned int tag = 3;
    uint32_t ea = 0;
    void *ptr = 0;
    CHECK(Cache::grab(ptr, 4, 0, tag, ea) == (int)CELL_SWCACHE_ERROR_NULL_POINTER);
    ptr = &ea;
    CHECK(Cache::grab(ptr, 4, 0, tag, ea) == (int)CELL_SWCACHE_ERROR_NON_CACHED_POINTER);
    CHECK(Cache::release(&ea) == (int)CELL_SWCACHE_ERROR_NON_CACHED_POINTER);
    CHECK(Cache::release((void *)0x50000) == (int)CELL_SWCACHE_ERROR_INVAL);

    // 20 KB in one piece, at an address that ends with 4.
    ptr = (void *)job.large;
    CHECK(Cache::grab(ptr, LARGE_WORDS * 4, IS_WRITABLE, tag, ea) ==
          (int)CELL_SWCACHE_ERROR_NOMEM || ((uint32_t)ptr & 15) == 4);
    if ((uint32_t)ptr < 0x40000) {
        CHECK(ea == job.large);
        CHECK(Cache::waitForGrab(ptr) == DMA_COMPLETED && Cache::waitForGrab(ptr) == CELL_OK);
        CHECK(Cache::verifyGrab(ptr) == CELL_OK && Cache::getDmaTag(ptr) == 3);
        uint32_t *word = (uint32_t *)ptr;
        unsigned int wrong = 0;
        for (int i = 0; i < LARGE_WORDS; i++) {
            wrong += word[i] != ((uint32_t)(i + 1) ^ 0x5500);
            word[i] += i;
        }
        CHECK(wrong == 0);
        void *again = Cache::grabIfCached((void *)job.large, 0);
        CHECK(again == ptr);
        unsigned int queryTag = 0;
        uint32_t queryEa = 0;
        CHECK(Cache::query(ptr, 4, queryTag, queryEa) == (int)(CACHED | IS_WRITABLE) &&
              queryEa == job.large && queryTag == 3);
        CHECK(Cache::release(ptr) == CELL_OK && Cache::release(again) == CELL_OK);
    } else {
        CHECK(false);
    }
    CHECK(Cache::grabIfCached((void *)(job.blocks + 16), 0) == 0);

    // An object in a buffer of this program.
    static vec_uint4 buffer[2];
    read(buffer, job.blocks, sizeof(buffer));
    ptr = buffer;
    tag = 4;
    CHECK(Cache::grabWithNoAlloc(ptr, job.blocks + 4, 32, 0, tag) ==
          (int)CELL_SWCACHE_ERROR_ALIGN);
    const int ret = Cache::grabWithNoAlloc(ptr, job.blocks, 32, IS_WRITABLE, tag);
    CHECK(ret > 0 && ((ret & 3) == CACHED || ptr == buffer));
    uint32_t *word = (uint32_t *)ptr;
    Pointer<uint32_t> alias((uint32_t *)job.blocks);
    CHECK(&*alias == word);
    word[1] += 50;
    Cache::flushAll(5);
    CHECK(same(word, job.blocks, 32));
    word[1] += 7;               // not flushed: the next line takes it back
    Cache::refreshAll(5);
    CHECK(word[1] == 51);
    word[1] = 1;
    CHECK(Cache::release(ptr) == CELL_OK);
}

static void testHeap()
{
    static uint8_t area[256] __attribute__((aligned(16)));
    CHECK(DefaultHeap::initialize(0, 256) == (int)CELL_SWCACHE_ERROR_NULL_POINTER);
    CHECK(DefaultHeap::initialize(area + 4, 128) == (int)CELL_SWCACHE_ERROR_ALIGN);
    CHECK(DefaultHeap::initialize(area, sizeof(area)) == CELL_OK);
    void *a = DefaultHeap::malloc(40), *b = DefaultHeap::malloc(40), *c = DefaultHeap::malloc(40);
    CHECK(a && b && c && !((uint32_t)b & 15) && !DefaultHeap::malloc(80));
    CHECK(DefaultHeap::isContiguous(a, b) && !DefaultHeap::isContiguous(a, c));
    DefaultHeap::free(b);
    CHECK(DefaultHeap::isAllocated(a) && !DefaultHeap::isAllocated(b));
    void *d = DefaultHeap::malloc(48);
    CHECK(d == b);
    CHECK(DefaultHeap::coalesce(a, d) >= 88);
    DefaultHeap::free(a);
    CHECK(DefaultHeap::malloc(100) == a);
    CHECK(DefaultHeap::realloc(a, 20) == a && DefaultHeap::malloc(48) != 0);
    DefaultHeap::finalize();
}

int main(uint64_t jobEa, uint64_t, uint64_t, uint64_t)
{
    read(&job, (uint32_t)jobEa, sizeof(job));

    testHeap();
    CHECK(Cache::initialize(heap, 100) == (int)CELL_SWCACHE_ERROR_NOMEM);
    CHECK(DMATag::finalize() == (int)CELL_SWCACHE_ERROR_PERM);
    CHECK(DMATag::initialize(32) == (int)CELL_SWCACHE_ERROR_INVAL);
    CHECK(CacheResource<Cache>::initialize(heap, sizeof(heap)) == CELL_OK);
    DMATag::reserveChannels(1);     // this program uses tag 0

    testCache();
    testPointer();
    testWriteModes();
    testOdd();
    testPatch();
    testRelink();
    testReplacement();
    testVariable();
    testVirtual();
    Cache::finalCheck();
    CHECK(CacheResource<Cache>::finalize() == CELL_OK);

    result.done = 0xcafe;
    mfc_put(&result, job.result, sizeof(result), 0, 0, 0);
    cellDmaWaitTagStatusAll(1);
    sys_spu_thread_exit(0);
}
