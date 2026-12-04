// gcm-inline-forms-host.cpp: every Inline / UnsafeInline route of
// <cell/gcm/gcm_command_inline.h> against its pinned target (host build,
// PPU-side targets; see gcm-inline-forms-test.sh).  For each route:
//   ample  - lots of room: the same words, the same current, the same return
//            value, and the context argument evaluated exactly once;
//   relocate (targets that check: Inline, and UnsafeInline checked fallbacks)
//          - no room, a callback that moves the context to a second buffer:
//            the same callback count, words and current as the target;
//   bypass (UnsafeInline routes to an unchecked twin)
//          - real storage for every word, but an end that says "full" and a
//            counting callback: the route must write the target's words
//            without calling the callback (no write past the real storage).
// The class routes run on real cell::Gcm::Inline / UnsafeInline::CellGcmContext
// objects, never on a cast base object.
// The routes of PPU-only commands (Finish, Flush, flips) wait on the GPU or
// call firmware: cases.inc compiles them out here (they are compile-checked).
#define GCM_INLINE_FORMS_EXEC 1
#include <cell/gcm.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <type_traits>

static_assert(sizeof(cell::Gcm::Inline::CellGcmContext) == sizeof(CellGcmContextData), "Inline class adds data");
static_assert(sizeof(cell::Gcm::UnsafeInline::CellGcmContext) == sizeof(CellGcmContextData), "UnsafeInline class adds data");
static_assert(alignof(cell::Gcm::Inline::CellGcmContext) == alignof(CellGcmContextData), "Inline class alignment");
static_assert(alignof(cell::Gcm::UnsafeInline::CellGcmContext) == alignof(CellGcmContextData), "UnsafeInline class alignment");
static_assert(std::is_base_of<CellGcmContextData, cell::Gcm::Inline::CellGcmContext>::value, "Inline base");
static_assert(std::is_base_of<CellGcmContextData, cell::Gcm::UnsafeInline::CellGcmContext>::value, "UnsafeInline base");

enum { WORDS = 4096, ROOM = 2048 };
static uint32_t bufA[WORDS] __attribute__((aligned(128)));
static uint32_t bufB[WORDS] __attribute__((aligned(128)));
static uint32_t relA[WORDS] __attribute__((aligned(128)));
static uint32_t relB[WORDS] __attribute__((aligned(128)));
static uint64_t g_blob[2048] __attribute__((aligned(128)));
static void *g_outp;
static unsigned evals, g_cb, routes, failures, ample_n, relocate_n, bypass_n, setup_n;
// cellGcmSetupContextData's routes: the buffer and callback they install
static uint32_t g_setbuf[64] __attribute__((aligned(128)));
static int32_t g_setup_cb(gcmContextData *, uint32_t) { return 0; }
static uint32_t *g_rel;   // where the relocating callback moves the context

// gcmContextData *: the callback type's own parameter (in C++
// CellGcmContextData is a struct derived from it).
static int32_t cb_count(gcmContextData *, uint32_t) { ++g_cb; return 1; }
static int32_t cb_relocate(gcmContextData *c, uint32_t)
{
    ++g_cb;
    c->begin = g_rel;
    c->current = g_rel;
    c->end = g_rel + ROOM;
    return 0;
}

static void fill(uint32_t *p) { for (unsigned i = 0; i < WORDS; ++i) p[i] = 0xdeadbeefu; }
static void prep(CellGcmContextData *c, uint32_t *buf, uint32_t room, CellGcmContextCallback cb)
{
    fill(buf);
    c->begin = buf;
    c->current = buf;
    c->end = buf + room;
    c->callback = cb;
}

static void fail(const char *label, const char *phase, const char *what)
{
    if (failures < 40)
        std::printf("FAIL %s [%s]: %s\n", label, phase, what);
    ++failures;
}

static uintptr_t rel_ptr(const void *p, const uint32_t *base)
{
    return p ? (uintptr_t)p - (uintptr_t)base : (uintptr_t)-1;
}

// Compare the two sides after a phase: words used, words, current, callback.
static void compare(const char *label, const char *phase, const CellGcmContextData &a, const uint32_t *abuf,
                    const CellGcmContextData &b, const uint32_t *bbuf, unsigned cba, unsigned cbb)
{
    const long na = a.current - a.begin, nb = b.current - b.begin;
    if (a.begin != abuf && !(abuf == bufA && a.begin == relA))
        fail(label, phase, "target context begin moved unexpectedly");
    if (na != nb) { fail(label, phase, "words used differ"); return; }
    if (na < 0 || na > WORDS) { fail(label, phase, "current out of range"); return; }
    if (std::memcmp(a.begin, b.begin, (size_t)na * 4u) != 0) fail(label, phase, "words differ");
    if ((a.begin == relA) != (b.begin == relB)) fail(label, phase, "relocation differs");
    if (cba != cbb) fail(label, phase, "callback count differs");
    (void)bbuf;
}

// One route: TARGET runs on context A (a plain CellGcmContextData), ROUTE on
// a real class object (KI / KU) or, for the free-function routes, on that
// object through its base.  KIND: VOID, VAL (compare values), PTR (compare
// offsets into the buffer).
#define CTX (++evals, ctx)
#define RUN_PHASE(KIND, RT, phase, room, cb, TARGET, ROUTE)                                     \
    do {                                                                                         \
        CellGcmContextData A;                                                                    \
        cell::Gcm::Inline::CellGcmContext KI;                                                    \
        cell::Gcm::UnsafeInline::CellGcmContext KU;                                              \
        CellGcmContextData *ctx = &A;                                                            \
        prep(&A, bufA, (room), (cb)); g_rel = relA; fill(relA); g_cb = 0; evals = 0;            \
        KIND##_DECL(RT, ra) TARGET;                                                              \
        unsigned cba = g_cb;                                                                     \
        prep(&KI, bufB, (room), (cb)); prep(&KU, bufB, (room), (cb));                            \
        const bool cls_u = std::strstr(label, "class-UnsafeInline") != 0;                        \
        CellGcmContextData *rb = cls_u ? (CellGcmContextData *)&KU : (CellGcmContextData *)&KI; \
        ctx = rb; g_rel = relB; fill(relB); g_cb = 0; evals = 0;                                 \
        KIND##_DECL(RT, rr) ROUTE;                                                               \
        unsigned cbb = g_cb;                                                                     \
        if (!std::strstr(label, "class-") && evals != 1) fail(label, phase, "context argument not evaluated once"); \
        compare(label, phase, A, bufA, *rb, bufB, cba, cbb);                                     \
        KIND##_CMP(label, phase, ra, rr, A.begin, rb->begin);                                    \
    } while (0)
#define VOID_DECL(RT, v)
#define VOID_CMP(l, p, a, b, ba, bb) ((void)0)
#define VAL_DECL(RT, v) RT v =
#define VAL_CMP(l, p, a, b, ba, bb) do { if (!((a) == (b))) fail(l, p, "return values differ"); } while (0)
#define PTR_DECL(RT, v) RT v =
#define PTR_CMP(l, p, a, b, ba, bb) do { if (rel_ptr((const void *)(a), (ba)) != rel_ptr((const void *)(b), (bb))) fail(l, p, "returned pointers differ"); } while (0)

#define ROUTE_ANY(KIND, LABEL, RT, UNCHECKED, TARGET, ROUTE)                                     \
    do {                                                                                         \
        const char *label = LABEL;                                                               \
        ++routes;                                                                                \
        RUN_PHASE(KIND, RT, "ample", ROOM, cb_count, TARGET, ROUTE); ++ample_n;                  \
        if (UNCHECKED) { RUN_PHASE(KIND, RT, "bypass", 0, cb_count, TARGET, ROUTE); ++bypass_n;  \
                         if (g_cb != 0) fail(label, "bypass", "the callback ran"); }             \
        else { RUN_PHASE(KIND, RT, "relocate", 0, cb_relocate, TARGET, ROUTE); ++relocate_n; }   \
    } while (0)
// cellGcmSetupContextData is not a writer: each route must leave the context
// exactly as the target does (begin, current, end, the stored callback) and,
// like the target, write nothing into the buffer.
#define ROUTE_SETUP(LABEL, RT, UNCHECKED, TARGET, ROUTE)                                         \
    do {                                                                                         \
        const char *label = LABEL;                                                               \
        ++routes; ++setup_n;                                                                     \
        CellGcmContextData A;                                                                    \
        cell::Gcm::Inline::CellGcmContext KI;                                                    \
        cell::Gcm::UnsafeInline::CellGcmContext KU;                                              \
        std::memset((void *)&A, 0xa5, sizeof(A));                                                \
        std::memset((void *)&KI, 0xa5, sizeof(KI));                                              \
        std::memset((void *)&KU, 0xa5, sizeof(KU));                                              \
        for (unsigned i = 0; i < 64; ++i) g_setbuf[i] = 0xdeadbeefu;                             \
        CellGcmContextData *ctx = &A; evals = 0;                                                 \
        TARGET;                                                                                  \
        const bool cls_u = std::strstr(label, "class-UnsafeInline") != 0;                        \
        CellGcmContextData *rb = cls_u ? (CellGcmContextData *)&KU : (CellGcmContextData *)&KI; \
        ctx = rb; evals = 0;                                                                     \
        ROUTE;                                                                                   \
        if (!std::strstr(label, "class-") && evals != 1) fail(label, "setup", "context argument not evaluated once"); \
        if (A.begin != (uint32_t *)g_setbuf) fail(label, "setup", "target did not take the buffer"); \
        if (rb->begin != A.begin || rb->current != A.current || rb->end != A.end)                \
            fail(label, "setup", "context pointers differ from the target's");                  \
        if (rb->callback != A.callback) fail(label, "setup", "stored callback differs");         \
        for (unsigned i = 0; i < 64; ++i)                                                        \
            if (g_setbuf[i] != 0xdeadbeefu) { fail(label, "setup", "words written"); break; }    \
        (void)UNCHECKED;                                                                         \
    } while (0)
#define ROUTE_VOID(L, RT, U, T, R) ROUTE_ANY(VOID, L, RT, U, T, R)
#define ROUTE_VAL(L, RT, U, T, R)  ROUTE_ANY(VAL, L, RT, U, T, R)
#define ROUTE_PTR(L, RT, U, T, R)  ROUTE_ANY(PTR, L, RT, U, T, R)

int main()
{
    // the classes are real objects whose base converts implicitly
    cell::Gcm::Inline::CellGcmContext ki;
    CellGcmContextData *base = &ki;
    (void)base;
#include "cases.inc"
    std::printf("gcm-inline-forms host: routes %u, ample %u, relocate %u, bypass %u, setup %u, failures %u\n",
                routes, ample_n, relocate_n, bypass_n, setup_n, failures);
    if (failures == 0 && routes > 0) {
        std::printf("gcm-inline-forms host: PASS\n");
        return 0;
    }
    std::printf("gcm-inline-forms host: FAIL\n");
    return 1;
}
