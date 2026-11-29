/*
 * gcm-state-setters-host.c — exact command words for the line, clip,
 * anisotropy and notify state commands (card t_819bb57f, subset 1).
 *
 * Every command is checked three ways: the public safe form (static inline
 * in <cell/gcm/gcm_command_c.h>), its unsafe native, and the link-time
 * *Unsafe entry point (sdk/libgcm_cmd/src/gcm_state_link.c, compiled into
 * this test).  Each must write exactly the expected words, advance current
 * by exactly that many words, and leave the next slot untouched.  The safe
 * form must also write nothing on a full ring with no callback.
 *
 * The expected words are written out from the method offsets and field
 * layouts (method header = count << 18 | offset), not from <rsx/nv40.h>, so
 * a wrong register name in the implementation is caught here.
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
#define M(offset, count) (((uint32_t)(count) << 18) | (uint32_t)(offset))

static int failures;
static uint32_t ring[16];
static CellGcmContextData ctx;

/* The context's begin/end/current are __restrict pointers, so GCC may assume
 * they never alias `ring`: comparing them with `ring`, or reading `ring`
 * right after a write through them, can be folded or reordered at -O2.  The
 * checks therefore compare integer addresses and read the ring through a
 * volatile view. */
static volatile const uint32_t *const view = ring;
static long advanced(void) { return (long)(((uintptr_t)ctx.current - (uintptr_t)ring) / sizeof(uint32_t)); }

static void reset(uint32_t room)
{
    volatile uint32_t *fill = ring;
    for (unsigned i = 0; i < 16; i++) fill[i] = SENTINEL;
    ctx.begin = ring;
    ctx.current = ring;
    ctx.end = ring + room;
    ctx.callback = NULL;
}

/* expect NAME WANT N: the ring holds exactly WANT[0..N), current moved by N,
 * and ring[N] is still the sentinel. */
static void expect(const char *name, const uint32_t *want, unsigned n)
{
    int ok = advanced() == (long)n && view[n] == SENTINEL;
    for (unsigned i = 0; ok && i < n; i++) ok = view[i] == want[i];
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     advanced %ld word(s), want %u:", advanced(), n);
        for (unsigned i = 0; i <= n; i++) printf(" %08x", view[i]);
        printf("\n     want:");
        for (unsigned i = 0; i < n; i++) printf(" %08x", want[i]);
        printf("\n");
    }
}

/* nothing written and current unchanged */
static void expect_refused(const char *name)
{
    int ok = advanced() == 0;
    for (unsigned i = 0; ok && i < 16; i++) ok = view[i] == SENTINEL;
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     current moved %ld word(s); ring:", advanced());
        for (unsigned i = 0; i < 16; i++) printf(" %08x", view[i]);
        printf("\n");
    }
}

/* Run one command three ways, plus the full-ring refusal of the safe form. */
#define CHECK(label, want, safe_call, native_call, link_call) do {           \
    unsigned n_ = (unsigned)(sizeof(want) / sizeof((want)[0]));               \
    reset(16); safe_call;   expect(label " safe", want, n_);                  \
    reset(16); native_call; expect(label " unsafe native", want, n_);         \
    reset(16); link_call;   expect(label " link-time Unsafe", want, n_);      \
    reset(n_ - 1); safe_call; expect_refused(label " safe, ring one word short"); \
} while (0)

int main(void)
{
    static const uint16_t stipple = 0xf0f0;

    {   /* LINE_WIDTH 0x3b8: the width word passes through. */
        const uint32_t want[] = { M(0x3b8, 1), 0x00001234u };
        CHECK("SetLineWidth", want,
              cellGcmSetLineWidth(&ctx, 0x1234),
              ps3tc_gcm_state_line_width_unsafe(&ctx, 0x1234),
              cellGcmSetLineWidthUnsafe(&ctx, 0x1234));
    }
    {   /* LINE_STIPPLE_ENABLE 0x1db4 */
        const uint32_t want[] = { M(0x1db4, 1), 1u };
        CHECK("SetLineStippleEnable", want,
              cellGcmSetLineStippleEnable(&ctx, 1),
              ps3tc_gcm_state_line_stipple_enable_unsafe(&ctx, 1),
              cellGcmSetLineStippleEnableUnsafe(&ctx, 1));
    }
    {   /* LINE_STIPPLE_PATTERN 0x1db8: pattern << 16 | factor; the pattern
         * is passed by pointer. */
        const uint32_t want[] = { M(0x1db8, 1), 0xf0f00003u };
        CHECK("SetLineStipplePattern", want,
              cellGcmSetLineStipplePattern(&ctx, &stipple, 3),
              ps3tc_gcm_state_line_stipple_pattern_unsafe(&ctx, stipple, 3),
              cellGcmSetLineStipplePatternUnsafe(&ctx, &stipple, 3));
    }
    {   /* clip min/max pair 0x394/0x398 as IEEE-32 bits: 0.25f, 0.75f */
        const uint32_t want[] = { M(0x394, 2), 0x3e800000u, 0x3f400000u };
        CHECK("SetClipMinMax", want,
              cellGcmSetClipMinMax(&ctx, 0.25f, 0.75f),
              ps3tc_gcm_state_clip_min_max_unsafe(&ctx, 0.25f, 0.75f),
              cellGcmSetClipMinMaxUnsafe(&ctx, 0.25f, 0.75f));
    }
    {   /* ANISO_SPREAD 0x3c0 + 4*index; unit 3: spacing 5 [2:0], reduce 1 [4],
         * hSpacing 2 [10:8], hReduce 0 [12], vSpacing 7 [18:16], vReduce 1 [20] */
        const uint32_t want[] = { M(0x3cc, 1), 0x00170215u };
        /* cellGcmSetAnisoSpreadUnsafe lives in gcm_rsx_wrappers.c (the rsx
         * alias of this native), which does not build on the host, so the
         * third leg repeats the native; the PPU link-surface test covers the
         * archive symbol. */
        CHECK("SetAnisoSpread", want,
              cellGcmSetAnisoSpread(&ctx, 3, 1, 0, 1, 5, 2, 7),
              ps3tc_gcm_state_aniso_spread_unsafe(&ctx, 3, 1, 0, 1, 5, 2, 7),
              ps3tc_gcm_state_aniso_spread_unsafe(&ctx, 3, 1, 0, 1, 5, 2, 7));
    }
    {   /* every field masked to its width: 0xff inputs on unit 0 */
        const uint32_t want[] = { M(0x3c0, 1), 0x00171717u };
        reset(16);
        cellGcmSetAnisoSpread(&ctx, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff);
        expect("SetAnisoSpread field masks", want, 2);
    }
    {   /* NOTIFY 0x104 type 0, then NOP 0x100: 4 words, no argument */
        const uint32_t want[] = { M(0x104, 1), 0u, M(0x100, 1), 0u };
        CHECK("SetNotify", want,
              cellGcmSetNotify(&ctx),
              ps3tc_gcm_state_notify_unsafe(&ctx),
              cellGcmSetNotifyUnsafe(&ctx));
    }
    {   /* notify context DMA 0x180 = 0x6660420f - index; index 2 */
        const uint32_t want[] = { M(0x180, 1), 0x6660420du };
        CHECK("SetNotifyIndex", want,
              cellGcmSetNotifyIndex(&ctx, 2),
              ps3tc_gcm_state_notify_index_unsafe(&ctx, 2),
              cellGcmSetNotifyIndexUnsafe(&ctx, 2));
    }

    if (failures) {
        printf("gcm-state-setters: FAIL (%d)\n", failures);
        return 1;
    }
    printf("gcm-state-setters: PASS\n");
    return 0;
}
