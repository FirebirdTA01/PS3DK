/* Recording tests. No packets are submitted. The deliberately inert control
 * register makes a wait for a refused command observable to the runner. */
#include <cell/gcm.h>
#include <ppu-lv2.h>
#include <rsx/rsx.h>
#include <rsx/nv40.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>

SYS_PROCESS_PARAM(1001, 0x100000);

enum { IDLE, CONSTANTS, DRAW, RESET, FINISH, CELL_FINISH };
enum { ROOM, EXACT, REFUSE, ONE, ZERO, NONE };
enum { GUARD = 0x51627384, CAP = 640, TOKEN = 0x31415926 };
static const char *const op_name[] = {"idle","constants","draw","reset","finish","cell-finish"};
static const char *const mode_name[] = {"room","exact","refuse","one","zero","none"};
static const unsigned words[] = {2,544,10,1,2,2};
static unsigned first[CAP], second[CAP], expected[CAP];
static float values[512];
static unsigned mode, calls, requests[4], tests, failures, controls, offsets;
static gcmControlRegister ctrl;

gcmControlRegister *gcmGetControlRegister(void)
{
    ++controls;
    return &ctrl;
}

int32_t gcmAddressToOffset(const void *p, uint32_t *out)
{
    (void)p;
    ++offsets;
    *out = 0x2000;
    return 0;
}

static int32_t refill(gcmContextData *ctx, uint32_t n)
{
    if (calls < 4) requests[calls] = n;
    ++calls;
    if (mode == REFUSE || mode == ROOM || calls > 2 || n > CAP - 32) return -7;
    unsigned *p = second + (calls == 1 ? 1 : 1 + requests[0]);
    ctx->begin = ctx->current = p;
    ctx->end = p + (mode == EXACT ? n : mode == ONE ? 1 : 0);
    return 0;
}

static void reference(unsigned op)
{
    for (unsigned i = 0; i < CAP; ++i) first[i] = second[i] = expected[i] = GUARD;
    unsigned *w = expected + 1;
    if (op == IDLE) {
        w[0] = (1u << 18) | NV40TCL_WAIT_FOR_IDLE;
        w[1] = 0;
    } else if (op == CONSTANTS) {
        for (unsigned i = 0; i < 512; ++i) values[i] = (float)(i + 1);
        for (unsigned b = 0; b < 16; ++b) {
            *w++ = (33u << 18) | NV40TCL_VP_UPLOAD_CONST_ID;
            *w++ = 5 + 8*b;
            memcpy(w, values + 32*b, 32*sizeof(float));
            w += 32;
        }
    } else if (op == DRAW) {
        w[0] = 0x40000000u | (3u << 18) | NV40TCL_VTX_CACHE_INVALIDATE;
        w[1] = w[2] = w[3] = 0;
        w[4] = w[8] = (1u << 18) | NV40TCL_BEGIN_END;
        w[5] = GCM_TYPE_TRIANGLES;
        w[6] = (1u << 18) | NV40TCL_VB_VERTEX_BATCH;
        w[7] = (2u << 24) | 7u;
        w[9] = NV40TCL_BEGIN_END_STOP;
    } else if (op == RESET) {
        w[0] = 0x20001000u;
    } else {
        w[0] = (1u << 18) | NV406ETCL_SET_REF;
        w[1] = TOKEN;
    }
}

static void check(unsigned op, unsigned kind, int prefix)
{
    mode = kind;
    reference(op);
    unsigned need = words[op];
    unsigned room = kind == ROOM ? need : prefix ? 8 : 0;
    int granted = kind == ROOM || kind == EXACT || (op == RESET && kind == ONE);
    unsigned want = granted ? need : prefix ? 8 : 0;
    unsigned ncall = kind == ROOM || kind == NONE ? 0 : kind == EXACT && op == DRAW ? 2 : 1;
    unsigned ask = op == DRAW ? (prefix ? 2 : 8) : need;
    calls = controls = offsets = 0;
    memset(requests, 0, sizeof(requests));
    ctrl.put = GUARD;
    ctrl.get = granted ? 0x1000 : 0;
    ctrl.ref = granted ? TOKEN : 0;
    gcmContextData ctx = {0};
    ctx.begin = ctx.current = first+1;
    ctx.end = first+1+room;
    ctx.callback = kind == NONE ? NULL :
        (gcmContextCallback)(uintptr_t)lv2_fn_to_callback_ea(refill);
    printf("BEGIN %s %s prefix=%d\n", op_name[op], mode_name[kind], prefix);
    fflush(stdout);
    switch (op) {
    case IDLE: rsxSetWaitForIdle(&ctx); break;
    case CONSTANTS: rsxLoadVertexProgramParameterBlock(&ctx,5,128,values); break;
    case DRAW: rsxDrawVertexArray(&ctx,GCM_TYPE_TRIANGLES,7,3); break;
    case RESET: rsxResetCommandBuffer(&ctx); break;
    case FINISH: rsxFinish(&ctx,TOKEN); break;
    case CELL_FINISH: cellGcmFinish(&ctx,TOKEN); break;
    }
    int moved = kind == EXACT || kind == ONE || kind == ZERO;
    unsigned *target = moved ? second : first;
    unsigned *other = moved ? first : second;
    int ok = calls == ncall && (!ncall || requests[0] == ask) &&
             (ncall < 2 || requests[1] == 2);
    ok &= ctx.current == target + 1 + (op == RESET ? 0 : want);
    unsigned bad = 0;
    for (unsigned i = 0; i < CAP; ++i)
        bad += target[i] != (i <= want ? expected[i] : GUARD) || other[i] != GUARD;
    ok &= !bad;
    if (op >= RESET && granted) {
        ok &= ctrl.put == (op == RESET ? 0x1000u : 0x2000u);
        ok &= offsets == (op == RESET ? 0u : 1u);
    } else {
        ok &= !controls && !offsets && ctrl.put == GUARD;
    }
    ++tests;
    if (!ok) ++failures;
    printf("ROW %s %s prefix=%d calls=%u ask=%u,%u bad=%u controls=%u offsets=%u %s\n",
           op_name[op],mode_name[kind],prefix,calls,requests[0],requests[1],
           bad,controls,offsets,ok ? "PASS" : "FAIL");
    fflush(stdout);
}

int main(void)
{
#ifdef SINGLE_OP
    check(SINGLE_OP,SINGLE_MODE,0);
#else
    for (unsigned op = IDLE; op <= CELL_FINISH; ++op)
        for (unsigned kind = ROOM; kind <= NONE; ++kind) {
#ifdef SPLIT_FAILURES
            if (kind == NONE || (op >= RESET && kind >= REFUSE)) continue;
#endif
            check(op,kind,0);
        }
    /* A later reservation may fail after complete earlier packets. */
    check(DRAW,REFUSE,1);
#endif
    printf("RSX_CALLBACK tests=%u pass=%u fail=%u\n", tests, tests-failures, failures);
    fflush(stdout);
    return failures != 0;
}
