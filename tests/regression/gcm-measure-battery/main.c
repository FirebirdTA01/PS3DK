/* gcm-measure-battery: every cellGcm<X>Measure / cellGcm<X>MeasureSize against
 * the words X itself writes.  No RSX involved.
 *
 * For each command and argument set: X writes into a plain buffer (wctx,
 * whose callback must never run); XMeasureSize(1000, ...) must return 1000
 * plus exactly those words; XMeasure on mctx must advance mctx.current by
 * the same count without writing mctx's buffer or calling mctx's callback
 * (mctx's end is only 8 words past current, so any reservation through it
 * would call its callback).  Rows for every command whose arguments are
 * plain values come from battery_gen.h (scripts/gen-gcm-measure.py); the
 * commands below it take counts, data, strings or structs, and Finish and
 * Flush (which measure their cellGcmSetReferenceCommand and nothing).
 *
 * Prints GCM_MEASURE_OK, or GCM_MEASURE_FAIL with one line per mismatch. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include <cell/gcm.h>

SYS_PROCESS_PARAM(1001, 0x10000);

#define NW   32768u
#define SENT 0xa5a5a5a5u
static uint32_t wbuf[NW] __attribute__((aligned(128)));
static uint32_t mbuf[NW] __attribute__((aligned(128)));
static CellGcmContextData wctx, mctx;
static int wcalls, mcalls;
static unsigned rows, bad;
static uint32_t data[4096] __attribute__((aligned(128)));
static float fdata[4096] __attribute__((aligned(16)));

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

static const uint32_t counts[] = { 1, 2, 3, 7, 8, 255, 256, 257, 1000, 2047, 2048, 2049 };

static void run_sized(void)
{
	char name[64];
	for (unsigned i = 0; i < sizeof counts / sizeof counts[0]; i++) {
		uint32_t n = counts[i], size;
		reset(); cellGcmInlineTransferMeasure(&mctx, 0x1000, data, n, CELL_GCM_LOCATION_LOCAL);
		size = cellGcmInlineTransferMeasureSize(1000u, 0x1000, data, n, CELL_GCM_LOCATION_LOCAL);
		cellGcmInlineTransfer(&wctx, 0x1000, data, n, CELL_GCM_LOCATION_LOCAL);
		snprintf(name, sizeof name, "cellGcmInlineTransfer n=%u", n); check(name, 0, size);
		reset(); cellGcmSetDrawInlineArrayMeasure(&mctx, CELL_GCM_PRIMITIVE_TRIANGLES, n, data);
		size = cellGcmSetDrawInlineArrayMeasureSize(1000u, CELL_GCM_PRIMITIVE_TRIANGLES, n, data);
		cellGcmSetDrawInlineArray(&wctx, CELL_GCM_PRIMITIVE_TRIANGLES, n, data);
		snprintf(name, sizeof name, "cellGcmSetDrawInlineArray n=%u", n); check(name, 0, size);
		reset(); cellGcmSetDrawInlineIndexArray16Measure(&mctx, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n, (const uint16_t *)data);
		size = cellGcmSetDrawInlineIndexArray16MeasureSize(1000u, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n, (const uint16_t *)data);
		cellGcmSetDrawInlineIndexArray16(&wctx, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n, (const uint16_t *)data);
		snprintf(name, sizeof name, "cellGcmSetDrawInlineIndexArray16 n=%u", n); check(name, 0, size);
		reset(); cellGcmSetDrawInlineIndexArray32Measure(&mctx, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n, data);
		size = cellGcmSetDrawInlineIndexArray32MeasureSize(1000u, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n, data);
		cellGcmSetDrawInlineIndexArray32(&wctx, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n, data);
		snprintf(name, sizeof name, "cellGcmSetDrawInlineIndexArray32 n=%u", n); check(name, 0, size);
		reset(); cellGcmSetDrawArraysMeasure(&mctx, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n * 300u);
		size = cellGcmSetDrawArraysMeasureSize(1000u, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n * 300u);
		cellGcmSetDrawArrays(&wctx, CELL_GCM_PRIMITIVE_TRIANGLES, 0, n * 300u);
		snprintf(name, sizeof name, "cellGcmSetDrawArrays count=%u", n * 300u); check(name, 0, size);
		if (n <= 468u * 4u) {
			reset(); cellGcmSetVertexProgramConstantsMeasure(&mctx, 0, n, fdata);
			size = cellGcmSetVertexProgramConstantsMeasureSize(1000u, 0, n, fdata);
			cellGcmSetVertexProgramConstants(&wctx, 0, n, fdata);
			snprintf(name, sizeof name, "cellGcmSetVertexProgramConstants n=%u", n); check(name, 0, size);
		}
		if (n <= 468u) {
			reset(); cellGcmSetVertexProgramParameterBlockMeasure(&mctx, 0, n, fdata);
			size = cellGcmSetVertexProgramParameterBlockMeasureSize(1000u, 0, n, fdata);
			cellGcmSetVertexProgramParameterBlock(&wctx, 0, n, fdata);
			snprintf(name, sizeof name, "cellGcmSetVertexProgramParameterBlock n=%u", n); check(name, 0, size);
		}
	}
	static const char *const marks[] = { "", "a", "abcd", "abcde", "0123456789abcdefghijklmnopqrstuvwxyz" };
	for (unsigned i = 0; i < sizeof marks / sizeof marks[0]; i++) {
		uint32_t size;
		reset(); cellGcmSetPerfMonMarkerMeasure(&mctx, marks[i]);
		size = cellGcmSetPerfMonMarkerMeasureSize(1000u, marks[i]); cellGcmSetPerfMonMarker(&wctx, marks[i]);
		snprintf(name, sizeof name, "cellGcmSetPerfMonMarker len=%u", (unsigned)strlen(marks[i])); check(name, 0, size);
	}
	{
		CellGcmSurface sf;
		memset(&sf, 0, sizeof sf);
		sf.type = CELL_GCM_SURFACE_PITCH; sf.antiAlias = CELL_GCM_SURFACE_CENTER_1;
		sf.colorFormat = CELL_GCM_SURFACE_A8R8G8B8; sf.colorTarget = CELL_GCM_SURFACE_TARGET_MRT1;
		for (int k = 0; k < 4; k++) { sf.colorLocation[k] = CELL_GCM_LOCATION_LOCAL; sf.colorPitch[k] = 1024; sf.colorOffset[k] = 0x100000u * (k + 1); }
		sf.depthFormat = CELL_GCM_SURFACE_Z24S8; sf.depthLocation = CELL_GCM_LOCATION_LOCAL;
		sf.depthPitch = 1024; sf.depthOffset = 0x800000; sf.width = 256; sf.height = 256;
		reset(); cellGcmSetSurfaceMeasure(&mctx, &sf);
		uint32_t size = cellGcmSetSurfaceMeasureSize(1000u, &sf); cellGcmSetSurface(&wctx, &sf); check("cellGcmSetSurface", 0, size);
		CellGcmTexture tx;
		memset(&tx, 0, sizeof tx);
		tx.format = CELL_GCM_TEXTURE_A8R8G8B8 | CELL_GCM_TEXTURE_LN; tx.mipmap = 1; tx.dimension = CELL_GCM_TEXTURE_DIMENSION_2;
		tx.location = CELL_GCM_LOCATION_LOCAL; tx.width = 64; tx.height = 64; tx.depth = 1; tx.pitch = 256; tx.offset = 0x100000;
		reset(); cellGcmSetTextureMeasure(&mctx, 0, &tx);
		size = cellGcmSetTextureMeasureSize(1000u, 0, &tx); cellGcmSetTexture(&wctx, 0, &tx); check("cellGcmSetTexture", 0, size);
	}
	{
		/* Finish measures the cellGcmSetReferenceCommand it writes (it also flushes
		 * and waits, which a measure never does); Flush writes nothing. */
		uint32_t size;
		reset(); cellGcmFinishMeasure(&mctx, 7);
		size = cellGcmFinishMeasureSize(1000u, 7); cellGcmSetReferenceCommand(&wctx, 7); check("cellGcmFinish", 0, size);
		reset(); cellGcmFlushMeasure(&mctx);
		size = cellGcmFlushMeasureSize(1000u);
		++rows;
		if (size != 1000u || mctx.current != mbuf + 8 || mcalls) { ++bad; printf("GCM_MEASURE_FAIL cellGcmFlush: %u words\n", size - 1000u); }
	}
}

int main(void)
{
	run_battery();
	run_sized();
	printf("gcm-measure-battery: %u rows, %u bad\n", rows, bad);
	printf(bad ? "GCM_MEASURE_FAIL %u\n" : "GCM_MEASURE_OK\n", bad);
	return bad != 0;
}
