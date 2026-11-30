/*
 * gcm-cg-slot-markers-host.c — the performance-monitor markers and the
 * vertex-program instruction-slot functions (card t_819bb57f, subset 5b).
 *
 * Markers (safe and *Unsafe): NOP 0x100 non-incrementing with count W + 1,
 * the tag (0x68750001 marker, 0x68750002 push, 0x68750003 pop), then the
 * string in W = (strlen + 3) / 4 big-endian words, zero-padded; nothing on
 * a ring one word short.
 * cellGcmCgSetInstructionSlotUCode: branch-family scalar opcodes (word 1
 * bits 31..27 in {8, 9, 10, 11, 17, 18}) get target + newSlot - currentSlot
 * in the 10-bit field (word 0 bit 23, word 2 bits 5..0, word 3 bits 31..29);
 * every other bit is kept; newSlot + count > 512 -> CELL_GCM_ERROR_INVALID_VALUE
 * with nothing changed; a rebased target above 512 -> the same error, the
 * instructions before it already rebased; success returns newSlot + count.
 * cellGcmCgSetInstructionSlot / GetInstructionSlot on a crafted program blob.
 *
 * Expected words are written out from those rules.  Host note:
 * -DATTRIBUTE_PRXPTR= neutralizes the PowerPC pointer mode.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <cell/gcm.h>
#include <cell/gcm/gcm_cg_func.h>

#define SENTINEL 0xccccccccu
#define INVALID ((int32_t)0x80210003u)
#define FAILURE 0x802100ffu

static int failures;
static void report(int ok, const char *name)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}

/* ---- markers ---- */
static uint32_t ring[32];
static const char *a_str;
typedef void (*emit_fn)(CellGcmContextData *c);
static unsigned emit(emit_fn fn, uint32_t room)
{
    for (unsigned i = 0; i < 32; i++) ring[i] = SENTINEL;
    CellGcmContextData c;
    c.begin = c.current = ring; c.end = ring + room; c.callback = NULL;
    fn(&c);
    return (unsigned)(c.current - c.begin);
}
static void e_m(CellGcmContextData *c) { cellGcmSetPerfMonMarker(c, a_str); }
static void e_m_u(CellGcmContextData *c) { cellGcmSetPerfMonMarkerUnsafe(c, a_str); }
static void e_push(CellGcmContextData *c) { cellGcmSetPerfMonPushMarker(c, a_str); }
static void e_push_u(CellGcmContextData *c) { cellGcmSetPerfMonPushMarkerUnsafe(c, a_str); }
static void e_pop(CellGcmContextData *c) { cellGcmSetPerfMonPopMarker(c); }
static void e_pop_u(CellGcmContextData *c) { cellGcmSetPerfMonPopMarkerUnsafe(c); }

static void check_marker(const char *name, emit_fn safe, emit_fn unsafe, const uint32_t *want, unsigned n)
{
    char label[96];
    for (int form = 0; form < 2; form++) {
        unsigned adv = emit(form ? unsafe : safe, 32);
        int ok = adv == n && ring[n] == SENTINEL;
        for (unsigned i = 0; ok && i < n; i++) ok = ring[i] == want[i];
        snprintf(label, sizeof label, "%s%s", name, form ? " (Unsafe)" : "");
        report(ok, label);
        if (!ok) {
            printf("     got:");
            for (unsigned i = 0; i < n + 1 && i < 8; i++) printf(" %08x", ring[i]);
            printf("\n");
        }
    }
    unsigned adv = emit(safe, n - 1);
    int ok = adv == 0;
    for (unsigned i = 0; ok && i < 32; i++) ok = ring[i] == SENTINEL;
    snprintf(label, sizeof label, "%s, ring one word short", name);
    report(ok, label);
}

static void check_markers(void)
{
    a_str = "AB";
    { const uint32_t w[] = { 0x40080100u, 0x68750001u, 0x41420000u }; check_marker("Marker \"AB\"", e_m, e_m_u, w, 3); }
    a_str = "ABCD";
    { const uint32_t w[] = { 0x40080100u, 0x68750001u, 0x41424344u }; check_marker("Marker \"ABCD\"", e_m, e_m_u, w, 3); }
    a_str = "ABCDEFGHIJ";
    { const uint32_t w[] = { 0x40100100u, 0x68750001u, 0x41424344u, 0x45464748u, 0x494a0000u }; check_marker("Marker \"ABCDEFGHIJ\"", e_m, e_m_u, w, 5); }
    a_str = "";
    { const uint32_t w[] = { 0x40040100u, 0x68750001u }; check_marker("Marker \"\"", e_m, e_m_u, w, 2); }
    a_str = "XYZ";
    { const uint32_t w[] = { 0x40080100u, 0x68750002u, 0x58595a00u }; check_marker("PushMarker \"XYZ\"", e_push, e_push_u, w, 3); }
    { const uint32_t w[] = { 0x40040100u, 0x68750003u }; check_marker("PopMarker", e_pop, e_pop_u, w, 2); }
}

/* ---- vertex program slots ---- */
static const uint32_t plain[4] = { 0x401f9c6cu, 0x0040000du, 0x8106c083u, 0x6041ff80u };

/* A branch with every bit outside the target field set to a known pattern. */
static void branch(uint32_t *w, uint32_t op, uint32_t t)
{
    w[0] = 0x5a1a5a5au & ~(1u << 23);   /* bit 22 clear, so reading the wrong bit shows */
    w[1] = (0x0000000du & ~(0x1fu << 27)) | (op << 27);
    w[2] = 0xa5a5a5a5u & ~0x3fu;
    w[3] = 0x13579bdfu & 0x1fffffffu;
    w[0] |= ((t >> 9) & 1u) << 23;
    w[2] |= (t >> 3) & 0x3fu;
    w[3] |= (t & 7u) << 29;
}
static uint32_t target(const uint32_t *w) { return (((w[0] >> 23) & 1u) << 9) | ((w[2] & 0x3fu) << 3) | (w[3] >> 29); }
static int outside_same(const uint32_t *a, const uint32_t *b)
{
    return (a[0] & ~(1u << 23)) == (b[0] & ~(1u << 23)) && a[1] == b[1] &&
           (a[2] & ~0x3fu) == (b[2] & ~0x3fu) && (a[3] & 0x1fffffffu) == (b[3] & 0x1fffffffu);
}

static void check_slots(void)
{
    char label[128];
    uint32_t u[16], before[16];

    int sweep_ok = 1;
    for (uint32_t op = 0; op < 32; op++) {
        memcpy(u, plain, 16); branch(u + 4, op, 2); memcpy(u + 8, plain, 16); memcpy(u + 12, plain, 16);
        memcpy(before, u, sizeof u);
        int32_t r = cellGcmCgSetInstructionSlotUCode(20, 4, 4, u);
        int is_branch = op == 8 || op == 9 || op == 10 || op == 11 || op == 17 || op == 18;
        int ok = r == 24 && target(u + 4) == (is_branch ? 18u : 2u) && outside_same(u + 4, before + 4)
                 && !memcmp(u, before, 16) && !memcmp(u + 8, before + 8, 32);
        if (!ok) { printf("     opcode %u: ret %d target %u\n", (unsigned)op, (int)r, (unsigned)target(u + 4)); sweep_ok = 0; }
    }
    report(sweep_ok, "UCode: opcodes 8-11, 17, 18 rebased (2 -> 18), all others untouched, other bits kept");

    branch(u, 9, 30);
    report(cellGcmCgSetInstructionSlotUCode(4, 20, 1, u) == 5 && target(u) == 14, "UCode: rebase downwards (30 -> 14), returns newSlot + count");
    branch(u, 9, 512); memcpy(before, u, 16);
    report(cellGcmCgSetInstructionSlotUCode(0, 100, 1, u) == 1 && target(u) == 412 && outside_same(u, before),
           "UCode: 10-bit target 512 (word 0 bit 23) read and rewritten (512 -> 412)");
    branch(u, 9, 412);
    report(cellGcmCgSetInstructionSlotUCode(100, 0, 1, u) == 101 && target(u) == 512 && ((u[0] >> 23) & 1u),
           "UCode: rebased target exactly 512 allowed, bit 23 set");
    branch(u, 9, 7); memcpy(before, u, 16);
    report(cellGcmCgSetInstructionSlotUCode(9, 9, 1, u) == 10 && !memcmp(u, before, 16), "UCode: same slot leaves the ucode unchanged");

    branch(u, 9, 10); branch(u + 4, 9, 500); memcpy(before, u, 32);
    int32_t r = cellGcmCgSetInstructionSlotUCode(100, 0, 2, u);
    snprintf(label, sizeof label, "UCode: rebased target above 512 -> INVALID_VALUE, earlier branch already rebased (ret %08x)", (unsigned)r);
    report(r == INVALID && target(u) == 110 && !memcmp(u + 4, before + 4, 16), label);

    branch(u, 9, 2); memcpy(before, u, 16);
    report(cellGcmCgSetInstructionSlotUCode(510, 0, 3, u) == INVALID && !memcmp(u, before, 16),
           "UCode: newSlot + count > 512 -> INVALID_VALUE, nothing changed");
    memcpy(u, plain, 16); branch(u + 4, 9, 2); memcpy(before, u, 32);
    report(cellGcmCgSetInstructionSlotUCode(20, 4, 1, u) == 21 && !memcmp(u, before, 32),
           "UCode: only the first count instructions are rebased");
    report(cellGcmCgSetInstructionSlotUCode(30, 0, 0, u) == 30, "UCode: count 0 returns newSlot");

    /* A crafted vertex program: header at +64, 2 instructions of ucode at +128. */
    static uint32_t blob[64] __attribute__((aligned(16)));
    memset(blob, 0, sizeof blob);
    CgBinaryProgram *p = (CgBinaryProgram *)blob;
    p->profile = (CGprofile)7003;
    p->program = 64;
    p->ucode = 128;
    p->ucodeSize = 32;
    CgBinaryVertexProgram *vh = (CgBinaryVertexProgram *)((uint8_t *)blob + 64);
    vh->instructionCount = 2;
    vh->instructionSlot = 5;
    uint32_t *code = (uint32_t *)((uint8_t *)blob + 128);
    memcpy(code, plain, 16); branch(code + 4, 9, 6);
    report(cellGcmCgGetInstructionSlot((CGprogram)p) == 5, "GetInstructionSlot: vertex program -> its slot");
    r = cellGcmCgSetInstructionSlot((CGprogram)p, 40);
    report(r == 42 && vh->instructionSlot == 40 && target(code + 4) == 41, "SetInstructionSlot: 5 -> 40, branch 6 -> 41, returns 42");
    r = cellGcmCgSetInstructionSlot((CGprogram)p, 511);
    report(r == INVALID && vh->instructionSlot == 40, "SetInstructionSlot: out of range -> INVALID_VALUE, slot kept");
    p->profile = (CGprofile)7004;
    report(cellGcmCgGetInstructionSlot((CGprogram)p) == FAILURE, "GetInstructionSlot: fragment program -> CELL_GCM_ERROR_FAILURE");
    report(cellGcmCgSetInstructionSlot((CGprogram)p, 1) == (int32_t)FAILURE && vh->instructionSlot == 40,
           "SetInstructionSlot: fragment program -> CELL_GCM_ERROR_FAILURE, untouched");
}

int main(void)
{
    check_markers();
    check_slots();
    if (failures) {
        printf("gcm-cg-slot-markers: %d failure(s)\n", failures);
        return 1;
    }
    printf("gcm-cg-slot-markers: PASS\n");
    return 0;
}
