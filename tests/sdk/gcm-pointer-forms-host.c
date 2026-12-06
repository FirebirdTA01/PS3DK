/* Host model of the Pointer / AlignedPointer GCM writers beyond the plain
 * word checks of gcm-state-setters: the AlignedPointer pad at all four
 * 16-byte residues, relocation by the callback to a position needing more
 * or less pad (exact fit and one word short), callback refusal (nothing
 * written, *pointer NULL, current where the callback left it), and the
 * debug hook (CELL_GCM_DEBUG): which kind (span / header), where and how
 * long, and when (SetInlineTransfer: after its words are copied; the Pointer
 * forms: header only, before the caller fills the data).
 * Built by gcm-pointer-forms-test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ppu-types.h>
#include <cell/gcm.h>
#include "../../sdk/libgcm_cmd/src/gcm_state_link.c"   /* the link-time Unsafe forms */

#define SENT 0xccccccccu
#define RING 1024u
static uint32_t ring[RING] __attribute__((aligned(64)));
static int failures;
static void ok(int c, const char *what) { printf("%s %s\n", c ? "ok  " : "FAIL", what); failures += !c; }

/* ---- the debug hook, recorded ---- */
enum { SPAN = 1, HEADER = 2 };
static struct { int kind; unsigned at, n; uint32_t first_data; } calls[16];
static unsigned ncalls, data_word;   /* data_word: ring index whose value each call snapshots */
void ps3tc_gcm_debug_check_span(const uint32_t *start, uint32_t nwords)
{ if (ncalls < 16) { calls[ncalls].kind = SPAN; calls[ncalls].at = (unsigned)(start - ring); calls[ncalls].n = nwords; calls[ncalls].first_data = ring[data_word]; } ncalls++; }
void ps3tc_gcm_debug_texture(const uint32_t *packet, const void *texture, uint8_t border)
{ (void)packet; (void)texture; (void)border; }   /* the texture forms linked in through gcm_state_link.c */
void ps3tc_gcm_debug_check_header(const uint32_t *start, uint32_t nwords)
{ if (ncalls < 16) { calls[ncalls].kind = HEADER; calls[ncalls].at = (unsigned)(start - ring); calls[ncalls].n = nwords; calls[ncalls].first_data = ring[data_word]; } ncalls++; }

/* ---- contexts and the relocating callback ---- */
static struct { unsigned start, room; int32_t rc; int called; uint32_t asked; } cbk;
static int32_t reloc(CellGcmContextData *c, uint32_t count)
{
    cbk.called++; cbk.asked = count;
    if (cbk.rc) return cbk.rc;
    c->current = ring + cbk.start;
    c->end = c->current + cbk.room;
    return 0;
}
static CellGcmContextData ctx_at(unsigned start, unsigned room, int with_cb)
{
    for (unsigned i = 0; i < RING; i++) ring[i] = SENT;
    CellGcmContextData c;
    c.begin = ring; c.current = ring + start; c.end = c.current + room;
    c.callback = with_cb ? reloc : NULL;
    ncalls = 0; cbk.called = 0;
    return c;
}
static unsigned pad_for(unsigned word, unsigned lead) { return (4u - ((word + lead) & 3u)) & 3u; }
static int untouched(unsigned from, unsigned to) { for (unsigned i = from; i < to; i++) if (ring[i] != SENT) return 0; return 1; }

typedef void (*aligned_fn)(CellGcmContextData *, uint32_t, uint32_t, void **);
struct form { const char *name; aligned_fn safe, unsafe_; unsigned lead; unsigned data; uint32_t a, n; uint32_t hdr; };
static void itap(CellGcmContextData *c, uint32_t a, uint32_t n, void **p) { cellGcmSetInlineTransferAlignedPointer(c, a, n, p); }
static void itap_u(CellGcmContextData *c, uint32_t a, uint32_t n, void **p) { cellGcmSetInlineTransferAlignedPointerUnsafe(c, a, n, p); }
static void vcap(CellGcmContextData *c, uint32_t a, uint32_t n, void **p) { cellGcmSetVertexProgramConstantsAlignedPointer(c, a, n, p); }
static void vcap_u(CellGcmContextData *c, uint32_t a, uint32_t n, void **p) { cellGcmSetVertexProgramConstantsAlignedPointerUnsafe(c, a, n, p); }

int main(void)
{
    char t[160];
    /* data = words after the header the caller fills */
    const struct form forms[2] = {
        { "InlineTransferAlignedPointer", itap, itap_u, 10, 4, 0x1000u, 3, 0x0004630cu },
        { "VPConstantsAlignedPointer", vcap, vcap_u, 2, 4, 5, 4, 0x00141efcu },
    };
    for (int f = 0; f < 2; f++) {
        const struct form *F = &forms[f];
        const unsigned total = F->lead + F->data;
        /* 1. every residue, safe and unsafe: pad NOPs, header at the pad, 16-byte aligned data */
        for (unsigned r = 0; r < 4; r++) for (int u = 0; u < 2; u++) {
            CellGcmContextData c = ctx_at(8 + r, 64, 0);
            void *p = (void *)1;
            (u ? F->unsafe_ : F->safe)(&c, F->a, F->n, &p);
            const unsigned pad = pad_for(8 + r, F->lead), at = 8 + r + pad;
            int good = p == (void *)(ring + at + F->lead) && ((uintptr_t)p & 15u) == 0 && c.current == ring + at + total
                       && ring[at] == F->hdr && untouched(8 + r + pad + total, 8 + r + pad + total + 4) && untouched(0, 8 + r);
            for (unsigned i = 0; i < pad; i++) good &= ring[8 + r + i] == 0;
            snprintf(t, sizeof t, "%s %s residue %u: pad %u, data 16-byte aligned", F->name, u ? "unsafe" : "safe", r, pad);
            ok(good, t);
        }
        /* 2. relocation: from residue r0 (no room) to residue r1 with exact room or one short */
        for (unsigned r0 = 0; r0 < 4; r0++) for (unsigned r1 = 0; r1 < 4; r1++) for (int shortby = 0; shortby < 2; shortby++) {
            const unsigned pad0 = pad_for(8 + r0, F->lead), pad1 = pad_for(256 + r1, F->lead);
            const unsigned need = (pad0 > pad1 ? pad0 : pad1) + total;
            CellGcmContextData c = ctx_at(8 + r0, 0, 1);
            cbk.start = 256 + r1; cbk.room = need - (unsigned)shortby; cbk.rc = 0;
            void *p = (void *)1;
            F->safe(&c, F->a, F->n, &p);
            int good;
            if (!shortby) {
                const unsigned at = 256 + r1 + pad1;
                good = cbk.called == 1 && cbk.asked == pad0 + total && p == (void *)(ring + at + F->lead)
                       && ring[at] == F->hdr && c.current == ring + at + total && untouched(0, 256 + r1);
            } else {
                good = cbk.called == 1 && p == NULL && c.current == ring + 256 + r1 && untouched(0, RING);
            }
            snprintf(t, sizeof t, "%s relocation residue %u -> %u (pad %u -> %u), %s", F->name, r0, r1, pad0, pad1,
                     shortby ? "one word short: refused" : "exact room: placed at the new position");
            ok(good, t);
        }
        /* 3. callback refusal */
        {
            CellGcmContextData c = ctx_at(9, 0, 1);
            cbk.rc = -1;
            void *p = (void *)1;
            F->safe(&c, F->a, F->n, &p);
            snprintf(t, sizeof t, "%s callback refuses: nothing written, pointer NULL, current kept", F->name);
            ok(cbk.called == 1 && p == NULL && c.current == ring + 9 && untouched(0, RING), t);
            cbk.rc = 0;
        }
    }
    /* 4. the debug hook */
    {   /* InlineTransferPointer at word 8: span of the 9 set-up words, then the colour header over its data */
        CellGcmContextData c = ctx_at(8, 64, 0); void *p = 0; data_word = 8 + 10;
        cellGcmSetInlineTransferPointer(&c, 0x1000u, 3, &p);
        ok(ncalls == 2 && calls[0].kind == SPAN && calls[0].at == 8 && calls[0].n == 9 && calls[1].kind == HEADER
           && calls[1].at == 17 && calls[1].n == 5 && calls[1].first_data == SENT, "InlineTransferPointer hook: span 9, then header 5 over unfilled data");
        c = ctx_at(8, 64, 0); data_word = 8 + 10;
        cellGcmSetInlineTransferPointerUnsafe(&c, 0x1000u, 3, &p);
        ok(ncalls == 2 && calls[0].kind == SPAN && calls[0].n == 9 && calls[1].kind == HEADER && calls[1].n == 5, "InlineTransferPointerUnsafe hook: the same");
        c = ctx_at(9, 64, 0); data_word = 9 + 1 + 10;   /* residue 1: one NOP */
        cellGcmSetInlineTransferAlignedPointer(&c, 0x1000u, 3, &p);
        ok(ncalls == 2 && calls[0].kind == SPAN && calls[0].at == 10 && calls[0].n == 9 && calls[1].kind == HEADER
           && calls[1].at == 19 && calls[1].n == 5, "InlineTransferAlignedPointer hook: after the NOP pad (pad not reported)");
    }
    {   /* SetInlineTransfer: one span over the completed words, data and pad already in place */
        static const uint32_t src[3] = { 1u, 2u, 3u };
        CellGcmContextData c = ctx_at(8, 64, 0); data_word = 8 + 10;
        cellGcmSetInlineTransfer(&c, 0x1000u, src, 3);
        ok(ncalls == 1 && calls[0].kind == SPAN && calls[0].at == 8 && calls[0].n == 14 && calls[0].first_data == 1u
           && ring[8 + 13] == 0u, "SetInlineTransfer hook: one span of 14 after the copy (data and pad present)");
        c = ctx_at(8, 64, 0); data_word = 8 + 10;
        cellGcmSetInlineTransferUnsafe(&c, 0x1000u, src, 3);
        ok(ncalls == 1 && calls[0].kind == SPAN && calls[0].n == 14 && calls[0].first_data == 1u, "SetInlineTransferUnsafe hook: the same");
    }
    {   /* VP constants: header only, over the reserved words */
        CellGcmContextData c = ctx_at(8, 64, 0); void *p = 0; data_word = 8 + 2;
        cellGcmSetVertexProgramConstantsPointer(&c, 5, 4, &p);
        ok(ncalls == 1 && calls[0].kind == HEADER && calls[0].at == 8 && calls[0].n == 6 && calls[0].first_data == SENT,
           "VPConstantsPointer hook: header 6 over unfilled data");
        c = ctx_at(9, 64, 0); data_word = 9 + 1 + 2;   /* residue 1 with lead 2: one NOP */
        cellGcmSetVertexProgramConstantsAlignedPointer(&c, 5, 4, &p);
        ok(ncalls == 1 && calls[0].kind == HEADER && calls[0].at == 10 && calls[0].n == 6 && calls[0].first_data == SENT,
           "VPConstantsAlignedPointer hook: header after the pad");
        c = ctx_at(8, 64, 0); data_word = 8 + 2;
        cellGcmSetVertexProgramParameterBlockPointerUnsafe(&c, 7, 2, &p);
        ok(ncalls == 1 && calls[0].kind == HEADER && calls[0].n == 10, "VPParamBlockPointerUnsafe hook: header 10");
    }
    if (failures) { printf("gcm-pointer-forms: FAIL (%d)\n", failures); return 1; }
    printf("gcm-pointer-forms: PASS\n");
    return 0;
}
