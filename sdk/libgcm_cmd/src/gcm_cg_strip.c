/*
 * gcm_cg_strip.c -- cellGcmCgStripBranchesFromFragmentUCode.
 *
 * Removes the IF/ELSE/ENDIF constructs of a fragment program whose
 * condition is known when the program is prepared, and keeps the rest.
 *
 * Fragment-program microcode is a sequence of 16-byte instructions; in
 * memory each 32-bit word has its two halfwords swapped, so every field
 * below is read from the swapped ("natural") form.  An instruction that
 * reads an inline constant is followed by a 16-byte block of four floats.
 *
 * The pass walks the program once, in order, tracking what is known about
 * the two condition-code registers: for each register and component, one
 * of "greater than 0", "less than 0", "equal to 0" or unknown.  A MOV from
 * an inline constant that sets the condition codes makes the written
 * components known (after the source swizzle, abs, negate, the precision
 * clamp, saturation and the bias flag); any other instruction that sets
 * them makes the written components unknown.
 *
 * At an IF (opcode IFE) the tested component is looked up:
 *   - known true:  the IF is dropped and its else part skipped;
 *   - known false: the IF and its body are dropped, the else part is kept;
 *   - unknown:     the IF is kept, its else and end offsets rewritten to
 *                  the instruction indices of the compacted output.
 * A dropped IF leaves one fence instruction (FENCB) in its place unless a
 * fence is already next to it.  LOOP and REP are kept as they are, with
 * their end offsets rewritten the same way; CAL is refused.  Nesting is
 * limited to 48 open constructs.
 *
 * Returns CELL_OK and the output size in bytes; CELL_GCM_ERROR_* for bad
 * arguments; CELL_GCM_ERROR_FAILURE for a program it cannot process (an
 * unknown opcode, CAL, or nesting over 48), with the input size in
 * *outSize and the instructions before the failing one already written.
 * The output is never longer than the input.
 */
#include <float.h>
#include <stdint.h>
#include <string.h>

#include <cell/gcm.h>
#include <cell/gcm/gcm_cg_func.h>

#define ERR_FAILURE           0x802100ffu
#define ERR_INVALID_VALUE     0x80210003u
#define ERR_INVALID_ALIGNMENT 0x80210004u

#define MAX_DEPTH 48

/* Opcode classes. */
enum { C_ALU, C_KIL, C_IF, C_COPY, C_LOOP, C_CALL };

#define OP_KIL    18
#define OP_FENCT  61
#define OP_FENCB  62
#define OP_BRK    64
#define OP_CAL    65
#define OP_IFE    66
#define OP_LOOP   67
#define OP_REP    68
#define OP_RET    69
#define OP_MOV    1
#define OP_LAST   69

static int op_class(unsigned op)
{
    switch (op) {
    case 0: case 48: case 50: case 63:
    case OP_FENCT: case OP_FENCB: case OP_BRK: case OP_RET:
        return C_COPY;
    case OP_KIL:  return C_KIL;
    case OP_IFE:  return C_IF;
    case OP_LOOP: case OP_REP: return C_LOOP;
    case OP_CAL:  return C_CALL;
    default:      return C_ALU;     /* 1-17, 19-47, 49, 51-60 */
    }
}

/* Condition-code knowledge: one nibble per (register c, component k) at
 * bit 8k + 4c.  Nibble bits: 1 greater, 2 less, 4 equal, 8 unknown. */
#define CC_GT      1u
#define CC_LT      2u
#define CC_EQ      4u
#define CC_UNKNOWN 8u
#define CC_ALL_UNKNOWN 0x88888888u

static uint32_t nat(uint32_t w) { return (w << 16) | (w >> 16); }

/* Big-endian word access, so the same code is right on a host build. */
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void wr32(uint8_t *p, uint32_t w)
{
    p[0] = (uint8_t)(w >> 24);
    p[1] = (uint8_t)(w >> 16);
    p[2] = (uint8_t)(w >> 8);
    p[3] = (uint8_t)w;
}

/* One instruction (or constant block) in natural order. */
static void load(uint32_t *d, const uint8_t *p)
{
    for (int i = 0; i < 4; i++)
        d[i] = nat(rd32(p + 4 * i));
}

static unsigned opcode(const uint32_t *w)
{
    return ((w[0] >> 24) & 0x3fu) | ((w[2] >> 31) << 6);
}

static float as_float(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

/* The clamp range of a precision selector; 6 and 7 are not real
 * precisions and keep what the values next to the six real ones give. */
static void clamp_range(unsigned sel, unsigned lane, float *lo, float *hi)
{
    static const float lo6[6] = { -FLT_MAX, -65536.0f, -2.0f, -1.0f, 0.0f, -FLT_MAX };
    static const float hi6[6] = {  FLT_MAX,  65536.0f,  2.0f,  1.0f, 1.0f,  FLT_MAX };

    if (sel < 6) {
        *lo = lo6[sel];
        *hi = hi6[sel];
    } else if (sel == 6) {
        *lo = FLT_MAX;
        *hi = 0.0f;
    } else {
        *lo = 65536.0f;
        *hi = lane == 0 ? as_float(0x7fc00000u) : 0.0f;
    }
}

/* Fold a MOV from the inline constant c[] into condition flags for the
 * write mask: returns one nibble per lane (lane k at bit 8k). */
static uint32_t fold_mov(const uint32_t *w, const uint32_t *c)
{
    const unsigned swz = (w[1] >> 9) & 0xffu;
    const int abs_f = (w[1] >> 29) & 1u, neg_f = (w[1] >> 17) & 1u;
    const int sat = (w[0] >> 31) & 1u, bias = (w[0] >> 21) & 1u;
    unsigned sel = (w[2] >> 19) & 7u;
    uint32_t flags = 0;

    if (sel == 0)
        sel = sat ? 4u : (w[0] >> 22) & 3u;
    for (unsigned k = 0; k < 4; k++) {
        uint32_t bits = c[(swz >> (2 * k)) & 3u];
        float v, lo, hi;

        if (abs_f)
            bits &= 0x7fffffffu;
        v = as_float(bits);
        if (neg_f)
            v = v * -1.0f + 0.0f;
        clamp_range(sel, k, &lo, &hi);
        v = v > lo ? v : lo;
        v = v > hi ? hi : v;
        if (sat) {
            if (v < 0.0f) v = 0.0f;
            if (v > 1.0f) v = 1.0f;
        }
        if (bias)
            v = (v - 0.5f) * 2.0f;
        flags |= (0.0f > v ? CC_LT : v == 0.0f ? CC_EQ : v > 0.0f ? CC_GT : 0u) << (8 * k);
    }
    return flags;
}

/* Does the IF condition (mask 1 = LT, 2 = EQ, 4 = GT) hold for nibble n?
 * Returns 0 false, 1 true, 2 unknown. */
static int if_condition(unsigned mask, uint32_t n)
{
    if (mask == 0) return 0;
    if (mask == 7) return 1;
    if (n & CC_UNKNOWN) return 2;
    switch (mask) {
    case 1: return (n & CC_LT) != 0;
    case 2: return (n & CC_EQ) != 0;
    case 4: return (n & CC_GT) != 0;
    case 3: return (n & (CC_LT | CC_EQ)) != 0;
    case 6: return (n & (CC_EQ | CC_GT)) != 0;
    default: return (n & (CC_LT | CC_GT)) != 0 && !(n & CC_EQ);   /* 5: LT|GT */
    }
}

/* Write an instruction index into bits 2..18 of word `word` of the output
 * instruction at index at (memory form: swap, insert, swap back). */
static void patch_index(uint8_t *out, unsigned at, unsigned word, unsigned index)
{
    uint8_t *p = out + 16u * at + 4u * word;
    uint32_t w = nat(rd32(p));

    w = (w & ~0x7fffcu) | ((index << 2) & 0x7fffcu);
    wr32(p, nat(w));
}

/* The FENCB left in place of a dropped IF (natural order). */
static const uint32_t fence_nat[4] = { 0x7e001e7eu, 0x1c9dc800u, 0x0001c800u, 0x0001c800u };

enum { K_FALSE, K_TRUE, K_KEPT };

struct construct {
    uint32_t out_at;    /* output index of the kept instruction */
    uint16_t else_at;   /* IF: else target; LOOP/REP: its own index */
    uint16_t end_at;
    int kind;
};

int32_t cellGcmCgStripBranchesFromFragmentUCode(const void *ucode, uint32_t size,
                                                void *pOutUCode, uint32_t *pOutUCodeSize)
{
    const uint8_t *in = (const uint8_t *)ucode;
    uint8_t *out = (uint8_t *)pOutUCode;
    const uintptr_t addr = (uintptr_t)ucode;
    struct construct stack[MAX_DEPTH];
    unsigned depth = 0, i = 0, n = 0, prev_op = ~0u, count;
    uint32_t cc = CC_ALL_UNKNOWN;

    if (!ucode || size == 0 || !pOutUCode)
        return (int32_t)ERR_INVALID_VALUE;
    if ((addr & 15u) || ((uintptr_t)pOutUCode & 15u))
        return (int32_t)ERR_INVALID_ALIGNMENT;
    if (addr >= 0xc0000000u && addr <= 0xcfffffffu)
        return (int32_t)ERR_INVALID_VALUE;
    count = size / 16u;
    if (count == 0) {
        if (pOutUCodeSize)
            *pOutUCodeSize = size;
        return (int32_t)ERR_INVALID_VALUE;
    }

    while (i < count) {
        uint32_t w[4];
        unsigned op;
        int cls, end;

        /* Close the constructs whose else or end point is reached. */
        while (depth > 0) {
            struct construct *e = &stack[depth - 1];

            if (e->else_at == i) {
                if (e->kind == K_TRUE) {
                    i = e->end_at;      /* skip the else part */
                    --depth;
                    continue;
                }
                if (e->kind == K_KEPT)
                    patch_index(out, e->out_at, 2, n);
            }
            if (e->end_at == i) {
                if (e->kind == K_KEPT)
                    patch_index(out, e->out_at, 3, n);
                --depth;
                continue;
            }
            break;
        }
        if (i >= count)
            break;

        load(w, in + 16u * i);
        op = opcode(w);
        end = w[0] & 1u;
        if (op > OP_LAST || (cls = op_class(op)) == C_CALL)
            goto fail;

        if (cls == C_IF) {
            const uint32_t cond = w[1];
            const unsigned reg = (cond >> 30) & 1u, comp = (cond >> 21) & 3u;
            const unsigned else_at = (w[2] >> 2) & 0x1ffffu, end_at = (w[3] >> 2) & 0x1ffffu;
            const int c = if_condition((cond >> 18) & 7u, (cc >> (8 * comp + 4 * reg)) & 0xfu);
            struct construct *e;

            if (depth == MAX_DEPTH)
                goto fail;
            e = &stack[depth++];
            e->out_at = n;
            e->else_at = (uint16_t)else_at;
            e->end_at = (uint16_t)end_at;
            e->kind = c == 2 ? K_KEPT : c ? K_TRUE : K_FALSE;
            if (e->kind == K_KEPT) {
                memcpy(out + 16u * n++, in + 16u * i, 16);
                prev_op = op;
                i++;
            } else {
                /* The instruction that follows the dropped IF in the output. */
                const unsigned next = e->kind == K_TRUE ? i + 1 : (uint16_t)else_at;
                int next_fence = 0;

                if (next < count) {
                    uint32_t nw[4];
                    load(nw, in + 16u * next);
                    next_fence = opcode(nw) == OP_FENCB;
                }
                if (!((n > 0 && (prev_op == OP_FENCT || prev_op == OP_FENCB)) || next_fence)) {
                    for (int k = 0; k < 4; k++)
                        wr32(out + 16u * n + 4u * k, nat(fence_nat[k]));
                    n++;
                    prev_op = OP_FENCB;
                }
                i = next;
            }
        } else if (cls == C_LOOP) {
            struct construct *e;

            if (depth == MAX_DEPTH)
                goto fail;
            e = &stack[depth++];
            e->out_at = n;
            e->else_at = (uint16_t)i;
            e->end_at = (uint16_t)((w[3] >> 2) & 0x1ffffu);
            e->kind = K_KEPT;
            memcpy(out + 16u * n++, in + 16u * i, 16);
            prev_op = op;
            i++;
        } else {
            memcpy(out + 16u * n++, in + 16u * i, 16);
            prev_op = op;
            if (cls == C_ALU) {
                const int has_const = (w[1] & 3u) == 2 || (w[2] & 3u) == 2 || (w[3] & 3u) == 2;

                if ((w[0] >> 8) & 1u) {             /* sets the condition codes */
                    const unsigned reg = (w[1] >> 31) & 1u, mask = (w[0] >> 9) & 0xfu;
                    uint32_t value = 0x88888888u, sel = 0;

                    if (op == OP_MOV && (w[1] & 3u) == 2 && i + 1 < count) {
                        uint32_t c[4];
                        load(c, in + 16u * (i + 1));
                        value = fold_mov(w, c);
                    }
                    for (unsigned k = 0; k < 4; k++)
                        if (mask & (1u << k))
                            sel |= 0xfu << (8 * k);
                    sel <<= 4 * reg;
                    if (value != 0x88888888u)
                        value <<= 4 * reg;
                    cc = (cc & ~sel) | (value & sel);
                }
                if (has_const && i + 1 < count) {
                    memcpy(out + 16u * n++, in + 16u * (i + 1), 16);
                    i++;
                }
            }
            i++;
        }
        if (end)
            break;
    }

    if (pOutUCodeSize)
        *pOutUCodeSize = 16u * n;
    return CELL_OK;

fail:
    if (pOutUCodeSize)
        *pOutUCodeSize = size;
    return (int32_t)ERR_FAILURE;
}
