/* dbg-backtrace: libdbg on the real stack, both ABIs.  Ordinary valid-stack
 * calls at pinned depths plus argument errors that read nothing (no
 * synthetic or malformed chains: those are host-tested).
 *
 * Pins, in each function that calls the library:
 *   - trace entry 0 is that function's own return address
 *     (__builtin_return_address(0));
 *   - the count equals the number of entries the trace writes (same function);
 *   - each nesting level adds exactly one frame.
 * Prints DBG_BACKTRACE_OK checks=N or DBG_BACKTRACE_FAIL <first failure>. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cell/dbg.h>

static int failures, checks;
static void check(int ok, const char *what)
{
    ++checks;
    if (!ok) {
        if (!failures) printf("DBG_BACKTRACE_FAIL %s\n", what);
        ++failures;
    }
}

#define CAP 128
static uintptr_t buf[CAP + 2];
static const uintptr_t SENT = (uintptr_t)0xa5a5a5a5u;

static unsigned trace_len(void)
{
    unsigned n = 0;
    while (n < CAP && buf[n] != SENT) ++n;
    return n;
}

/* One measurement from the calling function: count, trace, entry 0. */
__attribute__((noinline, noclone))
static unsigned measure(const char *where)
{
    uint32_t count = 0xa5a5a5a5u;
    int rc = cellDbgPpuThreadCountStackFrames(&count);
    for (unsigned i = 0; i < CAP + 2; ++i) buf[i] = SENT;
    int rt = cellDbgPpuThreadGetStackBackTrace(0, CAP, buf, NULL);
    unsigned len = trace_len();
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    printf("DBG_SITE %s count_rc=0x%08x count=%u trace_rc=0x%08x entries=%u entry0=%p ra=%p\n", where,
           (unsigned)rc, (unsigned)count, (unsigned)rt, len, (void *)buf[0], (void *)ra);
    check(rc == 0 && rt == 0, "valid stack: rc 0");
    check(count == len, "count equals the trace length from the same function");
    check(len >= 2 && buf[0] == ra, "trace entry 0 is the caller's own return address");
    check(buf[CAP] == SENT && buf[CAP + 1] == SENT, "nothing written past the requested entries");
    return count;
}

static volatile int sink;
__attribute__((noinline, noclone)) static unsigned d3(void) { unsigned c = measure("d3"); sink = (int)c; return c; }
__attribute__((noinline, noclone)) static unsigned d2(void) { unsigned c = d3(); sink = (int)c; return c; }
__attribute__((noinline, noclone)) static unsigned d1(void) { unsigned c = d2(); sink = (int)c; return c; }

int main(void)
{
    printf("DBG_BACKTRACE begin sizeof(uintptr_t)=%u\n", (unsigned)sizeof(uintptr_t));
    unsigned c0 = measure("d0");
    unsigned c3 = d1();
    check(c3 == c0 + 3, "each nesting level adds one frame");

    /* argument rules (no stack read before the refusal) */
    uint32_t count = 0;
    uint64_t opt = 0;
    check(cellDbgPpuThreadCountStackFrames(NULL) == CELL_DBG_ENULL, "count NULL -> ENULL");
    check(cellDbgPpuThreadGetStackBackTrace(0, 1, NULL, NULL) == CELL_DBG_ENULL, "buffer NULL -> ENULL");
    check(cellDbgPpuThreadGetStackBackTrace(0xffffffffu, 1, NULL, &opt) == CELL_DBG_ENULL, "ENULL is checked first");
    for (unsigned i = 0; i < CAP + 2; ++i) buf[i] = SENT;
    check(cellDbgPpuThreadGetStackBackTrace(0, 1, buf, &opt) == CELL_DBG_EINVAL && trace_len() == 0,
          "non-NULL option -> EINVAL, nothing written");
    check(cellDbgPpuThreadGetStackBackTrace(1, 0xfffffffeu, buf, NULL) == CELL_DBG_EINVAL && trace_len() == 0,
          "skip + number reaching 0xFFFFFFFF -> EINVAL, nothing written");
    check(cellDbgPpuThreadGetStackBackTrace(0, 0, buf, NULL) == 0 && trace_len() == 1,
          "skip 0, number 0 writes one entry");
    for (unsigned i = 0; i < CAP + 2; ++i) buf[i] = SENT;
    check(cellDbgPpuThreadGetStackBackTrace(1, 0, buf, NULL) == 0 && trace_len() == 0, "skip 1, number 0 writes nothing");
    check(cellDbgPpuThreadCountStackFrames(&count) == 0, "count after the argument checks");
    for (unsigned i = 0; i < CAP + 2; ++i) buf[i] = SENT;
    check(cellDbgPpuThreadGetStackBackTrace(count, 4, buf, NULL) == 0 && trace_len() == 0,
          "skip at the end of the chain writes nothing, rc 0");

    if (failures)
        printf("DBG_BACKTRACE_FAIL failures=%d checks=%d\n", failures, checks);
    else
        printf("DBG_BACKTRACE_OK checks=%d\n", checks);
    return failures ? 1 : 0;
}
