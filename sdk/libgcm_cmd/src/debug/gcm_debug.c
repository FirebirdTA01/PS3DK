/*
 * PS3 Custom Toolchain — sdk/libgcm_cmd/src/debug/gcm_debug.c
 *
 * The checker behind libgcm_cmddbg.a: the public debug API declared in
 * <cell/gcm.h> under CELL_GCM_DEBUG, and the per-packet hook from
 * <cell/gcm/gcm_debug.h>.  Built only into the debug archive.
 *
 * Policy (this project's own):
 *  - checking starts disabled; cellGcmDebugCheckEnable(x) turns it on or off;
 *  - each failed rule calls gCellGcmDebugCheckCallback(first word of the
 *    packet), or prints one line when it is null, then the call returns:
 *    no abort, and no command buffer is ever written;
 *  - a scan reads only inside the extent it was given; a malformed packet
 *    ends that scan;
 *  - methods and subchannels we have not modelled are accepted and counted,
 *    never reported;
 *  - one thread-local depth counter makes any check, texture check or
 *    finish entered from inside another (for example from a callback)
 *    return at once;
 *  - the two callback pointers are plain globals: assign them only before
 *    any thread uses the checker or after all such threads have stopped.
 *
 * Rules are on the encoded words our emitters write, keyed by subchannel
 * and method offset, and only where the restriction is confirmed (an
 * enumerated value, a field's width, or the definition of the quantity).
 */
#include <stdint.h>
#include <stdio.h>
#include <cell/gcm.h>
#include "gcm_debug_internal.h"

/* --- state ------------------------------------------------------------ */

void (*gCellGcmDebugCallback)(CellGcmContextData *) = 0;
void (*gCellGcmDebugCheckCallback)(uint32_t *cmd) = 0;

static uint32_t g_enabled;                 /* atomic accesses only */
static __thread uint32_t t_depth;          /* reentrancy guard */
static __thread int t_label;               /* 0 = hook/public, 1 = finish scan */
static __thread const uint32_t *t_tex_pkt; /* texture packet whose description was just checked */
static ps3tc_gcm_debug_stats g_stats;      /* test counters (atomic adds) */

static void bump(uint32_t *field) { __atomic_add_fetch(field, 1u, __ATOMIC_RELAXED); }

void cellGcmDebugCheckEnable(uint32_t enable)
{
    __atomic_store_n(&g_enabled, enable ? 1u : 0u, __ATOMIC_RELAXED);
}

uint32_t cellGcmIsDebugCheckEnabled(void)
{
    return __atomic_load_n(&g_enabled, __ATOMIC_RELAXED);
}

void ps3tc_gcm_debug_get_stats(ps3tc_gcm_debug_stats *out)
{
    out->packets     = __atomic_load_n(&g_stats.packets, __ATOMIC_RELAXED);
    out->failures    = __atomic_load_n(&g_stats.failures, __ATOMIC_RELAXED);
    out->unsupported = __atomic_load_n(&g_stats.unsupported, __ATOMIC_RELAXED);
    out->malformed   = __atomic_load_n(&g_stats.malformed, __ATOMIC_RELAXED);
    out->control     = __atomic_load_n(&g_stats.control, __ATOMIC_RELAXED);
    out->finishes    = __atomic_load_n(&g_stats.finishes, __ATOMIC_RELAXED);
}

void ps3tc_gcm_debug_reset_stats(void)
{
    __atomic_store_n(&g_stats.packets, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stats.failures, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stats.unsupported, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stats.malformed, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stats.control, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stats.finishes, 0u, __ATOMIC_RELAXED);
}

/* --- reporting -------------------------------------------------------- */

static void report(const uint32_t *packet, const char *rule, uint32_t method, uint32_t value)
{
    bump(&g_stats.failures);
    void (*cb)(uint32_t *) = gCellGcmDebugCheckCallback;   /* read once (policy: no concurrent replacement) */
    if (cb) {
        cb((uint32_t *)packet);
        return;
    }
    printf("GCM_DEBUG%s rule=%s method=0x%04x value=0x%08x\n",
           t_label ? " finish" : "", rule, (unsigned)method, (unsigned)value);
}

/* --- word classes ----------------------------------------------------- */

#define W_NI         0x40000000u
#define W_JUMP_OLD   0x20000000u
#define W_RETURN     0x00020000u
#define W_COUNT(w)   (((w) >> 18) & 0x7ffu)
#define W_SUBCH(w)   (((w) >> 13) & 0x7u)
#define W_METHOD(w)  ((w) & 0x1ffcu)

enum word_kind { WK_METHOD, WK_JUMP, WK_CALL, WK_RETURN, WK_RESERVED };

/* A word's class is decided by its whole class bits, never by one flag:
 *   bits 1:0 = 01  new-style jump (offset | 1)
 *   bits 1:0 = 10  call (offset | 2)
 *   bits 1:0 = 11  reserved
 *   bits 1:0 = 00  the return word 0x00020000, or by bits 31:29:
 *                  001 old-style jump, 000 incrementing method,
 *                  010 non-incrementing method, anything else reserved;
 *                  a method also needs bits 17:16 clear. */
static enum word_kind classify(uint32_t w)
{
    switch (w & 3u) {
    case 1u: return WK_JUMP;
    case 2u: return WK_CALL;
    case 3u: return WK_RESERVED;
    default: break;
    }
    if (w == W_RETURN) return WK_RETURN;
    switch (w >> 29) {
    case 1u: return WK_JUMP;                                 /* old-style jump: bit 29 alone */
    case 0u:
    case 2u: return (w & 0x00030000u) ? WK_RESERVED : WK_METHOD;
    default: return WK_RESERVED;                             /* 011 (NI + jump), 1xx */
    }
}

/* --- rules (subchannel 0) --------------------------------------------- */

/* One register's value.  Returns the name of the failed rule, or 0.
 * *known is set when the register is modelled. */
static const char *rule_3d(uint32_t method, uint32_t value, int *known)
{
    *known = 1;
    if (method == NV40TCL_BEGIN_END) {
        /* 0 ends a draw; 1..10 are the defined primitives. */
        return value > CELL_GCM_PRIMITIVE_POLYGON ? "begin-end-primitive" : 0;
    }
    if (method >= NV40TCL_VTXFMT(0) && method <= NV40TCL_VTXFMT(15)) {
        const uint32_t type = value & 0xfu, size = (value >> 4) & 0xfu;
        if (size > 4u) return "vertex-format-size";          /* at most 4 components */
        if (size && (type == 0u || type > CELL_GCM_VERTEX_UB256)) return "vertex-format-type";
        return 0;
    }
    if (method >= NV40TCL_TEX_FORMAT(0) && method <= NV40TCL_TEX_FORMAT(15) &&
        ((method - NV40TCL_TEX_FORMAT(0)) % 32u) == 0u) {
        const uint32_t dma = value & 3u, dims = (value >> 4) & 0xfu, mips = (value >> 16) & 0xfu;
        if (dma != 1u && dma != 2u) return "texture-location";     /* location + 1: local or main */
        if (dims < 1u || dims > 3u) return "texture-dimension";
        if (mips == 0u) return "texture-mipmap-count";
        return 0;
    }
    *known = 0;
    return 0;
}

/* Check the registers of one packet whose payload lies inside the extent. */
static void check_payload(const uint32_t *packet, uint32_t hdr, const uint32_t *data, uint32_t count)
{
    const uint32_t subch = W_SUBCH(hdr), method = W_METHOD(hdr);
    if (subch != 0u) {                  /* other classes: method and count only for now */
        bump(&g_stats.unsupported);
        return;
    }
    int any_known = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t m = (hdr & W_NI) ? method : method + 4u * i;
        int known = 0;
        const char *bad = rule_3d(m, data[i], &known);
        any_known |= known;
        /* A texture-load packet whose description was just checked: its
         * TEX_FORMAT fields were reported there already. */
        if (bad && packet == t_tex_pkt && m >= NV40TCL_TEX_FORMAT(0) && m <= NV40TCL_TEX_FORMAT(15))
            bad = 0;
        if (bad) report(packet, bad, m, data[i]);
    }
    if (!any_known) bump(&g_stats.unsupported);
}

/* Scan [start, start + nwords): packets back to back.  Ends at the first
 * malformed packet or control word. */
static void scan(const uint32_t *start, uint32_t nwords)
{
    uint32_t at = 0;
    while (at < nwords) {
        const uint32_t *p = start + at;
        const uint32_t w = p[0];
        const enum word_kind k = classify(w);
        if (k == WK_JUMP || k == WK_CALL || k == WK_RETURN) {
            bump(&g_stats.control);      /* the target is never followed */
            return;
        }
        if (k == WK_RESERVED) {
            bump(&g_stats.malformed);
            report(p, "reserved-bits", 0u, w);
            return;
        }
        const uint32_t c = W_COUNT(w);
        const uint32_t room = nwords - at - 1u;   /* at < nwords, so no underflow */
        if (c > room) {
            bump(&g_stats.malformed);
            report(p, "count-exceeds-extent", W_METHOD(w), w);
            return;
        }
        bump(&g_stats.packets);
        if (c) check_payload(p, w, p + 1, c);
        at += 1u + c;
    }
}

static int enter(void)
{
    if (t_depth) return 0;
    ++t_depth;
    return 1;
}
static void leave(void) { --t_depth; }

/* cellGcm<X>Measure (gcm_measure_variable.c) runs command writers into a
 * private counting context, not the application's buffer: no rule is checked
 * and no check callback runs on this thread in between, so a callback cannot
 * reenter a Measure while it holds the measure scratch. */
void ps3tc_gcm_debug_measure_enter(void) { ++t_depth; }
void ps3tc_gcm_debug_measure_leave(void) { if (t_depth) --t_depth; }

/* --- hook entry points ------------------------------------------------ */

void ps3tc_gcm_debug_check_span(const uint32_t *start, uint32_t nwords)
{
    if (!nwords || !start || !cellGcmIsDebugCheckEnabled() || !enter()) { t_tex_pkt = 0; return; }
    scan(start, nwords);
    t_tex_pkt = 0;   /* the mark covers this one span only */
    leave();
}

void ps3tc_gcm_debug_check_header(const uint32_t *start, uint32_t nwords)
{
    if (!nwords || !start || !cellGcmIsDebugCheckEnabled() || !enter()) return;
    const uint32_t w = start[0];
    const enum word_kind k = classify(w);
    if (k != WK_METHOD) {
        bump(&g_stats.malformed);
        report(start, "header-not-a-method", 0u, w);
    } else if (W_COUNT(w) > nwords - 1u) {
        bump(&g_stats.malformed);
        report(start, "count-exceeds-extent", W_METHOD(w), w);
    } else {
        bump(&g_stats.packets);          /* payload is filled later by the caller */
    }
    leave();
}

/* --- public API ------------------------------------------------------- */

/* Methods whose payload length is fixed, so cellGcmDebugCheck may read it
 * when the header's count matches.  Everything else is header-only. */
static uint32_t fixed_count(uint32_t hdr)
{
    const uint32_t m = W_METHOD(hdr);
    if (W_SUBCH(hdr) != 0u) return 0u;
    if (m == NV40TCL_BEGIN_END) return 1u;
    if (m >= NV40TCL_VTXFMT(0) && m <= NV40TCL_VTXFMT(15)) return 1u;
    if (m >= NV40TCL_TEX_OFFSET(0) && m <= NV40TCL_TEX_OFFSET(15) &&
        ((m - NV40TCL_TEX_OFFSET(0)) % 32u) == 0u) return 2u;   /* offset + format */
    return 0u;
}

void cellGcmDebugCheck(uint32_t *cmd)
{
    /* Precondition (documented in <cell/gcm.h>): cmd is the first word of a
     * complete packet the caller owns. */
    if (!cmd || !cellGcmIsDebugCheckEnabled() || !enter()) return;
    const uint32_t w = cmd[0];
    const enum word_kind k = classify(w);
    if (k == WK_METHOD) {
        const uint32_t fixed = fixed_count(w);
        bump(&g_stats.packets);
        if (fixed && W_COUNT(w) == fixed) check_payload(cmd, w, cmd + 1, fixed);
        else bump(&g_stats.unsupported);     /* header-only */
    } else if (k == WK_RESERVED) {
        bump(&g_stats.malformed);
        report(cmd, "reserved-bits", 0u, w);
    } else {
        bump(&g_stats.control);
    }
    leave();
}

static uint32_t floor_log2(uint32_t v)
{
    uint32_t r = 0;
    while (v >>= 1) ++r;
    return r;
}

/* The description rules, reported against packet `at` (may be null). */
static void texture_rules(const uint32_t *at, const CellGcmTexture *t)
{
    const uint32_t biggest = t->width > t->height
        ? (t->width > t->depth ? t->width : t->depth)
        : (t->height > t->depth ? t->height : t->depth);
    if (t->location > 1u) report(at, "texture-location", 0u, t->location);
    if (t->cubemap > 1u) report(at, "texture-cubemap-flag", 0u, t->cubemap);
    if (t->dimension < 1u || t->dimension > 3u) report(at, "texture-dimension", 0u, t->dimension);
    if (t->width == 0u || t->height == 0u || t->depth == 0u)
        report(at, "texture-size-zero", 0u, ((uint32_t)t->width << 16) | t->height);
    if (t->depth > 0xfffu) report(at, "texture-depth-field", 0u, t->depth);
    if (t->pitch > 0xffffu) report(at, "texture-pitch-field", 0u, t->pitch);
    if (t->mipmap == 0u || t->mipmap > 15u ||
        (biggest && t->mipmap > 1u + floor_log2(biggest)))
        report(at, "texture-mipmap-count", 0u, t->mipmap);
    if (t->cubemap == 1u && (t->width != t->height || t->dimension != 2u))
        report(at, "texture-cubemap-shape", 0u, ((uint32_t)t->width << 16) | t->height);
    bump(&g_stats.packets);
}

void cellGcmDebugTextureCheck(uint32_t *cmd, const CellGcmTexture *t, uint8_t border)
{
    (void)border;
    if (!t || !cellGcmIsDebugCheckEnabled() || !enter()) return;
    texture_rules(cmd, t);
    leave();
}

void ps3tc_gcm_debug_texture(const uint32_t *packet, const void *texture, uint8_t border)
{
    (void)border;
    if (!texture || !cellGcmIsDebugCheckEnabled() || !enter()) return;
    texture_rules(packet, (const CellGcmTexture *)texture);
    t_tex_pkt = packet;   /* the packet check that follows skips TEX_FORMAT */
    leave();
}

void cellGcmDebugFinish(CellGcmContextData *con)
{
    if (!enter()) return;
    bump(&g_stats.finishes);
    if (cellGcmIsDebugCheckEnabled()) {
        if (!con || !con->begin || !con->current || !con->end ||
            con->current < con->begin || con->current > con->end) {
            bump(&g_stats.malformed);
            report(0, "finish-invalid-context", 0u, 0u);
        } else {
            t_label = 1;
            scan(con->begin, (uint32_t)(con->current - con->begin));   /* bounded re-scan */
            t_label = 0;
        }
    }
    void (*fin)(CellGcmContextData *) = gCellGcmDebugCallback;
    if (fin) fin(con);
    leave();
}
