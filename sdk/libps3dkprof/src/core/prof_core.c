/* ps3dk-prof portable core: init and the sink setters, thread registration and retirement, zones, frames, the STOP
 * batch and descriptor registration.  The drainer, the sink and sealing are in prof_drain.c.
 *
 * References: "5.1" etc. are sections of docs/design/ps3dk-prof-format.md; "r2 3.2" is STAGE3-PLAN-r2; "E2" and "F1"
 * are its errata 1 and 2; "BC" is the boundary correction (format 5.1, "Counter ceiling (fail-closed)").
 * CODE-REVIEW.md maps every rule to the code. */
#include "prof_internal.h"
#include "../../../include/ps3dk/prof_rolling.h"
#if defined(P_ROLLING_RUNTIME) && defined(PS3DK_PROF_ROLLING_PUBLIC)
#include "../rolling/roll_public.h"
#endif
#include "prof_frame_hook.h"
#ifdef PS3DK_PROF_WITH_AUTO
#include "../auto_rsx/auto_internal.h"
#include "../fifo/fifo_account_runtime.h"
#endif
#ifdef PS3DK_PROF_WITH_WAITS
#include "../waits/wait_internal.h"
#endif
#ifdef PS3DK_PROF_WITH_FUNC
#include "../func/func_internal.h"
#endif
#ifdef PS3DK_PROF_WITH_COUNTERS
#include "../counters/counter_internal.h"
#endif
#ifdef PS3DK_PROF_WITH_SPU
#include "psp_ppu.h"
#include "prof_spu.h"
#include "gpu_internal.h"
#endif

#ifdef PS3DK_PROF_TEST_HOOKS
#include "../rolling/roll_runtime_test.h"
#endif
#include <stdio.h>
#include <string.h>

/* C11 <stdlib.h>; declared here so a pre-C11 -std still links the handler (newlib and glibc both provide it). */
int at_quick_exit(void (*func)(void));

prof *g_prof;
uint32_t g_gate;
_Thread_local tls_state g_tls;

/* The single capture's state.  Never freed once the gate is READY (7, storage lifetime). */
static prof g_storage;

/* The sink chosen by the setters (E3): written only while the gate is CONFIGURING, read only while INITIALIZING. */
static struct {
    int kind;                   /* 0 default directory, 1 a set directory, 2 callbacks */
    char dir[256];
    ps3dk_prof_sink_callbacks cb;
    uint32_t retention_keep;
#ifdef P_ROLLING_RUNTIME
    p_roll_options rolling;
    p_roll_selection rolling_selection;
#endif
#ifdef PS3DK_PROF_WITH_ARCS
    struct ps3dk_prof_arc_options arcs;
#endif
} g_pending;

#ifdef PS3DK_PROF_TEST_HOOKS
ps3dk_prof_test_hooks_t ps3dk_prof_test_hooks;
uint64_t ps3dk_prof_test_stats[128];
#endif

/* The capture record: outside g_storage, so a failed init (which clears g_storage) never touches it.  Filled once by
 * the successful init, then published by a release store of g_capture_state; immutable afterwards, never freed. */
static ps3dk_prof_capture_record g_capture;
/* Published by g_capture_state with the immutable capture record. Kept out of
 * the public record ABI; legacy live offsets are valid only for append files. */
static uint32_t g_capture_rolling;
static uint32_t g_capture_state;   /* 0 none, 1 FILE sink (record valid), 2 callback sink */

/* ---- primitives --------------------------------------------------------------------------------------------------- */

void p_le16(uint8_t *d, uint16_t v)
{
    d[0] = (uint8_t)v;
    d[1] = (uint8_t)(v >> 8);
}

void p_le32(uint8_t *d, uint32_t v)
{
    d[0] = (uint8_t)v;
    d[1] = (uint8_t)(v >> 8);
    d[2] = (uint8_t)(v >> 16);
    d[3] = (uint8_t)(v >> 24);
}

void p_le64(uint8_t *d, uint64_t v)
{
    p_le32(d, (uint32_t)v);
    p_le32(d + 4, (uint32_t)(v >> 32));
}

uint64_t p_fnv(uint64_t h, const void *data, size_t n)
{
    const uint8_t *b = (const uint8_t *)data;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= b[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static uint32_t crc_table[256];

/* Called only by init (gate INITIALIZING), before anything that reads the table can run. */
void p_crc32_init(void)
{
    uint32_t i, j, c;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        crc_table[i] = c;
    }
}

uint32_t p_crc32(const void *data, size_t n)
{
    const uint8_t *b = (const uint8_t *)data;
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    for (i = 0; i < n; i++)
        c = crc_table[(c ^ b[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

#ifdef PS3DK_PROF_WITH_ARCS
/* Extend a finalized IEEE CRC (empty prefix = 0), sharing the existing table. */
uint32_t ps3dk_prof__crc32_extend(uint32_t crc, const void *data, size_t n)
{
    const uint8_t *b = (const uint8_t *)data;
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i)
        c = crc_table[(c ^ b[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}
#endif

/* 5.5: the timebase read between compiler barriers. */
uint64_t p_tb(void)
{
    uint64_t t;
    __asm__ __volatile__("" ::: "memory");
    t = pal_tb();
    __asm__ __volatile__("" ::: "memory");
    return t;
}

uint64_t p_tb_freq(void) { return pal_tb_freq(); }

int p_mono_now(prof *p, uint64_t *us)
{
    (void)p;
    return pal_mono_now_us(us);
}

/* Every mutex call is checked (r2 2).  A failure is recorded; the capture then fails closed at sealing. */
int p_lock(prof *p, pal_mutex *m)
{
#ifdef PS3DK_PROF_TEST_HOOKS
    if (ps3dk_prof_test_hooks.p_lock_fail_at && ++ps3dk_prof_test_hooks.p_lock_ops == ps3dk_prof_test_hooks.p_lock_fail_at) {
        ST_RLX(&p->lock_failed, 1);
        return -1;
    }
#endif
    if (g_tls.qx) {
        /* the quick_exit drain never waits without a bound: another thread may hold the lock for good */
        unsigned i;
        for (i = 0; pal_mutex_trylock(m) != 0; i++) {
            if (i + 1 >= P_QX_TRIES) {
                ST_RLX(&p->lock_failed, 1);
                return -1;
            }
            pal_sleep_us(P_QX_SLEEP_US);
        }
        return 0;
    }
    if (pal_mutex_lock(m) != 0) {
        ST_RLX(&p->lock_failed, 1);
        return -1;
    }
    return 0;
}

void p_unlock(prof *p, pal_mutex *m)
{
    if (pal_mutex_unlock(m) != 0)
        ST_RLX(&p->lock_failed, 1);
#ifdef PS3DK_PROF_TEST_HOOKS
    if (ps3dk_prof_test_hooks.p_unlock_fail_at &&
        ++ps3dk_prof_test_hooks.p_unlock_ops == ps3dk_prof_test_hooks.p_unlock_fail_at)
        ST_RLX(&p->lock_failed, 1); /* the seam: really unlocked, then the error */
#endif
}

static prof *ready(void) { return LD_ACQ(&g_gate) == G_READY ? g_prof : NULL; }

/* Nonzero while this thread runs a libgcm_cmd cellGcm<X>Measure: the GCM writers it runs then write a private
 * counting context, not the application's commands, so every hook that asks p_ready() ignores them. */
static _Thread_local uint32_t g_measure_depth;

void ps3dk_prof__measure_enter(void) { ++g_measure_depth; }
void ps3dk_prof__measure_leave(void) { if (g_measure_depth) --g_measure_depth; }

int p_ready(void) { return g_measure_depth == 0 && ready() != NULL; }

/* ---- strings (1: u16-length UTF-8, no NUL, at most 512 bytes) ---------------------------------------------------- */

static size_t bounded_len(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n])
        n++;
    return n;
}

static int utf8_valid(const char *str, size_t n)
{
    const uint8_t *s = (const uint8_t *)str;
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        uint32_t cp, min;
        size_t len, j;
        if (c < 0x80) {
            i++;
            continue;
        }
        if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1Fu;
            min = 0x80;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0Fu;
            min = 0x800;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07u;
            min = 0x10000;
        } else {
            return 0;
        }
        if (n - i < len)
            return 0;
        for (j = 1; j < len; j++) {
            if ((s[i + j] & 0xC0) != 0x80)
                return 0;
            cp = (cp << 6) | (s[i + j] & 0x3Fu);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return 0;
        i += len;
    }
    return 1;
}

/* The length of s cut to at most max bytes, backed off to a UTF-8 character boundary. */
static size_t utf8_prefix(const char *s, size_t max)
{
    size_t n = bounded_len(s, max + 1);
    if (n <= max)
        return n;
    n = max;
    while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80)
        n--;
    return n;
}

/* A thread name: at most 63 bytes, every non-ASCII byte replaced, so the THREADS string is always valid. */
static void copy_name(char *dst, const char *src)
{
    size_t i = 0;
    if (src) {
        for (; i < 63 && src[i]; i++)
            dst[i] = ((uint8_t)src[i] < 0x80) ? src[i] : '?';
    }
    dst[i] = 0;
}

/* ---- counters (BC: exact, or fail closed) ------------------------------------------------------------------------ */

/* A counter or id ceiling was reached: the incarnation records nothing more (SEQ_LIMIT, limit_flags bit0). */
static void exhaust(cblock *cb)
{
    cb->limit = 1;
    cb->exhausted = 1;
}

/* refused_count += k, never past 2^63.  An increment that does not fit is NOT applied; SEQ_LIMIT records the loss. */
static void count_refused(cblock *cb, uint64_t k)
{
    if (cb->refused > P_CEIL - k) {
        exhaust(cb);
        return;
    }
    cb->refused += k;
}

/* ---- ring publication (5.1, r2 7) --------------------------------------------------------------------------------- */

static uint8_t *rslot(ring *rg, uint64_t idx) { return rg->slots + (size_t)(idx & rg->mask) * P_REC; }

static void put_rec(uint8_t *d, uint8_t kind, uint8_t depth, uint16_t flags, uint32_t a, uint64_t seq, uint64_t b,
                    uint64_t c)
{
    d[0] = kind;
    d[1] = depth;
    p_le16(d + 2, flags);
    p_le32(d + 4, a);
    p_le64(d + 8, seq);
    p_le64(d + 16, b);
    p_le64(d + 24, c);
}

/* 5.1 admission of an n-slot event: 1 = it may take sequences; 0 = REFUSED, nothing assigned.  An event that would
 * need sequence 2^63 is refused WHOLE and sets SEQ_LIMIT. */
static int seq_admit(cblock *cb, uint32_t n)
{
    if (cb->limit)
        return 0;
    if (cb->next_seq > P_CEIL - n) {
        cb->limit = 1;
        return 0;
    }
    return 1;
}

static uint64_t seq_assign(cblock *cb, uint32_t n)
{
    uint64_t first = cb->next_seq;
    cb->next_seq += n;
    STEP(PS3DK_PROF_TEST_STEP_ASSIGN, n);
    return first;
}

/* Reserve one publication for n ASSIGNED slots [first, first + n - 1], plus the pending GAP if there is one.  The whole
 * publication's space is checked before any slot is written.  Returns 1 with *ws = the publication's first slot and
 * *we = its first event slot (the GAP, if any, is already written at *ws); returns 0 if the event was DROPPED. */
static int reserve(cblock *cb, ring *rg, uint32_t n, uint64_t first, uint64_t *ws, uint64_t *we)
{
    uint64_t w = LD_RLX(&rg->write_idx);   /* only this producer stores it */
    uint64_t r = LD_ACQ(&rg->read_idx);
    uint32_t need = n + (cb->pend ? 1u : 0u);
    if ((uint64_t)rg->cap - (w - r) < need) {
        if (!cb->pend) {
            cb->pend = 1;
            cb->pend_first = first;
        }
        cb->pend_last = first + n - 1;
        cb->dropped += n;
        STEP(PS3DK_PROF_TEST_STEP_DROP, n);
        return 0;
    }
    *ws = w;
    if (cb->pend) {
        put_rec(rslot(rg, w), K_GAP, 0, 0, 0, cb->pend_first, cb->pend_first, cb->pend_last);
        cb->pend = 0;
        w++;
    }
    *we = w;
    return 1;
}

/* Mark the publication [ws, wend) and publish it with ONE release store of write_idx. */
static void commit(ring *rg, uint64_t ws, uint64_t wend)
{
    uint32_t n = (uint32_t)(wend - ws), i;
    rg->pub_len[ws & rg->mask] = (uint16_t)n;
    for (i = 1; i < n; i++)
        rg->pub_len[(ws + i) & rg->mask] = 0;
#ifdef PS3DK_PROF_TEST_HOOKS
    if (ps3dk_prof_test_hooks.corrupt_next_pub_len) {
        ps3dk_prof_test_hooks.corrupt_next_pub_len = 0;
        rg->pub_len[ws & rg->mask] = (uint16_t)(P_MAX_PUB + 1);
    }
#endif
    HOOK(after_reserve_before_publish);
    STEP(PS3DK_PROF_TEST_STEP_PUBLISH, n);
    ST_REL(&rg->write_idx, wend);
}

/* One 1-slot logical event (END, REGERR): 1 = assigned (published or dropped); 0 = REFUSED and counted. */
static int emit1(cblock *cb, ring *rg, uint8_t kind, uint8_t depth, uint16_t flags, uint32_t a, uint64_t b, uint64_t c)
{
    uint64_t seq, ws, we;
    if (!seq_admit(cb, 1)) {
        count_refused(cb, 1);
        return 0;
    }
    seq = seq_assign(cb, 1);
    if (reserve(cb, rg, 1, seq, &ws, &we)) {
        put_rec(rslot(rg, we), kind, depth, flags, a, seq, b, c);
        commit(rg, ws, we + 1);
    }
    return 1;
}

/* ---- descriptor registration (5.3, Q5) ---------------------------------------------------------------------------- */

/* 5.3: increment regerr_count unconditionally, then try a REGERR event.  BC: at the ceiling the increment is not
 * applied, the incarnation fails closed, and no REGERR is attempted (a REGERR never outnumbers its counter). */
static void regerr(cblock *cb, ring *rg, uint32_t code, const char *name, size_t nl, const char *tag, size_t tl,
                   uint64_t id)
{
    uint64_t key;
    if (cb->regerr >= P_CEIL) {
        exhaust(cb);
        return;
    }
    cb->regerr++;
    key = p_fnv(P_FNV_BASIS, name, nl);
    key = p_fnv(key, "", 1);
    key = p_fnv(key, tag, tl);
    (void)emit1(cb, rg, K_REGERR, 0, 0, code, key, id);
}

/* The cold path: lock, RE-CHECK the call-site state, then register or fail.  Returns the new call-site state (index + 1
 * or a failure code), or 0 if the lock failed (nothing cached; the zone is refused). */
static uint32_t desc_register(prof *p, cblock *cb, ring *rg, ps3dk_prof_desc *d)
{
    const char *tag = d->logical_tag ? d->logical_tag : "";
    const char *file = d->file ? d->file : "";
    size_t nl = 0, tl, fl;
    uint32_t st, n, i, code = 0;
    uint64_t id = 0, cand, h;
    uint8_t le[4];
    desc_entry *e;

    if (p_lock(p, &p->desc_mutex) != 0)
        return 0;
    st = LD_RLX(&d->state);   /* stored only under desc_mutex */
    if (st != 0) {
        /* Registered (or failed) by another thread meanwhile: nothing measured, nothing to report. */
        p_unlock(p, &p->desc_mutex);
        return st;
    }
    tl = utf8_prefix(tag, P_STR_MAX);
    fl = utf8_prefix(file, P_STR_MAX);
    if (d->name)
        nl = utf8_prefix(d->name, P_STR_MAX);
    if (nl == 0 || (d->scope != 1 && d->scope != 2) || !utf8_valid(d->name, nl) || !utf8_valid(tag, tl) ||
        !utf8_valid(file, fl)) {
        st = DESC_FAILED_INVALID;   /* a descriptor the format cannot carry is refused, never written */
        goto out;
    }
    p_le32(le, d->line);
    h = p_fnv(p->fnv_build, file, fl);
    h = p_fnv(h, "", 1);
    h = p_fnv(h, le, 4);
    id = p_fnv(h, d->name, nl);
    cand = id;
#ifdef PS3DK_PROF_TEST_HOOKS
    /* SYNTHETIC branch coverage only: a test may replace the candidate id of this comparison (never the stored id). */
    if (ps3dk_prof_test_hooks.candidate_desc_id)
        cand = ps3dk_prof_test_hooks.candidate_desc_id(d->name, d->line, id);
#endif
    n = LD_RLX(&p->desc_count);   /* stored only under desc_mutex */
    for (i = 0; i < n; i++) {
        e = &p->descs[i];
        if (e->id != cand)
            continue;
        if (e->line == d->line && e->name_len == nl && e->file_len == fl && memcmp(e->name, d->name, nl) == 0 &&
            memcmp(e->file, file, fl) == 0) {
            st = i + 1;   /* the same (file, line, name) from another static: one descriptor */
            goto out;
        }
        code = 2;
        st = DESC_FAILED_COLLISION;
        goto out;
    }
    if (n >= p->cfg.max_descriptors) {
        code = 1;
        st = DESC_FAILED_TABLE_FULL;
        goto out;
    }
    e = &p->descs[n];
    e->name = d->name;
    e->tag = tag;
    e->file = file;
    e->name_len = (uint32_t)nl;
    e->tag_len = (uint32_t)tl;
    e->file_len = (uint32_t)fl;
    e->line = d->line;
    e->scope = d->scope;
    e->id = id;
    HOOK(between_desc_entry_and_publish);
    ST_REL(&p->desc_count, n + 1);   /* the complete entry, then the count */
    st = n + 1;
out:
    ST_REL(&d->state, st);           /* then the call site */
    p_unlock(p, &p->desc_mutex);
    if (code && cb)
        regerr(cb, rg, code, d->name, nl, tag, tl, id);   /* outside the mutex; c = the id it would have had */
    return st;
}

/* 1 = *idx is a published descriptor index; 0 = the zone is REFUSED (the caller counts it). */
static int desc_index(prof *p, cblock *cb, ring *rg, ps3dk_prof_desc *d, uint32_t *idx)
{
    uint32_t st = LD_ACQ(&d->state);
    if (st == 0)
        st = desc_register(p, cb, rg, d);
    if (st == 0 || st > p->cfg.max_descriptors)
        return 0;
    *idx = st - 1;
    return 1;
}

/* ---- threads (5.4, 7, r2 3.1, E1) --------------------------------------------------------------------------------- */

static int thread_begin_impl(prof *p, const char *name)
{
    tls_state *t = &g_tls;
    slot *s = NULL;
    uint32_t i, inc;
    uint64_t os_id;

    if (t->slot1 && !t->acked && !t->retired)
        return PS3DK_PROF_EALREADY;
    if (t->acked)
        return PS3DK_PROF_ESTOPPED;   /* an ack implies the latch */
    if (p_lock(p, &p->thread_mutex) != 0)
        return PS3DK_PROF_ETHREAD;
    if (LD_ACQ(&p->stop_latch)) {     /* 5.4: the incarnation set is fixed at the latch */
        p_unlock(p, &p->thread_mutex);
        return PS3DK_PROF_ESTOPPED;
    }
    for (i = 0; i < p->nslots; i++) {
        if (p->slots[i].state == SLOT_FREE) {
            s = &p->slots[i];
            break;
        }
    }
    if (!s || p->next_incarnation == 0) {
        /* The informational counter's scope: capacity and incarnation-id exhaustion (EFULL) only.  Other refused
         * registrations (ETHREAD below, ESTOPPED) and zones that are simply never registered are not counted. */
        __atomic_fetch_add(&p->unregistered_refusals, 1, __ATOMIC_RELAXED);
        p_unlock(p, &p->thread_mutex);
        return PS3DK_PROF_EFULL;
    }
    /* R3 (review 2026-10-22): the OS thread id is read BEFORE anything changes.  A failed read refuses the registration
     * with ETHREAD while the slot is still FREE and the incarnation counter, the slot generation and the TLS state are
     * untouched, so there is nothing to roll back and no placeholder id is ever recorded.  It is not counted in
     * unregistered_refusals (review 03:21).  auto_register goes through here too: the zone or frame is then INERT. */
    if (pal_os_thread_id(&os_id) != 0) {
#ifdef PS3DK_PROF_WITH_ARCS
        /* Frozen v1 excludes ETHREAD from unregistered_refusals. An arc-enabled
         * capture instead uses the existing terminal PAL-failure channel, under
         * the same mutex as STOP. No new counter or silently missing producer. */
        if (p->arc_options.max_arcs_per_thread)
            ST_RLX(&p->lock_failed, 1);
#endif
        p_unlock(p, &p->thread_mutex);
        return PS3DK_PROF_ETHREAD;
    }
    inc = p->next_incarnation;
    p->next_incarnation = (inc == UINT32_MAX) ? 0 : inc + 1;   /* 0: ids exhausted, later registrations refused */
#ifdef PS3DK_PROF_TEST_HOOKS
    if (ps3dk_prof_test_hooks.slot_generation_seed_set && i == ps3dk_prof_test_hooks.slot_generation_seed_slot) {
        s->generation = ps3dk_prof_test_hooks.slot_generation_seed; /* the near-wrap tests: the ++ below follows */
        ps3dk_prof_test_hooks.slot_generation_seed_set = 0;
    }
#endif
    s->generation++;
    s->incarnation = inc;
    s->os_id = os_id;
    copy_name(s->name, name);
    /* Reset in FREE state, under the mutex, before the LIVE publication (r2 3.1).  The drainer's last access to the
     * previous incarnation happened before it freed the slot under this mutex. */
    memset(s->cb, 0, sizeof *s->cb);
    s->cb->next_span_id = 1;
    s->cb->next_refused_id = 1;
    ST_RLX(&s->rg->write_idx, 0);
    ST_RLX(&s->rg->read_idx, 0);
#ifdef PS3DK_PROF_WITH_ARCS
    if (p->arc_options.max_arcs_per_thread) {
        /* Only FREE storage is reset; the previous incarnation was accepted by
         * the sole drainer before it released this slot under thread_mutex. */
        memset(&s->arcs, 0, sizeof s->arcs);
        (void)ps3dk_prof__arcs_init(&s->arcs, s->arc_rows, p->arc_options.max_arcs_per_thread,
                                  s->arc_index, p->arc_index_capacity);
    }
#endif
#ifdef PS3DK_PROF_WITH_WAITS
    p_wait_enroll(p,inc,s->generation);
#endif
#ifdef PS3DK_PROF_WITH_FUNC
    p_func_enroll(p, i, inc);
#endif
    s->state = SLOT_LIVE;
    p_unlock(p, &p->thread_mutex);

    t->slot1 = i + 1;
    t->generation = s->generation;
    t->incarnation = inc;
    t->acked = 0;
    t->retired = 0;
    t->depth = 0;
    t->refused_top = 0;
    return PS3DK_PROF_OK;
}

int ps3dk_prof_thread_begin(const char *name)
{
    prof *p = ready();
    if (!p)
        return PS3DK_PROF_ENOTINIT;
    return thread_begin_impl(p, name);
}

/* Q10: opt-in, and never for a thread whose TLS is acked or retired. */
static int auto_register(prof *p)
{
    tls_state *t = &g_tls;
    if (!p->cfg.auto_register || t->acked || t->retired)
        return -1;
    return thread_begin_impl(p, "auto") == PS3DK_PROF_OK ? 0 : -1;
}
#ifdef PS3DK_PROF_WITH_FUNC
int p_func_auto_register(prof *p) { return auto_register(p); }
#endif

#ifdef PS3DK_PROF_WITH_ARCS
int ps3dk_prof__record_arc(uint64_t caller, uint64_t callee, uint32_t flags)
{
    prof *p = ready();
    tls_state *t = &g_tls;
    slot *s;
    int rc;
    if (!p || !p->arc_options.max_arcs_per_thread)
        return PS3DK_PROF_ENOTINIT;
    if (t->in_drain)
        return PS3DK_PROF_EBUSY;
    /* Terminal TLS is checked BEFORE any access to potentially reused storage. */
    if (t->acked || t->retired)
        return PS3DK_PROF_ESTOPPED;
    if (LD_RLX(&p->lock_failed))
        return PS3DK_PROF_ESINKFAIL;
    if (!t->slot1) {
        if (!p->cfg.auto_register)
            return PS3DK_PROF_ETHREAD;
        rc = thread_begin_impl(p, "auto");
        if (rc != PS3DK_PROF_OK)
            return rc;
    }
    s = &p->slots[t->slot1 - 1];
    if (s->generation != t->generation || s->incarnation != t->incarnation)
        return PS3DK_PROF_ESTOPPED;
    if (LD_ACQ(&p->stop_latch)) {
        p_observe_stop(p); /* release ack remains the LAST producer write */
        return PS3DK_PROF_ESTOPPED;
    }
    return ps3dk_prof__arcs_record(&s->arcs, caller, callee, flags);
}
#endif

/* The STOP batch and the ack (5.1, 7).  The caller has checked: an incarnation, not acked, not retired, latch set. */
void p_observe_stop(prof *p)
{
    tls_state *t = &g_tls;
    slot *s = &p->slots[t->slot1 - 1];
    cblock *cb = s->cb;
    ring *rg = s->rg;
    uint32_t k = t->depth, i, d;
    uint64_t seq, ws, we, tb;

    cb->open_spans = k;   /* 1. the snapshot: the k spans the batch covers */
    if (k > 0) {
        if (cb->limit || cb->next_seq > P_CEIL - k) {
            /* Not admitted: refused WHOLE.  BC: refused_count += k only if it stays within 2^63. */
            STEP(PS3DK_PROF_TEST_STEP_REFUSE, k);
            if (cb->refused <= P_CEIL - k)
                cb->refused += k;
            else
                cb->exhausted = 1;
            cb->limit = 1;
        } else {
            /* Admitted WHOLE: all k sequences at once, then one publication of k (+ GAP) or all k dropped. */
            tb = p_tb();
            seq = seq_assign(cb, k);
            if (reserve(cb, rg, k, seq, &ws, &we)) {
                for (i = 0; i < k; i++) {
                    d = k - 1 - i;   /* innermost first */
                    put_rec(rslot(rg, we + i), K_END, (uint8_t)d, 1, t->stack[d].desc, seq + i, tb,
                            t->stack[d].span_id);
                }
                commit(rg, ws, we + k);
            }
        }
    }
    t->depth = 0;         /* 3. clear the stack */
    t->refused_top = 0;
#ifdef PS3DK_PROF_WITH_AUTO
    p_auto_owner_retire();
#endif
    t->acked = 1;         /* 4. the thread-local flag */
#ifdef PS3DK_PROF_WITH_WAITS
    p_wait_ack(p);
#endif
#ifdef PS3DK_PROF_WITH_FUNC
    p_func_stamp_final(p);
#endif
    HOOK(before_ack_store);
    ST_REL(&cb->ack_retire, (uint32_t)ST_ACKED);   /* 5. the LAST write */
}

void ps3dk_prof_thread_end(void)
{
    tls_state *t = &g_tls;
    prof *p;
    slot *s;
    cblock *cb;

    if (t->acked || t->retired || !t->slot1)
        return;   /* after the ack: refused silently, nothing changes */
    p = ready();
    if (!p)
        return;
    if (LD_ACQ(&p->stop_latch)) {
        p_observe_stop(p);   /* thread_end as the first call to observe STOP: it ends ACKED */
        return;
    }
    s = &p->slots[t->slot1 - 1];
    cb = s->cb;
    p_window_retire(p, t->incarnation);   /* a retiring frame thread hands an open window to the next one */
    HOOK(before_live_to_retiring);
    if (p_lock(p, &p->thread_mutex) == 0) {   /* allowed after the latch too (E1) */
        s->state = SLOT_RETIRING;
        p_unlock(p, &p->thread_mutex);
    }
    cb->open_spans = t->depth;   /* 1. the snapshot; no END is synthesised */
    t->depth = 0;                /* 3. clear the stack */
    t->refused_top = 0;
#ifdef PS3DK_PROF_WITH_AUTO
    p_auto_owner_retire();
#endif
    t->retired = 1;              /* 4. */
#ifdef PS3DK_PROF_WITH_WAITS
    p_wait_ack(p);
#endif
#ifdef PS3DK_PROF_WITH_FUNC
    p_func_stamp_final(p);
#endif
    HOOK(before_retire_store);
    ST_REL(&cb->ack_retire, (uint32_t)ST_RETIRED);   /* 5. the LAST write */
}

/* ---- zones (5.1, 5.2, r2 3.2, E2, F1) ----------------------------------------------------------------------------- */

#ifdef PS3DK_PROF_WITH_SPU
/* P3.3 R2: a GPU zone's descriptor through the calling thread's own registration path (auto-register as zone_begin
 * does); OK with the index and scope of a published descriptor; ETHREAD when the calling thread has no live
 * incarnation and cannot register one; EINVAL when the descriptor is refused */
int p_gpu_desc(prof *p, ps3dk_prof_desc *d, uint32_t *idx, uint32_t *scope)
{
    tls_state *t = &g_tls;
    slot *s;
    if (!d)
        return PS3DK_PROF_EINVAL;
    if (t->acked || t->retired || (!t->slot1 && auto_register(p) != 0))
        return PS3DK_PROF_ETHREAD;
    s = &p->slots[t->slot1 - 1];
    if (!desc_index(p, s->cb, s->rg, d, idx))
        return PS3DK_PROF_EINVAL;
    *scope = p->descs[*idx].scope; /* published before d->state (the acquire in desc_index) */
    return PS3DK_PROF_OK;
}
#endif

ps3dk_prof_zone ps3dk_prof_zone_begin(ps3dk_prof_desc *desc, ps3dk_prof_token token)
{
    ps3dk_prof_zone h;
    tls_state *t = &g_tls;
    prof *p;
    slot *s;
    cblock *cb;
    ring *rg;
    uint32_t depth, di;
    uint64_t top, id, seq, ws, we, tb;

    memset(&h, 0, sizeof h);   /* INERT */
    p = ready();
    if (!p || !desc || t->in_drain || t->acked || t->retired)
        return h;              /* terminal TLS touches nothing (E2 step 2); no self-instrumentation in a drain */
    if (!t->slot1 && auto_register(p) != 0)
        return h;
    if (LD_ACQ(&p->stop_latch)) {
        p_observe_stop(p);
        return h;
    }
    if (!p_window_gate(p))
        return h;              /* no zone outside a capture window (an INERT handle, END does nothing) */
    s = &p->slots[t->slot1 - 1];
    cb = s->cb;
    rg = s->rg;
    depth = t->depth;
    top = depth ? t->stack[depth - 1].span_id : 0;
    h.incarnation = t->incarnation;
    h.generation = t->generation;
    h.prev_refused_top = t->refused_top;
    h.span_top_at_begin = top;

    if (!desc_index(p, cb, rg, desc, &di))
        goto refused;          /* 5.3: a failed descriptor refuses every zone of its site */
    if (depth >= P_MAX_DEPTH)
        goto refused;          /* 5.2 */
    if (cb->next_span_id >= P_CEIL) {
        exhaust(cb);           /* BC; unreachable below the sequence limit (Q6: at most 2^62 span ids) */
        goto refused;
    }
    if (!seq_admit(cb, 2))
        goto refused;          /* 5.1: refused WHOLE at the boundary */
    id = cb->next_span_id++;   /* every non-refused BEGIN takes an id, dropped ones included (Q6) */
    tb = p_tb();
    seq = seq_assign(cb, 2);
    if (reserve(cb, rg, 2, seq, &ws, &we)) {
        put_rec(rslot(rg, we), K_BEGIN, (uint8_t)depth, 0, di, seq, tb, id);
        put_rec(rslot(rg, we + 1), K_BEGIN_PARENT, (uint8_t)depth, token.owner ? 1 : 0, token.owner, seq + 1, top,
                token.owner ? token.frame : 0);
        commit(rg, ws, we + 2);
    }
    t->stack[depth].span_id = id;   /* 5.1: a dropped BEGIN is still pushed */
    t->stack[depth].desc = di;
    t->depth = depth + 1;
    h.kind = ZK_PUSHED;
    h.id = id;
    return h;

refused:
    count_refused(cb, 1);
    if (cb->next_refused_id >= P_CEIL) {
        /* F1 + BC: a refused-begin id past 2^63 is never issued.  The incarnation fails closed and the handle is
         * INERT (it takes no part in the LIFO check).  Reachable only with refused_count at its ceiling. */
        exhaust(cb);
        memset(&h, 0, sizeof h);
        return h;
    }
    h.kind = ZK_REFUSED;
    h.id = cb->next_refused_id++;
    t->refused_top = h.id;
    return h;
}

void ps3dk_prof_zone_end(ps3dk_prof_zone *h)
{
    tls_state *t = &g_tls;
    prof *p;
    slot *s;
    cblock *cb;
    uint32_t kind, depth;
    uint64_t top;

    if (!h || (h->kind != ZK_PUSHED && h->kind != ZK_REFUSED))
        return;                /* 1. SPENT or INERT (or not a handle): no slot access, no counter */
    kind = h->kind;
    h->kind = ZK_SPENT;        /* every path below leaves the handle SPENT: one-shot per object */
    if (t->acked || t->retired)
        return;                /* 2. */
    p = ready();
    if (!p || !t->slot1)
        return;                /* 3. */
    if (LD_ACQ(&p->stop_latch)) {
        p_observe_stop(p);     /* 4. the batch covers this span; no END handling, no mismatch counting */
        return;
    }
    if (h->incarnation != t->incarnation || h->generation != t->generation)
        return;                /* 5. stale or foreign: no pop, no counter */
    s = &p->slots[t->slot1 - 1];
    cb = s->cb;
    depth = t->depth;
    top = depth ? t->stack[depth - 1].span_id : 0;
    if (kind == ZK_REFUSED) {
        if (t->refused_top == h->id && top == h->span_top_at_begin)
            t->refused_top = h->prev_refused_top;
        else
            count_refused(cb, 1);   /* F1: a nesting misuse of this incarnation */
        return;
    }
    if (depth && top == h->id && t->refused_top == h->prev_refused_top) {
        (void)emit1(cb, s->rg, K_END, (uint8_t)(depth - 1), 0, t->stack[depth - 1].desc, p_tb(), h->id);
        t->depth = depth - 1;  /* the stack follows the calls; a refused END still closes its span */
        return;
    }
    count_refused(cb, 1);      /* F1: misuse */
}

/* ---- frames (5.6) -------------------------------------------------------------------------------------------------- */

static void (*g_frame_hook)(void);   /* prof_frame_hook.h */
/* Weak: linked only with the live auto-start member (prof_frame_hook.h). */
extern __typeof__(ps3dk_prof__live_autostart_after_init) ps3dk_prof__live_autostart_after_init __attribute__((weak));
void ps3dk_prof__set_frame_hook(void (*fn)(void)) { __atomic_store_n(&g_frame_hook, fn, __ATOMIC_RELEASE); }

void ps3dk_prof_frame(void)
{
    tls_state *t = &g_tls;
    prof *p = ready();
    slot *s;
    cblock *cb;
    ring *rg;
    uint64_t fid, seq, ws, we, tb;

    if (!p || t->in_drain || t->acked || t->retired)
        return;
    if (!t->slot1 && auto_register(p) != 0)
        return;
    if (LD_ACQ(&p->stop_latch)) {
        p_observe_stop(p);
        return;
    }
    s = &p->slots[t->slot1 - 1];
    cb = s->cb;
    rg = s->rg;
    if (!seq_admit(cb, 1)) {
        count_refused(cb, 1);  /* a refused FRAME assigns no id and leaves current_frame unchanged */
        return;
    }
    if (cb->next_frame_id >= P_CEIL) {
        exhaust(cb);           /* BC; unreachable: a frame id is at most its own seq (4) */
        count_refused(cb, 1);
        return;
    }
    fid = cb->next_frame_id++;
    tb = p_tb();
    seq = seq_assign(cb, 1);
    if (reserve(cb, rg, 1, seq, &ws, &we)) {
        put_rec(rslot(rg, we), K_FRAME, 0, 0, 0, seq, tb, fid);
        commit(rg, ws, we + 1);
    }
    ST_REL(&cb->current_frame, fid + 1);   /* after the publish or the drop */
#ifdef PS3DK_PROF_WITH_AUTO
    uint64_t fifo_window_before = ps3dk_prof__fifo_owner_window();
#endif
    {
        void (*hook)(void) = __atomic_load_n(&g_frame_hook, __ATOMIC_ACQUIRE);
        if (hook)
            hook();   /* live capture triggers (prof_frame_hook.h): before this mark's window step */
    }
    p_window_frame(p, t->slot1, t->incarnation, fid);   /* a window opens or closes here, before AUTO sees it */
#ifdef PS3DK_PROF_WITH_AUTO
    ps3dk_prof__fifo_account_native_frame(fid,fifo_window_before,ps3dk_prof__fifo_owner_window());
    p_auto_frame(fid,tb);
#endif
}

ps3dk_prof_token ps3dk_prof_frame_token(void)
{
    ps3dk_prof_token tok;
    tls_state *t = &g_tls;
    prof *p = ready();
    uint64_t cf;

    memset(&tok, 0, sizeof tok);
    if (!p || t->in_drain || t->acked || t->retired || !t->slot1)
        return tok;
    if (LD_ACQ(&p->stop_latch)) {
        p_observe_stop(p);
        return tok;
    }
    cf = LD_ACQ(&p->slots[t->slot1 - 1].cb->current_frame);
    if (cf) {
        tok.owner = t->incarnation;
        tok.frame = cf - 1;
    }
    return tok;
}

/* ---- capture windows (file_flags bit 9) --------------------------------------------------------------------------- */

static void win_lock(prof *p)
{
    uint32_t z = 0;
    while (!__atomic_compare_exchange_n(&p->window_lock, &z, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        z = 0;
}
static void win_unlock(prof *p) { __atomic_store_n(&p->window_lock, 0u, __ATOMIC_RELEASE); }
#ifdef PS3DK_PROF_WITH_AUTO
/* Copy identity under its existing lock; release before touching GCM. Never
 * retain the lock across a reserve/callback/PUT or observer call. */
uint64_t ps3dk_prof__fifo_owner_window(void)
{
    prof *p = g_prof;
    uint64_t id = 0;
    if (!p || !g_tls.slot1) return 0;
    win_lock(p);
    if (p->window_open && p->win.owner_slot1 == g_tls.slot1 && p->win.owner_inc == g_tls.incarnation)
        id = p->win.id;
    win_unlock(p);
    return id;
}
#endif
static void w_le16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void w_le32(uint8_t *b, uint32_t v) { for (unsigned i = 0; i < 4; i++) b[i] = (uint8_t)(v >> (8 * i)); }
static void w_le64(uint8_t *b, uint64_t v) { for (unsigned i = 0; i < 8; i++) b[i] = (uint8_t)(v >> (8 * i)); }
/* Under window_lock: queue one record for the drainer.  Admission reserved room for it (win.reserved), so the
 * full-queue branch is unreachable; it only counts, and never leaves an END without its BEGIN (both are reserved
 * together). */
static void win_push(prof *p, uint32_t type, uint32_t desc, const uint8_t b[32])
{
    uint32_t w = p->winq_w, r = LD_ACQ(&p->winq_r);
    p_winrec *e;
    if (p->win.reserved)
        p->win.reserved--;
    if (w - r >= P_WINQ) {
        p->win.dropped++;
        return;
    }
    e = &p->winq[w % P_WINQ];
    e->type = type;
    e->desc = desc;
    memcpy(e->b, b, 32);
    ST_REL(&p->winq_w, w + 1u);
}
static void win_begin_record(prof *p)
{
    uint8_t b[32] = {0};
    w_le16(b, 1);
    w_le32(b + 4, p->win.id);
    w_le32(b + 8, p->win.desc);
    w_le64(b + 12, p->win.first);
    b[20] = 1; /* source APP */
    b[21] = (uint8_t)(p->win.kind == PS3DK_PROF_WINDOW_WHOLE ? PS3DK_PROF_WINDOW_MANUAL : p->win.kind);
    if (p->win.kind == PS3DK_PROF_WINDOW_FRAMES)
        w_le32(b + 24, p->win.n);
    win_push(p, C_WINDOW_BEGIN, p->win.desc, b);
}
/* Under window_lock: the END record, the gate closed, the slot idle. reason: 1 END, 2 COUNT, 3 SHUTDOWN, 4 SEAL. */
static void win_close(prof *p, uint32_t reason, uint64_t last)
{
    uint8_t b[32] = {0};
    if (last < p->win.first)
        last = p->win.first;
    w_le16(b, 1);
    w_le32(b + 4, p->win.id);
    b[8] = (uint8_t)reason;
    w_le64(b + 12, last);
    win_push(p, C_WINDOW_END, 0, b);
    ST_REL(&p->window_open, 0u);
    p->win.state = 0;
    p->win.prev_last = last;
    p->win.have_prev = 1;
}
/* Under window_lock: the window opens with `first` as its first frame. */
static void win_open(prof *p, uint64_t first)
{
    p->win.first = first;
    p->win.state = 2;
    p->win.opened++;
    win_begin_record(p);
    /* the gate carries the window's id (>= 1, never reused): an owner that sees END and a reopen only as two
     * different nonzero values still tells the windows apart (AUTO report-ring blocks) */
    ST_REL(&p->window_open, p->win.id ? p->win.id : 1u);
}
/* The frame in progress on a thread (0 before its first frame). */
static uint64_t slot_current(prof *p, uint32_t slot1)
{
    uint64_t cf = slot1 ? LD_ACQ(&p->slots[slot1 - 1].cb->current_frame) : 0;
    return cf ? cf - 1 : 0;
}
/* the owner's frame in progress; after the owner retired (until a thread adopts the window), its last one */
static uint64_t win_current(prof *p)
{
    return p->win.owner_slot1 ? slot_current(p, p->win.owner_slot1) : p->win.owner_last;
}
/* Opener identities (tls win_token): taken at a thread's first BEGIN, registered or not; 64-bit, never reused. */
static uint64_t win_token_next;
/* Under window_lock: queue room for a new window's BEGIN and END beside what is queued and still owed. */
static int win_room(prof *p)
{
    uint32_t used = p->winq_w - LD_ACQ(&p->winq_r);
    return used + p->win.reserved + 2u <= P_WINQ;
}

void p_window_frame(prof *p, uint32_t slot1, uint32_t inc, uint64_t fid)
{
    win_lock(p);
    p->win.frame_slot1 = slot1;   /* the established frame thread */
    p->win.frame_inc = inc;
    if (!p->win.owner_slot1 && p->win.state != 0) {
        p->win.owner_slot1 = slot1;   /* no frame owner yet: the first thread that marks a frame owns the window */
        p->win.owner_inc = inc;
    }
    if (p->win.owner_slot1 == slot1 && p->win.owner_inc == inc) {
        if (p->win.state == 1) {
            win_open(p, fid);
        } else if (p->win.state == 3) {
            win_close(p, 1, fid ? fid - 1 : 0);
        } else if (p->win.state == 2 && p->win.kind == PS3DK_PROF_WINDOW_FRAMES && fid - p->win.first >= p->win.n) {
            win_close(p, 2, p->win.first + p->win.n - 1);
        }
    }
    win_unlock(p);
}

void p_window_shutdown(prof *p)
{
    win_lock(p);
    if (p->win.state == 2 || p->win.state == 3) {
        win_close(p, p->win.seal ? 4 : 3, win_current(p));
    } else if (p->win.state == 1) {
        p->win.state = 0;   /* never opened: nothing to record */
        p->win.reserved = 0;
    }
    win_unlock(p);
}

void p_window_retire(prof *p, uint32_t inc)
{
    if (!inc)
        return;
    win_lock(p);
    if (p->win.frame_inc == inc)
        p->win.frame_slot1 = p->win.frame_inc = 0;
    if (p->win.owner_inc == inc) {
        p->win.owner_last = slot_current(p, p->win.owner_slot1);
        p->win.owner_slot1 = p->win.owner_inc = 0;   /* the next thread that marks a frame adopts the window */
    }
    win_unlock(p);
}

int ps3dk_prof_capture_begin(ps3dk_prof_desc *name, uint32_t kind, uint32_t frames)
{
    tls_state *t = &g_tls;
    prof *p = ready();
    slot *s;
    uint32_t idx;
    int rc = PS3DK_PROF_OK;
    if (!p)
        return PS3DK_PROF_ENOTINIT;
    if ((!name && kind != PS3DK_PROF_WINDOW_WHOLE) || kind < PS3DK_PROF_WINDOW_MANUAL || kind > PS3DK_PROF_WINDOW_WHOLE ||
        (kind == PS3DK_PROF_WINDOW_FRAMES) != (frames != 0) || t->in_drain || t->acked || t->retired)
        return PS3DK_PROF_EINVAL;
    if (LD_ACQ(&p->stop_latch))
        return PS3DK_PROF_ESTOPPED;
    {
        int immediate = kind == PS3DK_PROF_WINDOW_SECTION || kind == PS3DK_PROF_WINDOW_WHOLE;
        /* a window that opens at a frame boundary belongs to the thread marking frames; an immediate one may be
         * opened from a thread that is not registered (right after init): the first thread that marks a frame
         * then owns it */
        if (!t->slot1 && !immediate && auto_register(p) != 0)   /* an immediate window never registers its caller */
            return PS3DK_PROF_EFULL;
        if (!t->slot1 && !immediate)
            return PS3DK_PROF_ETHREAD;
    }
    s = t->slot1 ? &p->slots[t->slot1 - 1] : NULL;   /* the opener's slot: descriptors only, never the owner */
    /* a whole-run window is unnamed: no descriptor (name_desc 0xffffffff), so it costs the application none */
    if (kind == PS3DK_PROF_WINDOW_WHOLE)
        idx = 0xffffffffu;
    else if (!desc_index(p, s ? s->cb : NULL, s ? s->rg : NULL, name, &idx))
        return PS3DK_PROF_EINVAL;
    win_lock(p);
    if (p->win.state != 0) {
        p->win.refused++;
        rc = PS3DK_PROF_EBUSY;
    } else if (!win_room(p)) {
        /* no room to record both its BEGIN and its END (the drainer is behind): nothing opens */
        p->win.refused++;
        p->win.queue_full++;
        rc = PS3DK_PROF_EFULL;
    } else {
        /* the owner is the established frame thread, whoever opens the window; with none yet, the first thread that
         * marks a frame adopts it (p_window_frame) */
        uint32_t owner = p->win.frame_slot1, owner_inc = p->win.frame_inc;
        uint64_t now = slot_current(p, owner);
        int immediate = kind == PS3DK_PROF_WINDOW_SECTION || kind == PS3DK_PROF_WINDOW_WHOLE;
        /* windows never share a frame: an immediate window in the frame the previous one ended in waits for none */
        if (immediate && p->win.have_prev && now <= p->win.prev_last) {
            p->win.refused++;
            rc = PS3DK_PROF_EBUSY;
        } else {
            p->win.id++;
            p->win.desc = idx;
            p->win.kind = kind;
            p->win.n = frames;
            p->win.owner_slot1 = owner;
            p->win.owner_inc = owner_inc;
            p->win.owner_last = now;
            if (!t->win_token)
                t->win_token = __atomic_add_fetch(&win_token_next, 1u, __ATOMIC_RELAXED);   /* never 0, never reused */
            p->win.opener_token = t->win_token;
            p->win.reserved = 2u;
            p->win.name = name ? name->name : "whole run";
            if (immediate)
                win_open(p, now);
            else
                p->win.state = 1;
        }
    }
    win_unlock(p);
    return rc;
}

int ps3dk_prof_capture_end(void)
{
    tls_state *t = &g_tls;
    prof *p = ready();
    int rc = PS3DK_PROF_OK;
    if (!p)
        return PS3DK_PROF_ENOTINIT;
    win_lock(p);
    if (p->win.state == 0 || p->win.state == 3) {
        rc = PS3DK_PROF_EINVAL;
    } else if (!(p->win.owner_slot1 && p->win.owner_slot1 == t->slot1 && p->win.owner_inc == t->incarnation) &&
               !(t->win_token && t->win_token == p->win.opener_token)) {
        rc = PS3DK_PROF_EPERM;   /* neither the frame thread that owns it nor the thread that began it */
    } else if (p->win.state == 1) {
        p->win.state = 0;   /* not yet open: cancelled, nothing recorded */
        p->win.reserved = 0;
    } else if (p->win.kind == PS3DK_PROF_WINDOW_SECTION || p->win.kind == PS3DK_PROF_WINDOW_WHOLE) {
        win_close(p, 1, win_current(p));
    } else {
        p->win.state = 3;   /* after the current frame */
    }
    win_unlock(p);
    return rc;
}

int ps3dk_prof_capture_state(ps3dk_prof_capture_info *out)
{
    prof *p = ready();
    if (!out)
        return PS3DK_PROF_EINVAL;
    memset(out, 0, sizeof *out);
    if (!p)
        return PS3DK_PROF_ENOTINIT;
    win_lock(p);
    out->state = p->win.state;
    out->id = p->win.id;
    out->kind = p->win.kind;
    out->windows = p->win.opened;
    out->refused = p->win.refused;
    out->queue_full = p->win.queue_full;
    out->name = p->win.name;
    if (p->win.state == 2 || p->win.state == 3) {
        uint64_t cf = p->win.owner_slot1 ? LD_ACQ(&p->slots[p->win.owner_slot1 - 1].cb->current_frame) : 0;
        out->first_frame = p->win.first;
        out->frames = cf > p->win.first ? cf - p->win.first : 0;
    }
    win_unlock(p);
    return PS3DK_PROF_OK;
}

int ps3dk_prof_capture_seal(void)
{
    prof *p = ready();
    if (p) {
        win_lock(p);
        p->win.seal = 1;
        win_unlock(p);
    }
    return ps3dk_prof_shutdown();
}

/* ---- setters and init (E3, F3, r2 3.3) ---------------------------------------------------------------------------- */

static int gate_enter(uint32_t to)
{
    uint32_t g = G_UNINIT;
    if (CAS_ACQREL(&g_gate, &g, to))
        return PS3DK_PROF_OK;
    return (g == G_READY || g == G_TERMINAL) ? PS3DK_PROF_EALREADY : PS3DK_PROF_EBUSY;
}

#ifdef PS3DK_PROF_WITH_ARCS
int ps3dk_prof__configure_arcs(const struct ps3dk_prof_arc_options *o)
{
    int rc = gate_enter(G_CONFIGURING);
    if (rc != PS3DK_PROF_OK)
        return rc;
    if (o && (!o->max_arcs_per_thread || o->max_arcs_per_thread > 65536 || !o->consume || !o->finish))
        rc = PS3DK_PROF_EINVAL;
    else if (o)
        g_pending.arcs = *o;
    else
        memset(&g_pending.arcs, 0, sizeof g_pending.arcs);
    ST_REL(&g_gate, (uint32_t)G_UNINIT);
    return rc;
}
#endif

int ps3dk_prof_set_capture_retention(uint32_t keep)
{
    int rc = gate_enter(G_CONFIGURING);
    if (rc != PS3DK_PROF_OK)
        return rc;
    if (keep > 1024)
        rc = PS3DK_PROF_EINVAL;
    else
        g_pending.retention_keep = keep;
    ST_REL(&g_gate, (uint32_t)G_UNINIT);
    return rc;
}

int ps3dk_prof_set_rolling_options(const ps3dk_prof_rolling_options *options)
{
    int rc=gate_enter(G_CONFIGURING);unsigned i;
    if(rc)return rc;
    if(!options||options->size!=192||options->version!=1)rc=PS3DK_PROF_EINVAL;
    else {
        for(i=0;i<10&&!options->reserved[i];++i){}
        if(i!=10||options->mode>1||options->profile>3)rc=PS3DK_PROF_EINVAL;
        else {
#if defined(P_ROLLING_RUNTIME) && defined(PS3DK_PROF_ROLLING_PUBLIC)
            p_roll_options o;p_roll_selection selection;
            rc=ps3dk_prof__roll_options_decode(options,&o,&selection);
            if(!rc){g_pending.rolling=o;g_pending.rolling_selection=selection;}
#else
            ps3dk_prof_rolling_options append=PS3DK_PROF_ROLLING_OPTIONS_INIT;
            rc=options->mode ? PS3DK_PROF_ENOTSUP :
                memcmp(options,&append,sizeof append) ? PS3DK_PROF_EINVAL : PS3DK_PROF_OK;
#ifdef P_ROLLING_RUNTIME
            if(!rc){memset(&g_pending.rolling,0,sizeof g_pending.rolling);
                memset(&g_pending.rolling_selection,0,sizeof g_pending.rolling_selection);}
#endif
#endif
        }
    }
    ST_REL(&g_gate,(uint32_t)G_UNINIT);return rc;
}

int ps3dk_prof_get_rolling_result(ps3dk_prof_rolling_result *out)
{
    if(!out||out->size!=128||out->version!=1)return PS3DK_PROF_EINVAL;
    if(!p_ready())return PS3DK_PROF_ENOTINIT;
#ifdef P_ROLLING_RUNTIME
    if(!g_prof->rolling)return PS3DK_PROF_ENOTSUP;
    if(!LD_ACQ(&g_prof->finalization_ready))return PS3DK_PROF_EBUSY;
    {
        const p_roll_record *r=&g_prof->rolling->record;
        ps3dk_prof_rolling_result v={0};
        v.size=sizeof v;v.version=1;v.format=1;
        switch(g_prof->rolling->selection.kind) {
        case P_ROLL_PPU:v.profile=PS3DK_PROF_ROLLING_PROFILE_PPU;break;
        case P_ROLL_COMBINED:v.profile=PS3DK_PROF_ROLLING_PROFILE_SPU;break;
        case P_ROLL_SCHEMA2:v.profile=PS3DK_PROF_ROLLING_PROFILE_AUTO_FIFO;break;
        default:return PS3DK_PROF_ENOTSUP;
        }
        v.original_flags=r->original_flags;v.state=r->state;v.reason=r->reason;
        v.accepted_next_chunk=r->accepted_next_chunk;v.accepted_payload_bytes=r->accepted_payload_bytes;
        v.committed_next_chunk=r->committed_next_chunk;v.committed_payload_bytes=r->committed_payload_bytes;
        v.revision=r->revision;v.file_bytes=r->file_bytes;v.fixed_state_bytes=r->state_bytes;
        v.result=r->result;v.io_result=r->io_result ? PS3DK_PROF_ESINKFAIL : 0;
        v.close_result=r->close_result;v.join_result=r->join_result;
        *out=v;return 0;
    }
#else
    return PS3DK_PROF_ENOTSUP;
#endif
}

#ifdef PS3DK_PROF_TEST_HOOKS
int ps3dk_prof_test_rolling_set(const ps3dk_prof_test_rolling_options *o)
{
    int rc = gate_enter(G_CONFIGURING);
    if (rc) return rc;
    if (!o || o->size != sizeof *o || o->version != 1 || o->reserved || o->enabled > 1)
        rc = PS3DK_PROF_EINVAL;
    else {
#ifdef P_ROLLING_RUNTIME
        size_t bytes;
        p_roll_selection selection = {0};
        selection.kind = P_ROLL_PPU;
        rc = p_roll_plan(o, &selection, &bytes);
        if (!rc) {
            g_pending.rolling = *o;
            if (!o->enabled) selection.kind = P_ROLL_NONE;
            g_pending.rolling_selection = selection;
        }
#else
        rc = o->enabled ? PS3DK_PROF_ENOTSUP : 0;
#endif
    }
    ST_REL(&g_gate, (uint32_t)G_UNINIT);
    return rc;
}
int ps3dk_prof_test_rolling_combined_set(const ps3dk_prof_test_rolling_options *o, const pfm_config *m)
{
    int rc = gate_enter(G_CONFIGURING);
    if (rc) return rc;
    if (!o || o->size != sizeof *o || o->version != 1 || o->reserved || o->enabled > 1 ||
        (o->enabled && !m) || o->ppu.incarnations || o->ppu.descriptors || o->ppu.stack_rows ||
        o->ppu.frame_identities || o->ppu.metadata_bytes || o->ppu.checkpoint_bytes)
        rc = PS3DK_PROF_EINVAL;
    else {
#ifdef P_ROLLING_RUNTIME
        size_t bytes;
        p_roll_selection selection = {0};
        selection.kind = o->enabled ? P_ROLL_COMBINED : P_ROLL_NONE;
        if (o->enabled) selection.limits.combined = *m;
        rc = p_roll_plan(o, &selection, &bytes);
        if (!rc) {
            g_pending.rolling = *o;
            g_pending.rolling_selection = selection;
        }
#else
        rc = o->enabled ? PS3DK_PROF_ENOTSUP : 0;
#endif
    }
    ST_REL(&g_gate, (uint32_t)G_UNINIT);
    return rc;
}
int ps3dk_prof_test_rolling_schema2_set(const ps3dk_prof_test_rolling_options *o, const pfm2_config *m)
{
    int rc = gate_enter(G_CONFIGURING);
    if (rc) return rc;
    if (!o || o->size != sizeof *o || o->version != 1 || o->reserved || o->enabled > 1 ||
        (o->enabled && !m) || o->ppu.incarnations || o->ppu.descriptors || o->ppu.stack_rows ||
        o->ppu.frame_identities || o->ppu.metadata_bytes || o->ppu.checkpoint_bytes)
        rc = PS3DK_PROF_EINVAL;
    else {
#ifdef P_ROLLING_RUNTIME
        size_t bytes;
        p_roll_selection selection = {0};
        selection.kind = o->enabled ? P_ROLL_SCHEMA2 : P_ROLL_NONE;
        if (o->enabled) selection.limits.schema2 = *m;
        rc = p_roll_plan(o, &selection, &bytes);
        if (!rc) {
            g_pending.rolling = *o;
            g_pending.rolling_selection = selection;
        }
#else
        rc = o->enabled ? PS3DK_PROF_ENOTSUP : 0;
#endif
    }
    ST_REL(&g_gate, (uint32_t)G_UNINIT);
    return rc;
}
int ps3dk_prof_test_rolling_result(ps3dk_prof_test_rolling_record *out)
{
    if (!out) return PS3DK_PROF_EINVAL;
    if (!p_ready()) return PS3DK_PROF_ENOTINIT;
#ifdef P_ROLLING_RUNTIME
    if (!g_prof->rolling) return PS3DK_PROF_ENOTSUP;
    if (!LD_ACQ(&g_prof->finalization_ready)) return PS3DK_PROF_EBUSY;
    *out = g_prof->rolling->record;
    return 0;
#else
    return PS3DK_PROF_ENOTSUP;
#endif
}
#endif

int ps3dk_prof_set_sink_path(const char *dir)
{
    int rc = gate_enter(G_CONFIGURING);
    size_t n;
    if (rc != PS3DK_PROF_OK)
        return rc;
    n = dir ? bounded_len(dir, 256) : 0;
    if (n == 0 || n >= 256) {
        rc = PS3DK_PROF_EINVAL;
    } else {
        memcpy(g_pending.dir, dir, n);
        g_pending.dir[n] = 0;
        g_pending.kind = 1;
    }
    ST_REL(&g_gate, (uint32_t)G_UNINIT);
    return rc;
}

int ps3dk_prof_set_sink_callbacks(const ps3dk_prof_sink_callbacks *cb)
{
    int rc = gate_enter(G_CONFIGURING);
    if (rc != PS3DK_PROF_OK)
        return rc;
    if (!cb || !cb->write || !cb->close) {
        rc = PS3DK_PROF_EINVAL;
    } else {
        g_pending.cb = *cb;
        g_pending.kind = 2;
    }
    ST_REL(&g_gate, (uint32_t)G_UNINIT);
    return rc;
}

void ps3dk_prof_config_defaults(ps3dk_prof_config *cfg)
{
    if (!cfg)
        return;
    memset(cfg, 0, sizeof *cfg);
    cfg->mode = PS3DK_PROF_MODE_APP;
    cfg->max_threads = 64;
    cfg->max_descriptors = 1024;
    cfg->ring_records = 4096;
    cfg->drain_interval_us = 10000;    /* Q8 defaults, provisional */
    cfg->drain_stack_bytes = 65536;
    cfg->quiesce_timeout_us = 1000000;
    cfg->auto_register = 0;            /* Q10: off */
    cfg->app = "app";
}

static int app_valid(const char *a, size_t *len)
{
    size_t i, n;
    if (!a)
        return 0;
    n = bounded_len(a, 33);
    if (n == 0 || n > 32)
        return 0;
    for (i = 0; i < n; i++) {
        char c = a[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    *len = n;
    return 1;
}

/* A HEADER string: NULL is empty; more than 512 bytes, or (utf8) invalid UTF-8, is EINVAL. */
static int header_string(char *dst, uint32_t *len, const char *src, int utf8)
{
    size_t n = src ? bounded_len(src, P_STR_MAX + 1) : 0;
    if (n > P_STR_MAX || (utf8 && !utf8_valid(src, n)))
        return 0;
    if (n)
        memcpy(dst, src, n);
    dst[n] = 0;
    *len = (uint32_t)n;
    return 1;
}

static int is_pow2(uint32_t v) { return v && !(v & (v - 1)); }

/* Overflow-checked layout: reserve count x elem bytes, rounded up to 128, at *off. */
static int take(size_t *off, size_t count, size_t elem, size_t *at)
{
    size_t bytes;
    if (elem && count > (size_t)-1 / elem)
        return -1;
    bytes = count * elem;
    if (bytes > (size_t)-1 - 127)
        return -1;
    bytes = (bytes + 127) & ~(size_t)127;
    if (bytes > (size_t)-1 - *off)
        return -1;
    *at = *off;
    *off += bytes;
    return 0;
}

#define P_TOTAL_MAX ((size_t)256 * 1024 * 1024)

#ifdef PS3DK_PROF_WITH_SPU
/* The resolved extension configuration: enabled == 0 is the unchanged v1 path. */
typedef struct ext_cfg {
    int enabled;  /* either extension */
    int spu;      /* SPU lanes */
    uint32_t lanes_max, ring_slots, image_bytes;
    uint64_t mem_max;
    uint32_t gpu_max, gpu_slots; /* P3.3 R2: GPU domains (0 = off) */
} ext_cfg;

/* 0 valid (disabled or enabled), -1 EINVAL.  Each extension's fields must be 0 when it is off; spu_mem_max may be
 * nonzero only when an extension is on; the reserved words must be 0. */
static int ext_resolve(const ps3dk_prof_ext_config *e, ext_cfg *x)
{
    memset(x, 0, sizeof *x);
    if (!e)
        return 0;
    if (e->size != PS3DK_PROF_EXT_CONFIG_SIZE || e->reserved[0] || e->reserved[1])
        return -1;
    if (!e->spu_lanes_max) {
        if (e->spu_ring_slots || e->spu_image_bytes_max)
            return -1;
    } else {
        x->spu = 1;
        x->lanes_max = e->spu_lanes_max;
        x->ring_slots = e->spu_ring_slots ? e->spu_ring_slots : 8192u;
        x->image_bytes = e->spu_image_bytes_max ? e->spu_image_bytes_max : 65536u;
        if (x->lanes_max > 64 || !is_pow2(x->ring_slots) || x->ring_slots < 64 || x->ring_slots > 1048576 ||
            x->image_bytes < 4096 || x->image_bytes > 16777216)
            return -1;
    }
    if (!e->gpu_domains_max) {
        if (e->gpu_report_slots_max)
            return -1;
    } else {
        x->gpu_max = e->gpu_domains_max;
        x->gpu_slots = e->gpu_report_slots_max ? e->gpu_report_slots_max : 256u;
        if (x->gpu_max > 4 || x->gpu_slots < 2 || x->gpu_slots > PRG_SLOTS_MAX)
            return -1;
    }
    if (!x->spu && !x->gpu_max)
        return e->spu_mem_max ? -1 : 0;
    x->enabled = 1;
    x->mem_max = e->spu_mem_max ? e->spu_mem_max : (uint64_t)16 * 1024 * 1024;
    return 0;
}
#endif

static int init_impl(const ps3dk_prof_config *cfg_in, const void *ext_in, int *terminal)
{
    prof *p = &g_storage;
    ps3dk_prof_config c;
    size_t off = 0, o_slots, o_cb, o_rg, o_data, o_pub, o_desc, o_buf, o_decl, o_wr, o_ret, o_snap, o_front, o_ts;
    size_t cbsz = (sizeof(cblock) + 127) & ~(size_t)127, rgsz = (sizeof(ring) + 127) & ~(size_t)127, app_len = 0;
    uint32_t i;
    uint64_t now;
    int rc, err = 0, n;
    const char *dir;
#ifdef P_ROLLING_RUNTIME
    size_t roll_bytes = 0, o_roll = 0;
#endif
#ifdef PS3DK_PROF_WITH_ARCS
    size_t o_arc_rows = 0, o_arc_index = 0;
#endif
#ifdef PS3DK_PROF_WITH_SPU
    ext_cfg x;
    size_t o_spu = 0, o_scr = 0, o_copy = 0, o_arena = 0, o_lslots = 0, o_acc = 0, ext_start = 0, ext_bytes = 0;
    size_t o_gslots = 0, o_gled = 0, o_gmeta = 0, o_gstage = 0, o_gscr = 0;
#endif

    if (!cfg_in)
        return PS3DK_PROF_EINVAL;
#ifdef PS3DK_PROF_WITH_SPU
    if (ext_resolve((const ps3dk_prof_ext_config *)ext_in, &x) != 0)
        return PS3DK_PROF_EINVAL;
#else
    (void)ext_in;
#endif
    c = *cfg_in;
    if ((c.mode != PS3DK_PROF_MODE_APP && c.mode != PS3DK_PROF_MODE_THREAD) || c.max_threads < 1 ||
        c.max_threads > 1024 || c.max_descriptors < 1 || c.max_descriptors > 65536 || !is_pow2(c.ring_records) ||
        c.ring_records < 512 || c.ring_records > 1048576 || c.drain_interval_us < 1000 ||
        c.drain_interval_us > 1000000 || c.drain_stack_bytes < 16384 || c.drain_stack_bytes > 1048576 ||
        c.quiesce_timeout_us > 60000000 || !app_valid(c.app, &app_len))
        return PS3DK_PROF_EINVAL;

    memset(p, 0, sizeof *p);
    memcpy(p->app, c.app, app_len);
    p->app[app_len] = 0;
    p->app_len = (uint32_t)app_len;
    if (!header_string(p->build_id, &p->build_id_len, c.build_id, 0) ||
        !header_string(p->flags, &p->flags_len, c.flags, 1) ||
        !header_string(p->workload_tag, &p->workload_tag_len, c.workload_tag, 1))
        return PS3DK_PROF_EINVAL;
    c.app = p->app;
    c.build_id = p->build_id;
    c.flags = p->flags;
    c.workload_tag = p->workload_tag;
    p->cfg = c;
    p->nslots = c.max_threads;

    /* r2 3.3 steps 2-3: every size checked in size_t (32-bit on ILP32), one block. */
    if (take(&off, c.max_threads, sizeof(slot), &o_slots) || take(&off, c.max_threads, cbsz, &o_cb) ||
        take(&off, c.max_threads, rgsz, &o_rg) || take(&off, c.max_threads, (size_t)c.ring_records * P_REC, &o_data) ||
        take(&off, c.max_threads, (size_t)c.ring_records * sizeof(uint16_t), &o_pub) ||
        take(&off, c.max_descriptors, sizeof(desc_entry), &o_desc) ||
        take(&off, 1, 16 + (size_t)P_CHUNK_CAP + 4, &o_buf) || take(&off, c.max_threads, sizeof(uint32_t), &o_decl) ||
        take(&off, c.max_threads, sizeof(uint64_t), &o_wr) || take(&off, c.max_threads, sizeof(uint32_t), &o_ret) ||
        take(&off, c.max_threads, sizeof(snap), &o_snap) || take(&off, c.max_threads, sizeof(fentry), &o_front) ||
        take(&off, c.max_threads, sizeof(tdecl), &o_ts) || off > P_TOTAL_MAX)
        return PS3DK_PROF_EINVAL;
#ifdef PS3DK_PROF_WITH_ARCS
    p->arc_options = g_pending.arcs;
    if (p->arc_options.max_arcs_per_thread) {
        uint32_t cap = p->arc_options.max_arcs_per_thread, idx = 2;
        while (idx < 2 * cap)
            idx *= 2;
        p->arc_index_capacity = idx;
        /* cap <= 65536 and idx <= 131072 make the inner products safe even
         * with 32-bit size_t; take checks multiplication by max_threads. */
        if (take(&off, c.max_threads, (size_t)cap * sizeof(struct ps3prof_arc_row), &o_arc_rows) ||
            take(&off, c.max_threads, (size_t)idx * sizeof(uint32_t), &o_arc_index) || off > P_TOTAL_MAX)
            return PS3DK_PROF_EINVAL;
    }
#endif
#ifdef PS3DK_PROF_WITH_SPU
    /* The extension regions follow every v1 region, so a disabled or absent ext leaves the v1 layout untouched.
     * Each take() is overflow-checked and 128-aligned; the subtotal includes that alignment. */
    if (x.enabled) {
        ext_start = off;
        /* SPU regions, then decl_acc, then GPU regions: an SPU-only layout is byte-for-byte the I1/I2 one */
        if ((x.spu && (take(&off, 1, sizeof(psp_ppu), &o_spu) || take(&off, 1, PSP_SCRATCH_BYTES, &o_scr) ||
                       take(&off, x.ring_slots, PSP_SLOT, &o_copy) || take(&off, 1, x.image_bytes, &o_arena) ||
                       take(&off, x.lanes_max, (size_t)x.ring_slots * PSP_SLOT + PSP_CTL_BYTES, &o_lslots))) ||
            take(&off, c.max_threads, sizeof(ext_acc), &o_acc) ||
            (x.gpu_max && (take(&off, x.gpu_max, sizeof(gpu_slot), &o_gslots) ||
                           take(&off, 1, sizeof(prg_ledger), &o_gled) ||
                           take(&off, (size_t)x.gpu_max * x.gpu_slots, sizeof(prg_meta), &o_gmeta) ||
                           take(&off, (size_t)x.gpu_max * x.gpu_slots, sizeof(prg_stage), &o_gstage) ||
                           take(&off, x.gpu_max, PRG_SCRATCH_FOR(x.gpu_slots), &o_gscr))) ||
            off > P_TOTAL_MAX || (uint64_t)(off - ext_start) > x.mem_max)
            return PS3DK_PROF_EINVAL;
        ext_bytes = off - ext_start;
    }
#endif
#ifdef P_ROLLING_RUNTIME
    if (g_pending.rolling.enabled) {
        uint32_t kind = g_pending.rolling_selection.kind;
        if (g_pending.kind == 2
#ifdef PS3DK_PROF_WITH_SPU
            || (kind == P_ROLL_PPU && x.enabled)
            || (kind == P_ROLL_COMBINED && (!x.spu || x.gpu_max))
#else
            || kind != P_ROLL_PPU
#endif
#ifdef PS3DK_PROF_WITH_ARCS
            || p->arc_options.max_arcs_per_thread
#endif
#if defined(PS3DK_PROF_WITH_WAITS) || defined(PS3DK_PROF_WITH_FUNC) || defined(PS3DK_PROF_WITH_COUNTERS)
            || 1
#endif
            ) return PS3DK_PROF_ENOTSUP;
        if (kind == P_ROLL_SCHEMA2) {
#if defined(P_ROLLING_SCHEMA2) && defined(PS3DK_PROF_WITH_AUTO)
            uint32_t families = 128;
#ifdef PS3DK_PROF_WITH_FIFO
            families |= 64;
#endif
            /* Match the actual original header before allocating/opening.
             * This private runtime profile admits managed AUTO leases only. */
            if (!x.enabled || !x.gpu_max || g_pending.rolling_selection.limits.schema2.family_flags != families)
                return PS3DK_PROF_ENOTSUP;
            if (x.spu && !g_pending.rolling_selection.limits.schema2.shared.spu_lanes)
                return PS3DK_PROF_ENOTSUP;
#else
            return PS3DK_PROF_ENOTSUP;
#endif
        }
        if (p_roll_plan(&g_pending.rolling,
                        &g_pending.rolling_selection, &roll_bytes) ||
            take(&off, 1, roll_bytes, &o_roll) || off > P_TOTAL_MAX ||
            (uint64_t)off > g_pending.rolling.max_state_bytes)
            return PS3DK_PROF_EINVAL;
    }
#endif
    p->block = (uint8_t *)pal_alloc(off);
    if (!p->block)
        return PS3DK_PROF_ENOMEM;
#ifdef P_ROLLING_RUNTIME
    if (roll_bytes) p_roll_bind(p, p->block + o_roll, &g_pending.rolling,
                               &g_pending.rolling_selection, off);
#endif
#ifdef PS3DK_PROF_WITH_SPU
    p->block_bytes = off;
    if (x.enabled) {
        p->spu_bytes = ext_bytes; /* rolling storage is a separate preallocated region */
        p->ext_flags = 1;
#ifdef PS3DK_PROF_WITH_PROFILE
        {
            /* PROFILE (profile-format-spec.md 3.4 field 7): the accepted configuration after defaults, LE fields in
             * declaration order; the record itself is encoded by the first drain (dr_start) */
            uint8_t *c = p->prof_ext_cfg;
            uint32_t w[4] = {PS3DK_PROF_EXT_CONFIG_SIZE, x.spu ? x.lanes_max : 0u, x.spu ? x.ring_slots : 0u,
                             x.spu ? x.image_bytes : 0u};
            uint32_t g[4] = {x.gpu_max, x.gpu_max ? x.gpu_slots : 0u, 0u, 0u};
            unsigned k;
            for (k = 0; k < 4; k++)
                p_le32(c + 4 * k, w[k]);
            p_le64(c + 16, x.mem_max);
            for (k = 0; k < 4; k++)
                p_le32(c + 24 + 4 * k, g[k]);
            p->ext_flags |= 2; /* file_flags bit 1 (PROFILE_RECORD), only with bit 0 */
        }
#endif
        p->decl_acc = (ext_acc *)(void *)(p->block + o_acc);
        memset(p->decl_acc, 0, sizeof(ext_acc) * c.max_threads);
    }
    if (x.spu) {
        psp_cfg pc = {x.ring_slots, x.lanes_max,
                      (uint64_t)x.lanes_max * ((uint64_t)x.ring_slots * PSP_SLOT + PSP_CTL_BYTES), 1024};
        psp_limits lim = psp_reader_limits();
        psp_storage st = {p->block + o_scr, PSP_SCRATCH_BYTES, p->block + o_copy, (size_t)x.ring_slots * PSP_SLOT,
                          p->block + o_arena, x.image_bytes};
        if (x.gpu_max) { /* D1: the static partition of the reader's file-wide aggregates */
            lim.loss_chunks = SPU_LOSS_CHUNKS_WITH_GPU;
            lim.brackets_file = SPU_BRACKETS_FILE_WITH_GPU;
            lim.epochs = SPU_EPOCHS_WITH_GPU;
        }
        p->spu = (psp_ppu *)(void *)(p->block + o_spu);
        p->spu_slots = p->block + o_lslots;
        /* the memory and output adapters are installed by p_ext_init, once the mutexes exist */
        if (psp_ppu_init(p->spu, &pc, &lim, NULL, NULL, &st) != PSP_P_OK) {
            rc = PS3DK_PROF_EINVAL;
            goto fail_block;
        }
#ifdef PS3DK_PROF_WITH_PROFILE
        /* SPU_ORDER records (spu-ticks slice design 3, delta D3): with a PROFILE record (file_flags bit 1) every
         * SPU lane this extension creates carries LANE_CREATED, the per-walk DRAINED + DRAIN_TB pairs, BRACKET_AT and
         * ORDER_FINAL, and the file declares them with file_flags bit 2 (which requires bits 0 and 1).  Enabled
         * once, before any lane exists; the reservation is 2 records per lane the capture may create. */
        if (psp_ppu_order(p->spu) != PSP_P_OK) {
            rc = PS3DK_PROF_EINVAL;
            goto fail_block;
        }
        p->ext_flags |= 4;
#endif
    }
    if (x.gpu_max) {
        p->gpu_max = x.gpu_max;
        p->gpu_slots_max = x.gpu_slots;
        p->gpu = (gpu_slot *)(void *)(p->block + o_gslots);
        p->gpu_ledger = (prg_ledger *)(void *)(p->block + o_gled);
        memset(p->gpu, 0, sizeof(gpu_slot) * x.gpu_max);
        *p->gpu_ledger = (prg_ledger){GPU_LOSS_CHUNKS, 0, 0, PRG_BRACKETS_EPOCH_MAX, GPU_BRACKETS_FILE, 0};
        for (i = 0; i < x.gpu_max; i++) {
            gpu_slot *g = &p->gpu[i];
            g->p = p;
            g->meta = (prg_meta *)(void *)(p->block + o_gmeta) + (size_t)i * x.gpu_slots;
            g->stage = (prg_stage *)(void *)(p->block + o_gstage) + (size_t)i * x.gpu_slots;
            g->scratch = p->block + o_gscr + (size_t)i * PRG_SCRATCH_FOR(x.gpu_slots); /* take() rounds the region */
        }
    }
#endif
    p->slots = (slot *)(p->block + o_slots);
    p->descs = (desc_entry *)(p->block + o_desc);
    p->dr.buf = p->block + o_buf;
    p->dr.decl_gen = (uint32_t *)(p->block + o_decl);
    p->dr.written = (uint64_t *)(p->block + o_wr);
    p->dr.retired_gen = (uint32_t *)(p->block + o_ret);
    p->dr.snaps = (snap *)(p->block + o_snap);
    p->dr.front = (fentry *)(p->block + o_front);
    p->dr.tscratch = (tdecl *)(p->block + o_ts);
    memset(p->slots, 0, sizeof(slot) * c.max_threads);
    memset(p->dr.decl_gen, 0, sizeof(uint32_t) * c.max_threads);
    memset(p->dr.written, 0, sizeof(uint64_t) * c.max_threads);
    memset(p->dr.retired_gen, 0, sizeof(uint32_t) * c.max_threads);
    for (i = 0; i < c.max_threads; i++) {
        slot *s = &p->slots[i];
        s->cb = (cblock *)(p->block + o_cb + (size_t)i * cbsz);
        s->rg = (ring *)(p->block + o_rg + (size_t)i * rgsz);
        memset(s->cb, 0, sizeof(cblock));
        memset(s->rg, 0, sizeof(ring));
        s->rg->cap = c.ring_records;
        s->rg->mask = c.ring_records - 1;
        s->rg->slots = p->block + o_data + (size_t)i * c.ring_records * P_REC;
        s->rg->pub_len = (uint16_t *)(p->block + o_pub + (size_t)i * (((size_t)c.ring_records * 2 + 127) & ~(size_t)127));
#ifdef PS3DK_PROF_WITH_ARCS
        if (p->arc_options.max_arcs_per_thread) {
            s->arc_rows = (struct ps3prof_arc_row *)(p->block + o_arc_rows) +
                          (size_t)i * p->arc_options.max_arcs_per_thread;
            s->arc_index = (uint32_t *)(p->block + o_arc_index) + (size_t)i * p->arc_index_capacity;
        }
#endif
    }
#ifdef PS3DK_PROF_WITH_WAITS
    rc=p_wait_init(p);
    if(rc)goto fail_block;
#endif
#ifdef PS3DK_PROF_WITH_COUNTERS
    rc = p_counter_init(p);
    if (rc)
        goto fail_block;
#endif
#ifdef PS3DK_PROF_WITH_FUNC
    rc = p_func_init(p);
    if (rc)
        goto fail_block;
#endif
    if (pal_mutex_init(&p->thread_mutex) != 0) {
        rc = PS3DK_PROF_ENOMEM;
        goto fail_block;
    }
    if (pal_mutex_init(&p->desc_mutex) != 0) {
        rc = PS3DK_PROF_ENOMEM;
        goto fail_mutex1;
    }
#ifdef PS3DK_PROF_WITH_SPU
    if (p->ext_flags && p_ext_init(p) != 0) {
        rc = PS3DK_PROF_ENOMEM; /* spu_mutex init failed: unwind like the other mutexes */
        goto fail_mutex2;
    }
#endif
    p_crc32_init();
    p->fnv_build = p_fnv(p_fnv(P_FNV_BASIS, p->build_id, p->build_id_len), "", 1);

    /* Step 5 (F3): clocks are ECLOCK, the APP owner identity is ETHREAD; all retryable. */
    p->tb_freq = p_tb_freq();
    if (p->tb_freq == 0 || p_mono_now(p, &now) != 0) {
        rc = PS3DK_PROF_ECLOCK;
        goto fail_mutex2;
    }
    if (c.mode == PS3DK_PROF_MODE_APP && pal_owner_get(&p->owner) != 0) {
        rc = PS3DK_PROF_ETHREAD;
        goto fail_mutex2;
    }
    p->tb_at_init = p_tb();
    p->next_incarnation = 1;

    /* Step 6: the sink. Retention requires an owned FILE, never callbacks. */
    p->retention_keep = g_pending.retention_keep;
    if (p->retention_keep && g_pending.kind == 2) {
        rc = PS3DK_PROF_ENOTSUP;
        goto fail_mutex2;
    }
    if (g_pending.kind == 2) {
        p->snk.kind = 2;
        p->snk.cb = g_pending.cb;   /* 6b: no callback runs during init */
    } else {
        dir = g_pending.kind == 1 ? g_pending.dir : PAL_DEFAULT_SINK_DIR;
        n = snprintf(p->snk.path, sizeof p->snk.path, "%s/%s-%016llx.%s", dir, p->app,
                     (unsigned long long)p->tb_at_init,
#ifdef P_ROLLING_RUNTIME
                     p->rolling ? "profr" :
#endif
                     "prof");
        if (n < 0 || (size_t)n >= sizeof p->snk.path) {
            rc = PS3DK_PROF_EINVAL;   /* Q7: a truncated name is never used */
            goto fail_mutex2;
        }
        rc =
#ifdef P_ROLLING_RUNTIME
            p->rolling ? pal_open_rw_excl(p->snk.path, &p->snk.fd, &err) :
#endif
            pal_open_excl(p->snk.path, &p->snk.fd, &err);
        if (rc != 0) {
            rc = err == PAL_EEXIST ? PS3DK_PROF_EEXIST : PS3DK_PROF_ESINKFAIL;   /* no file created: retryable */
            goto fail_mutex2;
        }
        p->snk.kind = 1;
    }

#ifdef P_ROLLING_RUNTIME
    if (p->rolling) {
        p_drain_prologue(p); /* real HEADER/CLOCKS committed before worker creation */
        rc = p->rolling->result ? p->rolling->result : p_roll_flush(p);
        if (rc) {
            (void)pal_close(p->snk.fd, &err);
            *terminal = 1;
            goto fail_mutex2;
        }
    }
#endif

    /* Step 7: THREAD mode's drain thread waits on the start gate until the state is published. */
    if (c.mode == PS3DK_PROF_MODE_THREAD) {
        if (pal_thread_create(&p->drain_thread, p_drain_main, p, c.drain_stack_bytes) != 0) {
            rc = PS3DK_PROF_ETHREAD;
            if (p->snk.kind == 1) {
                (void)pal_close(p->snk.fd, &err);   /* the file exists and is kept: TERMINAL */
                *terminal = 1;
            }
            goto fail_mutex2;
        }
        p->drain_thread_started = 1;
    }
    return PS3DK_PROF_OK;

fail_mutex2:
#ifdef PS3DK_PROF_WITH_SPU
    if (p->gpu_max)
        p_gpu_destroy(p); /* after p_ext_init succeeded: the snap mutexes, in reverse, before the block is freed */
    if (p->spu_mutex_ok)
        (void)pal_mutex_destroy(&p->spu_mutex);
#endif
    (void)pal_mutex_destroy(&p->desc_mutex);
fail_mutex1:
    (void)pal_mutex_destroy(&p->thread_mutex);
fail_block:
#ifdef PS3DK_PROF_WITH_WAITS
    p_wait_unwind(p);
#endif
#ifdef PS3DK_PROF_WITH_COUNTERS
    p_counter_unwind(p);
#endif
#ifdef PS3DK_PROF_WITH_FUNC
    p_func_unwind(p);
#endif
    pal_free(p->block);
    memset(p, 0, sizeof *p);
    return rc;
}

/* Only the successful init calls this, once: every field is written before the release store that publishes it. */
static void publish_capture_record(const prof *p)
{
    if (p->snk.kind != 1) {
        ST_REL(&g_capture_state, 2u);
        return;
    }
    memcpy(g_capture.path, p->snk.path, sizeof g_capture.path);   /* NUL-terminated by the init's snprintf check */
    g_capture.session_id = p->tb_at_init;
    memcpy(g_capture.app, p->app, sizeof g_capture.app);
    g_capture.app_len = p->app_len;
    memcpy(g_capture.build_id, p->build_id, p->build_id_len);
    g_capture.build_id_len = p->build_id_len;
#ifdef P_ROLLING_RUNTIME
    g_capture_rolling = p->rolling != NULL;
#endif
#ifdef PS3DK_PROF_TEST_HOOKS
    if (ps3dk_prof_test_hooks.before_capture_publish)
        ps3dk_prof_test_hooks.before_capture_publish();
#endif
    ST_REL(&g_capture_state, 1u);
}

int ps3dk_prof_get_capture_record(ps3dk_prof_capture_record *out)
{
    uint32_t s;
    if (!out)
        return PS3DK_PROF_EINVAL;
    s = LD_ACQ(&g_capture_state);
    if (s == 0)
        return PS3DK_PROF_ENOTINIT;
    if (s != 1)
        return PS3DK_PROF_ENOTSUP;
    *out = g_capture;
    return PS3DK_PROF_OK;
}

int ps3dk_prof__capture_rolling(void)
{
    return LD_ACQ(&g_capture_state) == 1u && g_capture_rolling != 0;
}

static int init_gate(const ps3dk_prof_config *cfg, const void *ext)
{
    int terminal = 0, rc = gate_enter(G_INITIALIZING);
    if (rc != PS3DK_PROF_OK)
        return rc;   /* EBUSY while a setter or init runs; EALREADY after READY or TERMINAL.  Never waits. */
    rc = init_impl(cfg, ext, &terminal);
    if (rc != PS3DK_PROF_OK) {
        ST_REL(&g_gate, (uint32_t)(terminal ? G_TERMINAL : G_UNINIT));
        return rc;   /* the capture record stays unpublished */
    }
    p_drain_prologue(&g_storage);   /* the file sink's start step, before publication (prof_drain.c dr_start) */
    publish_capture_record(&g_storage);
    g_prof = &g_storage;
#ifdef PS3DK_PROF_WITH_AUTO
    p_auto_init(&g_storage);
#endif
    ST_REL(&g_gate, (uint32_t)G_READY);       /* step 8: publish, */
#ifdef PS3DK_PROF_WITH_WAITS
    (void)thread_begin_impl(&g_storage,"init");
#endif
    ST_REL(&g_storage.start_gate, 1u);        /* then open the start gate */
    /* quick_exit: one last drain (prof_drain.c p_quick_exit_drain).  One capture per process, so this registers once;
     * a registration failure leaves quick_exit as before (whatever the drainer last wrote). */
    (void)at_quick_exit(p_quick_exit_drain);
    if (ps3dk_prof__live_autostart_after_init)
        ps3dk_prof__live_autostart_after_init();   /* opt-in live viewer auto-start (prof_frame_hook.h) */
    return PS3DK_PROF_OK;
}

int ps3dk_prof_init(const ps3dk_prof_config *cfg) { return init_gate(cfg, NULL); }

#ifdef PS3DK_PROF_WITH_SPU
int ps3dk_prof_init_ex(const ps3dk_prof_config *cfg, const ps3dk_prof_ext_config *ext)
{
    return init_gate(cfg, ext); /* ext NULL or disabled: exactly ps3dk_prof_init */
}
#endif

/* ---- test hooks ---------------------------------------------------------------------------------------------------- */

#if defined(PS3DK_PROF_TEST_HOOKS) && defined(PS3DK_PROF_WITH_SPU)
/* I1 layout measurements (host test builds with the extension only). */
size_t ps3dk_prof__test_spu_bytes(void) { return g_storage.spu_bytes; }
size_t ps3dk_prof__test_block_bytes(void) { return g_storage.block_bytes; }
unsigned ps3dk_prof__test_ext_flags(void) { return g_storage.ext_flags; }
/* I2: the owner record of a slot (valid flag), for the accepted-only assertion */
unsigned ps3dk_prof__test_decl_acc_valid(unsigned slot)
{
    return g_storage.decl_acc && slot < g_storage.nslots ? g_storage.decl_acc[slot].valid : 0u;
}
#endif

#ifdef PS3DK_PROF_TEST_HOOKS
static cblock *self_cb(void)
{
    prof *p = ready();
    if (!p || !g_tls.slot1)
        return NULL;
    return p->slots[g_tls.slot1 - 1].cb;
}

/* Presets for the calling thread's live incarnation.  NEXT_SEQ moves the sequence forward AS IF the skipped
 * sequences had been dropped, so the capture stays consistent (a GAP covers them). */
void ps3dk_prof_test_preset(int field, uint64_t v)
{
    cblock *cb = self_cb();
    if (!cb)
        return;
    switch (field) {
    case PS3DK_PROF_TEST_NEXT_SEQ:
        if (v > cb->next_seq) {
            if (!cb->pend) {
                cb->pend = 1;
                cb->pend_first = cb->next_seq;
            }
            cb->pend_last = v - 1;
            cb->dropped += v - cb->next_seq;
            cb->next_seq = v;
        }
        break;
    case PS3DK_PROF_TEST_REFUSED: cb->refused = v; break;
    case PS3DK_PROF_TEST_REGERR: cb->regerr = v; break;
    case PS3DK_PROF_TEST_NEXT_REFUSED_ID: cb->next_refused_id = v; break;
    case PS3DK_PROF_TEST_NEXT_SPAN_ID: cb->next_span_id = v; break;
    case PS3DK_PROF_TEST_LIMIT: cb->limit = (uint32_t)v; break;
    default: break;
    }
}

uint64_t ps3dk_prof_test_read(int field)
{
    tls_state *t = &g_tls;
    prof *p = ready();
    cblock *cb = (p && t->slot1) ? p->slots[t->slot1 - 1].cb : NULL;
    switch (field) {
    case PS3DK_PROF_TEST_DEPTH: return t->depth;
    case PS3DK_PROF_TEST_REFUSED_TOP: return t->refused_top;
    case PS3DK_PROF_TEST_INCARNATION: return t->incarnation;
    case PS3DK_PROF_TEST_GENERATION: return t->generation;
    case PS3DK_PROF_TEST_SLOT: return t->slot1;
    default: break;
    }
    if (!cb || t->retired)
        return P_UNKNOWN;   /* a retired thread never reads its old slot (7) */
    switch (field) {
    case PS3DK_PROF_TEST_NEXT_SEQ: return cb->next_seq;
    case PS3DK_PROF_TEST_REFUSED: return cb->refused;
    case PS3DK_PROF_TEST_REGERR: return cb->regerr;
    case PS3DK_PROF_TEST_NEXT_REFUSED_ID: return cb->next_refused_id;
    case PS3DK_PROF_TEST_NEXT_SPAN_ID: return cb->next_span_id;
    case PS3DK_PROF_TEST_DROPPED: return cb->dropped;
    case PS3DK_PROF_TEST_LIMIT: return cb->limit;
    case PS3DK_PROF_TEST_OPEN_SPANS: return cb->open_spans;
    case PS3DK_PROF_TEST_EXHAUSTED: return cb->exhausted;
    default: return P_UNKNOWN;
    }
}

uint64_t ps3dk_prof_test_stat(int which)
{
    prof *p = ready();
    uint64_t v;
    if (which == PS3DK_PROF_TEST_STAT_GATE)
        return LD_ACQ(&g_gate);
    if (which >= PS3DK_PROF_TEST_STAT_SLOT_STATE_BASE) {
        uint32_t i = (uint32_t)(which - PS3DK_PROF_TEST_STAT_SLOT_STATE_BASE);
        if (!p || i >= p->nslots || p_lock(p, &p->thread_mutex) != 0)
            return P_UNKNOWN;
        v = p->slots[i].state;
        p_unlock(p, &p->thread_mutex);
        return v;
    }
    if (which == PS3DK_PROF_TEST_STAT_FROZEN)
        return p ? (uint64_t)LD_ACQ(&p->dr.frozen) : 0;
    if (which == PS3DK_PROF_TEST_STAT_LATCH)
        return p ? (uint64_t)LD_ACQ(&p->stop_latch) : 0;
    if (which < 0 || which >= 128)
        return P_UNKNOWN;
    return STAT_GET(which);
}
#endif
