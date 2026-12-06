/* gcm-measure-battery: every supported cellGcm<X>Measure / <X>MeasureSize
 * (tests/sdk/gcm-measure-supported.txt) against the words X itself writes.
 * No RSX involved.
 *
 * For each command and argument set: X writes into a plain buffer (wctx,
 * whose callback must never run); XMeasureSize(1000, ...) must return 1000
 * plus exactly those words; XMeasure on mctx must advance mctx.current by
 * the same count without writing mctx's buffer or calling mctx's callback
 * (mctx's end is only 8 words past current).  Rows for the plain-value
 * commands come from battery_gen.h (scripts/gen-gcm-measure.py); run_hand()
 * checks the supported commands that take a pattern or structs.  The
 * generator refuses to run unless every supported command is checked here.
 *
 * Prints GCM_MEASURE_OK, or GCM_MEASURE_FAIL with one line per mismatch. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include <cell/gcm.h>

SYS_PROCESS_PARAM(1001, 0x10000);

#define NW   4096u
#define SENT 0xa5a5a5a5u
static uint32_t wbuf[NW] __attribute__((aligned(128)));
static uint32_t mbuf[NW] __attribute__((aligned(128)));
static CellGcmContextData wctx, mctx;
static int wcalls, mcalls;
static unsigned rows, bad;

static int32_t wcb(CellGcmContextData *c, uint32_t n) { (void)c; (void)n; ++wcalls; return -1; }
static int32_t mcb(CellGcmContextData *c, uint32_t n) { (void)c; (void)n; ++mcalls; return -1; }

static void reset(void)
{
	wctx.begin = wctx.current = wbuf; wctx.end = wbuf + NW; wctx.callback = wcb;
	for (unsigned i = 0; i < 64; i++) mbuf[i] = SENT;
	mctx.begin = mbuf; mctx.current = mbuf + 8; mctx.end = mbuf + 16; mctx.callback = mcb;
	wcalls = mcalls = 0;
}

static void check(const char *name, int set, uint32_t size)
{
	uint32_t wrote = (uint32_t)(wctx.current - wbuf);
	uint32_t moved = (uint32_t)(mctx.current - (mbuf + 8));
	int touched = 0;
	for (unsigned i = 0; i < 64; i++) touched |= mbuf[i] != SENT;
	++rows;
	if (size - 1000u == wrote && moved == wrote && !touched && !mcalls && !wcalls && wrote)
		return;
	++bad;
	printf("GCM_MEASURE_FAIL %s set %d: wrote %u, MeasureSize %u, Measure moved %u%s%s%s%s\n", name, set, wrote,
	       size - 1000u, moved, touched ? ", wrote the caller's buffer" : "", mcalls ? ", called the caller's callback" : "",
	       wcalls ? ", writer needed a callback" : "", wrote ? "" : ", wrote nothing");
}

static void run_battery(void)
{
#include "battery_gen.h"
}

static void run_hand(void)
{
	static const uint16_t pattern[32] = { 0xf0f0, 0x0f0f };
	for (int set = 0; set < 2; set++) {
		uint8_t factor = set ? 7 : 1;
		reset(); cellGcmSetLineStipplePatternMeasure(&mctx, pattern, factor);
		uint32_t size = cellGcmSetLineStipplePatternMeasureSize(1000u, pattern, factor);
		cellGcmSetLineStipplePattern(&wctx, pattern, factor); check("cellGcmSetLineStipplePattern", set, size);
	}
	/* cellGcmSetCylindricalWrap ignores its reserved argument: vary it alone. */
	static const uint32_t reserved[2] = { 0u, 0xFFFFFFFFu };
	for (int set = 0; set < 2; set++) {
		reset(); cellGcmSetCylindricalWrapMeasure(&mctx, 1u, reserved[set]);
		uint32_t size = cellGcmSetCylindricalWrapMeasureSize(1000u, 1u, reserved[set]);
		cellGcmSetCylindricalWrap(&wctx, 1u, reserved[set]); check("cellGcmSetCylindricalWrap reserved", set, size);
	}
	CellGcmTransferScale sc; CellGcmTransferSurface su; CellGcmTransferSwizzle sw;
	memset(&sc, 0, sizeof sc); memset(&su, 0, sizeof su); memset(&sw, 0, sizeof sw);
	sc.conversion = CELL_GCM_TRANSFER_CONVERSION_TRUNCATE; sc.format = CELL_GCM_TRANSFER_SCALE_FORMAT_A8R8G8B8;
	sc.operation = CELL_GCM_TRANSFER_OPERATION_SRCCOPY; sc.clipW = 64; sc.clipH = 64; sc.outW = 64; sc.outH = 64;
	sc.ratioX = 1 << 20; sc.ratioY = 1 << 20; sc.inW = 64; sc.inH = 64; sc.pitch = 256; sc.offset = 0x100000;
	su.format = CELL_GCM_TRANSFER_SURFACE_FORMAT_A8R8G8B8; su.pitch = 256; su.offset = 0x200000;
	sw.format = CELL_GCM_TRANSFER_SURFACE_FORMAT_A8R8G8B8; sw.width = 6; sw.height = 6; sw.offset = 0x300000;
	{
		reset(); cellGcmSetTransferScaleSurfaceMeasure(&mctx, &sc, &su);
		uint32_t size = cellGcmSetTransferScaleSurfaceMeasureSize(1000u, &sc, &su);
		cellGcmSetTransferScaleSurface(&wctx, &sc, &su); check("cellGcmSetTransferScaleSurface", 0, size);
		reset(); cellGcmSetTransferScaleSwizzleMeasure(&mctx, &sc, &sw);
		size = cellGcmSetTransferScaleSwizzleMeasureSize(1000u, &sc, &sw);
		cellGcmSetTransferScaleSwizzle(&wctx, &sc, &sw); check("cellGcmSetTransferScaleSwizzle", 0, size);
	}
}

int main(void)
{
	run_battery();
	run_hand();
	printf("gcm-measure-battery: %u rows, %u bad\n", rows, bad);
	printf(bad ? "GCM_MEASURE_FAIL %u\n" : "GCM_MEASURE_OK\n", bad);
	return bad != 0;
}
