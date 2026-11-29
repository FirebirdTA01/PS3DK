/*
 * PS3 Custom Toolchain — libgcm_cmd / ps3tc_fifo_wrap.c
 *
 * Native FIFO-wrap callback — replaces the firmware default installed
 * by cellGcmInit / gcmInitBodyEx.
 *
 * The ring wraps in two phases - publish the lap up to the tail JUMP and
 * wait for GET to reach it, then release the JUMP and wait for GET to park at
 * begin.  See ps3tc_fifo_wrap_protocol.h for the protocol and for the
 * command-loss defect of the one-phase version it replaces (t_38e8bf5a).
 */

#include <stdint.h>
#include <stdio.h>
#include <sys/timer.h>
#include <sys/systime.h>
#include <sys/lv2_types.h>
#include <ppu-asm.h>
#include <rsx/gcm_sys.h>
#include <cell/gcm/ps3tc_fifo_wrap.h>

#include "ps3tc_fifo_wrap_protocol.h"
#include "ps3tc_fifo_overlap.h"
#include "ps3tc_fifo_diag.h"
#ifdef PS3TC_PROF_AUTO
#include "ps3tc_prof_auto.h"
#endif
#ifdef PS3TC_FIFO_OBSERVE
#include "ps3tc_fifo_observe.h"
#endif

/* Wrap statistics (ps3tc_fifo_wrap_stats).  The callback runs on the thread
 * that emits into the context, so plain counters suffice; ticks are
 * timebase ticks, converted when read. */
static uint64_t wrap_count, wrap_ticks, wrap_max_ticks;

/* Timebase ticks to microseconds without overflowing: ticks * 1000000
 * alone wraps past about 1.8e13 ticks (some 64 hours of accumulated wait at
 * 79.8 MHz). */
static uint64_t ticks_to_us(uint64_t ticks, uint64_t hz)
{
    return (ticks / hz) * 1000000ull + (ticks % hz) * 1000000ull / hz;
}

/* Shared diagnostic rate limit for both pause hooks (ps3tc_fifo_pause and
 * ps3tc_fifo_overlap_pause): a wait of 100 ms or more prints at most once
 * every 2 s, so a minutes-long GPU-bound wait no longer prints every ~30 ms.
 * The callback runs only on the context owner thread, so a plain gate suffices. */
static ps3tc_fifo_diag g_fifo_diag;
/* The overlapped pause hook reads the raw timebase itself (its arg is the
 * control register, not the ps3tc_fifo_wait the drain hook carries).  The
 * frequency comes from one syscall and is remembered (read once, while it is
 * still 0); the wait-start timebase is stamped at the first pause of a wait
 * (spins == 0), so the wait length measures from that wait's start. */
static uint64_t g_fifo_ov_hz;
static uint64_t g_fifo_ov_start;

/* What one wrap's waits need: the control register, and the timebase
 * frequency for the protocol's clock.  The frequency comes from a syscall,
 * so the callback reads it once per wrap, before the waits, and the wait
 * loop makes none.  Each wrap fills its own copy on its stack and nothing
 * is kept between calls. */
typedef struct {
    gcmControlRegister volatile *ctrl;
    uint64_t hz;                    /* 0 if the syscall gave no frequency */
#ifdef PS3TC_FIFO_OBSERVE
    ps3tc_fifo_obs_wrap obs;        /* the observed wrap's frozen offsets */
#endif
#ifdef PS3TC_PROF_AUTO
    gcmContextData *context;
#endif
} ps3tc_fifo_wait;

#ifdef PS3TC_PROF_AUTO
static uint32_t ps3tc_fifo_publish_before(void *arg)
{
    return ps3dk_prof__auto_publish_before(((ps3tc_fifo_wait *)arg)->context);
}

static void ps3tc_fifo_publish_after(void *arg, uint32_t frontier)
{
    ps3dk_prof__auto_publish_after(((ps3tc_fifo_wait *)arg)->context, frontier);
}
#endif

#ifdef PS3TC_FIFO_OBSERVE
/* The observed variant (libgcm_cmd_prof_fifo.a): the bridge state of
 * ps3tc_fifo_observe.h.  Written by install/remove and read by the callback,
 * all on the context owner thread (the bridge's precondition), so plain
 * fields suffice. */
static ps3tc_fifo_obs_state g_obs;
static const void *g_account_begin, *g_account_end;
static uint32_t g_account_begin_off;
static gcmControlRegister volatile *g_account_control;

static uint64_t ps3tc_fifo_tb(void *arg)
{
    uint64_t tb;
    (void)arg;
    /* Order the issuing PPU's instruction execution around this observation.
     * sync covers prior storage instructions; isync prevents later accesses
     * starting before mftb completes. Neither stamp proves RSX completion.
     * The memory clobber also prevents compiler motion of memory accesses. */
    __asm__ __volatile__("sync\n\tmftb %0\n\tisync"
                         : "=r"(tb) : : "memory");
    return tb;
}

static void ps3tc_fifo_observe_phase(void *arg, unsigned int kind, uint64_t tb_before, uint64_t tb_after)
{
    ps3tc_fifo_obs_emit(&g_obs, kind, tb_before, tb_after, &((const ps3tc_fifo_wait *)arg)->obs);
}
#endif

/* The protocol's clock, in microseconds from the timebase origin.  The
 * function-pointer form lets the host model install its own clock. */
static uint64_t ps3tc_fifo_now_us(void *arg)
{
    const ps3tc_fifo_wait *w = (const ps3tc_fifo_wait *)arg;
    return w->hz ? ticks_to_us(__builtin_ppc_get_timebase(), w->hz) : 0;
}

static void ps3tc_fifo_sync(void *arg)
{
    (void)arg;
    __asm__ __volatile__ ("sync" ::: "memory");
}

/* Wait iteration hook.  The protocol passes the phase (1 or 2) and how
 * long (in microseconds, measured from the start of THAT phase's wait)
 * the wait has already lasted.  The old signature used want/spins only
 * and the diagnostic said nothing about which phase or for how long -
 * a 29 s phase-1 wait during a game's world load looked identical to a
 * later stall.  The rate limit (print every 1024 spins) and the
 * 30-us sleep are unchanged.  Phase 1 = waiting for GET == tail: the
 * lap is retired up to the JUMP, which is not fetched yet; phase 2 = the
 * JUMP is released, and the wait is for the GPU to fetch it and park at
 * begin (GET == begin). */
static void ps3tc_fifo_pause(void *arg, uint32_t want, uint32_t spins,
                             unsigned int phase, uint64_t elapsed_us)
{
    gcmControlRegister volatile *ctrl = ((const ps3tc_fifo_wait *)arg)->ctrl;
    if (ps3tc_fifo_diag_should_print(&g_fifo_diag, ps3tc_fifo_now_us(arg), elapsed_us))
        printf("PS3TC-FIFO-WRAP phase %u waiting for GET=0x%lx: get=0x%lx put=0x%lx (%lu ms)\n",
               (unsigned)phase, (unsigned long)want, (unsigned long)ctrl->get,
               (unsigned long)ctrl->put, (unsigned long)(elapsed_us / 1000ull));
    sys_timer_usleep(30);
}

/*
 * Return contract, and why the waits are unbounded: the reserve macro
 * (RSX_CONTEXT_CURRENT_BEGIN) treats a nonzero return by RETURNING WITHOUT
 * EMITTING - the packet is silently dropped.  So a wait that gave up and
 * returned an error would turn a stall into silent command loss, the very
 * defect this fixes.  The waits spin with periodic diagnostics instead, and
 * the one condition that cannot be satisfied at all - a reserve larger than
 * the empty ring - halts rather than returning.
 *
 * NOT changed by this fix, and still silent drops through that contract: a
 * NULL context, a NULL begin/current, and an address that does not map to
 * an IO offset return -1 as before.  None is reachable from a context that
 * cellGcmInit set up.
 */
#if !defined(PS3TC_PROF_AUTO) && !defined(PS3TC_FIFO_OBSERVE)
/* Overlapped wrap (ps3tc_fifo_overlap.h) for the default build: the ring
 * wraps without draining the RSX.  The profiled builds keep the drain wrap
 * below; their FIFO accounting assumes ctx->end stays the real end.
 * One context: the one the callback was installed on. */
static ps3tc_fifo_overlap_state g_ov;
static gcmContextData *g_ov_ctx;
static uint32_t *g_ov_real_end, *g_ov_begin;

static void ps3tc_fifo_overlap_store(void *arg, uint32_t off, uint32_t word)
{
    (void)arg;
    *(volatile uint32_t *)(uintptr_t)(g_ov_ctx->begin + (off - g_ov.begin_off) / 4u) = word;
}

static uint32_t ps3tc_fifo_overlap_load(void *arg, uint32_t off)
{
    (void)arg;
    return *(volatile const uint32_t *)(uintptr_t)(g_ov_ctx->begin + (off - g_ov.begin_off) / 4u);
}

static void ps3tc_fifo_overlap_pause(void *arg, uint32_t spins)
{
    gcmControlRegister volatile *ctrl = (gcmControlRegister volatile *)arg;
    uint64_t now = __builtin_ppc_get_timebase();
    /* `spins` starts at 0 for each wait (the reserve loop re-anchors it),
     * so the first call of a wait is its start: stamp it and remember the
     * timebase frequency.  Wait length = since the stamp. */
    if (spins == 0u) {
        if (g_fifo_ov_hz == 0u)
            g_fifo_ov_hz = sysGetTimebaseFrequency();
        g_fifo_ov_start = now;
    }
    if (g_fifo_ov_hz) {
        uint64_t now_us = ticks_to_us(now, g_fifo_ov_hz);
        uint64_t wait_us = ticks_to_us(now - g_fifo_ov_start, g_fifo_ov_hz);
        if (ps3tc_fifo_diag_should_print(&g_fifo_diag, now_us, wait_us))
            printf("PS3TC-FIFO-WRAP waiting for ring space: get=0x%lx put=0x%lx%c",
                   (unsigned long)ctrl->get, (unsigned long)ctrl->put, 10);
    }
    sys_timer_usleep(30);
}

static int32_t ps3tc_fifo_overlap_callback(gcmContextData *ctx, uint32_t count)
{
    if (ctx != g_ov_ctx || !g_ov_real_end || ctx->begin != g_ov_begin || ctx->end > g_ov_real_end ||
        ctx->current < ctx->begin || ctx->current > g_ov_real_end) {
        /* A context or buffer we have not seen (cellGcmInit, or the app moved
         * the context to another buffer): learn its real end now.  Our own
         * lowered end is never above the real end, so a larger end, a new
         * begin, or current outside the ring means a new buffer. */
        uint32_t b = 0, e = 0;
        if (gcmAddressToOffset((void *)ctx->begin, &b) != 0 ||
            gcmAddressToOffset((void *)ctx->end, &e) != 0)
            return -1;
        g_ov_ctx = ctx; g_ov_real_end = ctx->end; g_ov_begin = ctx->begin;
        g_ov = (ps3tc_fifo_overlap_state){ b, e, 0u, 0, 0u, 0u };
    }
    /* The empty-ring contract of the drain wrap: anything up to the whole ring
     * fits (the reserve drains when the guard cannot fit as well). */
    if ((uint64_t)(g_ov_real_end - ctx->begin) < (uint64_t)count) {
        printf("PS3TC-FIFO-WRAP: reserve of %lu words exceeds the %lu-word ring; halting%c",
               (unsigned long)count, (unsigned long)(g_ov_real_end - ctx->begin), 10);
        __builtin_trap();
    }
    gcmControlRegister volatile *ctrl = gcmGetControlRegister();
    const ps3tc_fifo_overlap_port port = {
        &ctrl->put, &ctrl->get, ps3tc_fifo_sync, ps3tc_fifo_overlap_store,
        ps3tc_fifo_overlap_load, ps3tc_fifo_overlap_pause, (void *)ctrl
    };
    uint32_t cur = g_ov.begin_off + (uint32_t)((ctx->current - ctx->begin) * 4u);
    const uint32_t before = cur;
    const uint64_t t0 = __builtin_ppc_get_timebase();
    const uint64_t w0 = g_ov.waits + g_ov.drains;
    const uint32_t end = ps3tc_fifo_overlap_reserve(&g_ov, &port, &cur, count * 4u);
    const uint64_t ticks = __builtin_ppc_get_timebase() - t0;
    if (cur != before || g_ov.waits + g_ov.drains != w0) {   /* count wraps and real waits, not cheap limit raises */
        if (cur < before) wrap_count++;
        wrap_ticks += ticks;
        if (ticks > wrap_max_ticks) wrap_max_ticks = ticks;
    }
    ctx->current = ctx->begin + (cur - g_ov.begin_off) / 4u;
    ctx->end = ctx->begin + (end - g_ov.begin_off) / 4u;
    return 0;
}
#endif

int32_t ps3tc_fifo_wrap_callback(gcmContextData *ctx, uint32_t count)
{
    if (!ctx || !ctx->begin || !ctx->current) return -1;
#if !defined(PS3TC_PROF_AUTO) && !defined(PS3TC_FIFO_OBSERVE)
    return ps3tc_fifo_overlap_callback(ctx, count);
#endif

#ifdef PS3TC_PROF_AUTO
    /* Before the JUMP position is known: the observer may append a report-ring
     * flush at current and restore the end it lowered.  Everything below
     * re-reads the context; no pointer or end from before this call is used. */
    ps3dk_prof__auto_prewrap(ctx);
#endif
    volatile uint32_t *const tail = (volatile uint32_t *)ctx->current;
    uint32_t begin_off = 0;   /* offset of ctx->begin (the JUMP target) */
    uint32_t tail_off  = 0;   /* offset of the word the JUMP goes into  */
    if (!tail || gcmAddressToOffset((void *)ctx->begin, &begin_off) != 0)
        return -1;
    if (gcmAddressToOffset((void *)tail, &tail_off) != 0)
        return -1;

    /* After the wrap the reserve resumes at begin; a request that does not
     * fit the EMPTY ring would be written past end.  count is in words. */
    if ((uint64_t)(ctx->end - ctx->begin) < (uint64_t)count) {
        printf("PS3TC-FIFO-WRAP: reserve of %lu words exceeds the %lu-word ring; halting\n",
               (unsigned long)count, (unsigned long)(ctx->end - ctx->begin));
        __builtin_trap();
    }

    ps3tc_fifo_wait wait = { gcmGetControlRegister(), sysGetTimebaseFrequency()
#ifdef PS3TC_FIFO_OBSERVE
                             , { 0u, 0u, 0u, 0u }
#endif
#ifdef PS3TC_PROF_AUTO
                             , ctx
#endif
    };
    gcmControlRegister volatile *ctrl = wait.ctrl;
#ifdef PS3TC_FIFO_OBSERVE
    /* WRAP_ENTER: after every check that can return or halt, before the tail
     * JUMP store.  Only the registered context is observed. */
    const int observed = g_obs.reg.event && g_obs.ctx == (const void *)ctx;
    wait.obs = (ps3tc_fifo_obs_wrap){ begin_off, tail_off, count, 0u };
    if (observed) {
        const uint64_t t = ps3tc_fifo_tb(NULL);
        ps3tc_fifo_obs_emit(&g_obs, PS3TC_FIFO_B_WRAP_ENTER, t, t, &wait.obs);
    }
#endif
    const ps3tc_fifo_port port = {
        &ctrl->put, &ctrl->get, ps3tc_fifo_sync, ps3tc_fifo_now_us,
        ps3tc_fifo_pause, &wait
#ifdef PS3TC_FIFO_OBSERVE
        , observed ? ps3tc_fifo_observe_phase : NULL, ps3tc_fifo_tb
#endif
#ifdef PS3TC_PROF_AUTO
        , ps3tc_fifo_publish_before, ps3tc_fifo_publish_after
#endif
    };
    const uint64_t t0 = __builtin_ppc_get_timebase();
    ps3tc_fifo_wrap_protocol(tail, tail_off, begin_off, &port);
    const uint64_t ticks = __builtin_ppc_get_timebase() - t0;
    wrap_count++;
    wrap_ticks += ticks;
    if (ticks > wrap_max_ticks)
        wrap_max_ticks = ticks;

    ctx->current = ctx->begin;
#ifdef PS3TC_FIFO_OBSERVE
    if (observed) {
        const uint64_t t = ps3tc_fifo_tb(NULL);
        ps3tc_fifo_obs_emit(&g_obs, PS3TC_FIFO_B_WRAP_EXIT, t, t, &wait.obs);
    }
#endif
    return 0;
}

void ps3tc_fifo_wrap_stats(uint64_t *wraps, uint64_t *stall_us, uint64_t *max_stall_us)
{
    const uint64_t hz = sysGetTimebaseFrequency();
    if (wraps)
        *wraps = wrap_count;
    if (stall_us)
        *stall_us = hz ? ticks_to_us(wrap_ticks, hz) : 0;
    if (max_stall_us)
        *max_stall_us = hz ? ticks_to_us(wrap_max_ticks, hz) : 0;
}

void ps3tc_fifo_wrap_stats_reset(void)
{
    wrap_count = 0;
    wrap_ticks = 0;
    wrap_max_ticks = 0;
}

void ps3tc_fifo_wrap_install(gcmContextData *ctx)
{
    if (!ctx) return;
#if !defined(PS3TC_PROF_AUTO) && !defined(PS3TC_FIFO_OBSERVE)
    g_ov_ctx = NULL; g_ov_real_end = NULL; g_ov_begin = NULL;   /* learnt at the first callback */
#endif
    ctx->callback = (gcmContextCallback)(uintptr_t)lv2_fn_to_callback_ea(ps3tc_fifo_wrap_callback);
}

#ifdef PS3TC_PROF_AUTO
int ps3tc_fifo_wrap_native(const struct _gcmCtxData *ctx)
{
    return ctx && ctx->callback == (gcmContextCallback)(uintptr_t)lv2_fn_to_callback_ea(ps3tc_fifo_wrap_callback);
}
#endif

#ifdef PS3TC_FIFO_OBSERVE
/* The bridge (ps3tc_fifo_observe.h), on the quiescent context owner.  The ring
 * offsets are validated once here: both ends map, are 4-aligned, below the
 * JUMP bit, and the IO extent equals the effective-address extent. */
int ps3tc_fifo_observe_install(struct _gcmCtxData *ctx, const ps3tc_fifo_observer *obs,
                               uint32_t *begin_off, uint32_t *end_off)
{
    uint32_t b = 0, e = 0;
    if (!ctx || !ctx->begin || !ctx->end)
        return -1;
    if (gcmAddressToOffset((void *)ctx->begin, &b) != 0 || gcmAddressToOffset((void *)ctx->end, &e) != 0)
        return -1;
    int rc = ps3tc_fifo_obs_install(&g_obs, ctx, obs, b, e,
                                  (uint64_t)((uintptr_t)(void *)ctx->end - (uintptr_t)(void *)ctx->begin),
                                  begin_off, end_off);
    if (rc == 0) {
        g_account_begin = ctx->begin; g_account_end = ctx->end;
        g_account_begin_off = b;
        g_account_control = gcmGetControlRegister();
    }
    return rc;
}

int ps3tc_fifo_observe_remove(struct _gcmCtxData *ctx, const ps3tc_fifo_observer *obs)
{
    return ps3tc_fifo_obs_remove(&g_obs, ctx, obs);
}

int ps3tc_fifo_observe_account_snapshot(struct _gcmCtxData *ctx, uint32_t *current, uint32_t *put)
{
    uintptr_t c, b, e;
    if (!ctx || !current || !put || !g_obs.reg.event || g_obs.ctx != ctx || !g_account_control ||
        ctx->callback != (gcmContextCallback)(uintptr_t)lv2_fn_to_callback_ea(ps3tc_fifo_wrap_callback) ||
        ctx->begin != g_account_begin) return -1;
#ifdef PS3TC_PROF_AUTO
    if (!ps3dk_prof__auto_fifo_end_known(ctx, g_account_end, ctx->end)) return -1;
#else
    if (ctx->end != g_account_end) return -1;
#endif
    c = (uintptr_t)(void *)ctx->current; b = (uintptr_t)g_account_begin; e = (uintptr_t)(void *)ctx->end;
    if (((c | e) & 3u) || e < b || e > (uintptr_t)g_account_end || c < b || c > e) return -1;
    *current = g_account_begin_off + (uint32_t)(c - b);
    *put = g_account_control->put;
    return 0;
}
uint64_t ps3tc_fifo_observe_suppressed(void) { return g_obs.suppressed; }
#endif
