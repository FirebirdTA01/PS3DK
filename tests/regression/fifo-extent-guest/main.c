/* Standalone FIFO admission/retirement diagnostic. No rendering, shaders or
 * live resizing. User label slots 64..81 are written once each; all must be
 * observed after wraps filling to the current ctx->end (the real end on the
 * first lap, the lowered end after an overlapped wrap). This proves
 * marker-command integrity, not rendering parity or the cost of a game's
 * command stream.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <cell/gcm.h>
#include <rsx/rsx.h>
#include <sys/process.h>
#include <sys/timer.h>
#include <sys/sys_time.h>

SYS_PROCESS_PARAM(1001, 0x100000);
#ifndef FIFO_BYTES
#define FIFO_BYTES (1024u * 1024u)
#endif
#ifndef EXPECT_EXTENT
#define EXPECT_EXTENT 1
#endif
#define HOST_BYTES (8u * 1024u * 1024u)
#define LAPS 6u
#define FIRST_LABEL 64u

static gcmContextData *ctx;
static unsigned rewinds, markers;
static uintptr_t address(const void *p) { return (uintptr_t)p; }
static void count_rewind(uintptr_t previous)
{
    if (address((void *)ctx->current) < previous) ++rewinds;
}
static uint32_t marker_value(unsigned n) { return 0x71500000u + n + 1u; }
static void marker(unsigned lane)
{
    uintptr_t previous = address((void *)ctx->current);
    if (lane & 1u)
        rsxSetWriteBackendLabel(ctx, FIRST_LABEL + markers, marker_value(markers));
    else
        cellGcmSetWriteBackEndLabel(ctx, FIRST_LABEL + markers, marker_value(markers));
    ++markers;
    count_rewind(previous);
}
static int report(const char *phase, void *io)
{
    uint32_t offsets[4];
    const void *p[4] = {io, (void *)ctx->begin, (void *)ctx->current, (void *)ctx->end};
    for (unsigned i=0; i<4; ++i) {
        int rc=gcmAddressToOffset(p[i], &offsets[i]);
        if (rc) { printf("FIFO_MAP_FAIL phase=%s field=%u rc=%x\n",phase,i,(unsigned)rc); return 1; }
    }
    printf("FIFO_BOUNDS phase=%s requested=%u ioBytes=%u base=%08x begin=%08x current=%08x end=%08x baseIO=%08x beginIO=%08x currentIO=%08x endIO=%08x capacity=%u\n",
        phase, FIFO_BYTES, HOST_BYTES, (unsigned)address(io),
        (unsigned)address(p[1]), (unsigned)address(p[2]), (unsigned)address(p[3]),
        offsets[0],offsets[1],offsets[2],offsets[3],
        (unsigned)(address(p[3])-address(p[1])));
    return 0;
}
int main(void)
{
    void *io=memalign(1024u*1024u, HOST_BYTES);
    if (!io) { puts("FIFO_FAIL allocation"); return 1; }
    int rc=cellGcmInit(FIFO_BYTES, HOST_BYTES, io);
    if (rc) { printf("FIFO_FAIL init=%x\n",(unsigned)rc); return 1; }
    ctx=gGcmContext;
    if (report("initial",io)) return 1;
    uintptr_t begin=address((void *)ctx->begin), end=address((void *)ctx->end);
    if (begin <= address(io) || end <= begin || end >= address(io)+FIFO_BYTES ||
        (EXPECT_EXTENT && end!=address(io)+FIFO_BYTES-4u)) {
        puts("FIFO_FAIL extent"); return 1;
    }
    for (unsigned n=0; n<LAPS*3u; ++n) {
        volatile uint32_t *label=cellGcmGetLabelAddress(FIRST_LABEL+n);
        *label=0;
    }
    __asm__ __volatile__("sync" ::: "memory");
    /* Deliberately no flush before these laps. Retirement must publish the
     * otherwise-unpublished commands, not mistake idle-at-begin for completion. */
    for (unsigned lap=0; lap<LAPS; ++lap) {
        marker(lap);
        while ((uint32_t)(ctx->end-ctx->current) > 4u) {
            uint32_t count=(uint32_t)(ctx->end-ctx->current)-4u;
            if (count>1024u) count=1024u;
            uintptr_t previous=address((void *)ctx->current);
            if (lap & 1u) rsxSetNopCommand(ctx,count);
            else cellGcmSetNopCommand(ctx,count);
            count_rewind(previous);
        }
        marker(lap); /* fills to current ctx->end (the real end on lap 0, lowered end after an overlapped wrap) */
        if (ctx->current != ctx->end) { puts("FIFO_FAIL tail"); return 1; }
        if (lap & 1u) {
            /* Exercise the header-owned compact-descriptor callback path,
             * not only the Cell wrappers that forward into librsx. */
            CgBinaryParameter parameter = {0};
            const float values[4] = {1.0f, 2.0f, 3.0f, 4.0f};
            parameter.type = CG_FLOAT4;
            parameter.resIndex = 0;
            uintptr_t previous=address((void *)ctx->current);
            cellGcmSetVertexProgramParameter(ctx, (CGparameter)&parameter, values);
            count_rewind(previous);
        }
        marker(lap); /* forces the next wrap without an explicit flush */
        printf("FIFO_LAP lap=%u rewinds=%u markers=%u\n",lap,rewinds,markers);
    }
    cellGcmFlush(ctx);
    uint64_t start=(uint64_t)sys_time_get_system_time();
    unsigned matched=0;
    do {
        matched=0;
        for (unsigned n=0;n<markers;++n) {
            volatile uint32_t *label=cellGcmGetLabelAddress(FIRST_LABEL+n);
            if (*label==marker_value(n)) ++matched;
        }
        if (matched==markers) break;
        sys_timer_usleep(1000);
    } while ((uint64_t)sys_time_get_system_time()-start < UINT64_C(10000000));
    __asm__ __volatile__("sync" ::: "memory");
    if (report("final",io)) return 1;
    printf("FIFO_COMPLETE markers=%u matched=%u rewinds=%u expectedWraps=%u\n",
           markers,matched,rewinds,LAPS);
    if (matched == markers && markers == LAPS * 3u && rewinds >= 1u) {
        printf("FIFO_OK markers=%u matched=%u rewinds=%u\n", markers, matched, rewinds);
        return 0;
    } else {
        printf("FIFO_FAIL markers=%u matched=%u rewinds=%u\n", markers, matched, rewinds);
        return 1;
    }
}
