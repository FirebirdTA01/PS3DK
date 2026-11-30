/*
 * gcm-report-window-host.c — exact command words for the report and
 * surface-window commands (card t_819bb57f, subset 4): SetSurfaceWindow,
 * SetTransferReportData, and the link-time SetReportLocationUnsafe and
 * SetTimeStampUnsafe.  SetSurface, now SetSurfaceWindow with the origin at
 * the bottom and pixel centers at the half, must emit the same 32 words as
 * before for every height below 4096; a height of 4096 goes out as 4095.
 *
 * Expected words are written out from the method offsets (header =
 * count << 18 | subchannel << 13 | offset), not from <rsx/nv40.h>.  Each
 * command runs on a context local to emit(), and the ring is inspected only
 * after emit() returns (see gcm-state-setters-host.c).
 *
 * Host note: -DATTRIBUTE_PRXPTR= neutralizes the PowerPC pointer mode.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <cell/gcm.h>

#define SENTINEL 0xccccccccu
#define RING_WORDS 40u
#define M(offset, count) (((uint32_t)(count) << 18) | (uint32_t)(offset))
#define M1(offset, count) (M(offset, count) | (1u << 13))   /* subchannel 1 */

static int failures;
static uint32_t ring[RING_WORDS];
static CellGcmSurface surf;
static uint32_t a_origin, a_center, a_offset, a_index, a_count, a_location;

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

static void expect(const char *name, const uint32_t *want, unsigned n, unsigned adv)
{
    int ok = adv == n && ring[n] == SENTINEL;
    for (unsigned i = 0; ok && i < n; i++) ok = ring[i] == want[i];
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     advanced %u word(s), want %u\n", adv, n);
        for (unsigned i = 0; i < n; i++)
            if (ring[i] != want[i]) printf("     word %u: %08x, want %08x\n", i, ring[i], want[i]);
    }
}

static void expect_refused(const char *name, unsigned adv)
{
    int ok = adv == 0;
    for (unsigned i = 0; ok && i < RING_WORDS; i++) ok = ring[i] == SENTINEL;
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}

#define EMITTER(fn, call) static void fn(CellGcmContextData *c) { call; }
EMITTER(e_surface,     cellGcmSetSurface(c, &surf))
EMITTER(e_surface_u,   ps3tc_gcm_state_surface_unsafe(c, &surf))
EMITTER(e_window,      cellGcmSetSurfaceWindow(c, &surf, a_origin, a_center))
EMITTER(e_window_u,    cellGcmSetSurfaceWindowUnsafe(c, &surf, a_origin, a_center))
EMITTER(e_xfer,        cellGcmSetTransferReportData(c, a_offset, a_index, a_count))
EMITTER(e_xfer_u,      cellGcmSetTransferReportDataUnsafe(c, a_offset, a_index, a_count))
EMITTER(e_loc_u,       cellGcmSetReportLocationUnsafe(c, a_location))
EMITTER(e_loc,         cellGcmSetReportLocation(c, a_location))
EMITTER(e_stamp_u,     cellGcmSetTimeStampUnsafe(c, a_index))
EMITTER(e_stamp,       cellGcmSetTimeStamp(c, a_index))

/* The 32 surface words, written out field by field. */
static void surface_words(uint32_t *w, uint32_t window_word)
{
    w[0] = M(0x0194, 1); w[1] = 0xfeed0000u + surf.colorLocation[0];
    w[2] = M(0x018c, 1); w[3] = 0xfeed0000u + surf.colorLocation[1];
    w[4] = M(0x01b4, 2); w[5] = 0xfeed0000u + surf.colorLocation[2]; w[6] = 0xfeed0000u + surf.colorLocation[3];
    w[7] = M(0x0198, 1); w[8] = 0xfeed0000u + surf.depthLocation;
    uint32_t lw = 31u - (uint32_t)__builtin_clz(surf.width), lh = 31u - (uint32_t)__builtin_clz(surf.height);
    w[9] = M(0x0208, 6);
    w[10] = (lh << 24) | (lw << 16) | ((uint32_t)surf.antialias << 12) | ((uint32_t)surf.type << 8)
          | ((uint32_t)surf.depthFormat << 5) | surf.colorFormat;
    w[11] = surf.colorPitch[0]; w[12] = surf.colorOffset[0]; w[13] = surf.depthOffset;
    w[14] = surf.colorOffset[1]; w[15] = surf.colorPitch[1];
    w[16] = M(0x022c, 1); w[17] = surf.depthPitch;
    w[18] = M(0x0280, 4); w[19] = surf.colorPitch[2]; w[20] = surf.colorPitch[3];
    w[21] = surf.colorOffset[2]; w[22] = surf.colorOffset[3];
    w[23] = M(0x0220, 1); w[24] = surf.colorTarget;
    w[25] = M(0x02b8, 1); w[26] = ((uint32_t)surf.y << 16) | surf.x;
    w[27] = M(0x0200, 2); w[28] = ((uint32_t)surf.width << 16) | surf.x; w[29] = ((uint32_t)surf.height << 16) | surf.y;
    w[30] = M(0x1d88, 1); w[31] = window_word;
}

static void check_surface(void)
{
    char name[128];
    uint32_t w[32];
    memset(&surf, 0, sizeof surf);
    surf.type = 1; surf.antialias = 0; surf.colorFormat = 8; surf.colorTarget = 1;
    surf.colorLocation[0] = 0; surf.colorLocation[1] = 1; surf.colorLocation[2] = 0; surf.colorLocation[3] = 1;
    surf.colorOffset[0] = 0x00100000u; surf.colorOffset[1] = 0x00200040u; surf.colorOffset[2] = 0x00300080u; surf.colorOffset[3] = 0x004000c0u;
    surf.colorPitch[0] = 0x1400; surf.colorPitch[1] = 0x1440; surf.colorPitch[2] = 0x1480; surf.colorPitch[3] = 0x14c0;
    surf.depthFormat = 2; surf.depthLocation = 0; surf.depthOffset = 0x00500000u; surf.depthPitch = 0x1500;
    surf.width = 1280; surf.height = 720; surf.x = 3; surf.y = 5;

    /* SetSurface: the old words, window word = height | bottom origin. */
    surface_words(w, 720u | (1u << 12));
    expect("SetSurface 1280x720 (unchanged words)", w, 32, emit(e_surface, RING_WORDS));
    expect("SetSurface unsafe native 1280x720 (unchanged words)", w, 32, emit(e_surface_u, RING_WORDS));
    expect_refused("SetSurface, ring one word short", emit(e_surface, 31));

    /* SetSurfaceWindow: every origin and pixel-center pair. */
    for (a_origin = 0; a_origin < 2; a_origin++)
        for (a_center = 0; a_center < 2; a_center++) {
            surface_words(w, 720u | (a_origin << 12) | (a_center << 16));
            snprintf(name, sizeof name, "SetSurfaceWindow origin %u center %u", (unsigned)a_origin, (unsigned)a_center);
            expect(name, w, 32, emit(e_window, RING_WORDS));
            snprintf(name, sizeof name, "SetSurfaceWindowUnsafe origin %u center %u", (unsigned)a_origin, (unsigned)a_center);
            expect(name, w, 32, emit(e_window_u, RING_WORDS));
        }
    a_origin = 0; a_center = 1;
    expect_refused("SetSurfaceWindow, ring one word short", emit(e_window, 31));

    /* Height 4096 goes out as 4095 in the window word (and only there). */
    surf.height = 4096;
    surface_words(w, 4095u | (1u << 12));
    expect("SetSurface height 4096: window height 4095", w, 32, emit(e_surface, RING_WORDS));
    surface_words(w, 4095u | (1u << 16));
    expect("SetSurfaceWindow height 4096: window height 4095", w, 32, emit(e_window, RING_WORDS));
    surf.height = 4095;
    surface_words(w, 4095u | (1u << 16));
    expect("SetSurfaceWindow height 4095: window height 4095", w, 32, emit(e_window, RING_WORDS));
}

static void check_reports(void)
{
    char name[96];
    uint32_t w[14];
    a_offset = 0x00012340u; a_index = 3; a_count = 5;
    const uint32_t want[14] = {
        M1(0x0184, 2), 0x66626660u, 0xfeed0001u,
        M1(0x030c, 8), 3u * 16u, 0x00012340u, 0, 0, 5u * 16u, 1, 0x0101u, 0,
        M1(0x0310, 1), 0
    };
    memcpy(w, want, sizeof w);
    expect("SetTransferReportData offset 0x12340 index 3 count 5", w, 14, emit(e_xfer, RING_WORDS));
    expect("SetTransferReportDataUnsafe offset 0x12340 index 3 count 5", w, 14, emit(e_xfer_u, RING_WORDS));
    expect_refused("SetTransferReportData, ring one word short", emit(e_xfer, 13));

    for (a_location = 0; a_location < 2; a_location++) {
        const uint32_t loc[2] = { M(0x01a8, 1), a_location ? 0xbad68000u : 0x66626660u };
        snprintf(name, sizeof name, "SetReportLocation location %u", (unsigned)a_location);
        expect(name, loc, 2, emit(e_loc, RING_WORDS));
        snprintf(name, sizeof name, "SetReportLocationUnsafe location %u", (unsigned)a_location);
        expect(name, loc, 2, emit(e_loc_u, RING_WORDS));
    }

    a_index = 7;
    const uint32_t stamp[2] = { M(0x1800, 1), (1u << 24) | 0x70u };
    expect("SetTimeStamp index 7", stamp, 2, emit(e_stamp, RING_WORDS));
    expect("SetTimeStampUnsafe index 7", stamp, 2, emit(e_stamp_u, RING_WORDS));
}

int main(void)
{
    check_surface();
    check_reports();
    if (failures) {
        printf("gcm-report-window: %d failure(s)\n", failures);
        return 1;
    }
    printf("gcm-report-window: PASS\n");
    return 0;
}
