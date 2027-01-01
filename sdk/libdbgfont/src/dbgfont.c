/*
 * PS3 Custom Toolchain -- libdbgfont / dbgfont.c
 *
 * Tier-2 renderer for the cellDbgFont* API family (see
 * sdk/include/cell/dbgfont.h).  Submits NV40 draw commands that
 * overlay text on top of the current frame using an 8-bit font
 * atlas + a vertex/fragment shader pair compiled by cgcomp.
 *
 * Text accumulates in main memory. Draw streams immediate quads into
 * the default FIFO. Short recordings can use the caller's local buffer.
 *
 * The shaders and atlas are embedded as bin2s symbols -- see
 * build/(vp|fp)shader_dbgfont.(vpo|fpo).o and
 * src/dbgfont_atlas_data.h.
 *
 * Layout math: the sample provides x,y as normalized [0..1] screen
 * coordinates.  We map to NDC as (2x-1, 1-2y) so y=0 is the top of
 * the frame.  Glyph size in NDC is a fixed pair of constants scaled
 * by the user's `scale` argument -- we assume ~1280x720 as the
 * baseline resolution.  There's no runtime query of
 * the actual surface resolution (the API doesn't pass it); change
 * DBGFONT_GLYPH_NDC_W/H if your app uses a non-standard resolution.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <ppu-lv2.h>
#include <cell/gcm/ps3tc_fifo_wrap.h>
#include <stdarg.h>
#include <string.h>

#include <ppu-asm.h>
#include <ppu-types.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>

#include <cell/dbgfont.h>
#include <cell/gcm.h>

/* Console subsystem integration. */
extern void _cellDbgFontInitStdoutConsole(void);
extern void _cellDbgFontDrawConsoles(void);

/* 128x128 8-bit-alpha font atlas -- bytes stored as a brace-list
 * fragment in dbgfont_atlas_data.h (matches PSL1GHT's include-in-
 * initializer idiom).  ASCII mapped starting at space on row 2. */
static const uint8_t dbgfont_atlas_data[128 * 128] = {
#include "dbgfont_atlas_data.h"
};

/* ----- atlas + glyph constants (match PSL1GHT's dbgfont.cpp) ------ */
#define DBGFONT_ATLAS_W            128
#define DBGFONT_ATLAS_H            128
#define DBGFONT_ATLAS_BYTES        (DBGFONT_ATLAS_W * DBGFONT_ATLAS_H)
#define DBGFONT_GLYPH_W_PX         8
#define DBGFONT_GLYPH_H_PX         9
#define DBGFONT_TAB_SIZE           4

/* Glyph size in NDC units at scale=1.0 on a 1280x720 baseline.
 * NDC ranges from -1..+1 across the screen -> 2 units total.  An 8px
 * glyph on a 1280px-wide screen is 2 * 8 / 1280 = 0.0125 wide; a 9px
 * tall glyph on 720 tall is 2 * 9 / 720 = 0.025.  Kerning adds 1 px
 * horizontally (glyph+1) and vertically (glyph+1). */
#define DBGFONT_GLYPH_NDC_W        (2.0f * (float)DBGFONT_GLYPH_W_PX / 1280.0f)
#define DBGFONT_GLYPH_NDC_H        (2.0f * (float)DBGFONT_GLYPH_H_PX / 720.0f)
#define DBGFONT_KERN_NDC_W         (2.0f * (float)(DBGFONT_GLYPH_W_PX + 1) / 1280.0f)
#define DBGFONT_LINE_NDC_H         (2.0f * (float)(DBGFONT_GLYPH_H_PX + 1) / 720.0f)

/* ----- bin2s-emitted shader binaries ------------------------------ */
extern const uint8_t vpshader_dbgfont_vpo[];
extern const uint8_t fpshader_dbgfont_fpo[];

/* ----- renderer state --------------------------------------------- */

typedef struct {
    float x, y, scale;
    uint32_t rgba;
    uint8_t code;
} Glyph;

typedef struct {
    uint16_t left, top, right, bottom;
    float u0, v0, u1, v1;
} GlyphUV;
static GlyphUV uv[256];

static struct {
    int      initialized;

    /* Region layout inside the caller-provided local buffer. */
    uint8_t *atlas_mem;        /* vidmem addr of font atlas upload   */
    uint32_t atlas_off;        /* RSX IO offset for the atlas        */
    uint8_t *fp_ucode_mem;     /* vidmem addr of fragment ucode copy */
    uint32_t fp_ucode_off;     /* RSX IO offset for fragment ucode   */

    Glyph *batch;
    uint32_t *commands;
    unsigned command_words;
    unsigned used;
    unsigned limit;

    /* Shader handles.  The .vpo / .fpo blobs we ship are CgBinaryProgram
     * containers (rsx-cg-compiler output), so we consume them through
     * the cellGcmCg* / cellGcmSet* API rather than the legacy cgcomp-
     * format `rsxVertexProgram` struct walkers (the layouts differ --
     * feeding a CgBinaryProgram to rsxLoadVertexProgram crashes the
     * GPU).  vp_ucode is a sys-mem pointer into the VP blob; the FP
     * ucode is memcpy'd into fp_ucode_mem so RSX can read it from
     * vidmem. */
    CGprogram vp;
    CGprogram fp;
    void     *vp_ucode;

    /* Shader attribute slot indices (resolved via rsx*ProgramGetAttrib
     * against the shader names "position", "color", "texcoord",
     * "texture"). */
    int pos_attrib;
    int col_attrib;
    int uv_attrib;
    int tex_unit;

    /* CELL_DBGFONT_MAGFILTER_* from the config (NEAREST unless asked). */
    int mag_linear;
    /* Half the screen size in pixels, from the config; 0 = unknown.
     * When known, glyph origins, sizes and advances land on whole
     * pixels, so every glyph samples the atlas at the same phase. */
    float half_w, half_h;
} g_dbgfont;

/* ------------------------------------------------------------------ */
/*   Helpers                                                          */
/* ------------------------------------------------------------------ */

/* Atlas coordinates are exact, nonnegative multiples of 1/128. For
 * n/128 the biased binary16 exponent is floor(log2(n)) + 8. */
static uint16_t atlas_half(unsigned n)
{
    if (!n) return 0;
    unsigned top = 31u - __builtin_clz(n);
    return (uint16_t)(((top + 7u) << 10) + (n << (10u - top)));
}

static void init_uv(void)
{
    for (unsigned c = 32; c < 256; ++c) {
        unsigned x = (c % 16) * DBGFONT_GLYPH_W_PX;
        unsigned y = (c / 16 - 2) * DBGFONT_GLYPH_H_PX + 1;
        uv[c] = (GlyphUV){atlas_half(x), atlas_half(y),
                         atlas_half(x + DBGFONT_GLYPH_W_PX),
                         atlas_half(y + DBGFONT_GLYPH_H_PX),
                         (float)x / DBGFONT_ATLAS_W, (float)y / DBGFONT_ATLAS_H,
                         (float)(x + DBGFONT_GLYPH_W_PX) / DBGFONT_ATLAS_W,
                         (float)(y + DBGFONT_GLYPH_H_PX) / DBGFONT_ATLAS_H};
    }
}

static inline int is_printable(char c) { return ((uint8_t)c & 0x7fu) > 31; }

/* Round an NDC coordinate or length to the pixel grid, when the screen
 * size is known (half = half the screen size in pixels). */
static float snap_pos(float ndc, float half)
{
    if (half <= 0.0f) return ndc;
    return (float)(int)((ndc + 1.0f) * half + 0.5f) / half - 1.0f;
}

static float snap_len(float ndc, float half)
{
    if (half <= 0.0f) return ndc;
    int px = (int)(ndc * half + 0.5f);
    return (float)(px < 1 ? 1 : px) / half;
}

/* ------------------------------------------------------------------ */
/*   Init / Exit                                                      */
/* ------------------------------------------------------------------ */

int32_t cellDbgFontInitGcm(const CellDbgFontConfigGcm *cfg)
{
    if (!cfg || !cfg->localBufAddr || cfg->localBufSize == 0) return -1;

    /* Preserve the old 36-byte vertex budget for small buffers. Larger
     * buffers get the measured character limit. Both layouts can hold
     * the corresponding number of 64-byte quads after the atlas. */
    const uint32_t prefix = CELL_DBGFONT_FRAGMENT_SIZE + CELL_DBGFONT_TEXTURE_SIZE;
    if (cfg->localBufSize < prefix + 4u * CELL_DBGFONT_VERTEX_SIZE) return -1;
    unsigned limit = (cfg->localBufSize - prefix) / (4u * CELL_DBGFONT_VERTEX_SIZE);
    if (cfg->localBufSize > 98432u) {
        unsigned measured = (cfg->localBufSize - 98432u) / 64u;
        if (measured > limit) limit = measured;
    }
    uint8_t *base = (uint8_t *)(uintptr_t)cfg->localBufAddr;
    uint8_t *atlas = base + CELL_DBGFONT_FRAGMENT_SIZE;
    uint32_t atlas_off, fp_off;
    if (gcmAddressToOffset(atlas, &atlas_off) || gcmAddressToOffset(base, &fp_off)) return -1;
    /* The state and short array bindings fit in 256 words. For a recording,
     * rsxDrawVertexArray adds one data word per 256 vertices and at
     * most one method header per data word. Keep both in the same
     * allocation as the glyphs, even for very large user buffers. */
    unsigned command_words = 256u + 2u * ((limit + 63u) / 64u);
    Glyph *batch = malloc(limit * sizeof(*batch) + command_words * sizeof(uint32_t));
    if (!batch) return CELL_ERROR_CAST(0x80010004);
    free(g_dbgfont.batch);
    memset(&g_dbgfont, 0, sizeof(g_dbgfont));
    g_dbgfont.fp_ucode_mem = base;
    g_dbgfont.fp_ucode_off = fp_off;
    g_dbgfont.atlas_mem = atlas;
    g_dbgfont.atlas_off = atlas_off;

    /* Copy the atlas bitmap into vidmem.  The provided texture
     * region is 256x256; we only use the top-left 128x128. */
    memcpy(g_dbgfont.atlas_mem, dbgfont_atlas_data, DBGFONT_ATLAS_BYTES);

    /* The compiled .vpo / .fpo are CgBinaryProgram blobs from
     * rsx-cg-compiler.  Walk them via the cellGcmCg* API: the FP ucode
     * blob lives inside the .fpo container -- copy it into vidmem and
     * leave fp_offset for cellGcmSetFragmentProgram; the VP ucode is
     * read straight from sysmem at draw time. */
    g_dbgfont.vp = (CGprogram)vpshader_dbgfont_vpo;
    g_dbgfont.fp = (CGprogram)fpshader_dbgfont_fpo;

    cellGcmCgInitProgram(g_dbgfont.vp);
    cellGcmCgInitProgram(g_dbgfont.fp);

    void *fp_src = NULL;
    uint32_t fp_size = 0;
    cellGcmCgGetUCode(g_dbgfont.fp, &fp_src, &fp_size);
    if (!fp_src || fp_size > CELL_DBGFONT_FRAGMENT_SIZE) goto fail;
    memcpy(g_dbgfont.fp_ucode_mem, fp_src, fp_size);

    uint32_t vp_size = 0;
    cellGcmCgGetUCode(g_dbgfont.vp, &g_dbgfont.vp_ucode, &vp_size);

    /* Resolve attribute slots from the CgBinary parameter table.
     * cellGcmCgGetParameterResource returns CG_ATTR0..15 for vertex
     * inputs and CG_TEXUNIT0..15 for fragment-program samplers; we
     * subtract the bank base so the result is a plain attribute /
     * texture-unit index. */
    CGparameter pa = cellGcmCgGetNamedParameter(g_dbgfont.vp, "position");
    CGparameter ca = cellGcmCgGetNamedParameter(g_dbgfont.vp, "color");
    CGparameter ta = cellGcmCgGetNamedParameter(g_dbgfont.vp, "texcoord");
    CGparameter tu = cellGcmCgGetNamedParameter(g_dbgfont.fp, "texture");
    if (!pa || !ca || !ta || !tu) goto fail;
    g_dbgfont.pos_attrib = (int)cellGcmCgGetParameterResource(g_dbgfont.vp, pa) - CG_ATTR0;
    g_dbgfont.col_attrib = (int)cellGcmCgGetParameterResource(g_dbgfont.vp, ca) - CG_ATTR0;
    g_dbgfont.uv_attrib  = (int)cellGcmCgGetParameterResource(g_dbgfont.vp, ta) - CG_ATTR0;
    g_dbgfont.tex_unit   = (int)cellGcmCgGetParameterResource(g_dbgfont.fp, tu) - CG_TEXUNIT0;

    g_dbgfont.mag_linear = (cfg->option & CELL_DBGFONT_MAGFILTER_LINEAR) != 0;
    g_dbgfont.half_w = cfg->screenWidth * 0.5f;
    g_dbgfont.half_h = cfg->screenHeight * 0.5f;
    init_uv();
    g_dbgfont.batch = batch;
    g_dbgfont.limit = limit;
    g_dbgfont.commands = (uint32_t *)(batch + limit);
    g_dbgfont.command_words = command_words;
    g_dbgfont.initialized = 1;

    /* Auto-create the stdout console at slot 0. */
    _cellDbgFontInitStdoutConsole();
    return 0;

fail:
    free(batch);
    return -1;
}

int32_t cellDbgFontExitGcm(void)
{
    /* Close all active console slots. */
    for (int i = 0; i < 8; i++) {
        cellDbgFontConsoleClose((CellDbgFontConsoleId)i);
    }
    free(g_dbgfont.batch);
    g_dbgfont.batch = NULL;
    g_dbgfont.initialized = 0;
    return 0;
}

/* ------------------------------------------------------------------ */
/*   String staging                                                   */
/* ------------------------------------------------------------------ */

int32_t cellDbgFontPuts(float x, float y, float scale, uint32_t color, const char *s)
{
    if (!g_dbgfont.initialized || !s) return 0;

    uint32_t rgba = (color << 8) | (color >> 24);

    /* Convert normalized [0..1] anchor to NDC [-1..+1] with Y-down
     * screen convention (y=0 is top).  Subsequent glyph positions
     * are in NDC and track via cursor offsets. */
    float cursor_x_ndc = snap_pos(2.0f * x - 1.0f, g_dbgfont.half_w);
    float cursor_y_ndc = snap_pos(1.0f - 2.0f * y, g_dbgfont.half_h);
    float origin_x_ndc = cursor_x_ndc;

    float kern_w = snap_len(DBGFONT_KERN_NDC_W * scale, g_dbgfont.half_w);
    float line_h = snap_len(DBGFONT_LINE_NDC_H * scale, g_dbgfont.half_h);
    float tab_w  = kern_w * DBGFONT_TAB_SIZE;

    int written = 0;
    for (const char *p = s; *p; p++) {
        char ch = *p;
        if (is_printable(ch)) {
            if (g_dbgfont.used == g_dbgfont.limit) return CELL_ERROR_CAST(0x80510106);
            g_dbgfont.batch[g_dbgfont.used++] =
                (Glyph){cursor_x_ndc, cursor_y_ndc, scale, rgba, (uint8_t)ch};
            cursor_x_ndc += kern_w;
            written++;
        } else if (ch == '\n') {
            cursor_x_ndc = origin_x_ndc;
            cursor_y_ndc -= line_h;
        } else if (ch == '\t') {
            cursor_x_ndc += tab_w;
        } else {
            /* Advance blanks (space and anything else non-printable) so
             * layout still makes sense -- matches PSL1GHT's fallthrough. */
            cursor_x_ndc += kern_w;
        }
    }
    return written;
}

int32_t cellDbgFontPrintf(float x, float y, float scale, uint32_t color, const char *fmt, ...)
{
    if (!g_dbgfont.initialized || !fmt) return 0;

    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (m < 0) return 0;
    return cellDbgFontPuts(x, y, scale, color, buf);
}

/* ------------------------------------------------------------------ */
/*   FIFO submit                                                      */
/* ------------------------------------------------------------------ */

/* Interleaved vertices for the short, vertex-array recording. */
typedef struct {
    float x, y;
    uint32_t rgba;
    uint16_t u, v;
} Vertex;

_Static_assert(sizeof(Vertex) == 16, "one quad must occupy 64 bytes");

static void write_quads(Vertex *v, const Glyph *glyphs, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        const Glyph *g = &glyphs[i];
        float x = g->x, y = g->y;
        float right = x + snap_len(DBGFONT_GLYPH_NDC_W * g->scale, g_dbgfont.half_w);
        float bottom = y - snap_len(DBGFONT_GLYPH_NDC_H * g->scale, g_dbgfont.half_h);
        GlyphUV t = uv[g->code];
        uint32_t c = g->rgba;
        *v++ = (Vertex){x,     y,      c, t.left,  t.top};
        *v++ = (Vertex){right, y,      c, t.right, t.top};
        *v++ = (Vertex){right, bottom, c, t.right, t.bottom};
        *v++ = (Vertex){x,     bottom, c, t.left,  t.bottom};
    }
}

static uint32_t room(const gcmContextData *ctx)
{
    uintptr_t here = (uintptr_t)ctx->current, end = (uintptr_t)ctx->end;
    return here && end > here ? (uint32_t)((end - here) / sizeof(uint32_t)) : 0;
}

/* Internal diagnostics for the recording and FIFO tests. */
unsigned ps3tc_dbgfont_immediate_count;
unsigned ps3tc_dbgfont_short_count;

static int draw_recorded(gcmContextData *dst, gcmContextData *state)
{
    const uint32_t off = g_dbgfont.atlas_off + CELL_DBGFONT_TEXTURE_SIZE;
    rsxBindVertexArrayAttrib(state, g_dbgfont.pos_attrib, 0, off,
                             sizeof(Vertex), 2, CELL_GCM_VERTEX_F, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(state, g_dbgfont.col_attrib, 0, off + offsetof(Vertex, rgba),
                             sizeof(Vertex), 4, CELL_GCM_VERTEX_UB, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(state, g_dbgfont.uv_attrib, 0, off + offsetof(Vertex, u),
                             sizeof(Vertex), 2, CELL_GCM_VERTEX_SF, GCM_LOCATION_RSX);

    /* rsxDrawVertexArray already sends the three 0x1714 invalidations.
     * Add 0x1710 in front where possible. Preserve the historical minimum
     * length of an exact-fit recording. */
    uint32_t *extra = state->current;
    *state->current++ = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE2, 1);
    *state->current++ = 0;
    rsxDrawVertexArray(state, GCM_TYPE_QUADS, 0, 4u * g_dbgfont.used);
    uint32_t count = (uint32_t)(state->current - state->begin);
    if (room(dst) < count) {
        if (room(dst) >= count - 2u) {
            memmove(extra, extra + 2, (state->current - extra - 2) * sizeof(*extra));
            count -= 2;
        } else if (!dst->callback || ps3tc_gcm_invoke_callback(dst, count) != 0 ||
                   room(dst) < count) {
            return -1;
        }
    }
    write_quads((Vertex *)(g_dbgfont.atlas_mem + CELL_DBGFONT_TEXTURE_SIZE),
                g_dbgfont.batch, g_dbgfont.used);
    memcpy(dst->current, state->begin, count * sizeof(uint32_t));
    dst->current += count;
    ++ps3tc_dbgfont_short_count;
    return 0;
}

/* Begin (including the vertex cache invalidation) and end take eight
 * words together. Each corner has two 2f methods. A colour change takes
 * one 4ub method, including the first colour of every chunk. */
enum { CHUNK_QUADS = 64, DRAW_WORDS = 8, QUAD_WORDS = 24, COLOR_WORDS = 2 };

static unsigned chunk_words(const Glyph *g, unsigned n)
{
    unsigned words = DRAW_WORDS + QUAD_WORDS * n + COLOR_WORDS;
    for (unsigned i = 1; i < n; ++i)
        if (g[i].rgba != g[i-1].rgba) words += COLOR_WORDS;
    return words;
}

static inline void corner(gcmContextData *part, float x, float y, float u, float v)
{
    /* Position completes the vertex. These emitters write directly into
     * the previously reserved chunk without a callback per attribute. */
    ps3tc_gcm_state_vertex_data_2f_unsafe(part, g_dbgfont.uv_attrib, (float[]){u, v});
    ps3tc_gcm_state_vertex_data_2f_unsafe(part, g_dbgfont.pos_attrib, (float[]){x, y});
}

static void emit_chunk(gcmContextData *part, const Glyph *glyphs, unsigned n)
{
    cellGcmSetDrawBegin(part, GCM_TYPE_QUADS);
    for (unsigned i = 0; i < n; ++i) {
        const Glyph *g = &glyphs[i];
        if (!i || g->rgba != g[-1].rgba)
            ps3tc_gcm_state_vertex_data_4ub_unsafe(part, g_dbgfont.col_attrib,
                                                   (const uint8_t *)&g->rgba);
        float x = g->x, y = g->y;
        float right = x + snap_len(DBGFONT_GLYPH_NDC_W * g->scale, g_dbgfont.half_w);
        float bottom = y - snap_len(DBGFONT_GLYPH_NDC_H * g->scale, g_dbgfont.half_h);
        const GlyphUV *t = &uv[g->code];
        corner(part, x, y, t->u0, t->v0);
        corner(part, right, y, t->u1, t->v0);
        corner(part, right, bottom, t->u1, t->v1);
        corner(part, x, bottom, t->u0, t->v1);
    }
    cellGcmSetDrawEnd(part);
}

static int submit(gcmContextData *dst, gcmContextData *state)
{
    unsigned prefix = (unsigned)(state->current - state->begin);
    const Glyph *batch = g_dbgfont.batch;
    unsigned used = g_dbgfont.used;
    /* Only the default FIFO may wrap between chunks. A custom context
     * must hold the entire draw before we write the first word. */
    if (dst->callback != (gcmContextCallback)(uintptr_t)lv2_fn_to_callback_ea(ps3tc_fifo_wrap_callback)) {
        unsigned words = prefix;
        for (unsigned i = 0; i < used; i += CHUNK_QUADS) {
            unsigned n = used - i;
            words += chunk_words(batch + i, n > CHUNK_QUADS ? CHUNK_QUADS : n);
            if (words > room(dst)) return draw_recorded(dst, state);
        }
    }
    uint32_t *out = ps3tc_gcm_reserve(dst, prefix);
    if (!out) return -1;
    memcpy(out, state->begin, prefix * sizeof(*out));
    for (unsigned i = 0; i < used; i += CHUNK_QUADS) {
        unsigned n = used - i;
        if (n > CHUNK_QUADS) n = CHUNK_QUADS;
        unsigned words = chunk_words(batch + i, n);
        uint32_t *p = ps3tc_gcm_reserve(dst, words);
        if (!p) return -1;
        gcmContextData part = *dst;
        part.current = part.begin = p;
        part.end = p + words;
        part.callback = NULL;
        emit_chunk(&part, batch + i, n);
    }
    ++ps3tc_dbgfont_immediate_count;
    return 0;
}


int32_t cellDbgFontDrawGcm(void)
{
    if (!g_dbgfont.initialized) return -1;

    gcmContextData *dst = gCellGcmCurrentContext;
    if (!dst) return -1;
    unsigned pending = g_dbgfont.used;
    _cellDbgFontDrawConsoles();
    if (!g_dbgfont.used) return 0;

    /* Stage the renderer state. Both submission paths can
     * determine the exact space required before touching a recording. */
    gcmContextData scratch = *dst;
    scratch.begin = scratch.current = g_dbgfont.commands;
    scratch.end = scratch.begin + g_dbgfont.command_words;
    scratch.callback = NULL;
    gcmContextData *ctx = &scratch;

    /* Overlay render state: alpha-blend on, depth-test off, no logic
     * op, no depth write.  Matches the PSL1GHT renderer. */
    rsxSetBlendFunc(ctx, GCM_SRC_ALPHA, GCM_ONE_MINUS_SRC_ALPHA,
                        GCM_SRC_ALPHA, GCM_ONE_MINUS_SRC_ALPHA);
    rsxSetBlendEquation(ctx, GCM_FUNC_ADD, GCM_FUNC_ADD);
    rsxSetBlendEnable(ctx, GCM_TRUE);
    rsxSetLogicOpEnable(ctx, GCM_FALSE);
    rsxSetDepthTestEnable(ctx, GCM_FALSE);

    /* Bind the vertex + fragment shaders. */
    cellGcmSetVertexProgram(ctx, g_dbgfont.vp, g_dbgfont.vp_ucode);
    cellGcmSetFragmentProgram(ctx, g_dbgfont.fp, g_dbgfont.fp_ucode_off);

    /* Describe the font atlas as a 2D 8-bit alpha texture.  The
     * fragment shader samples it and uses .w as the alpha-kill
     * coverage, so we remap all four destination channels onto the
     * B source channel (which, for _FORMAT_B8, carries the single
     * byte of the texel). */
    gcmTexture tex = {
        .format    = GCM_TEXTURE_FORMAT_B8 | GCM_TEXTURE_FORMAT_LIN,
        .mipmap    = 1,
        .dimension = GCM_TEXTURE_DIMS_2D,
        .cubemap   = GCM_FALSE,
        .remap     = GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_B_SHIFT |
                     GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_G_SHIFT |
                     GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_R_SHIFT |
                     GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_A_SHIFT |
                     GCM_TEXTURE_REMAP_COLOR_B    << GCM_TEXTURE_REMAP_COLOR_B_SHIFT |
                     GCM_TEXTURE_REMAP_COLOR_B    << GCM_TEXTURE_REMAP_COLOR_G_SHIFT |
                     GCM_TEXTURE_REMAP_COLOR_B    << GCM_TEXTURE_REMAP_COLOR_R_SHIFT |
                     GCM_TEXTURE_REMAP_COLOR_B    << GCM_TEXTURE_REMAP_COLOR_A_SHIFT,
        .width     = DBGFONT_ATLAS_W,
        .height    = DBGFONT_ATLAS_H,
        .depth     = 1,
        .pitch     = DBGFONT_ATLAS_W,
        .location  = GCM_LOCATION_RSX,
        .offset    = g_dbgfont.atlas_off,
    };
    rsxLoadTexture(ctx, g_dbgfont.tex_unit, &tex);
    rsxTextureControl(ctx, g_dbgfont.tex_unit, GCM_TRUE, 0 << 8, 12 << 8,
                      GCM_TEXTURE_MAX_ANISO_1);
    /* Minified text (smaller than the 8x9 font) filters, so a glyph
     * keeps every stroke as coverage instead of dropping rows; the
     * magnification filter follows the config. */
    rsxTextureFilter(ctx, g_dbgfont.tex_unit, 0,
                     GCM_TEXTURE_LINEAR,
                     g_dbgfont.mag_linear ? GCM_TEXTURE_LINEAR : GCM_TEXTURE_NEAREST,
                     GCM_TEXTURE_CONVOLUTION_QUINCUNX);
    rsxTextureWrapMode(ctx, g_dbgfont.tex_unit,
                       GCM_TEXTURE_REPEAT, GCM_TEXTURE_REPEAT, GCM_TEXTURE_REPEAT,
                       GCM_TEXTURE_UNSIGNED_REMAP_NORMAL,
                       GCM_TEXTURE_ZFUNC_LESS, 0);

    int result = submit(dst, ctx);
    /* On retry the consoles will be appended again. */
    g_dbgfont.used = result ? pending : 0;
    return result;
}

/* ------------------------------------------------------------------ */
/*   Backward-compat: pre-Gcm API wrappers                            */
/* ------------------------------------------------------------------ */
/*
 * Old-API CellDbgFontConfig uses three uint32_t fields (bufSize,
 * screenWidth, screenHeight).  The wrappers below allocate a
 * local-memory buffer large enough for the fragment ucode + texture
 * atlas + a 1024-vertex pool, fill a CellDbgFontConfigGcm, and
 * delegate to the Gcm API.
 *
 * Sample config site (cgb_basic_psgl main.cpp:452-457):
 *   CellDbgFontConfig cfg;
 *   memset(&cfg, 0, sizeof(CellDbgFontConfig));
 *   cfg.bufSize = 512;
 *   cfg.screenWidth = iWidth;
 *   cfg.screenHeight = iHeight;
 *   cellDbgFontInit(&cfg);
 *
 * Buffer pool: LOCAL (all buffers in RSX-local memory).
 * Option flags: VERTEX_LOCAL | TEXTURE_LOCAL (InitGcm does not
 *               consume option; included for forward compatibility).
 */

/* Total local-buffer size the compat wrapper allocates:
 *    fragment ucode (CELL_DBGFONT_FRAGMENT_SIZE)
 *  + texture atlas  (CELL_DBGFONT_TEXTURE_SIZE)
 *  + vertex pool    (1024 * CELL_DBGFONT_VERTEX_SIZE) */
#define DBGFONT_COMPAT_BUF_SIZE \
    (CELL_DBGFONT_FRAGMENT_SIZE + CELL_DBGFONT_TEXTURE_SIZE + \
     1024u * CELL_DBGFONT_VERTEX_SIZE)

static void *g_compat_buf = NULL;

int32_t cellDbgFontInit(const CellDbgFontConfig *cfg)
{
    if (!cfg || cfg->bufSize == 0u) return -1;

    void *buf = rsxMemalign(128, DBGFONT_COMPAT_BUF_SIZE);
    if (!buf) return -1;
    memset(buf, 0, DBGFONT_COMPAT_BUF_SIZE);

    CellDbgFontConfigGcm gcmCfg;
    memset(&gcmCfg, 0, sizeof(gcmCfg));
    gcmCfg.localBufAddr = (sys_addr_t)(uintptr_t)buf;
    gcmCfg.localBufSize = DBGFONT_COMPAT_BUF_SIZE;
    gcmCfg.screenWidth  = cfg->screenWidth;
    gcmCfg.screenHeight = cfg->screenHeight;
    gcmCfg.option       = CELL_DBGFONT_VERTEX_LOCAL
                        | CELL_DBGFONT_TEXTURE_LOCAL;

    int32_t rc = cellDbgFontInitGcm(&gcmCfg);
    if (rc != 0) {
        rsxFree(buf);
        return rc;
    }
    g_compat_buf = buf;
    return 0;
}

int32_t cellDbgFontExit(void)
{
    int32_t rc = cellDbgFontExitGcm();
    if (g_compat_buf) {
        rsxFree(g_compat_buf);
        g_compat_buf = NULL;
    }
    return rc;
}

int32_t cellDbgFontDraw(void)
{
    return cellDbgFontDrawGcm();
}

int32_t cellDbgFontVprintf(float x, float y, float scale, uint32_t color,
                           const char *fmt, va_list ap)
{
    if (!fmt) return 0;
    char buf[1024];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n < 0) return 0;
    return cellDbgFontPuts(x, y, scale, color, buf);
}
