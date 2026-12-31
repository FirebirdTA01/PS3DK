/* Exit can run after stdio cleanup. Format on the stack without stdio,
 * allocation or locks. Only the normal exit path writes these records. */
#ifndef PS3DK_RUN_EXIT_JOURNAL_H
#define PS3DK_RUN_EXIT_JOURNAL_H

#include <stdint.h>
#include <string.h>

#define PRN_JOURNAL_ARG "--ps3dk-exit-journal"
#define PRN_LITERAL_ARG "--ps3dk-literal"

static inline int prn_strip_run_args(int *argc, const char **argv, int marker)
{
    const char *arg = marker > 0 ? argv[marker - 1] : NULL;
    int enabled = arg && !strcmp(arg, PRN_JOURNAL_ARG);
    int extra = enabled || (arg && !strcmp(arg, PRN_LITERAL_ARG));
    int dst = marker - extra;
    for (int i = marker + 1; i <= *argc; ++i) argv[dst++] = argv[i];
    *argc -= 1 + extra;
    return enabled;
}

static inline char *prn_decimal(char *p, int64_t n)
{
    uint64_t value = n < 0 ? -(uint64_t)n : (uint64_t)n;
    char digits[20];
    int count = 0;
    if (n < 0) *p++ = '-';
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (count) *p++ = digits[--count];
    return p;
}

/* A short fixed label and up to four decimal numbers. One write per line. */
static inline int prn_exit_line(char line[192], uint32_t run, int64_t us, const char *step, int result, const int *join)
{
    char *p = line;
    memcpy(p, "run ", 4); p = prn_decimal(p + 4, run);
    *p++ = ':'; *p++ = ' ';
    p = prn_decimal(p, us);
    *p++ = ' ';
    while (*step && p < line + 128) *p++ = *step++;
    *p++ = '=';
    p = prn_decimal(p, result);
    if (join) {
        memcpy(p, " join=", 6);
        p = prn_decimal(p + 6, *join);
    }
    *p++ = '\n';
    return (int)(p - line);
}

#endif
