/*
 * gcm-texture-setters-host.c — exact command words for the texture sampler
 * commands (card t_819bb57f, subset 2): SetTextureBorder, SetTextureRemap,
 * SetTextureAddressAnisoBiasRemap, SetTextureControlAlphaKill,
 * SetTextureFilterSigned, and the vertex-texture SetVertexTextureAddress,
 * -Filter, -Control and -BorderColor.
 *
 * Each new command must write exactly the expected words, advance current by
 * that many, leave the next slot untouched, and write nothing on a ring one
 * word short with no callback.  The vertex-texture unsafe natives (behind
 * the existing link-time *Unsafe forms) are checked too.  The commands whose
 * natives were generalized (SetTexture, SetTextureControl, SetTextureFilter,
 * SetTextureAddressAnisoBias) must still emit their old words, with the new
 * field zero.
 *
 * The expected words are written out from the method offsets and field
 * layouts (method header = count << 18 | offset), not from <rsx/nv40.h>.
 * Fragment texture methods step by 32 bytes per unit (CONTROL3 by 4); vertex
 * texture methods by 32.  Unit 2 (fragment) and unit 1 (vertex) are used so
 * the per-unit stride is exercised.
 *
 * Aliasing: as in gcm-state-setters-host.c, each command runs on a context
 * local to emit(), and the ring is inspected only after emit() returns.
 *
 * Host note: -DATTRIBUTE_PRXPTR= neutralizes the PowerPC pointer mode.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <cell/gcm.h>
#include <cell/gcm/gcm_tex_bridge.h>

#define SENTINEL 0xccccccccu
#define RING_WORDS 16u
#define M(offset, count) (((uint32_t)(count) << 18) | (uint32_t)(offset))

static int failures;
static uint32_t ring[RING_WORDS];

typedef void (*emit_fn)(CellGcmContextData *c);

static unsigned emit(emit_fn fn, uint32_t room)
{
    for (unsigned i = 0; i < RING_WORDS; i++) ring[i] = SENTINEL;
    CellGcmContextData c;
    c.begin = ring;
    c.current = ring;
    c.end = ring + room;
    c.callback = NULL;
    fn(&c);
    return (unsigned)(c.current - c.begin);
}

static void expect(const char *name, const uint32_t *want, unsigned n, unsigned adv)
{
    int ok = adv == n && ring[n] == SENTINEL;
    for (unsigned i = 0; ok && i < n; i++) ok = ring[i] == want[i];
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     advanced %u word(s), want %u:", adv, n);
        for (unsigned i = 0; i <= n && i < RING_WORDS; i++) printf(" %08x", ring[i]);
        printf("\n     want:");
        for (unsigned i = 0; i < n; i++) printf(" %08x", want[i]);
        printf("\n");
    }
}

static void expect_refused(const char *name, unsigned adv)
{
    int ok = adv == 0;
    for (unsigned i = 0; ok && i < RING_WORDS; i++) ok = ring[i] == SENTINEL;
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}

/* A safe command: exact words, then refusal on a ring one word short. */
static void check_safe(const char *label, const uint32_t *want, unsigned n, emit_fn safe)
{
    char name[112];
    unsigned adv = emit(safe, RING_WORDS);
    snprintf(name, sizeof name, "%s", label); expect(name, want, n, adv);
    adv = emit(safe, n - 1);
    snprintf(name, sizeof name, "%s, ring one word short", label); expect_refused(name, adv);
}

static void check_words(const char *label, const uint32_t *want, unsigned n, emit_fn fn)
{
    expect(label, want, n, emit(fn, RING_WORDS));
}

#define EMITTER(fn, call) static void fn(CellGcmContextData *c) { call; }

static CellGcmTexture tex(void)
{
    CellGcmTexture t;
    memset(&t, 0, sizeof t);
    t.format = 0x85;            /* a real texture format: carries the 0x80 bit */
    t.mipmap = 1;
    t.dimension = 2;
    t.cubemap = 0;
    t.remap = 0x0000aae4u;
    t.width = 256;
    t.height = 128;
    t.depth = 1;
    t.location = 0;             /* local */
    t.pitch = 1024;
    t.offset = 0x00100000u;
    return t;
}

EMITTER(remap_safe,     cellGcmSetTextureRemap(c, 2, 0x0000aae4u))
EMITTER(addr_remap,     cellGcmSetTextureAddressAnisoBiasRemap(c, 2, 1, 3, 5, 1, 7, 0xf, 2, 1))
EMITTER(addr_old,       cellGcmSetTextureAddressAnisoBias(c, 2, 1, 3, 5, 1, 7, 0xf, 2))
EMITTER(ctl_alphakill,  cellGcmSetTextureControlAlphaKill(c, 2, 1, 0x10, 0xc00, 3, 2))
EMITTER(ctl_old,        cellGcmSetTextureControl(c, 2, 1, 0x10, 0xc00, 3))
EMITTER(flt_signed,     cellGcmSetTextureFilterSigned(c, 2, 0x1abc, 3, 2, 1, 1, 0, 1, 1))
EMITTER(flt_old,        cellGcmSetTextureFilter(c, 2, 0x1abc, 3, 2, 1))
static void border0(CellGcmContextData *c) { CellGcmTexture t = tex(); cellGcmSetTextureBorder(c, 2, &t, 0); }
static void border1(CellGcmContextData *c) { CellGcmTexture t = tex(); cellGcmSetTextureBorder(c, 2, &t, 1); }
static void settex(CellGcmContextData *c)  { CellGcmTexture t = tex(); cellGcmSetTexture(c, 2, &t); }

EMITTER(vaddr_safe,  cellGcmSetVertexTextureAddress(c, 1, 2, 3))
EMITTER(vaddr_un,    ps3tc_gcm_vertex_texture_address_unsafe(c, 1, 2, 3))
EMITTER(vflt_safe,   cellGcmSetVertexTextureFilter(c, 1, 0x0abc))
EMITTER(vflt_un,     ps3tc_gcm_vertex_texture_filter_unsafe(c, 1, 0x0abc))
EMITTER(vctl_safe,   cellGcmSetVertexTextureControl(c, 1, 1, 0x20, 0x40))
EMITTER(vctl_un,     ps3tc_gcm_vertex_texture_control_unsafe(c, 1, 1, 0x20, 0x40))
EMITTER(vctl_mask_min, cellGcmSetVertexTextureControl(c, 1, 0, 0xffff, 0))
EMITTER(vctl_mask_max, cellGcmSetVertexTextureControl(c, 1, 0, 0, 0xffff))
EMITTER(vbc_safe,    cellGcmSetVertexTextureBorderColor(c, 1, 0x11223344u))
EMITTER(vbc_un,      ps3tc_gcm_vertex_texture_border_color_unsafe(c, 1, 0x11223344u))

#define N(a) ((unsigned)(sizeof(a) / sizeof((a)[0])))

int main(void)
{
    {   /* CONTROL1 (remap) 0x1a10 + 32*2 */
        static const uint32_t w[] = { M(0x1a50, 1), 0x0000aae4u };
        check_safe("SetTextureRemap", w, N(w), remap_safe);
    }
    {   /* ADDRESS 0x1a08 + 32*2: wraps 1 | anisoBias 2 <<4 | wrapt 3 <<8 | unsignedRemap 1 <<12
         * | wrapr 5 <<16 | gamma 0xf <<20 | signedRemap 1 <<24 | zfunc 7 <<28 */
        static const uint32_t w[] = { M(0x1a48, 1), 0x71f51321u };
        check_safe("SetTextureAddressAnisoBiasRemap", w, N(w), addr_remap);
        static const uint32_t old[] = { M(0x1a48, 1), 0x70f51321u };
        check_words("SetTextureAddressAnisoBias unchanged (signed remap 0)", old, N(old), addr_old);
    }
    {   /* CONTROL0 0x1a0c + 32*2: alphakill 2 <<2 | maxaniso 3 <<4 | maxlod 0xc00 <<7
         * | minlod 0x10 <<19 | enable 1 <<31 */
        static const uint32_t w[] = { M(0x1a4c, 1), 0x80860038u };
        check_safe("SetTextureControlAlphaKill", w, N(w), ctl_alphakill);
        static const uint32_t old[] = { M(0x1a4c, 1), 0x80860030u };
        check_words("SetTextureControl unchanged (alpha-kill 0)", old, N(old), ctl_old);
    }
    {   /* FILTER 0x1a14 + 32*2: bias 0x1abc | conv 1 <<13 | min 3 <<16 | mag 2 <<24
         * | as 1 <<28 | rs 0 <<29 | gs 1 <<30 | bs 1 <<31 */
        static const uint32_t w[] = { M(0x1a54, 1), 0xd2033abcu };
        check_safe("SetTextureFilterSigned", w, N(w), flt_signed);
        static const uint32_t old[] = { M(0x1a54, 1), 0x02033abcu };
        check_words("SetTextureFilter unchanged (signs 0)", old, N(old), flt_old);
    }
    {   /* the 9-word texture load, unit 2: OFFSET+FORMAT 0x1a40 (2 words), CONTROL1
         * 0x1a50, IMAGE_RECT 0x1a58, CONTROL3 0x1848.  format = location+1 (1)
         * | dimension 2 <<4 | format 0x85 <<8 | mipmap 1 <<16 | border <<3 | 0x8000
         * (already in 0x85 <<8). */
        static const uint32_t w0[] = { M(0x1a40, 2), 0x00100000u, 0x00018521u,
                                       M(0x1a50, 1), 0x0000aae4u,
                                       M(0x1a58, 1), 0x01000080u,
                                       M(0x1848, 1), 0x00100400u };
        check_safe("SetTextureBorder border 0", w0, N(w0), border0);
        static const uint32_t w1[] = { M(0x1a40, 2), 0x00100000u, 0x00018529u,
                                       M(0x1a50, 1), 0x0000aae4u,
                                       M(0x1a58, 1), 0x01000080u,
                                       M(0x1848, 1), 0x00100400u };
        check_safe("SetTextureBorder border 1", w1, N(w1), border1);
        check_words("SetTexture unchanged (border 1)", w1, N(w1), settex);
    }
    {   /* vertex ADDRESS 0x908 + 32*1: wraps 2 | wrapt 3 <<8 */
        static const uint32_t w[] = { M(0x928, 1), 0x00000302u };
        check_safe("SetVertexTextureAddress", w, N(w), vaddr_safe);
        check_words("vertex address unsafe native", w, N(w), vaddr_un);
    }
    {   /* vertex FILTER 0x914 + 32*1: the bias word */
        static const uint32_t w[] = { M(0x934, 1), 0x00000abcu };
        check_safe("SetVertexTextureFilter", w, N(w), vflt_safe);
        check_words("vertex filter unsafe native", w, N(w), vflt_un);
    }
    {   /* vertex CONTROL0 0x90c + 32*1: maxlod 0x40 <<7 | minlod 0x20 <<19 | enable 1 <<31 */
        static const uint32_t w[] = { M(0x92c, 1), 0x81002000u };
        check_safe("SetVertexTextureControl", w, N(w), vctl_safe);
        check_words("vertex control unsafe native", w, N(w), vctl_un);
        /* each LOD masked to 12 bits; enable 0, so an unmasked minlod would
         * spill into bit 31 and an unmasked maxlod into the minlod field */
        static const uint32_t mmin[] = { M(0x92c, 1), 0x7ff80000u };
        check_words("SetVertexTextureControl minlod mask", mmin, N(mmin), vctl_mask_min);
        static const uint32_t mmax[] = { M(0x92c, 1), 0x0007ff80u };
        check_words("SetVertexTextureControl maxlod mask", mmax, N(mmax), vctl_mask_max);
    }
    {   /* vertex BORDER_COLOR 0x91c + 32*1 */
        static const uint32_t w[] = { M(0x93c, 1), 0x11223344u };
        check_safe("SetVertexTextureBorderColor", w, N(w), vbc_safe);
        check_words("vertex border colour unsafe native", w, N(w), vbc_un);
    }

    if (failures) {
        printf("gcm-texture-setters: FAIL (%d)\n", failures);
        return 1;
    }
    printf("gcm-texture-setters: PASS\n");
    return 0;
}
