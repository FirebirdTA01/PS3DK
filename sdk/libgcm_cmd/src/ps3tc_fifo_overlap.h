/*
 * PS3 Custom Toolchain — libgcm_cmd / ps3tc_fifo_overlap.h
 *
 * Overlapped FIFO wrap: the ring wraps without waiting for the RSX to drain,
 * whenever that is provably safe.  Internal; not installed.  Shared by the PPU
 * (ps3tc_fifo_wrap.c) and the host model test (tests/sdk/fifo-overlap-test.c).
 *
 * The drain wrap (ps3tc_fifo_wrap_protocol.h) waits for GET to reach the tail
 * and then to park at begin, so the CPU stops for the whole lap the GPU still
 * has queued, and the GPU idles until the CPU refills.  Here, at a wrap:
 *
 *   1. write JUMP-begin at the tail and publish PUT = tail (the lap up to, not
 *      including, the JUMP: the never-flushed-lap fix of the drain protocol);
 *   2. parse the retiring lap's command stream.  If it is LINEAR - only method
 *      packets and forward jumps that stay inside the lap - the GPU reads it
 *      front to back and GET only grows.  Otherwise (a CALL, a RETURN, a
 *      backward or out-of-ring jump, a malformed packet) GET can leave the
 *      lap and come back, so the wrap DRAINS instead: wait GET == tail, PUT =
 *      begin, wait GET == begin, exactly the drain protocol;
 *   3. for a linear lap, rewind current to begin at once.  While the GPU is in
 *      the old lap the CPU may write only [begin, GET - guard): every word
 *      below GET was fetched.  The writable end follows GET as it advances.
 *
 * Which lap is the GPU in?  After a wrap PUT = tail, and the GPU cannot pass
 * the JUMP until PUT moves into the new lap.  So:
 *   PUT == pending tail            -> old lap (GET in [.., tail]);
 *   otherwise GET <= PUT           -> new lap: the JUMP was taken;
 *   otherwise                      -> old lap.
 * In a linear lap GET only grows, the CPU never writes at or beyond GET - guard
 * while the old lap is live, and PUT never exceeds current, so the test cannot
 * be fooled.  (GET == begin alone is ambiguous right after a wrap: the GPU may
 * not have started the old lap.  That is why PUT is part of the test.)
 *
 * When the room is too small:
 *   - with new-lap words written, publish PUT = current (the GPU then has work,
 *     and takes the JUMP when it reaches the tail) and wait;
 *   - with current still at begin, never publish PUT = begin while the GPU may
 *     not have run the old lap (that would retract it); but once GET == tail
 *     the old lap has run completely, so releasing the JUMP (PUT = begin, wait
 *     GET == begin) is safe and frees the whole ring.  Without this a packet
 *     larger than the space below the tail would wait forever.
 *
 * Offsets are IO offsets in bytes; `need` is in bytes.
 */
#ifndef PS3TC_FIFO_OVERLAP_H
#define PS3TC_FIFO_OVERLAP_H

#include <stdint.h>

#ifndef PS3TC_NV40_JUMP_FLAG
#define PS3TC_NV40_JUMP_FLAG 0x20000000u
#endif

/* Bytes kept between the CPU's writable end and GET. */
#define PS3TC_FIFO_OVERLAP_GUARD_BYTES (32u * 4u)

typedef struct ps3tc_fifo_overlap_port {
    volatile uint32_t *put;                 /* the PUT register */
    volatile uint32_t *get;                 /* the GET register */
    void (*barrier)(void *arg);             /* full memory barrier */
    void (*store)(void *arg, uint32_t off, uint32_t word);   /* one FIFO word at an IO offset */
    uint32_t (*load)(void *arg, uint32_t off);               /* one FIFO word at an IO offset */
    void (*pause)(void *arg, uint32_t spins);                /* one wait iteration */
    void *arg;
} ps3tc_fifo_overlap_port;

typedef struct ps3tc_fifo_overlap_state {
    uint32_t begin_off;     /* JUMP target, first word of the ring */
    uint32_t end_off;       /* real end: the reserved JUMP word, not writable */
    uint32_t tail_off;      /* the pending JUMP's offset while pending */
    int pending;            /* a JUMP not yet taken by the GPU */
    uint64_t waits;         /* pause() calls */
    uint64_t drains;        /* wraps that drained (non-linear lap or no room) */
} ps3tc_fifo_overlap_state;

/* Is [begin, tail) a linear command stream?  Method headers are skipped with
 * their data; a forward jump inside the lap is followed.  Anything else -
 * CALL (low bits 2), RETURN, new-style JUMP (low bit 1) or old-style JUMP that
 * goes backward or out of the lap, a packet running past the tail - is not. */
static inline int ps3tc_fifo_lap_linear(const ps3tc_fifo_overlap_port *p,
                                        uint32_t begin, uint32_t tail)
{
    uint32_t off = begin;
    while (off < tail) {
        const uint32_t w = p->load(p->arg, off);
        if ((w & 0xe0000003u) == PS3TC_NV40_JUMP_FLAG) {           /* old-style JUMP */
            const uint32_t t = w & 0x1ffffffcu;
            if (t <= off || t > tail) return 0;
            off = t;
            continue;
        }
        if (w & 3u) return 0;                                       /* new JUMP / CALL */
        if (w & 0x00030000u) return 0;                              /* RETURN and other control words */
        {
            const uint32_t n = (w >> 18) & 0x7ffu;
            if ((w & 0xa0000000u) != 0u) return 0;                  /* unknown control bits (NI 0x40000000 is fine) */
            off += 4u + 4u * n;
        }
    }
    return off == tail;
}

static inline void ps3tc_fifo_overlap_publish(const ps3tc_fifo_overlap_port *p, uint32_t put)
{
    p->barrier(p->arg);
    *p->put = put;
    p->barrier(p->arg);
}

/* Wait until GET equals `want`. */
static inline void ps3tc_fifo_overlap_wait_get(ps3tc_fifo_overlap_state *s,
                                               const ps3tc_fifo_overlap_port *p, uint32_t want)
{
    uint32_t spins = 0;
    while (*p->get != want) { p->pause(p->arg, spins++); s->waits++; }
}

/* The writable end (exclusive) for the current lap, from GET and PUT. */
static inline uint32_t ps3tc_fifo_overlap_limit(ps3tc_fifo_overlap_state *s,
                                                const ps3tc_fifo_overlap_port *p)
{
    if (!s->pending)
        return s->end_off;
    {
        const uint32_t put = *p->put;
        const uint32_t get = *p->get;
        /* The old lap is linear (checked at the wrap), so GET outside the
         * ring means the GPU is already in the NEW lap, inside a CALL:
         * the JUMP was taken. */
        if ((put != s->tail_off && get <= put) || get < s->begin_off || get > s->end_off) {
            s->pending = 0;                 /* the GPU took the JUMP */
            return s->end_off;
        }
        if (get < s->begin_off + PS3TC_FIFO_OVERLAP_GUARD_BYTES)
            return s->begin_off;            /* nothing free yet */
        {
            /* Never let the new lap reach the old tail while the JUMP is
             * pending: then a PUT in the new lap can never equal the tail,
             * and "PUT == tail" always means the old lap. */
            uint32_t lim = get - PS3TC_FIFO_OVERLAP_GUARD_BYTES;
            const uint32_t cap = s->tail_off >= s->begin_off + PS3TC_FIFO_OVERLAP_GUARD_BYTES
                               ? s->tail_off - PS3TC_FIFO_OVERLAP_GUARD_BYTES : s->begin_off;
            if (lim > cap) lim = cap;
            return lim & ~3u;
        }
    }
}

/* Make room for `need` bytes at *cur.  On return *cur may have moved to begin
 * (a wrap) and the result is a writable end with *cur + need <= end.  The
 * caller sets ctx->current / ctx->end from them. */
static inline uint32_t ps3tc_fifo_overlap_reserve(ps3tc_fifo_overlap_state *s,
                                                  const ps3tc_fifo_overlap_port *p,
                                                  uint32_t *cur, uint32_t need)
{
    uint32_t spins = 0;
    for (;;) {
        if (!s->pending && *cur + need > s->end_off) {
            const uint32_t tail = *cur;
            const int linear = ps3tc_fifo_lap_linear(p, s->begin_off, tail);
            p->store(p->arg, tail, s->begin_off | PS3TC_NV40_JUMP_FLAG);
            ps3tc_fifo_overlap_publish(p, tail);
            *cur = s->begin_off;
            if (!linear) {
                /* Drain: the lap's control flow cannot be bounded by GET. */
                ps3tc_fifo_overlap_wait_get(s, p, tail);
                ps3tc_fifo_overlap_publish(p, s->begin_off);
                ps3tc_fifo_overlap_wait_get(s, p, s->begin_off);
                s->drains++;
                return s->end_off;
            }
            s->tail_off = tail;
            s->pending = 1;
        }
        {
            const uint32_t lim = ps3tc_fifo_overlap_limit(s, p);
            if (*cur + need <= lim)
                return lim;
            if (!s->pending)
                continue;                   /* JUMP taken: real end, maybe wrap */
        }
        if (*cur != s->begin_off) {
            /* New-lap words exist: hand them to the GPU (this also releases
             * the JUMP once the GPU reaches the tail) and wait for GET. */
            if (*p->put != *cur)
                ps3tc_fifo_overlap_publish(p, *cur);
        } else if (*p->get == s->tail_off) {
            /* Nothing written in the new lap and the old lap has run to the
             * tail: release the JUMP and let the GPU park at begin. */
            ps3tc_fifo_overlap_publish(p, s->begin_off);
            ps3tc_fifo_overlap_wait_get(s, p, s->begin_off);
            s->pending = 0;
            s->drains++;
            continue;
        }
        p->pause(p->arg, spins++);
        s->waits++;
    }
}

#endif /* PS3TC_FIFO_OVERLAP_H */
