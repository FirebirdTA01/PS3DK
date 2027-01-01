/* Run both SELF targets in RPCS3. Only record commands, never submit the
 * deliberately short contexts. A failed reservation must leave no prefix. */
#include <cell/dbgfont.h>
#include <ppu-lv2.h>
#include <rsx/rsx.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include "../../../samples/gcm/common/gcm_host_buffer.h"

SYS_PROCESS_PARAM(1001, 0x100000);

enum { EXACT, SEGMENT, SHORT, REFUSE, NONE };
enum { GUARD = 0x56789123 };
static uint32_t first[2048], next[2048];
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
    unsigned n = 2048;
    while (n && p[n-1] == GUARD) --n;
    return n;
}

static void recording(unsigned room, unsigned mode, unsigned length)
{
    ++tests;
    kind = mode;
    request = calls = 0;
    for (unsigned i = 0; i < 2048; ++i) first[i] = next[i] = GUARD;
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
        ok &= room == 2000 ? a > 131 : a <= 131;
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
 * must carry all four colour words of its own quad, even after later Puts. */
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
        unsigned hits = 0;
        uint32_t rgba = (colors[i] << 8) | (colors[i] >> 24);
        for (uint32_t *p = boundary[i]; p < boundary[i+1]; ++p)
            hits += *p == rgba;
        ok &= hits == 4 * (3-i);
    }
    gCellGcmCurrentContext = saved;
    cellDbgFontExitGcm();
    printf("%s three independent inline draws\n", ok ? "PASS" : "FAIL");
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
    }
    snapshots();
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
