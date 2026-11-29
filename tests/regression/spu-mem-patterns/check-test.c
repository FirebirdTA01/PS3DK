/* spu-mem-patterns: host test of check.h's mp_validate (built with the host C compiler, not part of the SPU row).
 * usage: cc -std=c11 -Wall -Werror -o check-test check-test.c && ./check-test   (exit 0 = every case as expected)
 * A complete, self-consistent synthetic block must validate; each malformed variant must be refused. */
#include <stdio.h>
#include <string.h>

#include "check.h"

static mp_results_t good(void)
{
    mp_results_t r;
    memset(&r, 0, sizeof r);
    r.magic = MP_MAGIC;
    r.version = MP_VERSION;
    for (int k = 0; k < MP_KINDS; k++)
        for (int a = 0; a < 2; a++)
            r.ncases_by[k][a] = mp_expect_cases[k];
    r.ncases = MP_EXPECT_TOTAL;
    r.reps = MP_REPS;
    r.ntimes = MP_EXPECT_NTIMES;
    for (uint32_t i = 0; i < MP_EXPECT_NTIMES; i++) {
        mp_time_t *t = &r.times[i];
        t->kind = mp_expect_cfg[i / 6].kind; t->sa = mp_expect_cfg[i / 6].sa; t->da = mp_expect_cfg[i / 6].da;
        t->len = mp_expect_tlens[i % 6];
        t->first_off = t->first_on = 100; t->min_off = t->min_on = 90; t->med_off = t->med_on = 95;
    }
    return r;
}

static int failures;

static void expect(const char *name, mp_results_t r, int32_t exit_status, int want)
{
    char why[160] = "";
    int got = mp_validate(&r, exit_status, why, sizeof why);
    printf("%s %-36s validate=%d want=%d %s\n", got == want ? "PASS" : "FAIL", name, got, want, why);
    if (got != want)
        failures++;
}

int main(void)
{
    mp_results_t r;
    expect("valid", good(), 0, 0);
    r = good(); r.failmask = 1u << 3; r.nfailed = 1; r.ff_kind = 1; r.ff_arm = 1;
    expect("valid failure (mask matches exit)", r, (int32_t)(1u << 3), 0);
    r = good(); r.magic ^= 1; expect("bad magic", r, 0, 1);
    r = good(); r.version = 1; expect("old version", r, 0, 1);
    r = good(); r.ncases = 1; r.ncases_by[0][0] = 1; expect("one case", r, 0, 1);
    r = good(); r.ncases_by[MP_MOVE_U8][1]--; r.ncases--; expect("one move case missing", r, 0, 1);
    r = good(); r.ncases = 10691; expect("total disagrees with per-kind", r, 0, 1);
    r = good(); r.nfailed = 1; expect("nfailed 1 with mask 0", r, 0, 1);
    r = good(); r.failmask = 1u << 2; r.nfailed = 1; expect("mask != exit", r, 0, 1);
    r = good(); r.failmask = 1u << 16; r.nfailed = 1; expect("illegal mask bit", r, (int32_t)(1u << 16), 1);
    r = good(); r.failmask = 1u << 3; r.nfailed = 1; r.ff_kind = 0; r.ff_arm = 0; expect("first failure not in mask", r, (int32_t)(1u << 3), 1);
    r = good(); r.failmask = 1u << 3; r.nfailed = 1; r.ff_kind = 9; expect("first failure kind out of range", r, (int32_t)(1u << 3), 1);
    r = good(); r.reps = 0; expect("no reps", r, 0, 1);
    r = good(); r.ntimes = 0; expect("no timing", r, 0, 1);
    r = good(); r.ntimes = 71; expect("one timing record short", r, 0, 1);
    r = good(); r.times[5].len = 8192; expect("timing record off schedule", r, 0, 1);
    r = good(); r.times[7].kind = MP_MOVE_U8; expect("timing record wrong kind", r, 0, 1);
    r = good(); r.times[3].sat_on = MP_REPS + 1; expect("saturation count > reps", r, 0, 1);
    r = good(); r.times[2].min_off = 200; expect("min > median", r, 0, 1);
    printf("check-test: %d failures\n", failures);
    return failures ? 1 : 0;
}
