/* Host model: each texture writer's Unsafe forms (the unchecked native and
 * the link-time cellGcm*Unsafe) write exactly the words of its safe form and
 * advance current by the same count; the safe form refuses a ring one word
 * short.  Built by gcm-texture-unsafe-test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ppu-types.h>
#include <cell/gcm.h>
#include "../../sdk/libgcm_cmd/src/gcm_state_link.c"

#define SENT 0xccccccccu
#define RING 64u
static uint32_t ring[RING];
static int failures;

#ifdef CELL_GCM_DEBUG
/* The debug build: a texture hook that appends a two-word packet through
 * the context (as a user diagnostic callback may), and a recorded packet
 * hook.  The packet the writer reports must still be its own 9 words at
 * its start, whatever the texture hook appended. */
static CellGcmContextData *g_hook_ctx;
static const uint32_t *g_tex_at, *g_pkt_at;
static uint32_t g_pkt_n;
void ps3tc_gcm_debug_texture(const uint32_t *packet, const void *texture, uint8_t border)
{
    (void)texture; (void)border;
    g_tex_at = packet;
    if (g_hook_ctx) { g_hook_ctx->current[0] = 0x00041d90u; g_hook_ctx->current[1] = 0x00ff00ffu; g_hook_ctx->current += 2; }
}
void ps3tc_gcm_debug_check_span(const uint32_t *start, uint32_t nwords) { if (nwords == 9) { g_pkt_at = start; g_pkt_n = nwords; } }
void ps3tc_gcm_debug_check_header(const uint32_t *start, uint32_t nwords) { (void)start; (void)nwords; }
#endif
typedef void (*emit_fn)(CellGcmContextData *c);
static unsigned emit(emit_fn fn, uint32_t room)
{
    for (unsigned i = 0; i < RING; i++) ring[i] = SENT;
    CellGcmContextData c;
    c.begin = c.current = ring; c.end = ring + room; c.callback = NULL;
    fn(&c);
    return (unsigned)(c.current - c.begin);
}
static CellGcmTexture tex;
static void init_tex(void)
{
    memset(&tex, 0, sizeof tex);
    tex.format = CELL_GCM_TEXTURE_A8R8G8B8 | CELL_GCM_TEXTURE_LN; tex.mipmap = 3; tex.dimension = CELL_GCM_TEXTURE_DIMENSION_2;
    tex.cubemap = 0; tex.remap = 0xaae4u; tex.width = 256; tex.height = 128; tex.depth = 1; tex.location = 1;
    tex.pitch = 1024; tex.offset = 0x00123400u;
}
#define TRIO(id, safe_call, native_call, link_call) \
    static void id##_s(CellGcmContextData *c) { safe_call; } \
    static void id##_n(CellGcmContextData *c) { native_call; } \
    static void id##_l(CellGcmContextData *c) { link_call; }
TRIO(tx,  cellGcmSetTexture(c, 3, &tex), ps3tc_gcm_load_texture_unsafe(c, 3, (const gcmTexture *)&tex), cellGcmSetTextureUnsafe(c, 3, &tex))
TRIO(txb, cellGcmSetTextureBorder(c, 5, &tex, 0), ps3tc_gcm_load_texture_border_unsafe(c, 5, (const gcmTexture *)&tex, 0), cellGcmSetTextureBorderUnsafe(c, 5, &tex, 0))
TRIO(tc,  cellGcmSetTextureControl(c, 2, 1, 0x123, 0x456, 3), ps3tc_gcm_tex_control_unsafe(c, 2, 1, 0x123, 0x456, 3), cellGcmSetTextureControlUnsafe(c, 2, 1, 0x123, 0x456, 3))
TRIO(tca, cellGcmSetTextureControlAlphaKill(c, 2, 1, 0x123, 0x456, 3, 2), ps3tc_gcm_tex_control_alpha_kill_unsafe(c, 2, 1, 0x123, 0x456, 3, 2), cellGcmSetTextureControlAlphaKillUnsafe(c, 2, 1, 0x123, 0x456, 3, 2))
TRIO(tf,  cellGcmSetTextureFilter(c, 7, 0x1abc, 2, 1, 1), ps3tc_gcm_tex_filter_unsafe(c, 7, 0x1abc, 2, 1, 1), cellGcmSetTextureFilterUnsafe(c, 7, 0x1abc, 2, 1, 1))
TRIO(tfs, cellGcmSetTextureFilterSigned(c, 7, 0x1abc, 2, 1, 1, 1, 0, 1, 0), ps3tc_gcm_tex_filter_signed_unsafe(c, 7, 0x1abc, 2, 1, 1, 1, 0, 1, 0), cellGcmSetTextureFilterSignedUnsafe(c, 7, 0x1abc, 2, 1, 1, 1, 0, 1, 0))
TRIO(ta,  cellGcmSetTextureAddress(c, 1, 1, 2, 3, 1, 4, 0xf), ps3tc_gcm_tex_wrap_mode_unsafe(c, 1, 1, 2, 3, 1, 4, 0xf), cellGcmSetTextureAddressUnsafe(c, 1, 1, 2, 3, 1, 4, 0xf))
TRIO(tab, cellGcmSetTextureAddressAnisoBias(c, 1, 1, 2, 3, 1, 4, 0xf, 9), ps3tc_gcm_tex_wrap_mode_aniso_bias_unsafe(c, 1, 1, 2, 3, 1, 4, 0xf, 9), cellGcmSetTextureAddressAnisoBiasUnsafe(c, 1, 1, 2, 3, 1, 4, 0xf, 9))
TRIO(tar, cellGcmSetTextureAddressAnisoBiasRemap(c, 1, 1, 2, 3, 1, 4, 0xf, 9, 5), ps3tc_gcm_tex_wrap_mode_aniso_bias_remap_unsafe(c, 1, 1, 2, 3, 1, 4, 0xf, 9, 5), cellGcmSetTextureAddressAnisoBiasRemapUnsafe(c, 1, 1, 2, 3, 1, 4, 0xf, 9, 5))
TRIO(to,  cellGcmSetTextureOptimization(c, 4, 0x11, 1, 2), ps3tc_gcm_tex_optimization_unsafe(c, 4, 0x11, 1, 2), cellGcmSetTextureOptimizationUnsafe(c, 4, 0x11, 1, 2))
TRIO(tr,  cellGcmSetTextureRemap(c, 6, 0x1234aae4u), ps3tc_gcm_tex_remap_unsafe(c, 6, 0x1234aae4u), cellGcmSetTextureRemapUnsafe(c, 6, 0x1234aae4u))
TRIO(vt,  cellGcmSetVertexTexture(c, 2, &tex), ps3tc_gcm_vertex_texture_unsafe(c, 2, (const gcmTexture *)&tex), cellGcmSetVertexTextureUnsafe(c, 2, &tex))

static void check(const char *name, emit_fn s, emit_fn n, emit_fn l)
{
    uint32_t want[RING];
    const unsigned adv = emit(s, RING);
    memcpy(want, ring, sizeof want);
    int good = adv > 0 && ring[adv] == SENT;
    const unsigned an = emit(n, RING); good &= an == adv && !memcmp(ring, want, sizeof want);
    printf("%s %s unsafe native = safe (%u words)\n", good ? "ok  " : "FAIL", name, adv); failures += !good;
    const unsigned al = emit(l, RING); good = al == adv && !memcmp(ring, want, sizeof want);
    printf("%s %s link-time Unsafe = safe\n", good ? "ok  " : "FAIL", name); failures += !good;
    const unsigned ar = emit(s, adv - 1); good = ar == 0; for (unsigned i = 0; i < RING; i++) good &= ring[i] == SENT;
    printf("%s %s safe, ring one word short: refused\n", good ? "ok  " : "FAIL", name); failures += !good;
}
#ifdef CELL_GCM_DEBUG
static void append_check(const char *name, emit_fn fn)
{
    for (unsigned i = 0; i < RING; i++) ring[i] = SENT;
    CellGcmContextData c;
    c.begin = c.current = ring; c.end = ring + RING; c.callback = NULL;
    g_hook_ctx = &c; g_tex_at = g_pkt_at = 0; g_pkt_n = 0;
    fn(&c);
    g_hook_ctx = 0;
    const int good = g_tex_at == ring && g_pkt_at == ring && g_pkt_n == 9 && c.current == ring + 11
                     && ring[9] == 0x00041d90u && ring[10] == 0x00ff00ffu;
    printf("%s %s with an appending texture hook: texture and packet at the start (9 words), the 2 appended words after\n",
           good ? "ok  " : "FAIL", name);
    failures += !good;
}
static void tx_ui(CellGcmContextData *c) { cellGcmSetTextureUnsafeInline(c, 3, &tex); }
static void txb_ui(CellGcmContextData *c) { cellGcmSetTextureBorderUnsafeInline(c, 5, &tex, 0); }
#endif

int main(void)
{
    init_tex();
#ifdef CELL_GCM_DEBUG
    append_check("SetTexture safe", tx_s);
    append_check("SetTexture unsafe native", tx_n);
    append_check("SetTexture link-time Unsafe", tx_l);
    append_check("SetTexture UnsafeInline", tx_ui);
    append_check("SetTextureBorder unsafe native", txb_n);
    append_check("SetTextureBorder link-time Unsafe", txb_l);
    append_check("SetTextureBorder UnsafeInline", txb_ui);
    if (failures) { printf("gcm-texture-unsafe (debug): FAIL (%d)\n", failures); return 1; }
    printf("gcm-texture-unsafe (debug): PASS\n");
    return 0;
#endif
    check("SetTexture", tx_s, tx_n, tx_l);
    check("SetTextureBorder", txb_s, txb_n, txb_l);
    check("SetTextureControl", tc_s, tc_n, tc_l);
    check("SetTextureControlAlphaKill", tca_s, tca_n, tca_l);
    check("SetTextureFilter", tf_s, tf_n, tf_l);
    check("SetTextureFilterSigned", tfs_s, tfs_n, tfs_l);
    check("SetTextureAddress", ta_s, ta_n, ta_l);
    check("SetTextureAddressAnisoBias", tab_s, tab_n, tab_l);
    check("SetTextureAddressAnisoBiasRemap", tar_s, tar_n, tar_l);
    check("SetTextureOptimization", to_s, to_n, to_l);
    check("SetTextureRemap", tr_s, tr_n, tr_l);
    check("SetVertexTexture", vt_s, vt_n, vt_l);
    if (failures) { printf("gcm-texture-unsafe: FAIL (%d)\n", failures); return 1; }
    printf("gcm-texture-unsafe: PASS\n");
    return 0;
}
