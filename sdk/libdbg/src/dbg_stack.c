/*
 * sdk/libdbg/src/dbg_stack.c - cellDbgPpuThreadCountStackFrames and
 * cellDbgPpuThreadGetStackBackTrace (<cell/dbg.h>).
 *
 * The walk starts at the caller's frame, which is this function's own back
 * chain.  Each entry point must therefore have a frame of its own: the core
 * is called out of line, and a barrier on the result keeps the call from
 * becoming a sibling call (which would leave this function frameless and
 * start the walk one frame too far out).  The Makefile also builds with
 * -fno-optimize-sibling-calls.
 */
#include <cell/dbg.h>

#include "dbg_core.h"

__attribute__((noinline))
static int count_out_of_line(uintptr_t f0, uint32_t *count)
{
    return dbg_count_from(f0, count);
}

__attribute__((noinline))
static int trace_out_of_line(uintptr_t f0, uint32_t skip, uint32_t number,
                             uintptr_t *backtrace, const uint64_t *option)
{
    return dbg_trace_from(f0, skip, number, backtrace, option);
}

/* the caller's frame: the back chain of this function's own frame */
#define CALLER_FRAME() ((uintptr_t)dbg_load64((uintptr_t)__builtin_frame_address(0)))

int cellDbgPpuThreadCountStackFrames(uint32_t *count)
{
    int rc = count_out_of_line(CALLER_FRAME(), count);
    __asm__ volatile("" : "+r"(rc));
    return rc;
}

int cellDbgPpuThreadGetStackBackTrace(uint32_t skip, uint32_t number, uintptr_t *backtrace, uint64_t *option)
{
    int rc = trace_out_of_line(CALLER_FRAME(), skip, number, backtrace, option);
    __asm__ volatile("" : "+r"(rc));
    return rc;
}
