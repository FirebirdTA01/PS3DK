// software-cache - PPU side: makes the data, runs the SPU program, checks it.

#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/spu.h>

#include "shared.h"
#include "software_cache_spu_bin.h"

#if !defined(__LP64__)
extern "C" char _ZTV5Shape[], _ZTV6Square[], _ZTV3Box[];
#endif

int Shape::area() { return 1000 + number; }
int Shape::corners() { return 0; }
int Square::area() { return side * side; }
int Box::area() { return width * height; }
int Box::corners() { return 8; }

static Node nodes[NODES] __attribute__((aligned(16)));
static PlainNode plainNodes[PLAIN_NODES] __attribute__((aligned(16)));
static Link links[LINKS] __attribute__((aligned(16)));
static PlainLink plainLinks[LINKS] __attribute__((aligned(16)));
static Odd odd __attribute__((aligned(16)));
static Block blocks[BLOCKS] __attribute__((aligned(16)));
static uint32_t large[LARGE_WORDS + 8] __attribute__((aligned(16)));
static uint32_t variable[8] __attribute__((aligned(16)));
static uint32_t readOnly[8] __attribute__((aligned(16)));
static ShapeTable shapeTable __attribute__((aligned(16)));
static Job job;
static volatile Result result;

static int failures;

// The lists with two directions jump through memory too.
static int place(int i)
{
    return (i * 7) % LINKS;
}

static uint32_t ea(const volatile void *p)
{
    return (uint32_t)(uintptr_t)p;
}

static void expect(const char *what, long got, long want)
{
    if (got == want)
        return;
    if (failures++ < 10)
        printf("software-cache: FAIL %s: %ld, expected %ld\n", what, got, want);
}

static void call(const char *what, int rc)
{
    if (rc) {
        printf("software-cache: FAIL %s: 0x%08x\n", what, (unsigned)rc);
        failures++;
    }
}

int main()
{
    printf("software-cache: start\n");

    // The lists jump through memory, so neighbours are not read in order.
    for (int i = 0; i < NODES; i++) {
        nodes[i].value = i * 3 + 1;
        nodes[i].visits = 0;
        nodes[i].next = 0;
    }
    for (int i = 0; i < NODES - 1; i++)
        nodes[(i * 7) % NODES].next = &nodes[((i + 1) * 7) % NODES];
    for (int i = 0; i < PLAIN_NODES; i++) {
        plainNodes[i].value = i + 10;
        plainNodes[i].visits = 0;
        plainNodes[i].pad = 0x5a5a;
        plainNodes[i].next = i + 1 < PLAIN_NODES ? ea(&plainNodes[i + 1]) : 0;
    }
    for (int i = 0; i < LINKS; i++) {
        links[place(i)].value = plainLinks[place(i)].value = i + 1;
        if (i) {
            links[place(i)].prev = &links[place(i - 1)];
            plainLinks[place(i)].prev = ea(&plainLinks[place(i - 1)]);
        }
        if (i + 1 < LINKS) {
            links[place(i)].next = &links[place(i + 1)];
            plainLinks[place(i)].next = ea(&plainLinks[place(i + 1)]);
        }
    }
    memset(&odd, 0xee, sizeof(odd));
    for (int i = 0; i < 37; i++)
        odd.body[i] = (uint8_t)(i + 1);
    for (int i = 0; i < BLOCKS; i++)
        for (int k = 0; k < 32; k++)
            blocks[i].word[k] = i * 1000 + k;
    for (int i = 0; i < LARGE_WORDS + 8; i++)
        large[i] = i ^ 0x5500;
    for (int i = 0; i < 8; i++) {
        variable[i] = 100 + i;
        readOnly[i] = 200 + i;
    }

    static Shape shape(1);
    static Square square(2, 9);
    static Box box(3, 6, 7);
    Shape *volatile shapes[SHAPES] = { &shape, &square, &box };
    uint32_t tables[SHAPES] = { 0, 0, 0 };

    job.nodes = ea(nodes);
    job.plainNodes = ea(plainNodes);
    job.links = ea(links);
    job.plainLinks = ea(plainLinks);
    job.odd = ea(odd.body);
    job.blocks = ea(blocks);
    job.large = ea(large + 1);
    job.variable = ea(&variable[1]);
    job.readOnly = ea(&readOnly[1]);
    job.result = ea(&result);
#if !defined(__LP64__)
    // A 64-bit address of the virtual table does not fit the SPU layout.
    shapeTable.add(_ZTV5Shape, ID_SHAPE);
    shapeTable.add(_ZTV6Square, ID_SQUARE);
    shapeTable.add(_ZTV3Box, ID_BOX);
    job.shapeTable = ea(&shapeTable);
    job.shapeTableSize = shapeTable.getSize();
    for (int i = 0; i < SHAPES; i++) {
        job.shapes[i] = ea(shapes[i]);
        memcpy(&tables[i], (void *)shapes[i], 4);
    }
#endif
    __sync_synchronize();

    sysSpuImage image;
    u32 group = 0, thread = 0, cause = 0, status = 0;
    call("sysSpuInitialize", sysSpuInitialize(6, 0));
    call("sysSpuImageImport", sysSpuImageImport(&image, software_cache_spu_bin, 0));
    sysSpuThreadGroupAttribute groupAttr;
    memset(&groupAttr, 0, sizeof(groupAttr));
    groupAttr.nsize = 6;
    groupAttr.name = "cache";
    call("sysSpuThreadGroupCreate", sysSpuThreadGroupCreate(&group, 1, 100, &groupAttr));
    sysSpuThreadAttribute threadAttr;
    memset(&threadAttr, 0, sizeof(threadAttr));
    threadAttr.nsize = 6;
    threadAttr.name = "cache";
    threadAttr.option = SPU_THREAD_ATTR_NONE;
    sysSpuThreadArgument arg;
    memset(&arg, 0, sizeof(arg));
    arg.arg0 = ea(&job);
    call("sysSpuThreadInitialize",
         sysSpuThreadInitialize(&thread, group, 0, &image, &threadAttr, &arg));
    if (failures)
        return 1;
    call("sysSpuThreadGroupStart", sysSpuThreadGroupStart(group));
    call("sysSpuThreadGroupJoin", sysSpuThreadGroupJoin(group, &cause, &status));
    sysSpuThreadGroupDestroy(group);
    sysSpuImageClose(&image);
    __sync_synchronize();

    expect("thread group ended with exit", cause, SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT);
    expect("SPU checks that failed", result.failures, 0);
    expect("line of the first failed SPU check", result.firstLine, 0);
    expect("SPU program reached its end", result.done, 0xcafe);

    for (int i = 0; i < NODES; i++) {
        expect("node visits", nodes[i].visits, i == ((NODES - 1) * 7) % NODES ? 11 : 1);
        expect("node value", nodes[i].value, i * 3 + 1);
    }
    for (int i = 0; i < PLAIN_NODES; i++) {
        expect("plain node visits", plainNodes[i].visits, 1);
        expect("plain node link", plainNodes[i].next,
               i + 1 < PLAIN_NODES ? ea(&plainNodes[i + 1]) : 0);
        expect("plain node padding", plainNodes[i].pad, 0x5a5a);
    }
    for (int i = 0; i < LINKS; i++) {
        const int at = place(i);
        const int before = i + 1 < LINKS ? place(i + 1) : -1, after = i ? place(i - 1) : -1;
        uint32_t words[5];      // value, prev, its SPU word, next, its SPU word
        memcpy(words, &links[at], sizeof(words));
        expect("link value", words[0], i + 1);
        expect("link to the one before", words[1], before < 0 ? 0 : ea(&links[before]));
        expect("link to the next", words[3], after < 0 ? 0 : ea(&links[after]));
        expect("SPU words of the links", words[2] | words[4], 0);
        expect("plain link value", plainLinks[at].value, i + 1);
        expect("plain link to the one before", plainLinks[at].prev,
               before < 0 ? 0 : ea(&plainLinks[before]));
        expect("plain link to the next", plainLinks[at].next,
               after < 0 ? 0 : ea(&plainLinks[after]));
    }
    for (int i = 0; i < 5; i++)
        expect("byte before the odd object", odd.before[i], i == 4 ? 0xb1 : 0xee);
    for (int i = 0; i < 37; i++)
        expect("odd object", odd.body[i], (uint8_t)((i + 1) * 2));
    for (int i = 0; i < 6; i++)
        expect("byte after the odd object", odd.after[i], i == 0 ? 0xa1 : 0xee);
    for (int i = 0; i < BLOCKS; i++)
        for (int k = 0; k < 32; k++)
            expect("block", blocks[i].word[k],
                   i * 1000 + k + (k == 5 ? 1 : 0) + (k == 31 && i % 3 == 0 ? 2 : 0));
    expect("word before the large array", large[0], 0x5500);
    for (int i = 0; i < LARGE_WORDS; i++)
        expect("large array", large[i + 1], ((i + 1) ^ 0x5500) + i);
    for (int i = LARGE_WORDS + 1; i < LARGE_WORDS + 8; i++)
        expect("words after the large array", large[i], i ^ 0x5500);
    for (int i = 0; i < 8; i++) {
        expect("variable", variable[i], i == 1 ? 1101 : i == 2 ? 1102 : 100 + i);
        expect("read-only object", readOnly[i], 200 + i);
    }
#if !defined(__LP64__)
    static const int areas[SHAPES] = { 1001, 81, 42 };
    for (int i = 0; i < SHAPES; i++) {
        uint32_t table;
        memcpy(&table, (void *)shapes[i], 4);
        expect("table of virtual functions", table, tables[i]);
        expect("calls on the SPU", shapes[i]->calls, 3);
        expect("area on the PPU", shapes[i]->area(), areas[i]);
        expect("corners on the PPU", shapes[i]->corners(), i == 2 ? 8 : 0);
    }
#else
    (void)tables;
#endif

    printf("software-cache: %u checks on the SPU\n", (unsigned)result.checks);
    printf(failures ? "software-cache: FAIL\n" : "software-cache: PASS\n");
    return failures != 0;
}
