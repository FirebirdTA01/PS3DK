/*
 * edge-lz-queue - LZMA and LZO1X on the SPUs (<edge/lzma/edgelzma_ppu.h>,
 * <edge/lzo/edgelzo_ppu.h>).
 *
 * Two LZMA inflate tasks, two LZO inflate tasks and one LZO deflate task share
 * one taskset.  The program
 *   1. unpacks streams that other programs made: LZMA with and without end
 *      marker, and LZO1X;
 *   2. compresses segments of different kinds and sizes with LZO, from and to
 *      addresses of every alignment, unpacks them, some only in part, and
 *      compares;
 *   3. hands both libraries damaged data, which must set the high bit of the
 *      counter and write nothing;
 *   4. prints how fast the SPUs were.
 *
 * Expected: one line for each part and "edge-lz-queue: PASS".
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
#include <edge/lzma/edgelzma_ppu.h>
#include <edge/lzo/edgelzo_ppu.h>

SYS_PROCESS_PARAM(1001, 0x10000);

namespace {

#include "streams.h"

const unsigned kSpus = 4, kDepth = 8, kTasks = 5;
const uint32_t kError = 0x80000000u, kText = 16384;
/* The first five bytes of an .lzma file: lc 3, lp 0, pb 2; 64 KB dictionary. */
const uint8_t kProperties[5] = { 0x5d, 0x00, 0x00, 0x01, 0x00 };

int g_failures;

void check(bool ok, const char *what)
{
    if (!ok) {
        ++g_failures;
        std::printf("  FAILED: %s\n", what);
    }
}

/* A buffer whose data starts SKEW bytes after a 128-byte boundary, with guard
   bytes on both sides. */
class Buffer {
public:
    explicit Buffer(uint32_t size, unsigned skew = 0)
        : m_size(size), m_base(static_cast<uint8_t *>(::aligned_alloc(128, (size + skew + 256 + 127) & ~127u))),
          m_data(m_base + 128 + skew)
    {
        std::memset(m_base, 0xa5, 128 + skew);
        std::memset(m_data, 0, size);
        std::memset(m_data + size, 0xa5, 128);
    }
    ~Buffer() { std::free(m_base); }
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    uint8_t *data() const { return m_data; }
    uint32_t size() const { return m_size; }
    bool intact() const
    {
        bool ok = true;
        for (const uint8_t *p = m_base; p < m_data; ++p) ok = ok && *p == 0xa5;
        for (unsigned i = 0; i < 128; ++i) ok = ok && m_data[m_size + i] == 0xa5;
        return ok;
    }
    bool zero() const
    {
        bool ok = true;
        for (uint32_t i = 0; i < m_size; ++i) ok = ok && m_data[i] == 0;
        return ok;
    }
private:
    uint32_t m_size;
    uint8_t *m_base, *m_data;
};

uint32_t g_seed;
uint32_t next_random() { g_seed = g_seed * 1103515245u + 12345u; return g_seed >> 8; }

void text(uint8_t *p, uint32_t size)
{
    static const char *const words[] = { "cell ", "spurs ", "task ", "queue ", "segment ",
                                         "effective ", "address ", "local ", "store ", "\n" };
    uint8_t *const end = p + size;
    g_seed = 12345;
    while (p < end)
        for (const char *w = words[next_random() % 10]; *w && p < end;) *p++ = *w++;
}

/* What the tasks work with.  Not on the stack: SPUs have no access to the stack
   of a PPU thread. */
struct Shared {
    uint32_t counter __attribute__((aligned(16)));
    CellSpursEventFlag event __attribute__((aligned(128)));
} g_shared;

EdgeLzmaInflateQHandle g_lzma;
EdgeLzo1xInflateQHandle g_lzo;
EdgeLzo1xDeflateQHandle g_lzo_deflate;

uint32_t wait()
{
    uint16_t bits = 1;
    const int rc = cellSpursEventFlagWait(&g_shared.event, &bits, CELL_SPURS_EVENT_FLAG_AND);
    if (rc) std::printf("  cellSpursEventFlagWait: %#x\n", rc);
    __sync_synchronize();
    return *static_cast<volatile uint32_t *>(&g_shared.counter);
}

void add_lzma(const void *in, uint32_t size, uint8_t *out, uint32_t expected, const uint8_t *properties = kProperties)
{
    edgeLzmaAddInflateQueueElement(g_lzma, properties, 5, in, size, out, expected,
                                   &g_shared.counter, &g_shared.event, 1, kEdgeLzmaInflateTask_Inflate);
}

void add_lzo(const void *in, uint32_t size, uint8_t *out, uint32_t expected)
{
    edgeLzo1xAddInflateQueueElement(g_lzo, in, size, out, expected,
                                    &g_shared.counter, &g_shared.event, 1, kEdgeLzo1xInflateTask_Inflate);
}

void test_streams()
{
    Buffer want(kText), marked(400, 3), lzma(kText, 9), lzo(kText, 14), middle(kText - 300, 5);
    text(want.data(), kText);
    g_shared.counter = 4;
    add_lzma(kLzmaMarked, sizeof kLzmaMarked, marked.data(), 400);
    add_lzma(kLzma, sizeof kLzma, lzma.data(), kText);
    add_lzo(kLzo, sizeof kLzo, lzo.data(), kText);
    edgeLzmaAddInflateQueueElementPartialCopyOut(g_lzma, kProperties, 5, kLzma, sizeof kLzma, middle.data(),
        100, kText - 300, 200, &g_shared.counter, &g_shared.event, 1, kEdgeLzmaInflateTask_Inflate);
    check(wait() == 0, "streams: counter");
    check(std::memcmp(marked.data(), want.data(), 400) == 0 && marked.intact(), "LZMA with end marker");
    check(std::memcmp(lzma.data(), want.data(), kText) == 0 && lzma.intact(), "LZMA without end marker");
    check(std::memcmp(middle.data(), want.data() + 100, kText - 300) == 0 && middle.intact(), "LZMA in part");
    check(std::memcmp(lzo.data(), want.data(), kText) == 0 && lzo.intact(), "LZO1X");
    std::printf("  streams of other programs: 16 KB, LZMA %u, LZO %u bytes\n", unsigned(sizeof kLzma), unsigned(sizeof kLzo));
}

struct Segment {
    Buffer *plain, *packed, *again;
    uint32_t stored __attribute__((aligned(16)));
};

void test_round_trip()
{
    static const uint32_t sizes[] = { 0, 1, 15, 128, 4097, 30000, 65535, 65536 };
    std::vector<Segment *> all;
    for (unsigned i = 0; i < 64; ++i) {
        Segment *s = static_cast<Segment *>(::aligned_alloc(16, sizeof(Segment)));
        const uint32_t size = sizes[i % 8];
        s->plain = new Buffer(size, (i * 7) % 16);
        s->packed = new Buffer(size + size / 16 + 67, (i * 5 + 3) % 16);
        s->again = new Buffer(size, (i * 3 + 1) % 16);
        s->stored = 0xffffffffu;
        uint8_t *p = s->plain->data();
        g_seed = i;
        switch (i / 8 % 4) {
        case 0: text(p, size); break;
        case 1: for (uint32_t k = 0; k < size; ++k) p[k] = uint8_t(next_random()); break;
        case 2: break;                          /* zeros */
        case 3: for (uint32_t k = 0; k < size; ++k) p[k] = uint8_t(k < 20000 ? next_random() : p[k - 20000]); break;
        }
        all.push_back(s);
    }

    g_shared.counter = all.size();
    for (unsigned i = 0; i < all.size(); ++i)
        edgeLzo1xAddDeflateQueueElement(g_lzo_deflate, all[i]->plain->data(), all[i]->plain->size(),
            all[i]->packed->data(), all[i]->packed->size(), &all[i]->stored, &g_shared.counter, &g_shared.event, 1,
            i < 32 ? kEdgeLzo1xDeflateTask_DeflateStoreCompressed : kEdgeLzo1xDeflateTask_DeflateStoreSmallest);
    check(wait() == 0, "LZO deflate: counter");

    uint32_t before = 0, after = 0, kept = 0;
    g_shared.counter = all.size();
    for (unsigned i = 0; i < all.size(); ++i) {
        Segment &s = *all[i];
        const bool packed = (s.stored & kEdgeLzo1xDeflateTask_HowStoredMask) != 0;
        const uint32_t size = s.stored & ~uint32_t(kEdgeLzo1xDeflateTask_HowStoredMask), n = s.plain->size();
        const uint16_t cut = (i & 3) == 3 && n > 100 ? 37 : 0;     /* only the middle */
        check(s.packed->intact() && size <= s.packed->size(), "LZO deflate: guard bytes or size");
        check(i < 32 ? packed : size <= n, "LZO deflate: form");
        before += n;
        after += size;
        kept += !packed;
        edgeLzo1xAddInflateQueueElementPartialCopyOut(g_lzo, s.packed->data(), size, s.again->data() + cut, cut,
            n - 2 * cut, cut, &g_shared.counter, &g_shared.event, 1,
            packed ? kEdgeLzo1xInflateTask_Inflate : kEdgeLzo1xInflateTask_Memcpy);
    }
    check(wait() == 0, "LZO inflate: counter");
    for (unsigned i = 0; i < all.size(); ++i) {
        Segment &s = *all[i];
        const uint32_t n = s.plain->size(), cut = (i & 3) == 3 && n > 100 ? 37 : 0;
        bool edges = true;
        for (uint32_t k = 0; k < cut; ++k) edges = edges && s.again->data()[k] == 0 && s.again->data()[n - 1 - k] == 0;
        check(edges && s.again->intact(), "LZO inflate: bytes outside the output");
        check(std::memcmp(s.again->data() + cut, s.plain->data() + cut, n - 2 * cut) == 0, "LZO inflate: data");
        delete s.plain;
        delete s.packed;
        delete s.again;
        std::free(all[i]);
    }
    std::printf("  LZO: %u segments, %u bytes -> %u, %u kept as they were\n",
                unsigned(all.size()), unsigned(before), unsigned(after), unsigned(kept));
}

void test_errors()
{
    static const uint8_t bad_properties[5] = { 0xff, 0, 0, 1, 0 };
    Buffer out(kText), lzma(sizeof kLzma), lzo(sizeof kLzo);
    for (unsigned i = 0; i < 8; ++i) {
        std::memcpy(lzma.data(), kLzma, sizeof kLzma);
        std::memcpy(lzo.data(), kLzo, sizeof kLzo);
        g_shared.counter = 1;
        switch (i) {
        case 0: add_lzma(lzma.data(), sizeof kLzma - 1, out.data(), kText); break;
        case 1: add_lzma(lzma.data(), sizeof kLzma, out.data(), kText - 1); break;
        case 2: lzma.data()[0] = 1; add_lzma(lzma.data(), sizeof kLzma, out.data(), kText); break;
        case 3: add_lzma(lzma.data(), sizeof kLzma, out.data(), kText, bad_properties); break;
        case 4: add_lzo(lzo.data(), sizeof kLzo - 1, out.data(), kText); break;
        case 5: add_lzo(lzo.data(), sizeof kLzo, out.data(), kText - 1); break;
        case 6: lzo.data()[0] = 0x40; add_lzo(lzo.data(), sizeof kLzo, out.data(), kText); break;
        case 7: add_lzo(lzo.data(), sizeof kLzo, out.data(), 0x10001); break;
        }
        check(wait() == kError, "damaged data: not refused");
        check(out.zero() && out.intact(), "damaged data: output written");
    }
    std::printf("  damaged data refused\n");
}

void test_speed()
{
    const unsigned n = 64;
    Buffer plain(n << 16), packed(n * 0x11080), again(n << 16), small(n * kText);
    static uint32_t stored[n] __attribute__((aligned(16)));
    text(plain.data(), plain.size());

    uint64_t t0 = sys_time_get_system_time();
    g_shared.counter = n;
    for (unsigned i = 0; i < n; ++i)
        edgeLzo1xAddDeflateQueueElement(g_lzo_deflate, plain.data() + (i << 16), 65536, packed.data() + i * 0x11080,
            0x11080, &stored[i], &g_shared.counter, &g_shared.event, 1, kEdgeLzo1xDeflateTask_DeflateStoreCompressed);
    check(wait() == 0, "speed: LZO deflate");
    uint64_t t1 = sys_time_get_system_time();
    g_shared.counter = n;
    for (unsigned i = 0; i < n; ++i)
        add_lzo(packed.data() + i * 0x11080, stored[i] & ~uint32_t(kEdgeLzo1xDeflateTask_HowStoredMask),
                again.data() + (i << 16), 65536);
    check(wait() == 0, "speed: LZO inflate");
    uint64_t t2 = sys_time_get_system_time();
    check(std::memcmp(plain.data(), again.data(), plain.size()) == 0, "speed: LZO data");
    uint64_t t3 = sys_time_get_system_time();
    g_shared.counter = n;
    for (unsigned i = 0; i < n; ++i) add_lzma(kLzma, sizeof kLzma, small.data() + i * kText, kText);
    check(wait() == 0, "speed: LZMA inflate");
    uint64_t t4 = sys_time_get_system_time();
    bool same = true;
    for (unsigned i = 0; i < n; ++i) same = same && std::memcmp(small.data() + i * kText, plain.data(), kText) == 0;
    check(same, "speed: LZMA data");
    std::printf("  LZO, 4 MB of text: deflate on one SPU %u us, inflate on two SPUs %u us\n", unsigned(t1 - t0), unsigned(t2 - t1));
    std::printf("  LZMA, 1 MB of text: inflate on two SPUs %u us\n", unsigned(t4 - t3));
}

bool run(CellSpurs *spurs)
{
    auto *taskset = static_cast<CellSpursTaskset2 *>(::aligned_alloc(CELL_SPURS_TASKSET2_ALIGN, CELL_SPURS_TASKSET2_SIZE));
    CellSpursTasksetAttribute2 attr;
    cellSpursTasksetAttribute2Initialize(&attr);
    int rc = cellSpursCreateTaskset2(spurs, taskset, &attr);
    if (rc) { std::printf("  cellSpursCreateTaskset2: %#x\n", rc); return false; }

    void *buffers[3];
    const uint32_t size = edgeLzmaGetInflateQueueSize(kDepth);         /* the same for all three */
    for (void *&b : buffers) b = ::aligned_alloc(128, (size + 127) & ~127u);
    g_lzma = edgeLzmaCreateInflateQueue(spurs, kDepth, buffers[0], size);
    g_lzo = edgeLzo1xCreateInflateQueue(spurs, kDepth, buffers[1], size);
    g_lzo_deflate = edgeLzo1xCreateDeflateQueue(spurs, kDepth, buffers[2], size);
    if (!g_lzma || !g_lzo || !g_lzo_deflate) { std::printf("  a queue was not created\n"); return false; }

    CellSpursTaskId ids[kTasks];
    void *contexts[kTasks];
    for (void *&c : contexts) c = ::aligned_alloc(128, 4096);
    ids[0] = edgeLzmaCreateInflateTask2(taskset, contexts[0], g_lzma);
    ids[1] = edgeLzmaCreateInflateTask2(taskset, contexts[1], g_lzma);
    ids[2] = edgeLzo1xCreateInflateTask2(taskset, contexts[2], g_lzo);
    ids[3] = edgeLzo1xCreateInflateTask2(taskset, contexts[3], g_lzo);
    ids[4] = edgeLzo1xCreateDeflateTask2(taskset, contexts[4], g_lzo_deflate);
    for (CellSpursTaskId id : ids)
        if (id >= CELL_SPURS_MAX_TASK) { std::printf("  a task was not created\n"); return false; }

    rc = cellSpursEventFlagInitializeIWL(spurs, &g_shared.event, CELL_SPURS_EVENT_FLAG_CLEAR_AUTO,
                                         CELL_SPURS_EVENT_FLAG_SPU2PPU);
    if (!rc) rc = cellSpursEventFlagAttachLv2EventQueue(&g_shared.event);
    if (rc) { std::printf("  event flag: %#x\n", rc); return false; }

    test_streams();
    test_round_trip();
    test_errors();
    test_speed();

    edgeLzmaRequestInflateTaskExit(g_lzma);
    edgeLzmaRequestInflateTaskExit(g_lzma);
    edgeLzo1xRequestInflateTaskExit(g_lzo);
    edgeLzo1xRequestInflateTaskExit(g_lzo);
    edgeLzo1xRequestDeflateTaskExit(g_lzo_deflate);
    for (unsigned i = 0; i < kTasks; ++i) {
        int code = -1;
        rc = cellSpursJoinTask2(taskset, ids[i], &code);
        check(rc == 0 && code == 0, "task exit");
        std::free(contexts[i]);
    }
    edgeLzmaShutdownInflateQueue(g_lzma);
    edgeLzo1xShutdownInflateQueue(g_lzo);
    edgeLzo1xShutdownDeflateQueue(g_lzo_deflate);
    cellSpursEventFlagDetachLv2EventQueue(&g_shared.event);
    cellSpursShutdownTaskset(reinterpret_cast<CellSpursTaskset *>(taskset));
    check(cellSpursJoinTaskset(reinterpret_cast<CellSpursTaskset *>(taskset)) == 0, "taskset join");
    for (void *b : buffers) std::free(b);
    std::free(taskset);
    return true;
}

}   /* namespace */

int main()
{
    std::printf("edge-lz-queue: LZMA and LZO1X on the SPUs\n");
    CellSpurs2 *spurs = static_cast<CellSpurs2 *>(::aligned_alloc(CELL_SPURS_ALIGN, CELL_SPURS_SIZE2));
    CellSpursAttribute attr;
    int rc = cellSpursAttributeInitialize(&attr, kSpus, 100, 2, false);
    if (!rc) rc = cellSpursAttributeSetNamePrefix(&attr, "EdgeL", 5);
    if (!rc) rc = cellSpursAttributeSetSpuThreadGroupType(&attr, SYS_SPU_THREAD_GROUP_TYPE_EXCLUSIVE_NON_CONTEXT);
    if (!rc) rc = cellSpursInitializeWithAttribute2(spurs, &attr);
    if (rc) {
        std::printf("  SPURS: %#x\nedge-lz-queue: FAIL\n", rc);
        return 1;
    }
    if (!run(reinterpret_cast<CellSpurs *>(spurs))) {
        std::printf("edge-lz-queue: FAIL\n");
        std::fflush(stdout);
        std::_Exit(1);                 /* tasks may still wait for work */
    }
    check(cellSpursFinalize(reinterpret_cast<CellSpurs *>(spurs)) == 0, "cellSpursFinalize");
    std::free(spurs);
    std::printf("edge-lz-queue: %s\n", g_failures ? "FAIL" : "PASS");
    return g_failures != 0;
}
