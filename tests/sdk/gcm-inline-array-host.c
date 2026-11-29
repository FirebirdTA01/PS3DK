/*
 * gcm-inline-array-host.c — exact command words for the inline-array draw
 * commands (card t_819bb57f, subset 3).
 *
 * Draws (safe static inline form and link-time *Unsafe form):
 *   SetDrawInlineArray, SetDrawInlineIndexArray32, SetDrawInlineIndexArray16:
 *   VTX_CACHE_INVALIDATE x3 (non-incrementing, 3 zero words), BEGIN_END mode,
 *   the data in non-incrementing packets of at most 2047 words, BEGIN_END 0.
 *   16-bit indices go two per word (first index in the low half); an odd
 *   count sends its first index alone as a 32-bit element.  `start` skips
 *   that many leading entries of `data`.
 * Pointer forms (safe and *Unsafe): one non-incrementing header for `count`
 *   words, *pointer = the word after it, current advanced by count + 1.
 * Aligned pointer forms: 1-3 zero words first so the data word is 16-byte
 *   aligned (none when it already is), then the pointer form.
 * Safe forms on a full ring with no callback write nothing; the pointer
 *   forms then set *pointer to NULL.
 *
 * The expected words are written out from the method offsets (header =
 * count << 18 | offset, | 0x40000000 when non-incrementing), not from
 * <rsx/nv40.h>.  Each command runs on a context local to emit(), and the
 * ring is inspected only after emit() returns (see gcm-state-setters-host.c).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <cell/gcm.h>

#define SENTINEL 0xccccccccu
#define RING_WORDS 4200u
#define M(offset, count) (((uint32_t)(count) << 18) | (uint32_t)(offset))
#define NI(offset, count) (M(offset, count) | 0x40000000u)

enum { INVALIDATE = 0x1714, BEGIN_END = 0x1808, ELEM16 = 0x180c, ELEM32 = 0x1810, VERTEX_DATA = 0x1818 };

static int failures;
static uint32_t ring[RING_WORDS] __attribute__((aligned(16)));
static uint32_t want[RING_WORDS];
static uint32_t src32[4200];
static uint16_t src16[16];

/* Arguments for the emitters (set before emit()). */
static uint32_t a_start, a_count;
static void *a_ptr;
static unsigned a_skip;   /* words to advance current by before the command */

typedef void (*emit_fn)(CellGcmContextData *c);

static unsigned emit(emit_fn fn, uint32_t room)
{
    for (unsigned i = 0; i < RING_WORDS; i++) ring[i] = SENTINEL;
    CellGcmContextData c;
    c.begin = ring;
    c.current = ring + a_skip;
    c.end = ring + a_skip + room;
    c.callback = NULL;
    a_ptr = (void *)&a_ptr;   /* a value no command would return */
    fn(&c);
    return (unsigned)(c.current - (ring + a_skip));
}

static void report(int ok, const char *name)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}

/* Words ring[a_skip..a_skip+n) must equal want[0..n), the next slot untouched. */
static int words_ok(unsigned n, unsigned adv)
{
    if (adv != n || ring[a_skip + n] != SENTINEL) return 0;
    for (unsigned i = 0; i < n; i++)
        if (ring[a_skip + i] != want[i]) return 0;
    return 1;
}

static void show(unsigned n, unsigned adv)
{
    printf("     advanced %u word(s), want %u; first words:", adv, n);
    for (unsigned i = 0; i < n + 1 && i < 12; i++) printf(" %08x", ring[a_skip + i]);
    printf("\n     want:");
    for (unsigned i = 0; i < n && i < 12; i++) printf(" %08x", want[i]);
    printf("\n");
}

static void check(const char *name, unsigned n, emit_fn fn)
{
    unsigned adv = emit(fn, RING_WORDS - 8);
    int ok = words_ok(n, adv);
    report(ok, name);
    if (!ok) show(n, adv);
}

static void check_refused(const char *name, uint32_t room, emit_fn fn, int pointer_form)
{
    unsigned adv = emit(fn, room);
    int ok = adv == 0;
    for (unsigned i = 0; ok && i < RING_WORDS; i++) ok = ring[i] == SENTINEL;
    if (pointer_form) ok = ok && a_ptr == NULL;
    report(ok, name);
}

#define EMITTER(fn, call) static void fn(CellGcmContextData *c) { call; }

EMITTER(e_va,     cellGcmSetDrawInlineArray(c, 5, a_count, src32))
EMITTER(e_va_u,   cellGcmSetDrawInlineArrayUnsafe(c, 5, a_count, src32))
EMITTER(e_i32,    cellGcmSetDrawInlineIndexArray32(c, 4, a_start, a_count, src32))
EMITTER(e_i32_u,  cellGcmSetDrawInlineIndexArray32Unsafe(c, 4, a_start, a_count, src32))
EMITTER(e_i16,    cellGcmSetDrawInlineIndexArray16(c, 6, a_start, a_count, src16))
EMITTER(e_i16_u,  cellGcmSetDrawInlineIndexArray16Unsafe(c, 6, a_start, a_count, src16))

EMITTER(e_pv,     cellGcmSetDrawInlineArrayPointer(c, a_count, &a_ptr))
EMITTER(e_pv_u,   cellGcmSetDrawInlineArrayPointerUnsafe(c, a_count, &a_ptr))
EMITTER(e_p32,    cellGcmSetDrawInlineIndexArray32Pointer(c, a_count, &a_ptr))
EMITTER(e_p32_u,  cellGcmSetDrawInlineIndexArray32PointerUnsafe(c, a_count, &a_ptr))
EMITTER(e_p16,    cellGcmSetDrawInlineIndexArray16Pointer(c, a_count, &a_ptr))
EMITTER(e_p16_u,  cellGcmSetDrawInlineIndexArray16PointerUnsafe(c, a_count, &a_ptr))
EMITTER(e_av,     cellGcmSetDrawInlineArrayAlignedPointer(c, a_count, &a_ptr))
EMITTER(e_av_u,   cellGcmSetDrawInlineArrayAlignedPointerUnsafe(c, a_count, &a_ptr))
EMITTER(e_a32,    cellGcmSetDrawInlineIndexArray32AlignedPointer(c, a_count, &a_ptr))
EMITTER(e_a32_u,  cellGcmSetDrawInlineIndexArray32AlignedPointerUnsafe(c, a_count, &a_ptr))
EMITTER(e_a16,    cellGcmSetDrawInlineIndexArray16AlignedPointer(c, a_count, &a_ptr))
EMITTER(e_a16_u,  cellGcmSetDrawInlineIndexArray16AlignedPointerUnsafe(c, a_count, &a_ptr))

/* Fill want[] with a whole draw: prologue, data packets, epilogue. */
static unsigned draw_words(uint32_t mode, uint32_t method, const uint32_t *data, uint32_t n, int odd16, uint32_t odd_first)
{
    unsigned k = 0;
    want[k++] = NI(INVALIDATE, 3); want[k++] = 0; want[k++] = 0; want[k++] = 0;
    want[k++] = M(BEGIN_END, 1); want[k++] = mode;
    if (odd16) { want[k++] = NI(ELEM32, 1); want[k++] = odd_first; }
    for (uint32_t done = 0; done < n;) {
        uint32_t chunk = n - done > 2047u ? 2047u : n - done;
        want[k++] = NI(method, chunk);
        for (uint32_t j = 0; j < chunk; j++) want[k++] = data[done + j];
        done += chunk;
    }
    want[k++] = M(BEGIN_END, 1); want[k++] = 0;
    return k;
}

static void check_draws(void)
{
    char name[96];
    a_skip = 0;
    for (uint32_t i = 0; i < 4200u; i++) src32[i] = 0x10000000u + i * 3u;
    for (uint32_t i = 0; i < 16u; i++) src16[i] = (uint16_t)(0xa000u + i);

    /* Vertex data: 3 words, then 2048 words (two packets: 2047 + 1). */
    const uint32_t vcounts[2] = {3u, 2048u};
    for (int v = 0; v < 2; v++) {
        a_count = vcounts[v];
        unsigned n = draw_words(5, VERTEX_DATA, src32, a_count, 0, 0);
        snprintf(name, sizeof name, "SetDrawInlineArray count %u", (unsigned)a_count); check(name, n, e_va);
        snprintf(name, sizeof name, "SetDrawInlineArrayUnsafe count %u", (unsigned)a_count); check(name, n, e_va_u);
    }

    /* 32-bit indices from start 2: 4 indices, then 2049 (2047 + 2). */
    const uint32_t icounts[2] = {4u, 2049u};
    a_start = 2;
    for (int v = 0; v < 2; v++) {
        a_count = icounts[v];
        unsigned n = draw_words(4, ELEM32, src32 + 2, a_count, 0, 0);
        snprintf(name, sizeof name, "SetDrawInlineIndexArray32 start 2 count %u", (unsigned)a_count); check(name, n, e_i32);
        snprintf(name, sizeof name, "SetDrawInlineIndexArray32Unsafe start 2 count %u", (unsigned)a_count); check(name, n, e_i32_u);
    }

    /* 16-bit indices from start 1: even count 6 (3 words), odd count 5
     * (first index alone as a 32-bit element, then 2 words). */
    uint32_t packed[8];
    a_start = 1;
    a_count = 6;
    for (unsigned j = 0; j < 3; j++) packed[j] = (uint32_t)src16[1 + 2 * j] | ((uint32_t)src16[2 + 2 * j] << 16);
    unsigned n = draw_words(6, ELEM16, packed, 3, 0, 0);
    check("SetDrawInlineIndexArray16 start 1 count 6", n, e_i16);
    check("SetDrawInlineIndexArray16Unsafe start 1 count 6", n, e_i16_u);
    a_count = 5;
    for (unsigned j = 0; j < 2; j++) packed[j] = (uint32_t)src16[2 + 2 * j] | ((uint32_t)src16[3 + 2 * j] << 16);
    n = draw_words(6, ELEM16, packed, 2, 1, src16[1]);
    check("SetDrawInlineIndexArray16 start 1 count 5 (odd)", n, e_i16);
    check("SetDrawInlineIndexArray16Unsafe start 1 count 5 (odd)", n, e_i16_u);
}

static void check_pointer(const char *label, uint32_t method, emit_fn safe, emit_fn unsafe)
{
    char name[112];
    a_skip = 1;
    a_count = 7;
    want[0] = NI(method, 7);
    for (int form = 0; form < 2; form++) {
        emit_fn fn = form ? unsafe : safe;
        unsigned adv = emit(fn, RING_WORDS - 8);
        /* the data words are the caller's: only the header is written */
        int ok = adv == 8 && ring[1] == want[0] && a_ptr == (void *)(ring + 2) && ring[9] == SENTINEL;
        for (unsigned i = 2; ok && i < 9; i++) ok = ring[i] == SENTINEL;
        snprintf(name, sizeof name, "%s%s count 7", label, form ? "Unsafe" : ""); report(ok, name);
        if (!ok) show(1, adv);
    }
    snprintf(name, sizeof name, "%s, ring one word short: nothing written, pointer NULL", label);
    check_refused(name, 7, safe, 1);
}

static void check_aligned(const char *label, uint32_t method, emit_fn safe, emit_fn unsafe)
{
    char name[128];
    a_count = 8;
    for (unsigned k = 0; k < 4; k++) {   /* current at word k of a 16-byte-aligned ring */
        unsigned pad = k == 3 ? 0u : 3u - k;
        a_skip = k;
        for (int form = 0; form < 2; form++) {
            emit_fn fn = form ? unsafe : safe;
            unsigned adv = emit(fn, RING_WORDS - 8);
            int ok = adv == pad + 1u + 8u && a_ptr == (void *)(ring + k + pad + 1u)
                     && ((uintptr_t)a_ptr & 15u) == 0 && ring[k + pad] == NI(method, 8)
                     && ring[k + pad + 9u] == SENTINEL;
            for (unsigned i = 0; ok && i < pad; i++) ok = ring[k + i] == 0;
            snprintf(name, sizeof name, "%s%s count 8 from word %u: %u pad word(s)", label, form ? "Unsafe" : "", k, pad);
            report(ok, name);
            if (!ok) show(pad + 1u, adv);
        }
    }
    /* The safe form reserves count + 4 up front, so it refuses below that
     * even where less padding would have fit. */
    a_skip = 3;
    snprintf(name, sizeof name, "%s, room count + 3: nothing written, pointer NULL", label);
    check_refused(name, 11, safe, 1);
}

int main(void)
{
    check_draws();
    check_pointer("SetDrawInlineArrayPointer", VERTEX_DATA, e_pv, e_pv_u);
    check_pointer("SetDrawInlineIndexArray32Pointer", ELEM32, e_p32, e_p32_u);
    check_pointer("SetDrawInlineIndexArray16Pointer", ELEM16, e_p16, e_p16_u);
    check_aligned("SetDrawInlineArrayAlignedPointer", VERTEX_DATA, e_av, e_av_u);
    check_aligned("SetDrawInlineIndexArray32AlignedPointer", ELEM32, e_a32, e_a32_u);
    check_aligned("SetDrawInlineIndexArray16AlignedPointer", ELEM16, e_a16, e_a16_u);
    if (failures) {
        printf("gcm-inline-array: %d failure(s)\n", failures);
        return 1;
    }
    printf("gcm-inline-array: PASS\n");
    return 0;
}
