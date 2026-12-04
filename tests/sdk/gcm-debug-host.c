/*
 * gcm-debug-host.c - the libgcm_cmddbg checker on scratch command buffers
 * (no GPU).  Built with -DCELL_GCM_DEBUG against
 * sdk/libgcm_cmd/src/debug/gcm_debug.c by gcm-debug-test.sh.
 */
#include <stdio.h>
#include <string.h>
#include <cell/gcm.h>
#include "../../sdk/libgcm_cmd/src/debug/gcm_debug_internal.h"

static int failures;
static unsigned checks;

#define EXPECT(cond, what) do { ++checks; if (!(cond)) { ++failures; printf("FAIL %s (line %d)\n", what, __LINE__); } \
                                 else printf("ok   %s\n", what); } while (0)

#define M(m, n)       (((uint32_t)(n) << 18) | (uint32_t)(m))
#define MS(ch, m, n)  (M(m, n) | ((uint32_t)(ch) << 13))
#define MNI(m, n)     (M(m, n) | 0x40000000u)

static uint32_t *last_cb;
static unsigned cb_calls;
static void on_fail(uint32_t *cmd) { last_cb = cmd; ++cb_calls; }

static ps3tc_gcm_debug_stats st;
static void snap(void) { ps3tc_gcm_debug_get_stats(&st); }
static void reset(void) { ps3tc_gcm_debug_reset_stats(); cb_calls = 0; last_cb = 0; }

/* A check callback that tries to check again (must be a no-op). */
static void on_fail_recursive(uint32_t *cmd)
{
    ++cb_calls;
    uint32_t bad[2] = { M(NV40TCL_BEGIN_END, 1), 99u };
    ps3tc_gcm_debug_check_span(bad, 2);
    cellGcmDebugCheck(bad);
    (void)cmd;
}

static unsigned fin_calls;
static void on_finish(CellGcmContextData *c) { ++fin_calls; (void)c; }
static void on_finish_recursive(CellGcmContextData *c) { ++fin_calls; cellGcmDebugFinish(c); }

static CellGcmTexture tex(uint16_t w, uint16_t h, uint16_t d, uint8_t dim, uint8_t mip, uint8_t cube, uint8_t loc)
{
    CellGcmTexture t;
    memset(&t, 0, sizeof t);
    t.format = CELL_GCM_TEXTURE_A8R8G8B8;
    t.width = w; t.height = h; t.depth = d; t.dimension = dim;
    t.mipmap = mip; t.cubemap = cube; t.location = loc; t.pitch = (uint32_t)w * 4u;
    return t;
}

int main(void)
{
    gCellGcmDebugCheckCallback = on_fail;

    /* Disabled by default: nothing is counted. */
    {
        reset();
        uint32_t b[2] = { M(NV40TCL_BEGIN_END, 1), 99u };
        EXPECT(cellGcmIsDebugCheckEnabled() == 0u, "checking starts disabled");
        ps3tc_gcm_debug_check_span(b, 2);
        cellGcmDebugCheck(b);
        snap();
        EXPECT(st.packets == 0 && st.failures == 0 && cb_calls == 0, "disabled: nothing checked");
    }
    cellGcmDebugCheckEnable(5);
    EXPECT(cellGcmIsDebugCheckEnabled() == 1u, "enable(5) reads back as 1");

    /* BEGIN_END: 0 and 1..10 valid, 11 invalid. */
    {
        reset();
        uint32_t ok0[2] = { M(NV40TCL_BEGIN_END, 1), 0u }, ok10[2] = { M(NV40TCL_BEGIN_END, 1), 10u };
        uint32_t bad[2] = { M(NV40TCL_BEGIN_END, 1), 11u };
        ps3tc_gcm_debug_check_span(ok0, 2);
        ps3tc_gcm_debug_check_span(ok10, 2);
        snap();
        EXPECT(st.packets == 2 && st.failures == 0, "BEGIN_END 0 and 10 pass");
        ps3tc_gcm_debug_check_span(bad, 2);
        snap();
        EXPECT(st.failures == 1 && cb_calls == 1 && last_cb == bad, "BEGIN_END 11 fails once, callback gets the packet");
    }

    /* Incrementing packet: the bad value is in the third register. */
    {
        reset();
        uint32_t b[4] = { M(NV40TCL_VTXFMT(0), 3), 0x00000221u, 0x00000241u, 0x00000251u };
        ps3tc_gcm_debug_check_span(b, 4);
        snap();
        EXPECT(st.packets == 1 && st.failures == 1, "VTXFMT(0..2): size 5 in register 3 is caught");
        uint32_t g[4] = { M(NV40TCL_VTXFMT(0), 3), 0x00000221u, 0x00000241u, 0x00000002u };
        reset();
        ps3tc_gcm_debug_check_span(g, 4);
        snap();
        EXPECT(st.failures == 0, "VTXFMT size 0 (disabled attribute) with type 2 passes");
        uint32_t t[2] = { M(NV40TCL_VTXFMT(15), 1), 0x00000228u };
        reset();
        ps3tc_gcm_debug_check_span(t, 2);
        snap();
        EXPECT(st.failures == 1, "VTXFMT(15) type 8 with size 2 fails");
    }

    /* Non-incrementing packet: every word goes to the same register. */
    {
        reset();
        uint32_t b[4] = { MNI(NV40TCL_BEGIN_END, 3), 1u, 2u, 12u };
        ps3tc_gcm_debug_check_span(b, 4);
        snap();
        EXPECT(st.failures == 1, "NI BEGIN_END x3: the third word (12) fails");
    }

    /* Bounds and control words. */
    {
        reset();
        uint32_t b[2] = { M(NV40TCL_BEGIN_END, 1), 1u };
        ps3tc_gcm_debug_check_span(b, 0);
        snap();
        EXPECT(st.packets == 0 && st.malformed == 0, "nwords 0: nothing read or counted");
        uint32_t c[3] = { M(NV40TCL_VTXFMT(0), 5), 0x21u, 0x21u };
        ps3tc_gcm_debug_check_span(c, 3);
        snap();
        EXPECT(st.malformed == 1 && st.failures == 1 && st.packets == 0, "count 5 in a 3-word extent: malformed, scan ends");
        reset();
        uint32_t j[4] = { M(NV40TCL_BEGIN_END, 1), 1u, 0x20001000u, M(NV40TCL_BEGIN_END, 1) };
        ps3tc_gcm_debug_check_span(j, 4);
        snap();
        EXPECT(st.packets == 1 && st.control == 1 && st.failures == 0, "jump ends the scan; its target is not followed");
        reset();
        uint32_t r[2] = { 0x00020000u, 0u };
        ps3tc_gcm_debug_check_span(r, 2);
        snap();
        EXPECT(st.control == 1 && st.packets == 0, "return word is a control word");
        reset();
        uint32_t x[2] = { 0x80000000u | M(NV40TCL_BEGIN_END, 1), 1u };
        ps3tc_gcm_debug_check_span(x, 2);
        snap();
        EXPECT(st.malformed == 1 && st.failures == 1, "bit 31 set: reserved bits reported");
        /* Class bits: whole masks, not single flags. */
        reset();
        uint32_t low11[2] = { M(NV40TCL_BEGIN_END, 1) | 3u, 1u };
        ps3tc_gcm_debug_check_span(low11, 2);
        snap();
        EXPECT(st.malformed == 1 && st.failures == 1 && st.packets == 0, "low bits 11: reserved, not a method");
        reset();
        uint32_t nijump[2] = { 0x60000000u | M(NV40TCL_BEGIN_END, 1), 1u };
        ps3tc_gcm_debug_check_span(nijump, 2);
        snap();
        EXPECT(st.malformed == 1 && st.failures == 1 && st.packets == 0, "NI flag plus old-jump flag: reserved, not a method");
        reset();
        uint32_t b16[2] = { M(NV40TCL_BEGIN_END, 1) | 0x00010000u, 1u };
        ps3tc_gcm_debug_check_span(b16, 2);
        snap();
        EXPECT(st.malformed == 1 && st.packets == 0, "method with bit 16 set: reserved");
        /* Valid controls of each class. */
        reset();
        uint32_t oldj[1] = { 0x20001000u }, newj[1] = { 0x00001001u }, call[1] = { 0x00001002u }, ret[1] = { 0x00020000u };
        ps3tc_gcm_debug_check_span(oldj, 1);
        ps3tc_gcm_debug_check_span(newj, 1);
        ps3tc_gcm_debug_check_span(call, 1);
        ps3tc_gcm_debug_check_span(ret, 1);
        snap();
        EXPECT(st.control == 4 && st.malformed == 0 && st.failures == 0, "old jump, new jump, call, return: control words, no report");
        reset();
        uint32_t ni[3] = { MNI(NV40TCL_BEGIN_END, 2), 5u, 0u };
        ps3tc_gcm_debug_check_span(ni, 3);
        snap();
        EXPECT(st.packets == 1 && st.malformed == 0 && st.failures == 0, "valid NI method: checked, no report");
        reset();
        uint32_t n[1] = { 0u };   /* count-0 method 0: padding */
        ps3tc_gcm_debug_check_span(n, 1);
        snap();
        EXPECT(st.packets == 1 && st.failures == 0, "a zero word is an empty packet");
    }

    /* Unmodelled subchannels and methods are accepted and counted. */
    {
        reset();
        uint32_t s1[3] = { MS(1, 0x0180, 2), 0xfeed0000u, 0xfeed0001u };
        uint32_t s5[2] = { MS(5, 0x0300, 1), 0x12345678u };
        uint32_t m0[2] = { M(0x0300, 1), 0xffffffffu };
        ps3tc_gcm_debug_check_span(s1, 3);
        ps3tc_gcm_debug_check_span(s5, 2);
        ps3tc_gcm_debug_check_span(m0, 2);
        snap();
        EXPECT(st.packets == 3 && st.unsupported == 3 && st.failures == 0, "subchannels 1/5 and an unmodelled 3D method: unsupported, no report");
    }

    /* Public cellGcmDebugCheck: payload only for a matching fixed count. */
    {
        reset();
        uint32_t ok[2] = { M(NV40TCL_BEGIN_END, 1), 3u }, bad[2] = { M(NV40TCL_BEGIN_END, 1), 40u };
        uint32_t zero[1] = { M(NV40TCL_BEGIN_END, 0) };
        uint32_t two[3] = { M(NV40TCL_BEGIN_END, 2), 40u, 40u };
        cellGcmDebugCheck(ok);
        snap();
        EXPECT(st.failures == 0, "public check: valid BEGIN_END");
        cellGcmDebugCheck(bad);
        snap();
        EXPECT(st.failures == 1, "public check: BEGIN_END 40 fails");
        reset();
        cellGcmDebugCheck(zero);
        cellGcmDebugCheck(two);
        snap();
        EXPECT(st.failures == 0 && st.unsupported == 2, "public check: count 0 and count 2 (not the fixed 1) are header-only");
        uint32_t tex2[3] = { M(NV40TCL_TEX_OFFSET(3), 2), 0x1000u, 0x00018522u };   /* dma 2, dims 2, mip 1 */
        reset();
        cellGcmDebugCheck(tex2);
        snap();
        EXPECT(st.failures == 0, "public check: TEX_OFFSET+FORMAT valid");
        tex2[2] = 0x00018523u;   /* dma 3 */
        cellGcmDebugCheck(tex2);
        snap();
        EXPECT(st.failures == 1, "public check: TEX_FORMAT dma 3 fails");
        tex2[2] = 0x00008522u;   /* dma 2, mip 0 */
        cellGcmDebugCheck(tex2);
        snap();
        EXPECT(st.failures == 2, "public check: TEX_FORMAT mip 0 fails");
        tex2[2] = 0x00008503u;   /* dma 3 and mip 0: one report per register (first rule) */
        cellGcmDebugCheck(tex2);
        snap();
        EXPECT(st.failures == 3, "public check: a register failing two rules is reported once");
    }

    /* Texture description. */
    {
        reset();
        CellGcmTexture a = tex(1, 1, 1, 2, 1, 0, 0), b = tex(256, 256, 1, 2, 9, 0, 1), c = tex(65535, 1, 1, 2, 16, 0, 0);
        CellGcmTexture cube = tex(128, 128, 1, 2, 8, 1, 0), d3 = tex(64, 32, 128, 3, 8, 0, 0);
        cellGcmDebugTextureCheck(0, &a, 0);
        cellGcmDebugTextureCheck(0, &b, 0);
        cellGcmDebugTextureCheck(0, &cube, 0);
        cellGcmDebugTextureCheck(0, &d3, 0);
        snap();
        EXPECT(st.failures == 0, "valid: 1x1 mip 1, 256x256 mip 9, cube 128 mip 8, 3D 64x32x128 mip 8 (depth sets the chain)");
        c.pitch = 0;   /* swizzled: no pitch */
        cellGcmDebugTextureCheck(0, &c, 0);
        snap();
        EXPECT(st.failures == 1, "65535x1 mip 16: the chain allows 16 but the 4-bit field does not");
        CellGcmTexture pf = tex(16384, 1, 1, 2, 1, 0, 0);   /* pitch 65536 */
        cellGcmDebugTextureCheck(0, &pf, 0);
        snap();
        EXPECT(st.failures == 2, "pitch 65536 exceeds the 16-bit field");
        CellGcmTexture pmax = tex(16383, 1, 1, 2, 1, 0, 0);   /* pitch 65532 */
        cellGcmDebugTextureCheck(0, &pmax, 0);
        snap();
        EXPECT(st.failures == 2, "pitch 65532 fits");
        reset();
        CellGcmTexture w0 = tex(0, 8, 1, 2, 1, 0, 0), loc = tex(8, 8, 1, 2, 1, 0, 2), m10 = tex(256, 256, 1, 2, 10, 0, 0);
        CellGcmTexture cr = tex(128, 64, 1, 2, 1, 1, 0), dm = tex(8, 8, 1, 4, 1, 0, 0);
        cellGcmDebugTextureCheck(0, &w0, 0);  snap(); EXPECT(st.failures == 1, "width 0 fails");
        cellGcmDebugTextureCheck(0, &loc, 0); snap(); EXPECT(st.failures == 2, "location 2 fails");
        cellGcmDebugTextureCheck(0, &m10, 0); snap(); EXPECT(st.failures == 3, "256x256 with 10 mips fails (chain is 9)");
        cellGcmDebugTextureCheck(0, &cr, 0);  snap(); EXPECT(st.failures == 4, "non-square cube fails");
        cellGcmDebugTextureCheck(0, &dm, 0);  snap(); EXPECT(st.failures == 5, "dimension 4 fails");
    }

    /* Recursion from the check callback is a no-op. */
    {
        reset();
        gCellGcmDebugCheckCallback = on_fail_recursive;
        uint32_t bad[2] = { M(NV40TCL_BEGIN_END, 1), 77u };
        ps3tc_gcm_debug_check_span(bad, 2);
        snap();
        EXPECT(cb_calls == 1 && st.failures == 1, "check callback re-entering the checker does nothing");
        gCellGcmDebugCheckCallback = on_fail;
    }

    /* Finish: bounded re-scan, then the finish callback. */
    {
        static uint32_t ring[16];
        CellGcmContextData ctx;
        memset(&ctx, 0, sizeof ctx);
        ring[0] = M(NV40TCL_BEGIN_END, 1); ring[1] = 5u;
        ring[2] = M(NV40TCL_BEGIN_END, 1); ring[3] = 20u;
        ctx.begin = ring; ctx.current = ring + 4; ctx.end = ring + 16;
        reset(); fin_calls = 0;
        gCellGcmDebugCallback = on_finish;
        cellGcmDebugFinish(&ctx);
        snap();
        EXPECT(st.finishes == 1 && st.packets == 2 && st.failures == 1 && fin_calls == 1, "finish re-scans begin..current and calls the finish callback");
        /* Same buffer reused from the start, and a wrap: Finish keeps no mark. */
        ring[0] = M(NV40TCL_BEGIN_END, 1); ring[1] = 2u; ctx.current = ring + 2;
        reset();
        cellGcmDebugFinish(&ctx);
        snap();
        EXPECT(st.packets == 1 && st.failures == 0, "reused buffer: only begin..current is scanned");
        ctx.current = ring + 4; ctx.end = ring + 3;   /* current past end */
        reset();
        cellGcmDebugFinish(&ctx);
        snap();
        EXPECT(st.malformed == 1 && st.packets == 0 && fin_calls == 3, "current past end: reported, not scanned, callback still called");
        reset(); fin_calls = 0;
        ctx.current = ring + 2; ctx.end = ring + 16;
        gCellGcmDebugCallback = on_finish_recursive;
        cellGcmDebugFinish(&ctx);
        snap();
        EXPECT(fin_calls == 1 && st.finishes == 1, "finish called from the finish callback returns at once");
        gCellGcmDebugCallback = 0;
        reset();
        cellGcmDebugFinish(0);
        snap();
        EXPECT(st.malformed == 1, "null context reported");
    }

    /* Disabling stops checks; the finish callback still runs. */
    {
        cellGcmDebugCheckEnable(0);
        reset(); fin_calls = 0;
        uint32_t bad[2] = { M(NV40TCL_BEGIN_END, 1), 77u };
        ps3tc_gcm_debug_check_span(bad, 2);
        gCellGcmDebugCallback = on_finish;
        static uint32_t r2[2] = { M(NV40TCL_BEGIN_END, 1), 77u };
        CellGcmContextData c2; memset(&c2, 0, sizeof c2);
        c2.begin = r2; c2.current = r2 + 2; c2.end = r2 + 2;
        cellGcmDebugFinish(&c2);
        snap();
        EXPECT(st.failures == 0 && st.packets == 0 && fin_calls == 1, "disabled: no checks, finish callback runs");
        gCellGcmDebugCallback = 0;
    }

    printf("gcm-debug: %s (%u checks, %d failed)\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
