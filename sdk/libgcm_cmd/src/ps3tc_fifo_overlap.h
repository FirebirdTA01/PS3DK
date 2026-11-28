/*
 * PS3 Custom Toolchain — libgcm_cmd / ps3tc_fifo_overlap.h
 *
 * Overlapped FIFO wrap: the ring wraps without waiting for the RSX to drain.
 * Internal; not installed.  Shared by the PPU (ps3tc_fifo_wrap.c) and the
 * host model test (tests/sdk/fifo-overlap-test.c).
 *
 * The drain wrap (ps3tc_fifo_wrap_protocol.h) waits for GET to reach the tail
 * and then to park at begin, so the CPU stops for the whole lap the GPU still
 * has queued, and the GPU idles until the CPU refills.  Here:
 *
 *   wrap   write JUMP-begin at the tail, publish PUT = tail (the lap up to,
 *          not including, the JUMP: the never-flushed-lap fix of the drain
 *          protocol is kept), and rewind current to begin at once;
 *   limit  while the GPU is still in the old lap, the CPU may write only
 *          [begin, GET - guard): every word below GET was already fetched.
 *          The writable end follows GET as the GPU advances;
 *   done   once the GPU has taken the JUMP, the old lap is consumed and the
 *          writable end is the real end of the ring again.
 *
 * Which lap is the GPU in?  After a wrap PUT = tail, and the GPU cannot pass
 * the JUMP until PUT moves into the new lap.  So:
 *   PUT == pending tail            -> old lap (GET in [.., tail]);
 *   otherwise GET <= PUT           -> new lap: the JUMP was taken;
 *   otherwise                      -> old lap.
 * This cannot be fooled: the CPU never writes at or beyond GET - guard while
 * the old lap is live, PUT never exceeds current, and in the old lap GET only
 * grows.  (GET == begin alone is ambiguous right after a wrap: the GPU may
 * not have started the old lap yet.  That is why PUT is part of the test.)
 *
 * When the room is too small the CPU publishes PUT = current (so the GPU has
 * work and can take the JUMP) and waits; that is the only wait, and it
 * happens only when the CPU is a whole ring ahead of the GPU.
 *
 * Offsets are IO offsets in bytes; `need` is in bytes.
 */
#ifndef PS3TC_FIFO_OVERLAP_H
#define PS3TC_FIFO_OVERLAP_H

#include <stdint.h>

#ifndef PS3TC_NV40_JUMP_FLAG
#define PS3TC_NV40_JUMP_FLAG 0x20000000u
#endif

/* Words kept between the CPU's writable end and GET. */
#define PS3TC_FIFO_OVERLAP_GUARD_BYTES (32u * 4u)

typedef struct ps3tc_fifo_overlap_port {
    volatile uint32_t *put;                 /* the PUT register */
    volatile uint32_t *get;                 /* the GET register */
    void (*barrier)(void *arg);             /* full memory barrier */
    /* store one FIFO word at an IO offset (the JUMP) */
    void (*store)(void *arg, uint32_t off, uint32_t word);
    /* one wait iteration; the host model advances its consumer here */
    void (*pause)(void *arg, uint32_t spins);
    void *arg;
} ps3tc_fifo_overlap_port;

typedef struct ps3tc_fifo_overlap_state {
    uint32_t begin_off;     /* JUMP target, first word of the ring */
    uint32_t end_off;       /* real end: the reserved JUMP word, not writable */
    uint32_t tail_off;      /* the pending JUMP's offset while pending */
    int pending;            /* a JUMP not yet taken by the GPU */
    uint64_t waits;         /* pause() calls, for the statistics */
} ps3tc_fifo_overlap_state;

/* The writable end (exclusive) for the current lap, from GET and PUT. */
static inline uint32_t ps3tc_fifo_overlap_limit(ps3tc_fifo_overlap_state *s,
                                                const ps3tc_fifo_overlap_port *p)
{
    if (!s->pending)
        return s->end_off;
    {
        const uint32_t put = *p->put;
        const uint32_t get = *p->get;
        if (put != s->tail_off && get <= put) {
            s->pending = 0;                 /* the GPU took the JUMP */
            return s->end_off;
        }
        if (get < s->begin_off + PS3TC_FIFO_OVERLAP_GUARD_BYTES)
            return s->begin_off;            /* nothing free yet */
        {
            uint32_t lim = get - PS3TC_FIFO_OVERLAP_GUARD_BYTES;
            if (lim > s->tail_off) lim = s->tail_off;
            return lim & ~3u;
        }
    }
}

/* Make room for `need` bytes at *cur.  On return *cur may have moved to
 * begin (a wrap), and the result is a writable end with *cur + need <= end.
 * The caller sets ctx->current / ctx->end from them. */
static inline uint32_t ps3tc_fifo_overlap_reserve(ps3tc_fifo_overlap_state *s,
                                                  const ps3tc_fifo_overlap_port *p,
                                                  uint32_t *cur, uint32_t need)
{
    uint32_t spins = 0;
    for (;;) {
        if (!s->pending && *cur + need > s->end_off) {
            /* Wrap: the JUMP goes at current; publish the lap up to it. */
            s->tail_off = *cur;
            p->store(p->arg, *cur, s->begin_off | PS3TC_NV40_JUMP_FLAG);
            p->barrier(p->arg);
            *p->put = *cur;
            p->barrier(p->arg);
            s->pending = 1;
            *cur = s->begin_off;
        }
        {
            const uint32_t lim = ps3tc_fifo_overlap_limit(s, p);
            if (*cur + need <= lim)
                return lim;
            if (!s->pending)
                continue;                   /* JUMP taken: real end, maybe wrap */
        }
        /* Not enough room while the old lap is live: give the GPU the work
         * written so far (this also releases the JUMP once PUT leaves the
         * tail) and wait for GET to move.  Never with current still at
         * begin: PUT = begin would retract the published old lap (PUT =
         * tail), and with GET still at begin (an old lap the GPU has not
         * started) the lap would never run and would look taken. */
        if (*cur != s->begin_off && *p->put != *cur) {
            p->barrier(p->arg);
            *p->put = *cur;
            p->barrier(p->arg);
        }
        p->pause(p->arg, spins++);
        s->waits++;
    }
}

#endif /* PS3TC_FIFO_OVERLAP_H */
