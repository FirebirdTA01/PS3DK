/* Run both SELF targets in RPCS3. Only record commands, never submit the
 * deliberately short contexts. A failed reservation must leave no prefix. */
#include <cell/dbgfont.h>
#include <cell/gcm/gcm_methods.h>
#include <ppu-lv2.h>
#include <rsx/rsx.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include "../../../samples/gcm/common/gcm_host_buffer.h"

SYS_PROCESS_PARAM(1001, 0x100000);

enum { EXACT, SEGMENT, SHORT, REFUSE, NONE };
enum { GUARD = 0x56789123 };
static uint32_t first[4096], next[4096];
static unsigned kind, calls, request, tests, failures;
static void *pool;

static int32_t refill(CellGcmContextData *ctx, uint32_t count)
{
    ++calls;
    request = count;
    if (kind == REFUSE || count > 2047) return -1;
    ctx->current = ctx->begin = next;
    ctx->end = next + (kind == EXACT ? count : kind == SHORT ? 1 : 512);
    return 0;
}

static int start(unsigned size)
{
    CellDbgFontConfigGcm c = {0};
    c.localBufAddr = (sys_addr_t)(uintptr_t)pool;
    c.localBufSize = size;
    c.option = CELL_DBGFONT_VERTEX_LOCAL | CELL_DBGFONT_TEXTURE_LOCAL;
    return cellDbgFontInitGcm(&c);
}

static unsigned modified(const uint32_t *p)
{
    unsigned n = 4096;
    while (n && p[n-1] == GUARD) --n;
    return n;
}

static void recording(unsigned room, unsigned mode, unsigned length)
{
    ++tests;
    kind = mode;
    request = calls = 0;
    for (unsigned i = 0; i < 4096; ++i) first[i] = next[i] = GUARD;
    CellGcmContextData *saved = CELL_GCM_CURRENT;
    CellGcmContextData ctx = *saved;
    ctx.current = ctx.begin = first;
    ctx.end = first + room;
    ctx.callback = mode == NONE ? NULL :
        (CellGcmContextCallback)(uintptr_t)lv2_fn_to_callback_ea(refill);
    gCellGcmCurrentContext = &ctx;
    int ok = start(390048) == 0;
    ok &= cellDbgFontDrawGcm() == 0 && ctx.current == first;
    char text[101];
    memset(text, 'X', length);
    text[length] = 0;
    ok &= cellDbgFontPuts(0, 0, 1, 0xffffffffu, text) == (int)length;
    int rc = cellDbgFontDrawGcm();
    unsigned a = modified(first), b = modified(next);
    int fits = room >= (length <= 64 ? 76u : 78u);
    if (fits) {
        ok &= !rc && !calls && a && a <= room && !b;
        ok &= ctx.current == first + a;
        if (room == 3000) ok &= a > 78;
        if (room == 80) ok &= a <= 80;
    } else if (mode == EXACT || mode == SEGMENT) {
        ok &= !rc && calls == 1 && !a && b == request && request >= 76 && request <= 86;
    } else {
        ok &= rc < 0 && calls == (mode != NONE) && !a && !b;
    }
    gCellGcmCurrentContext = saved;
    cellDbgFontExitGcm();
    printf("%s recording mode=%u room=%u chars=%u rc=%d calls=%u request=%u first=%u next=%u\n",
           ok ? "PASS" : "FAIL", mode, room, length, rc, calls, request, a, b);
    if (!ok) ++failures;
}

/* Record three different strings without advancing the RSX. Each packet
 * must keep its colour and positions without changing any array format. */
static void snapshots(void)
{
    ++tests;
    CellGcmContextData *saved = CELL_GCM_CURRENT;
    CellGcmContextData ctx = *saved;
    ctx.current = ctx.begin = first;
    ctx.end = first + 2048;
    ctx.callback = NULL;
    gCellGcmCurrentContext = &ctx;
    int ok = start(390048) == 0;
    uint32_t *boundary[4] = { first };
    const uint32_t colors[] = {0xff193c5a, 0xff6d2b48, 0xff59cdec};
    for (unsigned i = 0; i < 3; ++i) {
        ok &= cellDbgFontPuts(0, 0, 1, colors[i], "ABC" + i) == (int)(3-i);
        ok &= cellDbgFontDrawGcm() == 0;
        boundary[i+1] = ctx.current;
    }
    for (unsigned i = 0; i < 3; ++i) {
        unsigned hits = 0, positions = 0;
        uint32_t c = colors[i];
        uint32_t abgr = (c & 0xff00ff00u) | ((c & 255u) << 16) | ((c >> 16) & 255u);
        uint32_t *p = boundary[i];
        while (p < boundary[i+1]) {
            uint32_t method = *p++;
            unsigned count = (method >> 18) & 2047;
            unsigned addr = method & 0x1ffc;
            if (count > (unsigned)(boundary[i+1] - p)) { ok = 0; break; }
            if (addr == NV40TCL_VTX_ATTR_2F_X(0) && count == 2) ++positions;
            for (unsigned j = 0; j < count; ++j) {
                if (addr >= CELL_GCM_NV4097_SET_VERTEX_DATA_ARRAY_FORMAT && addr < CELL_GCM_NV4097_SET_VERTEX_DATA_ARRAY_FORMAT + 16 * 4) ok = 0;
                hits += p[j] == abgr;
                if (!(method & 0x40000000)) addr += 4;
            }
            p += count;
        }
        ok &= hits == 1 && positions == 4 * (3-i);
    }
    gCellGcmCurrentContext = saved;
    cellDbgFontExitGcm();
    printf("%s three independent immediate draws\n", ok ? "PASS" : "FAIL");
    if (!ok) ++failures;
}

/* With one place left, the accepted prefix must draw just like "A". */
static void partial_string(void)
{
    ++tests;
    CellGcmContextData *saved = CELL_GCM_CURRENT;
    CellGcmContextData ctx = *saved;
    ctx.callback = NULL;
    gCellGcmCurrentContext = &ctx;
    int ok = start(CELL_DBGFONT_FRAGMENT_SIZE + CELL_DBGFONT_TEXTURE_SIZE +
                   4 * CELL_DBGFONT_VERTEX_SIZE) == 0;
    ctx.begin = ctx.current = first;
    ctx.end = first + 4096;
    int rc = cellDbgFontPuts(0, 0, 1, 0xff193c5a, "ABC");
    ok &= (uint32_t)rc == 0x80510106u;
    ok &= cellDbgFontDrawGcm() == 0;
    unsigned words = (unsigned)(ctx.current - first);
    ctx.begin = ctx.current = next;
    ctx.end = next + 4096;
    ok &= cellDbgFontPuts(0, 0, 1, 0xff193c5a, "A") == 1;
    ok &= cellDbgFontDrawGcm() == 0;
    ok &= words && ctx.current == next + words &&
          !memcmp(first, next, words * sizeof(*first));
    gCellGcmCurrentContext = saved;
    cellDbgFontExitGcm();
    printf("%s partial string rc=%08x words=%u\n", ok ? "PASS" : "FAIL", (unsigned)rc, words);
    if (!ok) ++failures;
}

/* A vertex-array draw uses a variable number of words. Exercise a
 * recording longer than 1024 words without requiring room for inline data. */
static void large_recording(void)
{
    ++tests;
    CellGcmContextData *saved = CELL_GCM_CURRENT;
    CellGcmContextData ctx = *saved;
    ctx.current = ctx.begin = first;
    ctx.end = first + 2047;
    ctx.callback = NULL;
    first[2047] = GUARD;
    gCellGcmCurrentContext = &ctx;
    int ok = start(5u << 20) == 0;
    char line[257];
    memset(line, 'A', 256);
    line[256] = 0;
    for (unsigned i = 0; ok && i < 256; ++i)
        ok = cellDbgFontPuts(0, 0, 1, 0xffffffffu, line) == 256;
    ok = ok && cellDbgFontDrawGcm() == 0 && ctx.current > first + 1024 &&
         ctx.current <= ctx.end && first[2047] == GUARD;
    gCellGcmCurrentContext = saved;
    cellDbgFontExitGcm();
    printf("%s large recording (65536 characters)\n", ok ? "PASS" : "FAIL");
    if (!ok) ++failures;
}

/* Generate the same immediate draw with the public API. Two adjacent
 * glyphs share a colour and the third changes it within the batch. */
static void method_words(void)
{
    ++tests;
    CellGcmContextData *saved = CELL_GCM_CURRENT;
    CellGcmContextData ctx = *saved;
    ctx.callback = NULL;
    ctx.begin = ctx.current = first;
    ctx.end = first + 4096;
    gCellGcmCurrentContext = &ctx;
    int ok = start(390048) == 0;
    ok &= cellDbgFontPuts(.5f, .5f, 1, 0xff193c5a, "AB") == 2;
    ok &= cellDbgFontPuts(.5f, .5f, 1, 0x77443322, "C") == 1;
    ok &= cellDbgFontDrawGcm() == 0;
    unsigned total = (unsigned)(ctx.current - first);
    ctx.begin = ctx.current = next;
    ctx.end = next + 4096;
    cellGcmSetDrawBegin(&ctx, GCM_TYPE_QUADS);
    for (unsigned i = 0; i < 3; ++i) {
        if (i == 0) cellGcmSetVertexData4ub(&ctx, 3, (uint8_t[]){0x19, 0x3c, 0x5a, 0xff});
        if (i == 2) cellGcmSetVertexData4ub(&ctx, 3, (uint8_t[]){0x44, 0x33, 0x22, 0x77});
        float x = i == 1 ? 9.f / 640.f : 0;
        float u = (i+1) * 8.f / 128.f;
        for (unsigned j = 0; j < 4; ++j) {
            int right = j == 1 || j == 2;
            float st[] = {u + (right ? 8.f / 128.f : 0), (j < 2 ? 19.f : 28.f) / 128.f};
            float xy[] = {x + (right ? 8.f / 640.f : 0), j < 2 ? 0 : -9.f / 360.f};
            cellGcmSetVertexData2f(&ctx, 8, st);
            cellGcmSetVertexData2f(&ctx, 0, xy);
        }
    }
    cellGcmSetDrawEnd(&ctx);
    unsigned words = (unsigned)(ctx.current - next);
    ok &= total >= words && !memcmp(first + total - words, next, words * sizeof(*next));
    gCellGcmCurrentContext = saved;
    cellDbgFontExitGcm();
    printf("%s immediate methods vs public API words=%u\n", ok ? "PASS" : "FAIL", words);
    if (!ok) ++failures;
}

int main(void)
{
    sys_addr_t host = 0;
    if (gcm_host_buffer_alloc(32u << 20, &host) ||
        cellGcmInit(1u << 20, 32u << 20, (void *)(uintptr_t)host)) return 2;
    pool = rsxMemalign(128, 5u << 20);
    if (!pool) return 2;
    const unsigned sizes[][2] = {
        {102912,256}, {131072,510}, {196608,1534}, {262144,2558},
        {390048,4556}, {393216,4606}, {524288,6654}
    };
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; ++i) {
        ++tests;
        if (start(sizes[i][0])) return 2;
        unsigned n = 0;
        int rc = 0;
        while (n < 6700 && (rc = cellDbgFontPuts(0,0,1,0xffffffffu,"X")) == 1) ++n;
        int ok = n == sizes[i][1] && (uint32_t)rc == 0x80510106u;
        printf("%s capacity size=%u accepted=%u refusal=%08x\n",
               ok ? "PASS" : "FAIL", sizes[i][0], n, (unsigned)rc);
        if (!ok) ++failures;
        cellDbgFontExitGcm();
    }
    const unsigned room[] = {0,12,65,80};
    for (unsigned mode = EXACT; mode <= REFUSE; ++mode)
        for (unsigned i = 0; i < 4; ++i) recording(room[i], mode, 10);
    for (unsigned n = 1; n <= 100; n *= 10) {
        recording(80, NONE, n);
        recording(131, NONE, n);
        recording(2000, NONE, n);
        recording(3000, NONE, n);
    }
    partial_string();
    snapshots();
    method_words();
    large_recording();
    recording(76, NONE, 10);
    /* Old, unchecked emitters can invoke a NULL callback here. Run the
     * other cases first and allow a baseline without this last call. */
#ifndef DBGFONT_SKIP_SHORT
    printf("before 75-word test: tests=%u pass=%u fail=%u\n", tests, tests-failures, failures);
    fflush(stdout);
    recording(75, NONE, 10);
#endif
    printf("DBGFONT_DRAW tests=%u pass=%u fail=%u\n", tests, tests-failures, failures);
    return failures != 0;
}
