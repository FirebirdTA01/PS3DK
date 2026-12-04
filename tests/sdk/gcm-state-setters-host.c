/*
 * gcm-state-setters-host.c — exact command words for the line, clip,
 * anisotropy and notify state commands (card t_819bb57f, subset 1).
 *
 * Every command is checked three ways: the public safe form (static inline
 * in <cell/gcm/gcm_command_c.h>), its unsafe native, and the link-time
 * *Unsafe entry point (sdk/libgcm_cmd/src/gcm_state_link.c, compiled into
 * this test).  Each must write exactly the expected words, advance current
 * by exactly that many words, and leave the next slot untouched.  The safe
 * form must also write nothing on a ring one word short with no callback.
 *
 * The expected words are written out from the method offsets and field
 * layouts (method header = count << 18 | offset), not from <rsx/nv40.h>, so
 * a wrong register name in the implementation is caught here.
 *
 * Aliasing: the context's begin/end/current are __restrict pointers.  Each
 * command therefore runs inside emit(), on a context local to that call, and
 * the ring is only inspected after emit() has returned, outside the scope of
 * those restricted pointers.  The advance is measured inside emit() from two
 * members of the same context (current - begin).
 *
 * Host note: -DATTRIBUTE_PRXPTR= neutralizes the PowerPC pointer mode, as in
 * gcm-reserve-null-callback-host.c.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <cell/gcm.h>
#include <cell/gcm/gcm_state_native.h>

/* The link-time *Unsafe wrappers, built into this test. */
#include "../../sdk/libgcm_cmd/src/gcm_state_link.c"

#define SENTINEL 0xccccccccu
#define RING_WORDS 16u
#define M(offset, count) (((uint32_t)(count) << 18) | (uint32_t)(offset))

static int failures;
static uint32_t ring[RING_WORDS];

typedef void (*emit_fn)(CellGcmContextData *c);

/* Fill the ring with the sentinel, run FN on a fresh context with ROOM words
 * of space and no callback, and return how many words current advanced. */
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

/* expect NAME WANT N ADV: the ring holds exactly WANT[0..N), current moved by
 * N (ADV), and ring[N] is still the sentinel. */
static void expect(const char *name, const uint32_t *want, unsigned n, unsigned adv)
{
    int ok = adv == n && ring[n] == SENTINEL;
    for (unsigned i = 0; ok && i < n; i++) ok = ring[i] == want[i];
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     advanced %u word(s), want %u:", adv, n);
        for (unsigned i = 0; i <= n; i++) printf(" %08x", ring[i]);
        printf("\n     want:");
        for (unsigned i = 0; i < n; i++) printf(" %08x", want[i]);
        printf("\n");
    }
}

/* nothing written and current unchanged (ADV == 0) */
static void expect_refused(const char *name, unsigned adv)
{
    int ok = adv == 0;
    for (unsigned i = 0; ok && i < RING_WORDS; i++) ok = ring[i] == SENTINEL;
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     current moved %u word(s); ring:", adv);
        for (unsigned i = 0; i < RING_WORDS; i++) printf(" %08x", ring[i]);
        printf("\n");
    }
}

/* One command three ways, plus the safe form on a ring one word short. */
static void check(const char *label, const uint32_t *want, unsigned n,
                  emit_fn safe, emit_fn native, emit_fn link)
{
    char name[96];
    unsigned adv;
    adv = emit(safe, RING_WORDS);
    snprintf(name, sizeof name, "%s safe", label);             expect(name, want, n, adv);
    adv = emit(native, RING_WORDS);
    snprintf(name, sizeof name, "%s unsafe native", label);    expect(name, want, n, adv);
    adv = emit(link, RING_WORDS);
    snprintf(name, sizeof name, "%s link-time Unsafe", label); expect(name, want, n, adv);
    adv = emit(safe, n - 1);
    snprintf(name, sizeof name, "%s safe, ring one word short", label); expect_refused(name, adv);
}

#define EMITTER(fn, call) static void fn(CellGcmContextData *c) { call; }

static const uint16_t stipple = 0xf0f0;

EMITTER(lw_safe,   cellGcmSetLineWidth(c, 0x1234))
EMITTER(lw_native, ps3tc_gcm_state_line_width_unsafe(c, 0x1234))
EMITTER(lw_link,   cellGcmSetLineWidthUnsafe(c, 0x1234))

EMITTER(lse_safe,   cellGcmSetLineStippleEnable(c, 1))
EMITTER(lse_native, ps3tc_gcm_state_line_stipple_enable_unsafe(c, 1))
EMITTER(lse_link,   cellGcmSetLineStippleEnableUnsafe(c, 1))

EMITTER(lsp_safe,   cellGcmSetLineStipplePattern(c, &stipple, 3))
EMITTER(lsp_native, ps3tc_gcm_state_line_stipple_pattern_unsafe(c, stipple, 3))
EMITTER(lsp_link,   cellGcmSetLineStipplePatternUnsafe(c, &stipple, 3))

EMITTER(clip_safe,   cellGcmSetClipMinMax(c, 0.25f, 0.75f))
EMITTER(clip_native, ps3tc_gcm_state_clip_min_max_unsafe(c, 0.25f, 0.75f))
EMITTER(clip_link,   cellGcmSetClipMinMaxUnsafe(c, 0.25f, 0.75f))

EMITTER(aniso_safe,   cellGcmSetAnisoSpread(c, 3, 1, 0, 1, 5, 2, 7))
EMITTER(aniso_native, ps3tc_gcm_state_aniso_spread_unsafe(c, 3, 1, 0, 1, 5, 2, 7))
EMITTER(aniso_masks,  cellGcmSetAnisoSpread(c, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff))

EMITTER(vaim_safe,   cellGcmSetVertexAttribInputMask(c, 0x8a53))
EMITTER(vaim_native, ps3tc_gcm_state_vertex_attrib_input_mask_unsafe(c, 0x8a53))
EMITTER(vaim_link,   cellGcmSetVertexAttribInputMaskUnsafe(c, 0x8a53))

EMITTER(notify_safe,   cellGcmSetNotify(c))
EMITTER(notify_native, ps3tc_gcm_state_notify_unsafe(c))
EMITTER(notify_link,   cellGcmSetNotifyUnsafe(c))

EMITTER(nidx_safe,   cellGcmSetNotifyIndex(c, 2))
EMITTER(nidx_native, ps3tc_gcm_state_notify_index_unsafe(c, 2))
EMITTER(nidx_link,   cellGcmSetNotifyIndexUnsafe(c, 2))

#define N(a) ((unsigned)(sizeof(a) / sizeof((a)[0])))

int main(void)
{
    {   /* LINE_WIDTH 0x3b8: the width word passes through. */
        static const uint32_t want[] = { M(0x3b8, 1), 0x00001234u };
        check("SetLineWidth", want, N(want), lw_safe, lw_native, lw_link);
    }
    {   /* LINE_STIPPLE_ENABLE 0x1db4 */
        static const uint32_t want[] = { M(0x1db4, 1), 1u };
        check("SetLineStippleEnable", want, N(want), lse_safe, lse_native, lse_link);
    }
    {   /* LINE_STIPPLE_PATTERN 0x1db8: pattern << 16 | factor; the pattern
         * is passed by pointer. */
        static const uint32_t want[] = { M(0x1db8, 1), 0xf0f00003u };
        check("SetLineStipplePattern", want, N(want), lsp_safe, lsp_native, lsp_link);
    }
    {   /* clip min/max pair 0x394/0x398 as IEEE-32 bits: 0.25f, 0.75f */
        static const uint32_t want[] = { M(0x394, 2), 0x3e800000u, 0x3f400000u };
        check("SetClipMinMax", want, N(want), clip_safe, clip_native, clip_link);
    }
    {   /* ANISO_SPREAD 0x3c0 + 4*index; unit 3: spacing 5 [2:0], reduce 1 [4],
         * hSpacing 2 [10:8], hReduce 0 [12], vSpacing 7 [18:16], vReduce 1 [20].
         * cellGcmSetAnisoSpreadUnsafe lives in gcm_rsx_wrappers.c (the rsx
         * alias of this native), which does not build on the host, so the
         * third leg repeats the native; the PPU link-surface test covers the
         * archive symbol. */
        static const uint32_t want[] = { M(0x3cc, 1), 0x00170215u };
        check("SetAnisoSpread", want, N(want), aniso_safe, aniso_native, aniso_native);
    }
    {   /* every field masked to its width: 0xff inputs on unit 0 */
        static const uint32_t want[] = { M(0x3c0, 1), 0x00171717u };
        unsigned adv = emit(aniso_masks, RING_WORDS);
        expect("SetAnisoSpread field masks", want, N(want), adv);
    }
    {   /* VP_ATTRIB_EN 0x1ff0: the 16-bit input mask, zero-extended (bit 15
         * set here, so a sign extension would show). */
        static const uint32_t want[] = { M(0x1ff0, 1), 0x00008a53u };
        check("SetVertexAttribInputMask", want, N(want), vaim_safe, vaim_native, vaim_link);
    }
    {   /* NOTIFY 0x104 type 0, then NOP 0x100: 4 words, no argument */
        static const uint32_t want[] = { M(0x104, 1), 0u, M(0x100, 1), 0u };
        check("SetNotify", want, N(want), notify_safe, notify_native, notify_link);
    }
    {   /* notify context DMA 0x180 = 0x6660420f - index; index 2 */
        static const uint32_t want[] = { M(0x180, 1), 0x6660420du };
        check("SetNotifyIndex", want, N(want), nidx_safe, nidx_native, nidx_link);
    }

    if (failures) {
        printf("gcm-state-setters: FAIL (%d)\n", failures);
        return 1;
    }
    printf("gcm-state-setters: PASS\n");
    return 0;
}
