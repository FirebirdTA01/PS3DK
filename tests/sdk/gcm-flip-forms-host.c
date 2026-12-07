/* Host model of the flip command forms in <cell/gcm.h>:
 * cellGcmSetFlipUnsafe, cellGcmSetFlipWithWaitLabel (+ Unsafe, Measure,
 * MeasureSize) and cellGcmSetWaitFlipUnsafe.  The two libgcm_sys exports
 * and cellGcmSetWaitLabelUnsafe are stubbed here and record their arguments.  Built by
 * gcm-flip-forms-test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ppu-types.h>
#include <cell/gcm.h>

static int calls, last_id, last_index;
static uint32_t last_value;
static void *last_ctx;
void stub_flip(struct _gcmCtxData *c, uint8_t id) __asm__("_cellGcmSetFlipCommand");
void stub_flip(struct _gcmCtxData *c, uint8_t id) { calls++; last_ctx = c; last_id = id; last_index = -1; }
void stub_flip_wl(struct _gcmCtxData *c, uint8_t id, uint8_t index, uint32_t value) __asm__("_cellGcmSetFlipCommandWithWaitLabel");
void stub_flip_wl(struct _gcmCtxData *c, uint8_t id, uint8_t index, uint32_t value)
{ calls++; last_ctx = c; last_id = id; last_index = index; last_value = value; }

static int wl_calls, wl_index;
static uint32_t wl_value;
static void *wl_ctx;
void cellGcmSetWaitLabelUnsafe(CellGcmContextData *c, uint8_t index, uint32_t value)
{ wl_calls++; wl_ctx = c; wl_index = index; wl_value = value; }

#define RING 64u
/* Backing storage runs past the advertised end (ring + RING) so the past-end
 * cases point inside the array. */
static uint32_t ring[RING + 8];
static int failures, cb_calls, cb_result, cb_grow;
static uint32_t cb_count;
static CellGcmContextData ctx;
static int32_t cb(CellGcmContextData *c, uint32_t count)
{
    cb_calls++; cb_count = count;
    if (cb_grow) c->current = c->begin;
    return cb_result;
}
static void reset(unsigned room)
{
    for (unsigned i = 0; i < RING; i++) ring[i] = 0xccccccccu;
    ctx.begin = ring; ctx.end = ring + RING; ctx.current = ctx.end - room; ctx.callback = cb;
    calls = cb_calls = cb_grow = 0; cb_result = 0; cb_count = 0; last_ctx = NULL;
}
static void ok(int good, const char *what) { printf("%s %s\n", good ? "ok  " : "FAIL", what); failures += !good; }

int main(void)
{
    const int32_t FAIL = (int32_t)CELL_GCM_ERROR_FAILURE;
    int32_t rc;

    reset(RING); rc = cellGcmSetFlipUnsafe(&ctx, 8);
    ok(rc == FAIL && calls == 0, "SetFlipUnsafe id 8 fails, nothing called");
    reset(RING); rc = cellGcmSetFlipUnsafe(&ctx, 7);
    ok(rc == 0 && calls == 1 && last_id == 7 && last_index == -1 && last_ctx == (void *)&ctx, "SetFlipUnsafe id 7 = _cellGcmSetFlipCommand(ctx, 7)");

    reset(RING); rc = cellGcmSetFlipWithWaitLabelUnsafe(&ctx, 9, 3, 1);
    ok(rc == FAIL && calls == 0, "SetFlipWithWaitLabelUnsafe id 9 fails, nothing called");
    reset(0); rc = cellGcmSetFlipWithWaitLabelUnsafe(&ctx, 2, 5, 0x1234u);
    ok(rc == 0 && calls == 1 && cb_calls == 0 && last_id == 2 && last_index == 5 && last_value == 0x1234u,
       "SetFlipWithWaitLabelUnsafe never checks room, passes id, index, value");

    reset(RING); rc = cellGcmSetFlipWithWaitLabel(&ctx, 8, 0, 0);
    ok(rc == FAIL && calls == 0 && cb_calls == 0, "SetFlipWithWaitLabel id 8 fails before any room check");
    reset(23); rc = cellGcmSetFlipWithWaitLabel(&ctx, 1, 4, 0x55u);
    ok(rc == 0 && calls == 1 && cb_calls == 0 && last_index == 4 && last_value == 0x55u, "SetFlipWithWaitLabel with 23 words of room: no callback");
    reset(22); cb_grow = 1; rc = cellGcmSetFlipWithWaitLabel(&ctx, 1, 4, 0x55u);
    ok(rc == 0 && calls == 1 && cb_calls == 1 && cb_count == 23, "SetFlipWithWaitLabel with 22 words: callback asked for 23, then flips");
    reset(22); cb_result = -1; rc = cellGcmSetFlipWithWaitLabel(&ctx, 1, 4, 0x55u);
    ok(rc == FAIL && calls == 0 && cb_calls == 1, "SetFlipWithWaitLabel: a failing callback fails, nothing called");
    reset(22); rc = cellGcmSetFlipWithWaitLabel(&ctx, 1, 4, 0x55u);
    ok(rc == FAIL && calls == 0 && cb_calls == 1, "SetFlipWithWaitLabel: a callback that leaves too little room fails");
    reset(22); ctx.callback = NULL; rc = cellGcmSetFlipWithWaitLabel(&ctx, 1, 4, 0x55u);
    ok(rc == FAIL && calls == 0, "SetFlipWithWaitLabel: no callback and no room fails");

    reset(0); ctx.current = ctx.end + 4; cb_grow = 1; rc = cellGcmSetFlipWithWaitLabel(&ctx, 1, 4, 0x55u);
    ok(rc == 0 && calls == 1 && cb_calls == 1 && cb_count == 23, "SetFlipWithWaitLabel with current past end: callback asked for 23, then flips");
    reset(0); ctx.current = ctx.end + 4; rc = cellGcmSetFlipWithWaitLabel(&ctx, 1, 4, 0x55u);
    ok(rc == FAIL && calls == 0 && cb_calls == 1, "SetFlipWithWaitLabel: current still past end after the callback fails");
    reset(RING); cellGcmSetFlipWithWaitLabelMeasure(&ctx, 1, 2, 3);
    ok(ctx.current == ring + 23 && calls == 0 && ring[0] == 0xccccccccu, "SetFlipWithWaitLabelMeasure advances 23 words, writes nothing");
    ok(cellGcmSetFlipWithWaitLabelMeasureSize(10, 1, 2, 3) == 33u, "SetFlipWithWaitLabelMeasureSize(10) = 33");

    reset(RING); cellGcmSetWaitFlipUnsafe(&ctx);
    ok(wl_calls == 1 && wl_ctx == (void *)&ctx && wl_index == 1 && wl_value == 0u && calls == 0,
       "SetWaitFlipUnsafe = cellGcmSetWaitLabelUnsafe(ctx, 1, 0)");
    if (failures) { printf("gcm-flip-forms: FAIL (%d)\n", failures); return 1; }
    printf("gcm-flip-forms: PASS\n");
    return 0;
}
