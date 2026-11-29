/*
 * gcm-perfmon-callback-host.c — cellGcmSetPerfMonTrigger and
 * cellGcmCallbackForSnc (card t_819bb57f, subset 5a).
 *
 * SetPerfMonTrigger (safe and *Unsafe): WAIT_FOR_IDLE (0x110) 0, then
 * PM_TRIGGER (0x140) 1, 4 words; nothing written on a ring one word short.
 * CallbackForSnc: calls context->callback once with the same context and
 * count and returns its result; with no callback it returns
 * CELL_GCM_ERROR_FAILURE and calls nothing.
 *
 * Expected words are written out from the method offsets, not from
 * <rsx/nv40.h>.  Host note: -DATTRIBUTE_PRXPTR= neutralizes the PowerPC
 * pointer mode.
 */
#include <stdint.h>
#include <stdio.h>

#include <ppu-types.h>
#include <cell/gcm.h>

#define SENTINEL 0xccccccccu
#define RING_WORDS 8u
#define M(offset, count) (((uint32_t)(count) << 18) | (uint32_t)(offset))

static int failures;
static uint32_t ring[RING_WORDS];

static void report(int ok, const char *name)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}

typedef void (*emit_fn)(CellGcmContextData *c);

static unsigned emit(emit_fn fn, uint32_t room)
{
    for (unsigned i = 0; i < RING_WORDS; i++) ring[i] = SENTINEL;
    CellGcmContextData c;
    c.begin = ring;
    c.current = ring;
    c.end = ring + room;
    c.callback = NULL;
    fn(&c);
    return (unsigned)(c.current - c.begin);
}

static void e_trig(CellGcmContextData *c) { cellGcmSetPerfMonTrigger(c); }
static void e_trig_u(CellGcmContextData *c) { cellGcmSetPerfMonTriggerUnsafe(c); }

static void check_trigger(const char *name, emit_fn fn)
{
    const uint32_t want[4] = { M(0x0110, 1), 0, M(0x0140, 1), 1 };
    unsigned adv = emit(fn, RING_WORDS);
    int ok = adv == 4 && ring[4] == SENTINEL;
    for (unsigned i = 0; ok && i < 4; i++) ok = ring[i] == want[i];
    report(ok, name);
}

static int calls;
static CellGcmContextData *seen_ctx;
static uint32_t seen_count;

static int32_t cb(CellGcmContextData *c, uint32_t count)
{
    calls++;
    seen_ctx = c;
    seen_count = count;
    return 0x1234;
}

int main(void)
{
    check_trigger("SetPerfMonTrigger", e_trig);
    check_trigger("SetPerfMonTriggerUnsafe", e_trig_u);
    unsigned adv = emit(e_trig, 3);
    int ok = adv == 0;
    for (unsigned i = 0; ok && i < RING_WORDS; i++) ok = ring[i] == SENTINEL;
    report(ok, "SetPerfMonTrigger, ring one word short");

    CellGcmContextData c;
    c.begin = c.current = ring;
    c.end = ring + RING_WORDS;
    c.callback = (CellGcmContextCallback)cb;
    int32_t r = cellGcmCallbackForSnc(&c, 77);
    report(r == 0x1234 && calls == 1 && seen_ctx == &c && seen_count == 77,
           "CallbackForSnc: one call, same context and count, its result returned");
    c.callback = NULL;
    calls = 0;
    r = cellGcmCallbackForSnc(&c, 5);
    report(r == (int32_t)CELL_GCM_ERROR_FAILURE && calls == 0,
           "CallbackForSnc: no callback -> CELL_GCM_ERROR_FAILURE");

    if (failures) {
        printf("gcm-perfmon-callback: %d failure(s)\n", failures);
        return 1;
    }
    printf("gcm-perfmon-callback: PASS\n");
    return 0;
}
