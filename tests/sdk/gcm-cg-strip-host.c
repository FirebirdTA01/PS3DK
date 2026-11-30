/*
 * gcm-cg-strip-host.c — cellGcmCgStripBranchesFromFragmentUCode on crafted
 * fragment programs.
 *
 * Programs are written in natural word order and stored the way the RSX
 * reads them (each word's halfwords swapped, big-endian bytes); outputs
 * are read back the same way.  Blocks: An(k) a plain MOV, AnE(k) the same
 * with END, MC a MOV from an inline constant that sets condition code x,
 * K the constant block, IF(cond, else, end), FB the fence (FENCB).
 * Expected programs are written out from the rules in gcm_cg_strip.c.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <cell/gcm.h>
#include <cell/gcm/gcm_cg_func.h>

#define SENT 0xdeadbeefu
#define MAXB 64

static uint8_t inb[16 * MAXB] __attribute__((aligned(16)));
static uint8_t outb[16 * (MAXB + 4)] __attribute__((aligned(16)));
static uint32_t prog[4 * MAXB], want[4 * MAXB];
static unsigned np, nw;
static int failures;

static uint32_t sw(uint32_t w) { return (w << 16) | (w >> 16); }
static void wr(uint8_t *p, uint32_t w) { p[0] = w >> 24; p[1] = w >> 16; p[2] = w >> 8; p[3] = w; }
static uint32_t rd(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static void blk(uint32_t *d, unsigned *n, uint32_t a, uint32_t b, uint32_t c, uint32_t e)
{ d[(*n)++] = a; d[(*n)++] = b; d[(*n)++] = c; d[(*n)++] = e; }

/* Program builders (P*) and expected-output builders (W*). */
#define GT 0x00100000u
#define LT 0x00040000u
#define EQ 0x00080000u
#define F1 0x3f800000u
#define FM1 0xbf800000u
#define AN(d, n, k)  blk(d, n, 0x01001e00u + 2 * (k), 0x1c9dc800u, 0x0001c800u, 0x0001c800u)
#define ANE(d, n, k) blk(d, n, 0x01001e01u + 2 * (k), 0x1c9dc800u, 0x0001c800u, 0x0001c800u)
#define MCX(d, n, a, b) blk(d, n, a, b, 0x0001c800u, 0x0001c800u)
#define MC(d, n)     MCX(d, n, 0x01000300u, 0x0001c802u)
#define KB(d, n, x, y) blk(d, n, x, y, 0, 0)
#define IFB(d, n, c, e, f) blk(d, n, 0x02000000u, c, 0x80000000u | ((e) << 2), (f) << 2)
#define FBB(d, n)    blk(d, n, 0x7e001e7eu, 0x1c9dc800u, 0x0001c800u, 0x0001c800u)

static void report(int ok, const char *name)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}

/* Run the program built in prog[] and compare with want[] (nw words) and
 * the expected return and output size; the rest of the output buffer must
 * be untouched. */
static void check(const char *name, uint32_t size, int32_t want_ret, uint32_t want_size)
{
    uint32_t osz = 0x12345678u;
    unsigned i;
    int ok;

    for (i = 0; i < np; i++) wr(inb + 4 * i, sw(prog[i]));
    for (i = 0; i < 4 * (MAXB + 4); i++) wr(outb + 4 * i, SENT);
    if (size == 0) size = 4 * np;
    int32_t r = cellGcmCgStripBranchesFromFragmentUCode(inb, size, outb, &osz);
    ok = r == want_ret && osz == want_size;
    for (i = 0; ok && i < nw; i++) ok = sw(rd(outb + 4 * i)) == want[i];
    for (i = nw; ok && i < 4 * (MAXB + 4); i++) ok = rd(outb + 4 * i) == SENT;
    report(ok, name);
    if (!ok) {
        printf("     ret %08x size %u (want %08x %u)\n", (unsigned)r, (unsigned)osz, (unsigned)want_ret, (unsigned)want_size);
        for (i = 0; i < 4 * (MAXB + 4) && rd(outb + 4 * i) != SENT; i += 4)
            printf("     o%02u %08x %08x %08x %08x\n", i / 4, sw(rd(outb + 4 * i)), sw(rd(outb + 4 * i + 4)),
                   sw(rd(outb + 4 * i + 8)), sw(rd(outb + 4 * i + 12)));
    }
    np = nw = 0;
}

/* want = the program as it is (kept unchanged). */
static void want_same(void) { memcpy(want, prog, 4 * np); nw = np; }

/* The common shape: MC, K, IF(cond, 4, 5), An1, An2, AnE3, with the MOV
 * words and constant given; expected: true -> MC K FB An1 AnE3, false ->
 * MC K FB An2 AnE3. */
static void if_case(const char *name, uint32_t mw0, uint32_t mw1, uint32_t kx, uint32_t ky, uint32_t cond, int truth)
{
    MCX(prog, &np, mw0, mw1); KB(prog, &np, kx, ky); IFB(prog, &np, cond, 4, 5);
    AN(prog, &np, 1); AN(prog, &np, 2); ANE(prog, &np, 3);
    MCX(want, &nw, mw0, mw1); KB(want, &nw, kx, ky); FBB(want, &nw);
    if (truth) AN(want, &nw, 1); else AN(want, &nw, 2);
    ANE(want, &nw, 3);
    check(name, 0, 0, 80);
}

int main(void)
{
    uint32_t osz;
    unsigned i;

    /* Arguments. */
    osz = 7;
    report(cellGcmCgStripBranchesFromFragmentUCode(NULL, 16, outb, &osz) == (int32_t)0x80210003u && osz == 7, "NULL ucode -> INVALID_VALUE, size untouched");
    report(cellGcmCgStripBranchesFromFragmentUCode(inb, 0, outb, &osz) == (int32_t)0x80210003u && osz == 7, "size 0 -> INVALID_VALUE");
    report(cellGcmCgStripBranchesFromFragmentUCode(inb, 16, NULL, &osz) == (int32_t)0x80210003u && osz == 7, "NULL output -> INVALID_VALUE");
    report(cellGcmCgStripBranchesFromFragmentUCode(inb + 4, 16, outb, &osz) == (int32_t)0x80210004u && osz == 7, "unaligned ucode -> INVALID_ALIGNMENT");
    report(cellGcmCgStripBranchesFromFragmentUCode(inb, 16, outb + 8, &osz) == (int32_t)0x80210004u && osz == 7, "unaligned output -> INVALID_ALIGNMENT");
    report(cellGcmCgStripBranchesFromFragmentUCode(inb, 8, outb, &osz) == (int32_t)0x80210003u && osz == 8, "size under 16 -> INVALID_VALUE, input size reported");
    ANE(prog, &np, 0);
    for (i = 0; i < np; i++) wr(inb + 4 * i, sw(prog[i]));
    np = 0;
    report(cellGcmCgStripBranchesFromFragmentUCode(inb, 16, outb, NULL) == 0, "NULL size pointer allowed");

    /* Static conditions. */
    if_case("IF GT on known 1.0 -> body kept, else part dropped", 0x01000300u, 0x0001c802u, F1, 0, GT, 1);
    if_case("IF GT on known -1.0 -> body dropped, else part kept", 0x01000300u, 0x0001c802u, FM1, 0, GT, 0);
    if_case("condition register written by w1 bit 31, read by w1 bit 30", 0x01000300u, 0x8001c802u, F1, 0, 0x40100000u, 1);
    if_case("component y (mask y, condition swizzle y)", 0x01000500u, 0x0001c802u, F1, FM1, 0x00240000u, 1);
    if_case("negate", 0x01000300u, 0x0003c802u, F1, 0, GT, 0);
    if_case("abs", 0x01000300u, 0x2001c802u, FM1, 0, GT, 1);
    if_case("saturate clamps -1 to 0 (EQ)", 0x81000300u, 0x0001c802u, FM1, 0, EQ, 1);
    if_case("bias flag: 0.25 -> -0.5 (LT)", 0x01200300u, 0x0001c802u, 0x3e800000u, 0, LT, 1);
    if_case("no bias flag: 0.25 stays positive (LT false)", 0x01000300u, 0x0001c802u, 0x3e800000u, 0, LT, 0);

    /* Unknown conditions: kept, offsets retargeted. */
    AN(prog, &np, 1); IFB(prog, &np, GT, 3, 4); AN(prog, &np, 2); AN(prog, &np, 3); ANE(prog, &np, 4);
    want_same(); check("unknown condition: IF kept, same offsets", 0, 0, 80);
    MCX(prog, &np, 0x01000300u, 0x4001c802u); KB(prog, &np, F1, 0); IFB(prog, &np, 0x40100000u, 4, 5);
    AN(prog, &np, 1); AN(prog, &np, 2); ANE(prog, &np, 3);
    want_same(); check("other condition register stays unknown", 0, 0, 96);
    MCX(prog, &np, 0x01000500u, 0x0001c802u); KB(prog, &np, F1, FM1); IFB(prog, &np, 0x00040000u, 4, 5);
    AN(prog, &np, 1); AN(prog, &np, 2); ANE(prog, &np, 3);
    want_same(); check("component not written stays unknown", 0, 0, 96);
    MC(prog, &np); KB(prog, &np, F1, 0); blk(prog, &np, 0x03000300u, 0x1c9dc800u, 0x0001c800u, 0x0001c800u);
    IFB(prog, &np, GT, 5, 6); AN(prog, &np, 1); AN(prog, &np, 2); ANE(prog, &np, 3);
    want_same(); check("non-MOV condition write makes it unknown", 0, 0, 112);
    MC(prog, &np); KB(prog, &np, FM1, 0); IFB(prog, &np, GT, 4, 4); AN(prog, &np, 1);
    IFB(prog, &np, 0x40100000u, 6, 7); AN(prog, &np, 2); AN(prog, &np, 3); ANE(prog, &np, 4);
    MC(want, &nw); KB(want, &nw, FM1, 0); FBB(want, &nw); IFB(want, &nw, 0x40100000u, 5, 6);
    AN(want, &nw, 2); AN(want, &nw, 3); ANE(want, &nw, 4);
    check("kept IF after a removed body: else 6 -> 5, end 7 -> 6", 0, 0, 112);
    MC(prog, &np); KB(prog, &np, FM1, 0); IFB(prog, &np, GT, 4, 4); AN(prog, &np, 1);
    blk(prog, &np, 0x03000000u, 0x1c9dc800u, 0x80000000u, 7u << 2); AN(prog, &np, 2); AN(prog, &np, 3); ANE(prog, &np, 4);
    MC(want, &nw); KB(want, &nw, FM1, 0); FBB(want, &nw);
    blk(want, &nw, 0x03000000u, 0x1c9dc800u, 0x80000000u, 6u << 2); AN(want, &nw, 2); AN(want, &nw, 3); ANE(want, &nw, 4);
    check("LOOP kept, end 7 -> 6", 0, 0, 112);

    /* Fences. */
    MC(prog, &np); KB(prog, &np, F1, 0); blk(prog, &np, 0x3d000000u, 0x1c9dc800u, 0x0001c800u, 0x0001c800u);
    IFB(prog, &np, GT, 5, 5); AN(prog, &np, 1); ANE(prog, &np, 2);
    MC(want, &nw); KB(want, &nw, F1, 0); blk(want, &nw, 0x3d000000u, 0x1c9dc800u, 0x0001c800u, 0x0001c800u);
    AN(want, &nw, 1); ANE(want, &nw, 2);
    check("no fence after a FENCT", 0, 0, 80);
    MC(prog, &np); KB(prog, &np, F1, 0); IFB(prog, &np, GT, 4, 4); FBB(prog, &np); ANE(prog, &np, 1);
    MC(want, &nw); KB(want, &nw, F1, 0); FBB(want, &nw); ANE(want, &nw, 1);
    check("no fence before a FENCB", 0, 0, 64);
    IFB(prog, &np, 0x001c0000u, 2, 3); AN(prog, &np, 1); AN(prog, &np, 2); ANE(prog, &np, 3);
    FBB(want, &nw); AN(want, &nw, 1); ANE(want, &nw, 3);
    check("mask 7 is always true, even unknown", 0, 0, 48);
    IFB(prog, &np, 0, 2, 3); AN(prog, &np, 1); AN(prog, &np, 2); ANE(prog, &np, 3);
    FBB(want, &nw); AN(want, &nw, 2); ANE(want, &nw, 3);
    check("mask 0 is always false", 0, 0, 48);

    /* Failures: the input size is reported, earlier output kept. */
    AN(prog, &np, 1); blk(prog, &np, 0x01000000u, 0x1c9dc800u, 0x80000000u, 0); ANE(prog, &np, 2);
    AN(want, &nw, 1); check("CAL -> FAILURE", 0, (int32_t)0x802100ffu, 48);
    AN(prog, &np, 1); blk(prog, &np, 0x06000000u, 0x1c9dc800u, 0x80000000u, 0); ANE(prog, &np, 2);
    AN(want, &nw, 1); check("opcode 70 -> FAILURE", 0, (int32_t)0x802100ffu, 48);
    for (i = 0; i < 49; i++) IFB(prog, &np, GT, 50, 50);
    ANE(prog, &np, 1);
    memcpy(want, prog, 4 * 4 * 48); nw = 4 * 48;
    check("49 nested IFs -> FAILURE, 48 copied", 0, (int32_t)0x802100ffu, 800);
    for (i = 0; i < 48; i++) IFB(prog, &np, GT, 49, 49);
    ANE(prog, &np, 1);
    want_same(); check("48 nested IFs allowed", 0, 0, 784);
    blk(prog, &np, 0x12000000u, 0x00000002u, 0x0001c800u, 0x0001c800u);
    blk(prog, &np, 0x01000000u, 0, 0x80000000u, 0); ANE(prog, &np, 1);
    memcpy(want, prog, 16); nw = 4;
    check("a constant after KIL is decoded as an instruction (CAL -> FAILURE)", 0, (int32_t)0x802100ffu, 48);
    blk(prog, &np, 0x01001e00u, 0x00000002u, 0x0001c800u, 0x0001c800u);
    blk(prog, &np, 0x01000000u, 0, 0x80000000u, 0); ANE(prog, &np, 1);
    want_same(); check("a constant after an ALU instruction is copied", 0, 0, 48);
    AN(prog, &np, 1); AN(prog, &np, 2); AN(prog, &np, 3);
    want_same(); check("no END: stops at the size", 0, 0, 48);

    if (failures) {
        printf("gcm-cg-strip: %d failure(s)\n", failures);
        return 1;
    }
    printf("gcm-cg-strip: PASS\n");
    return 0;
}
