/*
 * PS3 Custom Toolchain — libgcm_cmd / ps3tc_fifo_diag.h
 *
 * Pure rate limit for the FIFO ring-wait diagnostic (ps3tc_fifo_wrap.c).
 * Both pause hooks (the drain wrap's ps3tc_fifo_pause and the overlapped
 * wrap's ps3tc_fifo_overlap_pause) share one diagnostic stream, so a wait of
 * 100 ms or more prints at most once per window of 2 s: a GPU-bound game that
 * waits for minutes no longer prints every 1024 spins (~30 ms).  Waits shorter
 * than the minimum print nothing.
 *
 * Header-only, stdint-only: the host diagnostic test builds it directly.  The
 * caller supplies a monotone non-decreasing now in microseconds; the helper
 * keeps no clock and touches no PS3 header.
 */
#ifndef PS3TC_FIFO_DIAG_H
#define PS3TC_FIFO_DIAG_H

#include <stdint.h>

/* A wait must reach this length before its first diagnostic. */
#define PS3TC_FIFO_DIAG_MIN_WAIT_US 100000ull
/* Once printed, the same stream waits this long before it may print again. */
#define PS3TC_FIFO_DIAG_PERIOD_US 2000000ull

typedef struct {
    uint64_t last_us;      /* now_us of the last line printed */
    unsigned printed;      /* a line has been printed from this stream yet */
} ps3tc_fifo_diag;

/* Decide whether this pause iteration prints.  Returns 0 and prints nothing
 * while the wait is under the minimum; 0 again until the period since the
 * last line has elapsed; 1 otherwise, recording that line's time. */
static inline int ps3tc_fifo_diag_should_print(ps3tc_fifo_diag *d,
                                               uint64_t now_us, uint64_t wait_us)
{
    if (wait_us < PS3TC_FIFO_DIAG_MIN_WAIT_US) return 0;
    if (d->printed && now_us - d->last_us < PS3TC_FIFO_DIAG_PERIOD_US) return 0;
    d->printed = 1;
    d->last_us = now_us;
    return 1;
}

#endif /* PS3TC_FIFO_DIAG_H */
