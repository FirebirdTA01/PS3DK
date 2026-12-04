/* gcm-spu-words (SPU side).
 *
 * argument 1: the effective address of the PPU's gsw_result block.
 *
 * For each case: set up a context over a 128-byte aligned local-store
 * buffer filled with the canary, run the case, and record the words used
 * and whether the canary past them survived.  Then run the callback /
 * refusal matrix (gsw_matrix below) through one native writer
 * (cellGcmSetClearColor, ps3tc_gcm_reserve) and one legacy emitter
 * (cellGcmSetJumpCommand, RSX_CONTEXT_CURRENT_BEGIN).  The result block is
 * put to the PPU in 16 KiB pieces, the tag is waited for, and only then does
 * the SPU exit (the PPU reads it after the thread group joins).
 *
 * Built with -DGSW_MUTANT the SPU changes one word of case 0 before the put,
 * so the PPU comparison must fail (the mutant self).
 */
#include <stdint.h>
#include <cell/gcm_spu.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "../cases.h"
#include "../result.h"

static uint32_t buf[GSW_BUF_WORDS] __attribute__((aligned(128)));
static uint32_t buf2[64] __attribute__((aligned(128)));
static gsw_result res __attribute__((aligned(128)));

static void fill(uint32_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i)
        p[i] = GSW_CANARY;
}

static int canary_ok(const uint32_t *p, uint32_t from, uint32_t n)
{
    for (uint32_t i = from; i < n; ++i)
        if (p[i] != GSW_CANARY)
            return 0;
    return 1;
}

/* ---- callback / refusal matrix ---------------------------------------- */

static uint32_t cb_calls;
static int32_t cb_refuse(CellGcmContextData *c, uint32_t n) { (void)c; (void)n; ++cb_calls; return 1; }
static int32_t cb_noroom(CellGcmContextData *c, uint32_t n) { (void)c; (void)n; ++cb_calls; return 0; }
static int32_t cb_move(CellGcmContextData *c, uint32_t n)
{
    (void)n;
    ++cb_calls;
    c->begin = buf2;
    c->current = buf2;
    c->end = buf2 + 63;
    return 0;
}

/* one writer: 0 = cellGcmSetClearColor (2 words), 1 = cellGcmSetJumpCommand (1 word) */
static uint32_t writer_words(int w) { return w == 0 ? 2u : 1u; }
static void write_one(CellGcmContextData *c, int w)
{
    if (w == 0)
        cellGcmSetClearColor(c, 0x11223344u);
    else
        cellGcmSetJumpCommand(c, 0x00001000u);
}

/* A valid context whose room (end - current) is exactly `room` words, also
 * for room 0: set up PRE more words of room (end = addr + size - 4, so
 * size = (room + PRE + 1) * 4 bytes) and step current past them.  BASE is
 * where the writer's words go. */
#define PRE 2u
#define BASE (buf + PRE)
static void setup_room(CellGcmContextData *c, uint32_t room, CellGcmContextCallback cb)
{
    fill(buf, 64);
    cellGcmSetupContextData(c, buf, (room + PRE + 1u) * 4u, cb);
    c->current += PRE;
}

/* Each case checks what was written, where current/end are, how often the
 * callback ran, and the canaries; returns 1 when all hold. */
static int m_case(int w, int kind)
{
    CellGcmContextData c;
    const uint32_t n = writer_words(w);
    cb_calls = 0;
    fill(buf2, 64);
    switch (kind) {
    case 0: /* exact fit, NULL callback: written */
        setup_room(&c, n, 0);
        write_one(&c, w);
        return c.current == BASE + n && BASE[0] != GSW_CANARY && canary_ok(buf, 0, PRE) &&
               canary_ok(buf, PRE + n, 64);
    case 1: /* one short, NULL callback: refused */
        setup_room(&c, n - 1u, 0);
        write_one(&c, w);
        return c.current == BASE && canary_ok(buf, 0, 64);
    case 2: /* one short, refusing callback: refused, called once */
        setup_room(&c, n - 1u, cb_refuse);
        write_one(&c, w);
        return c.current == BASE && cb_calls == 1 && canary_ok(buf, 0, 64);
    case 3: /* one short, relocating callback: written to the new buffer */
        setup_room(&c, n - 1u, cb_move);
        write_one(&c, w);
        return cb_calls == 1 && c.begin == buf2 && c.current == buf2 + n && buf2[0] != GSW_CANARY &&
               canary_ok(buf2, n, 64) && canary_ok(buf, 0, 64);
    case 4: /* one short, callback returns 0 without room: refused */
        setup_room(&c, n - 1u, cb_noroom);
        write_one(&c, w);
        return c.current == BASE && cb_calls == 1 && canary_ok(buf, 0, 64);
    case 5: /* invalid (NULL) setup, NULL callback: empty context, refused */
        fill(buf, 64);
        cellGcmSetupContextData(&c, 0, 64, 0);
        write_one(&c, w);
        return c.begin == 0 && c.current == 0 && c.end == 0 && canary_ok(buf, 0, 64);
    case 6: /* invalid setup, relocating callback: written to the new buffer */
        fill(buf, 64);
        cellGcmSetupContextData(&c, 0, 64, cb_move);
        write_one(&c, w);
        return cb_calls == 1 && c.current == buf2 + n && buf2[0] != GSW_CANARY && canary_ok(buf2, n, 64);
    case 7: /* misaligned, too small and past-LS inputs: each an empty context */
    {
        int ok = 1;
        CellGcmContextData d;
        cellGcmSetupContextData(&d, (const uint32_t *)((uintptr_t)buf + 2u), 64, 0);
        ok &= d.begin == 0 && d.current == 0 && d.end == 0;
        cellGcmSetupContextData(&d, buf, 7, 0);                         /* 4 after rounding */
        ok &= d.begin == 0 && d.current == 0 && d.end == 0;
        cellGcmSetupContextData(&d, (const uint32_t *)0x3fff0u, 64, 0); /* runs past 256 KiB */
        ok &= d.begin == 0 && d.current == 0 && d.end == 0;
        cellGcmSetupContextData(&d, (const uint32_t *)0x40000u, 8, 0);  /* starts past LS */
        ok &= d.begin == 0 && d.current == 0 && d.end == 0;
        cellGcmSetupContextData(&d, buf, 8, 0);                         /* minimum: valid */
        ok &= d.begin == buf && d.current == buf && d.end == buf + 1;
        return ok;
    }
    }
    return 0;
}

int main(uint64_t result_ea)
{
    for (int k = 0; k < GSW_NCASES; ++k) {
        CellGcmContextData c;
        fill(buf, GSW_BUF_WORDS);
        cellGcmSetupContextData(&c, buf, sizeof(buf), 0);
        gsw_run_case(k, &c);
        uint32_t used = (uint32_t)(c.current - c.begin);
        res.c[k].count = used;
        res.c[k].canary_ok = (c.begin == buf && used <= GSW_MAX_WORDS) ? (uint32_t)canary_ok(buf, used, GSW_BUF_WORDS) : 0u;
        for (uint32_t i = 0; i < GSW_MAX_WORDS; ++i)
            res.c[k].words[i] = i < used ? buf[i] : 0u;
    }
#ifdef GSW_MUTANT
    res.c[0].words[1] ^= 0x00000100u;
#endif
    res.matrix_fail = 0;
    for (int w = 0; w < 2; ++w)
        for (int kind = 0; kind < GSW_MATRIX_KINDS; ++kind)
            if (!m_case(w, kind))
                res.matrix_fail |= 1u << (w * 16 + kind);
    res.done = GSW_DONE_MAGIC;

    const uint32_t tag = 3;
    uint8_t *src = (uint8_t *)&res;
    for (uint32_t off = 0; off < sizeof(res); off += 16384u) {
        uint32_t len = sizeof(res) - off < 16384u ? sizeof(res) - off : 16384u;
        mfc_put(src + off, result_ea + off, len, tag, 0, 0);
    }
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
    sys_spu_thread_exit(0);
    return 0;
}
