/*
 * edge-zlib-queue - compress and decompress on the SPUs (<edge/zlib/edgezlib_ppu.h>).
 *
 * Four inflate tasks and two deflate tasks share one taskset and take their
 * work from two queues.  The program
 *   1. inflates a stream that another program made;
 *   2. compresses segments of different kinds and sizes, from and to addresses
 *      of every alignment, in each of the three storage modes;
 *   3. inflates them again, some only in part, and compares;
 *   4. copies through the inflate queue, and hands it damaged data, which must
 *      set the high bit of the counter and write nothing;
 *   5. prints how fast the SPUs were.
 * The queues hold 8 entries, fewer than there are segments, so adding also
 * waits for room.  Every buffer has guard bytes around it.
 *
 * Expected: one line for each part and "edge-zlib-queue: PASS".
 */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <sys/process.h>
#include <sys/spu_thread_group.h>
#include <sys/sys_time.h>

#include <cell/spurs.h>
#include <edge/zlib/edgezlib_ppu.h>

SYS_PROCESS_PARAM(1001, 0x10000);

namespace {

const unsigned kSpus = 4, kInflateTasks = 4, kDeflateTasks = 2, kDepth = 8;
const uint32_t kError = 0x80000000u;
const unsigned kGuard = 144;
const uint8_t kGuardByte = 0xa5;

/* 400 bytes of text, compressed by zlib 1.3.1 at level 9. */
const uint8_t kForeign[] = {
    0x0b, 0xc9, 0x48, 0x55, 0x28, 0x2c, 0xcd, 0x4c, 0xce, 0x56, 0x48, 0x2a,
    0xca, 0x2f, 0xcf, 0x53, 0x48, 0xcb, 0xaf, 0x50, 0xc8, 0x2a, 0xcd, 0x2d,
    0x28, 0x56, 0xc8, 0x2f, 0x4b, 0x2d, 0x52, 0x28, 0x01, 0x4a, 0xe7, 0x24,
    0x56, 0x55, 0x2a, 0xa4, 0xe4, 0xa7, 0xeb, 0x29, 0x84, 0x8c, 0x2a, 0xa6,
    0xb5, 0x62, 0x00 };
const char kForeignText[] = "The quick brown fox jumps over the lazy dog. ";

int g_failures;

void check(bool ok, const char *what)
{
    if (!ok) {
        ++g_failures;
        std::printf("  FAILED: %s\n", what);
    }
}

/* A buffer whose data starts SKEW bytes after a 128-byte boundary. */
class Buffer {
public:
    Buffer(uint32_t size, unsigned skew)
        : m_size(size), m_base(static_cast<uint8_t *>(
              ::aligned_alloc(128, (kGuard * 2 + size + skew + 255) & ~127u))),
          m_data(m_base + 128 + skew)
    {
        std::memset(m_base, kGuardByte, 128 + skew);
        std::memset(m_data, 0, size);
        std::memset(m_data + size, kGuardByte, 128);
    }
    ~Buffer() { std::free(m_base); }
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    uint8_t *data() const { return m_data; }
    uint32_t size() const { return m_size; }
    bool intact() const
    {
        for (const uint8_t *p = m_base; p < m_data; ++p)
            if (*p != kGuardByte) return false;
        for (unsigned i = 0; i < 128; ++i)
            if (m_data[m_size + i] != kGuardByte) return false;
        return true;
    }
private:
    uint32_t m_size;
    uint8_t *m_base, *m_data;
};

/* Work that is waited for: a counter and the event that ends it.  Not for the
   stack: SPUs have no access to the stack of a PPU thread. */
struct Batch {
    uint32_t counter __attribute__((aligned(16)));
    CellSpursEventFlag *event;
    uint32_t wait()
    {
        uint16_t bits = 1;
        int rc = cellSpursEventFlagWait(event, &bits, CELL_SPURS_EVENT_FLAG_AND);
        if (rc) std::printf("  cellSpursEventFlagWait: %#x\n", rc);
        __sync_synchronize();
        return *static_cast<volatile uint32_t *>(&counter);
    }
};

struct Segment {
    Buffer *plain, *packed, *again;
    uint32_t stored __attribute__((aligned(16)));
    EdgeZlibDeflateTaskProcessing mode;
};

uint32_t g_seed = 12345;
uint32_t next_random() { g_seed = g_seed * 1103515245u + 12345u; return g_seed >> 8; }

void fill(Buffer &b, unsigned kind)
{
    static const char *const words[] = { "cell ", "spurs ", "task ", "queue ", "segment ",
                                         "effective ", "address ", "local ", "store ", "\n" };
    uint8_t *p = b.data(), *const end = p + b.size();
    if (kind == 0)
        while (p < end)
            for (const char *w = words[next_random() % 10]; *w && p < end;) *p++ = *w++;
    else if (kind == 1)                         /* a smooth 16-bit wave */
        for (unsigned i = 0; p < end; ++i) *p++ = (i & 1) ? uint8_t(i >> 3) : uint8_t((i * i) >> 18);
    else if (kind == 2)                         /* does not compress */
        while (p < end) *p++ = uint8_t(next_random());
    /* kind 3: zeros */
}

uint32_t adler32(const uint8_t *p, uint32_t n)
{
    uint32_t a = 1, b = 0;
    while (n--) { a = (a + *p++) % 65521; b = (b + a) % 65521; }
    return b << 16 | a;
}

void test_foreign(EdgeZlibInflateQHandle q, Batch &batch)
{
    Buffer in(sizeof kForeign, 5), out(400, 11);
    std::memcpy(in.data(), kForeign, sizeof kForeign);
    batch.counter = 1;
    edgeZlibAddInflateQueueElement(q, in.data(), in.size(), out.data(), out.size(),
                                   &batch.counter, batch.event, 1, kEdgeZlibInflateTask_Inflate);
    check(batch.wait() == 0, "foreign stream: counter");
    bool same = true;
    for (unsigned i = 0; i < 400; ++i) same = same && out.data()[i] == uint8_t(kForeignText[i % 45]);
    check(same && out.intact(), "foreign stream: data");
    std::printf("  foreign stream ok\n");
}

void test_round_trip(EdgeZlibDeflateQHandle dq, EdgeZlibInflateQHandle iq, Batch &batch)
{
    static const uint32_t sizes[] = { 0, 1, 15, 128, 4097, 30000, 65535, 65536 };
    std::vector<Segment *> all;
    for (unsigned i = 0; i < 96; ++i) {
        Segment *s = static_cast<Segment *>(::aligned_alloc(16, sizeof(Segment)));
        const uint32_t size = sizes[i % 8];
        s->plain = new Buffer(size, (i * 7) % 16);
        s->packed = new Buffer(size + 700, (i * 5 + 3) % 16);
        s->again = new Buffer(size, (i * 3 + 1) % 16);
        s->mode = static_cast<EdgeZlibDeflateTaskProcessing>(i / 8 % 3);
        s->stored = 0xffffffffu;
        fill(*s->plain, i / 24);
        all.push_back(s);
    }

    batch.counter = all.size();
    for (unsigned i = 0; i < all.size(); ++i)
        edgeZlibAddDeflateQueueElement(dq, all[i]->plain->data(), all[i]->plain->size(),
            all[i]->packed->data(), all[i]->packed->size(), &all[i]->stored, &batch.counter,
            batch.event, 1, 1 + i % 9, all[i]->mode);
    check(batch.wait() == 0, "deflate: counter");

    uint32_t before = 0, after = 0, raw = 0;
    batch.counter = all.size();
    for (unsigned i = 0; i < all.size(); ++i) {
        Segment &s = *all[i];
        const bool packed = (s.stored & kEdgeZlibDeflateTask_HowStoredMask) != 0;
        uint32_t size = s.stored & ~uint32_t(kEdgeZlibDeflateTask_HowStoredMask);
        const uint8_t *from = s.packed->data();
        check(s.packed->intact() && size <= s.packed->size(), "deflate: guard bytes or size");
        before += s.plain->size();
        after += size;
        raw += !packed;
        if (s.mode == kEdgeZlibDeflateTask_DeflateStoreSmallest)
            check(size <= s.plain->size(), "deflate: smallest form");
        else
            check(packed, "deflate: compressed form");
        if (s.mode == kEdgeZlibDeflateTask_DeflateStoreCompressedWithHeader) {
            const uint8_t *e = from + size - 4;
            const uint32_t sum = uint32_t(e[0]) << 24 | uint32_t(e[1]) << 16 | uint32_t(e[2]) << 8 | e[3];
            check(from[0] == 0x78 && (from[0] * 256 + from[1]) % 31 == 0
                  && sum == adler32(s.plain->data(), s.plain->size()), "deflate: header or checksum");
            from += 2;
            size -= 6;
        }
        /* Every fourth segment: only its middle. */
        const uint32_t n = s.plain->size();
        const uint16_t cut = (i & 3) == 3 && n > 100 ? 37 : 0;
        edgeZlibAddInflateQueueElementPartialCopyOut(iq, from, size, s.again->data() + cut, cut,
            n - 2 * cut, cut, &batch.counter, batch.event, 1,
            packed ? kEdgeZlibInflateTask_Inflate : kEdgeZlibInflateTask_Memcpy);
    }
    check(batch.wait() == 0, "inflate: counter");
    for (unsigned i = 0; i < all.size(); ++i) {
        Segment &s = *all[i];
        const uint32_t n = s.plain->size();
        const uint32_t cut = (i & 3) == 3 && n > 100 ? 37 : 0;
        bool edges = true;
        for (uint32_t k = 0; k < cut; ++k)
            edges = edges && s.again->data()[k] == 0 && s.again->data()[n - 1 - k] == 0;
        check(edges && s.again->intact(), "inflate: bytes outside the output");
        check(std::memcmp(s.again->data() + cut, s.plain->data() + cut, n - 2 * cut) == 0, "inflate: data");
        delete s.plain;
        delete s.packed;
        delete s.again;
        std::free(all[i]);
    }
    std::printf("  %u segments, %u bytes -> %u, %u kept as they were\n",
                unsigned(all.size()), unsigned(before), unsigned(after), unsigned(raw));
}

void test_errors(EdgeZlibInflateQHandle q, Batch &batch)
{
    Buffer in(sizeof kForeign, 0), out(400, 0);
    static const struct { const char *what; uint32_t in, out, skip; uint8_t first; } cases[] = {
        { "cut off",         sizeof kForeign - 1, 400,     0, kForeign[0] },
        { "wrong size",      sizeof kForeign,     399,     0, kForeign[0] },
        { "larger size",     sizeof kForeign,     401 - 1, 1, kForeign[0] },
        { "bad block type",  sizeof kForeign,     400,     0, 0x07 },
        { "too large",       sizeof kForeign,     0x10001, 0, kForeign[0] },
    };
    for (const auto &c : cases) {
        std::memcpy(in.data(), kForeign, sizeof kForeign);
        in.data()[0] = c.first;
        batch.counter = 1;
        edgeZlibAddInflateQueueElementPartialCopyOut(q, in.data(), c.in, out.data(), c.skip, c.out, 0,
            &batch.counter, batch.event, 1, kEdgeZlibInflateTask_Inflate);
        check(batch.wait() == kError, c.what);
        bool untouched = out.intact();
        for (unsigned i = 0; i < 400; ++i) untouched = untouched && out.data()[i] == 0;
        check(untouched, "damaged data: output written");
    }
    std::printf("  damaged data refused\n");
}

void test_speed(EdgeZlibDeflateQHandle dq, EdgeZlibInflateQHandle iq, Batch &batch)
{
    const unsigned n = 64;
    Buffer plain(n << 16, 0), packed(n * 0x10300, 0), again(n << 16, 0);
    static uint32_t stored[n] __attribute__((aligned(16)));
    fill(plain, 0);

    uint64_t t0 = sys_time_get_system_time();
    batch.counter = n;
    for (unsigned i = 0; i < n; ++i)
        edgeZlibAddDeflateQueueElement(dq, plain.data() + (i << 16), 65536, packed.data() + i * 0x10300,
            0x10300, &stored[i], &batch.counter, batch.event, 1, 6, kEdgeZlibDeflateTask_DeflateStoreCompressed);
    check(batch.wait() == 0, "speed: deflate");
    uint64_t t1 = sys_time_get_system_time();
    batch.counter = n;
    for (unsigned i = 0; i < n; ++i)
        edgeZlibAddInflateQueueElement(iq, packed.data() + i * 0x10300,
            stored[i] & ~uint32_t(kEdgeZlibDeflateTask_HowStoredMask), again.data() + (i << 16), 65536,
            &batch.counter, batch.event, 1, kEdgeZlibInflateTask_Inflate);
    check(batch.wait() == 0, "speed: inflate");
    uint64_t t2 = sys_time_get_system_time();
    check(std::memcmp(plain.data(), again.data(), plain.size()) == 0, "speed: data");
    std::printf("  4 MB of text: deflate level 6 on %u SPUs %u us, inflate on %u SPUs %u us\n",
                kDeflateTasks, unsigned(t1 - t0), kInflateTasks, unsigned(t2 - t1));
}

bool run(CellSpurs *spurs)
{
    auto *taskset = static_cast<CellSpursTaskset2 *>(
        ::aligned_alloc(CELL_SPURS_TASKSET2_ALIGN, CELL_SPURS_TASKSET2_SIZE));
    CellSpursTasksetAttribute2 attr;
    cellSpursTasksetAttribute2Initialize(&attr);
    int rc = cellSpursCreateTaskset2(spurs, taskset, &attr);
    if (rc) { std::printf("  cellSpursCreateTaskset2: %#x\n", rc); return false; }

    void *ibuf = ::aligned_alloc(kEdgeZlibInflateQueueAlign, (edgeZlibGetInflateQueueSize(kDepth) + 127) & ~127u);
    void *dbuf = ::aligned_alloc(kEdgeZlibDeflateQueueAlign, (edgeZlibGetDeflateQueueSize(kDepth) + 127) & ~127u);
    EdgeZlibInflateQHandle iq = edgeZlibCreateInflateQueue(spurs, kDepth, ibuf, edgeZlibGetInflateQueueSize(kDepth));
    EdgeZlibDeflateQHandle dq = edgeZlibCreateDeflateQueue(spurs, kDepth, dbuf, edgeZlibGetDeflateQueueSize(kDepth));
    if (!iq || !dq) { std::printf("  a queue was not created\n"); return false; }

    CellSpursTaskId ids[kInflateTasks + kDeflateTasks];
    void *contexts[kInflateTasks + kDeflateTasks];
    for (unsigned i = 0; i < kInflateTasks + kDeflateTasks; ++i) {
        const bool inflate = i < kInflateTasks;
        contexts[i] = ::aligned_alloc(128, 4096);
        ids[i] = inflate ? edgeZlibCreateInflateTask2(taskset, contexts[i], iq)
                         : edgeZlibCreateDeflateTask2(taskset, contexts[i], dq);
        if (ids[i] >= CELL_SPURS_MAX_TASK) { std::printf("  task %u was not created\n", i); return false; }
    }

    static Batch batch;
    batch.event = static_cast<CellSpursEventFlag *>(::aligned_alloc(128, 128));
    rc = cellSpursEventFlagInitializeIWL(spurs, batch.event, CELL_SPURS_EVENT_FLAG_CLEAR_AUTO,
                                         CELL_SPURS_EVENT_FLAG_SPU2PPU);
    if (!rc) rc = cellSpursEventFlagAttachLv2EventQueue(batch.event);
    if (rc) { std::printf("  event flag: %#x\n", rc); return false; }

    test_foreign(iq, batch);
    test_round_trip(dq, iq, batch);
    test_errors(iq, batch);
    test_speed(dq, iq, batch);

    for (unsigned i = 0; i < kInflateTasks; ++i) edgeZlibRequestInflateTaskExit(iq);
    for (unsigned i = 0; i < kDeflateTasks; ++i) edgeZlibRequestDeflateTaskExit(dq);
    for (unsigned i = 0; i < kInflateTasks + kDeflateTasks; ++i) {
        int code = -1;
        rc = cellSpursJoinTask2(taskset, ids[i], &code);
        check(rc == 0 && code == 0, "task exit");
        std::free(contexts[i]);
    }
    edgeZlibShutdownInflateQueue(iq);
    edgeZlibShutdownDeflateQueue(dq);
    cellSpursEventFlagDetachLv2EventQueue(batch.event);
    cellSpursShutdownTaskset(reinterpret_cast<CellSpursTaskset *>(taskset));
    rc = cellSpursJoinTaskset(reinterpret_cast<CellSpursTaskset *>(taskset));
    check(rc == 0, "taskset join");
    std::free(batch.event);
    std::free(ibuf);
    std::free(dbuf);
    std::free(taskset);
    return true;
}

}   /* namespace */

int main()
{
    std::printf("edge-zlib-queue: compression on the SPUs\n");
    CellSpurs2 *spurs = static_cast<CellSpurs2 *>(::aligned_alloc(CELL_SPURS_ALIGN, CELL_SPURS_SIZE2));
    CellSpursAttribute attr;
    int rc = cellSpursAttributeInitialize(&attr, kSpus, 100, 2, false);
    if (!rc) rc = cellSpursAttributeSetNamePrefix(&attr, "EdgeZ", 5);
    if (!rc) rc = cellSpursAttributeSetSpuThreadGroupType(&attr, SYS_SPU_THREAD_GROUP_TYPE_EXCLUSIVE_NON_CONTEXT);
    if (!rc) rc = cellSpursInitializeWithAttribute2(spurs, &attr);
    if (rc) {
        std::printf("  SPURS: %#x\nedge-zlib-queue: FAIL\n", rc);
        return 1;
    }
    const bool done = run(reinterpret_cast<CellSpurs *>(spurs));
    if (!done) {
        std::printf("edge-zlib-queue: FAIL\n");
        std::fflush(stdout);
        std::_Exit(1);                 /* tasks may still wait for work */
    }
    rc = cellSpursFinalize(reinterpret_cast<CellSpurs *>(spurs));
    check(rc == 0, "cellSpursFinalize");
    std::free(spurs);
    std::printf("edge-zlib-queue: %s\n", g_failures ? "FAIL" : "PASS");
    return g_failures != 0;
}
