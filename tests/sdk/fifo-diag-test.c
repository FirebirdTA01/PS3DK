/*
 * PS3 Custom Toolchain — tests/sdk / fifo-diag-test.c
 *
 * Host test for the FIFO ring-wait diagnostic rate limit
 * (sdk/libgcm_cmd/src/ps3tc_fifo_diag.h).  Each check prints
 * "NAME=ok" or "NAME=FAIL" and the first FAIL makes the process exit 1.
 *
 *   short    wait_us under the minimum must not print.
 *   first    a fresh state and a wait at the minimum must print.
 *   period   just under a 2 s window after a print must not print.
 *   next     exactly at the window boundary may print again.
 *   mossbrook a 240 s continuous wait, stepped 30 us at a time, must print
 *             exactly 120 lines (one at 100 ms, then every 2 s).
 *
 * The two mutants (no-period, no-min) are built from a sed-edited copy of the
 * header by the .sh, and each must flip exactly its own check to FAIL.
 */
#include <stdint.h>
#include <stdio.h>

#include "ps3tc_fifo_diag.h"

static int fails;

static void ck(const char *name, int ok)
{
    printf("%s=%s\n", name, ok ? "ok" : "FAIL");
    if (!ok) fails++;
}

int main(void)
{
    ps3tc_fifo_diag d;

    /* (a) a fresh state, just under the minimum: must not print. */
    d = (ps3tc_fifo_diag){0, 0};
    ck("short", ps3tc_fifo_diag_should_print(&d, 0, 99999) == 0);

    /* (b) a fresh state, the first wait reaching the minimum: must print. */
    d = (ps3tc_fifo_diag){0, 0};
    ck("first", ps3tc_fifo_diag_should_print(&d, 5000000ull, 100000) == 1);

    /* (c) just under one period after that first print: must not print. */
    ck("period", ps3tc_fifo_diag_should_print(&d, 6999999ull, 500000) == 0);

    /* (d) exactly at the period boundary: may print again. */
    ck("next", ps3tc_fifo_diag_should_print(&d, 7000000ull, 4500000ull) == 1);

    /* (e) a continuous 240 s wait, re-anchored every 30 us, must print
     * exactly 120 lines (one at 100 ms, then one every 2 s). */
    d = (ps3tc_fifo_diag){0, 0};
    unsigned long long lines = 0, i;
    for (i = 0; i <= 240000000ull; i += 30)
        if (ps3tc_fifo_diag_should_print(&d, i, i))
            lines++;
    ck("mossbrook", lines == 120);

    if (fails) {
        printf("fifo-diag: FAIL (%d check(s))\n", fails);
        return 1;
    }
    printf("fifo-diag: PASS\n");
    return 0;
}
