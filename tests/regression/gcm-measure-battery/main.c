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
 * run_variable() does the same for the variable-size forms
 * (<cell/gcm/gcm_measure_variable.h>): single- and multi-packet counts, the
 * Pointer forms (whose pointer argument the Measure must not change), the
 * AlignedPointer forms at all four 16-byte residues of current, every
 * writer that can make one reservation larger than the measure scratch at a
 * count past it, two threads measuring at once, and the fixed counts of Finish, Flush, SetFlip and SetWaitFlip.
 * Not covered here (they need a compiled program container): the Measure forms
 * of SetVertexProgram, SetFragmentProgram, SetFragmentProgramControl,
 * SetFragmentProgramOffset, SetFragmentProgramParameter(Pointer) and
 * SetVertexProgramParameter; samples/gcm/hello-ppu-gcm-measure uses the first two.
 * The -dbg target (CELL_GCM_DEBUG, libgcm_cmddbg) adds run_debug(): a check
 * callback that measures is never reached from inside a Measure, and
 * checking works again afterwards.
 *
 * Prints GCM_MEASURE_OK, or GCM_MEASURE_FAIL with one line per mismatch. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include <sys/ppu_thread.h>
#include <cell/gcm.h>

SYS_PROCESS_PARAM(1001, 0x10000);

#define NW   4096u
#define NWB  40960u /* the writer buffer: room for counts past the 8192-word measure scratch */
#define SENT 0xa5a5a5a5u
static uint32_t wbuf[NWB] __attribute__((aligned(128)));
static uint32_t mbuf[NW] __attribute__((aligned(128)));
static CellGcmContextData wctx, mctx;
static int wcalls, mcalls;
static unsigned rows, bad;

static int32_t wcb(CellGcmContextData *c, uint32_t n) { (void)c; (void)n; ++wcalls; return -1; }
static int32_t mcb(CellGcmContextData *c, uint32_t n) { (void)c; (void)n; ++mcalls; return -1; }

static void reset(void)
{
	wctx.begin = wctx.current = wbuf; wctx.end = wbuf + NWB; wctx.callback = wcb;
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

/* ---- variable-size forms (<cell/gcm/gcm_measure_variable.h>) ---------------------------------------- */

/* Measure on mctx and MeasureSize(1000, ...), then the writer on wctx, then check (the plain rows). */
#define VROW(name, set, ...) do { \
	reset(); cellGcm##name##Measure(&mctx, __VA_ARGS__); \
	uint32_t vsize_ = cellGcm##name##MeasureSize(1000u, __VA_ARGS__); \
	cellGcm##name(&wctx, __VA_ARGS__); check("cellGcm" #name, set, vsize_); } while (0)
#define VROW0(name, set) do { \
	reset(); cellGcm##name##Measure(&mctx); uint32_t vsize_ = cellGcm##name##MeasureSize(1000u); \
	cellGcm##name(&wctx); check("cellGcm" #name, set, vsize_); } while (0)

static uint32_t vdata[32768] __attribute__((aligned(16)));

/* A Measure that must leave its pointer argument alone. */
static void check_pointer(const char *name, int set, void *seen)
{
	if (seen == (void *)vdata)
		return;
	++bad;
	printf("GCM_MEASURE_FAIL %s set %d: Measure changed its pointer argument\n", name, set);
}

/* AlignedPointer forms: no MeasureSize; the words depend on current modulo 16 bytes. */
#define VALIGNED(name, ...) do { \
	for (uint32_t r_ = 0; r_ < 4u; r_++) { \
		void *seen_ = vdata, *wp_ = 0; \
		reset(); wctx.begin = wctx.current = wbuf + r_; mctx.current = mbuf + 8 + r_; \
		cellGcm##name##Measure(&mctx, __VA_ARGS__, &seen_); \
		cellGcm##name(&wctx, __VA_ARGS__, &wp_); \
		uint32_t wrote_ = (uint32_t)(wctx.current - (wbuf + r_)), moved_ = (uint32_t)(mctx.current - (mbuf + 8 + r_)); \
		int touched_ = 0; for (unsigned i_ = 0; i_ < 64; i_++) touched_ |= mbuf[i_] != SENT; \
		++rows; check_pointer("cellGcm" #name, (int)r_, seen_); \
		if (moved_ != wrote_ || !wrote_ || touched_ || mcalls || wcalls) { ++bad; \
			printf("GCM_MEASURE_FAIL cellGcm%s residue %u: wrote %u, Measure moved %u%s%s%s\n", #name, r_, wrote_, moved_, \
			       touched_ ? ", wrote the caller's buffer" : "", mcalls ? ", called the caller's callback" : "", \
			       wcalls ? ", writer needed a callback" : ""); } \
	} } while (0)

/* Pointer forms: the writer's words, and the pointer argument untouched by the Measure. */
#define VPOINTER(name, set, ...) do { \
	void *seen_ = vdata, *wp_ = 0; \
	reset(); cellGcm##name##Measure(&mctx, __VA_ARGS__, &seen_); \
	uint32_t vsize_ = cellGcm##name##MeasureSize(1000u, __VA_ARGS__, &seen_); \
	cellGcm##name(&wctx, __VA_ARGS__, &wp_); check("cellGcm" #name, set, vsize_); \
	check_pointer("cellGcm" #name, set, seen_); } while (0)

/* Commands that need a live GPU context: fixed counts, no writer run. */
static void check_fixed(const char *name, uint32_t moved, uint32_t size, uint32_t words)
{
	int touched = 0;
	for (unsigned i = 0; i < 64; i++) touched |= mbuf[i] != SENT;
	++rows;
	if (moved == words && size == 1000u + words && !touched && !mcalls)
		return;
	++bad;
	printf("GCM_MEASURE_FAIL %s: Measure moved %u, MeasureSize %u, want %u\n", name, moved, size - 1000u, words);
}

static void run_variable(void)
{
	for (unsigned i = 0; i < sizeof vdata / sizeof vdata[0]; i++)
		vdata[i] = 0x3f800000u + i;

	/* draws: one packet, several packets, and the limits of an inline packet */
	VROW(SetDrawArrays, 0, CELL_GCM_PRIMITIVE_QUADS, 0u, 4u);
	VROW(SetDrawArrays, 1, CELL_GCM_PRIMITIVE_QUADS, 0u, 5000u);
	VROW(SetDrawIndexArray, 0, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 4u, (uint8_t)CELL_GCM_DRAW_INDEX_ARRAY_TYPE_32,
	     (uint8_t)CELL_GCM_LOCATION_LOCAL, 0x1000u);
	VROW(SetDrawIndexArray, 1, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 3000u, (uint8_t)CELL_GCM_DRAW_INDEX_ARRAY_TYPE_32,
	     (uint8_t)CELL_GCM_LOCATION_LOCAL, 0x1000u);
	VROW(SetDrawInlineArray, 0, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 16u, vdata);
	VROW(SetDrawInlineArray, 1, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 2100u, vdata);
	VROW(SetDrawInlineIndexArray16, 0, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 0u, 4u, (const uint16_t *)vdata);
	VROW(SetDrawInlineIndexArray16, 1, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 0u, 4097u, (const uint16_t *)vdata);
	VROW(SetDrawInlineIndexArray32, 0, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 0u, 4u, vdata);
	VROW(SetDrawInlineIndexArray32, 1, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 0u, 2049u, vdata);
	VROW(SetDrawBegin, 0, CELL_GCM_PRIMITIVE_QUADS);
	VROW0(SetDrawEnd, 0);
	VROW(SetClearSurface, 0, CELL_GCM_CLEAR_R);

	/* nops, inline transfers, constants */
	VROW(SetNopCommand, 0, 1u);
	VROW(SetNopCommand, 1, 1000u);
	VROW(SetSkipNop, 0, 1u);
	VROW(SetSkipNop, 1, 1000u);
	VROW(InlineTransfer, 0, 0x1000u, vdata, 1u, (uint8_t)CELL_GCM_LOCATION_LOCAL);
	VROW(InlineTransfer, 1, 0x1000u, vdata, 2049u, (uint8_t)CELL_GCM_LOCATION_LOCAL);
	VROW(SetInlineTransfer, 0, 0x1000u, vdata, 3u);
	VROW(SetInlineTransfer, 1, 0x1000u, vdata, 2049u);
	VROW(SetVertexProgramConstants, 0, 0u, 4u, (const float *)vdata);
	VROW(SetVertexProgramConstants, 1, 0u, 468u, (const float *)vdata);
	VROW(SetPolygonStipplePattern, 0, vdata);
	VROW(SetPerfMonMarker, 0, "");
	VROW(SetPerfMonMarker, 1, "a forty-character marker for the battery");
	VROW(SetPerfMonPushMarker, 0, "x");

	/* Past the 8192-word measure scratch: each of these writers makes one reservation larger than it, which the
	 * Measure counts and refuses; the count must still equal what the writer writes. */
	{
		static char marker[40001];
		for (unsigned i = 0; i < 40000u; i++) marker[i] = (char)('a' + i % 26u);
		marker[40000] = 0;
		VROW(SetNopCommand, 2, 20000u);
		VROW(SetSkipNop, 2, 20000u);
		VROW(SetInlineTransfer, 2, 0x1000u, vdata, 9000u);
		VROW(InlineTransfer, 2, 0x1000u, vdata, 9000u, (uint8_t)CELL_GCM_LOCATION_LOCAL);
		VROW(SetVertexProgramConstants, 2, 0u, 9000u, (const float *)vdata);
		VROW(SetVertexProgramParameterBlock, 2, 0u, 2300u, (const float *)vdata);
		VROW(SetPerfMonMarker, 2, marker);
		VROW(SetPerfMonPushMarker, 2, marker);
		VROW(SetDrawInlineArray, 2, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 20000u, vdata);
		VROW(SetDrawInlineIndexArray16, 2, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 0u, 30000u, (const uint16_t *)vdata);
		VROW(SetDrawInlineIndexArray32, 2, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 0u, 20000u, vdata);
		VPOINTER(SetDrawInlineArrayPointer, 2, 9000u);
		VPOINTER(SetDrawInlineIndexArray16Pointer, 2, 9000u);
		VPOINTER(SetDrawInlineIndexArray32Pointer, 2, 9000u);
		VPOINTER(SetInlineTransferPointer, 2, 0x1000u, 9000u);
		VPOINTER(SetVertexProgramConstantsPointer, 2, 0u, 9000u);
		VPOINTER(SetVertexProgramParameterBlockPointer, 2, 0u, 2300u);
		VALIGNED(SetDrawInlineArrayAlignedPointer, 9000u);
		VALIGNED(SetDrawInlineIndexArray16AlignedPointer, 9000u);
		VALIGNED(SetDrawInlineIndexArray32AlignedPointer, 9000u);
		VALIGNED(SetInlineTransferAlignedPointer, 0x1000u, 9000u);
		VALIGNED(SetVertexProgramConstantsAlignedPointer, 0u, 9000u);
		VALIGNED(SetVertexProgramParameterBlockAlignedPointer, 0u, 2300u);
	}

	/* Pointer and AlignedPointer forms */
	VPOINTER(SetDrawInlineArrayPointer, 0, 4u);
	VPOINTER(SetDrawInlineIndexArray16Pointer, 0, 7u);
	VPOINTER(SetDrawInlineIndexArray32Pointer, 0, 4u);
	VPOINTER(SetInlineTransferPointer, 0, 0x1000u, 7u);
	VPOINTER(SetVertexProgramConstantsPointer, 0, 0u, 8u);
	VPOINTER(SetVertexProgramParameterBlockPointer, 0, 0u, 2u);
	VALIGNED(SetDrawInlineArrayAlignedPointer, 4u);
	VALIGNED(SetDrawInlineIndexArray16AlignedPointer, 7u);
	VALIGNED(SetDrawInlineIndexArray32AlignedPointer, 4u);
	VALIGNED(SetInlineTransferAlignedPointer, 0x1000u, 7u);
	VALIGNED(SetVertexProgramConstantsAlignedPointer, 0u, 8u);
	VALIGNED(SetVertexProgramParameterBlockAlignedPointer, 0u, 2u);

	/* transfers */
	VROW(TransferData, 0, 0x1000u, 256u, 0x2000u, 256u, 256u, 4u);
	VROW(TransferData, 1, 0x1000u, 9000u, 0x200000u, 9000u, 9000u, 3u);
	VROW(SetTransferData, 0, (uint8_t)CELL_GCM_TRANSFER_LOCAL_TO_LOCAL, 0x1000u, 256u, 0x2000u, 256u, 256u, 4u);
	VROW(SetTransferData, 1, (uint8_t)CELL_GCM_TRANSFER_LOCAL_TO_LOCAL, 0x1000u, 8192u, 0x2000u, 8192u, 8192u, 3000u);
	VROW(SetTransferImage, 0, (uint8_t)CELL_GCM_TRANSFER_LOCAL_TO_LOCAL, 0x1000u, 256u, 0u, 0u, 0x2000u, 256u, 0u, 0u, 64u, 64u, 4u);
	VROW(SetTransferImage, 1, (uint8_t)CELL_GCM_TRANSFER_LOCAL_TO_LOCAL, 0x1000u, 8192u, 3u, 5u, 0x2000u, 8192u, 7u, 1u, 2000u, 1500u, 4u);
	VROW(SetTransferReportData, 0, 0x1000u, 0u, 4u);
	VROW(SetConvertSwizzleFormat, 0, 0x1000u, 64u, 64u, 0u, 0u, 0x2000u, 256u, 0u, 0u, 64u, 64u, 4u,
	     (uint32_t)CELL_GCM_TRANSFER_LOCAL_TO_LOCAL);
	VROW(SetConvertSwizzleFormat, 1, 0x1000u, 512u, 256u, 0u, 0u, 0x2000u, 2048u, 0u, 0u, 512u, 256u, 2u,
	     (uint32_t)CELL_GCM_TRANSFER_LOCAL_TO_LOCAL);

	/* labels, reports, small state */
	VROW(SetWaitLabel, 0, (uint8_t)64, 1u);
	VROW(SetWriteBackEndLabel, 0, (uint8_t)64, 1u);
	VROW(SetWriteCommandLabel, 0, (uint8_t)64, 1u);
	VROW(SetWriteTextureLabel, 0, (uint8_t)64, 1u);
	VROW(SetReport, 0, (uint8_t)1, 1u);
	VROW(SetTimeStamp, 0, 1u);
	VROW(SetRenderEnable, 0, 1u, 0u);
	VROW(SetUpdateFragmentProgramParameter, 0, 0x1000u);
	VROW(SetPointSize, 0, 4.0f);

	/* textures and surfaces */
	{
		CellGcmTexture t;
		memset(&t, 0, sizeof t);
		t.format = CELL_GCM_TEXTURE_A8R8G8B8 | CELL_GCM_TEXTURE_LN; t.mipmap = 1; t.dimension = 2;
		t.remap = 0xaae4u; t.width = 64; t.height = 64; t.depth = 1; t.location = CELL_GCM_LOCATION_LOCAL;
		t.pitch = 256; t.offset = 0x10000;
		VROW(SetTexture, 0, (uint8_t)0, &t);
		VROW(SetVertexTexture, 0, (uint8_t)0, &t);
		VROW(SetTextureBorder, 0, (uint8_t)0, &t, (uint8_t)1);
		VROW(SetTextureAddress, 0, (uint8_t)0, 1, 1, 1, 0, 0, 0);
		VROW(SetTextureAddressAnisoBias, 0, (uint8_t)0, 1, 1, 1, 0, 0, 0, 0);
		VROW(SetTextureAddressAnisoBiasRemap, 0, (uint8_t)0, 1, 1, 1, 0, 0, 0, 0, 0);
		VROW(SetTextureControl, 0, (uint8_t)0, 1u, 0, 0xfff, 0);
		VROW(SetTextureControlAlphaKill, 0, (uint8_t)0, 1u, 0, 0xfff, 0, 0);
		VROW(SetTextureFilter, 0, (uint8_t)0, 0, 1, 2, 1);
		VROW(SetTextureFilterSigned, 0, (uint8_t)0, 0, 1, 2, 1, 0, 0, 0, 0);
		VROW(SetTextureOptimization, 0, (uint8_t)0, 8, 0, 0);
		VROW(SetTextureRemap, 0, (uint8_t)0, 0xaae4u);
		VROW(SetVertexTextureAddress, 0, (uint8_t)0, 1, 1);
		VROW(SetVertexTextureBorderColor, 0, (uint8_t)0, 0u);
		VROW(SetVertexTextureControl, 0, (uint8_t)0, 1u, 0, 0xfff);
		VROW(SetVertexTextureFilter, 0, (uint8_t)0, 0);
	}
	{
		CellGcmSurface s;
		memset(&s, 0, sizeof s);
		s.type = CELL_GCM_SURFACE_PITCH; s.colorFormat = CELL_GCM_SURFACE_A8R8G8B8; s.colorTarget = CELL_GCM_SURFACE_TARGET_0;
		s.colorLocation[0] = CELL_GCM_LOCATION_LOCAL; s.colorOffset[0] = 0x100000; s.colorPitch[0] = 256;
		for (int i = 1; i < 4; i++) { s.colorLocation[i] = CELL_GCM_LOCATION_LOCAL; s.colorPitch[i] = 64; }
		s.depthFormat = CELL_GCM_SURFACE_Z24S8; s.depthLocation = CELL_GCM_LOCATION_LOCAL;
		s.depthOffset = 0x200000; s.depthPitch = 256; s.width = 64; s.height = 64;
		VROW(SetSurface, 0, &s);
		VROW(SetSurfaceWindow, 0, &s, CELL_GCM_WINDOW_ORIGIN_BOTTOM, CELL_GCM_SURFACE_CENTER_1);
	}

	/* program loads from a configuration (no program container) */
	{
		CellCgbVertexProgramConfiguration vc;
		CellCgbFragmentProgramConfiguration fc;
		memset(&vc, 0, sizeof vc); memset(&fc, 0, sizeof fc);
		vc.instructionSlot = 0; vc.instructionCount = 9; vc.attributeInputMask = 1; vc.registerCount = 4;
		fc.offset = 0x3000; fc.attributeInputMask = 1; fc.fragmentControl = 0x400; fc.registerCount = 2;
		VROW(SetVertexProgramLoad, 0, &vc, vdata);
		VROW(SetVertexProgramLoadSlot, 0, 0u, 9u, vdata);
		VROW(SetVertexProgramLoadSlot, 1, 0u, 512u, vdata);
		VROW(SetFragmentProgramLoad, 0, &fc);
		VROW(SetFragmentProgramLoadLocation, 0, &fc, (uint32_t)CELL_GCM_LOCATION_LOCAL);
		VROW(SetVertexProgramParameterBlock, 0, 0u, 100u, (const float *)vdata);
	}

	/* fixed counts */
	reset(); cellGcmFinishMeasure(&mctx, 1u);
	check_fixed("cellGcmFinish", (uint32_t)(mctx.current - (mbuf + 8)), cellGcmFinishMeasureSize(1000u, 1u), 2u);
	reset(); cellGcmFlushMeasure(&mctx);
	check_fixed("cellGcmFlush", (uint32_t)(mctx.current - (mbuf + 8)), cellGcmFlushMeasureSize(1000u), 0u);
	reset(); cellGcmSetFlipMeasure(&mctx, (uint8_t)0);
	check_fixed("cellGcmSetFlip", (uint32_t)(mctx.current - (mbuf + 8)), cellGcmSetFlipMeasureSize(1000u, (uint8_t)0), 19u);
	reset(); cellGcmSetWaitFlipMeasure(&mctx);
	check_fixed("cellGcmSetWaitFlip", (uint32_t)(mctx.current - (mbuf + 8)), cellGcmSetWaitFlipMeasureSize(1000u), 4u);
}

/* Two threads measuring at once share the one measure scratch: each must get
 * the single-threaded answer every time (in-scratch, past-scratch, multi-packet). */
static uint32_t conc_want[3];
static volatile unsigned conc_bad[2];

static void conc_work(unsigned who)
{
	for (unsigned i = 0; i < 300u; i++) {
		if (cellGcmSetDrawInlineArrayMeasureSize(0u, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 2100u, vdata) != conc_want[0]) conc_bad[who]++;
		if (cellGcmSetNopCommandMeasureSize(0u, 20000u) != conc_want[1]) conc_bad[who]++;
		if (cellGcmSetDrawArraysMeasureSize(0u, CELL_GCM_PRIMITIVE_QUADS, 0u, 5000u) != conc_want[2]) conc_bad[who]++;
	}
}

static void conc_entry(uint64_t arg) { (void)arg; conc_work(1); }

static void run_concurrent(void)
{
	sys_ppu_thread_t tid;
	uint64_t ret = 0;
	conc_want[0] = cellGcmSetDrawInlineArrayMeasureSize(0u, (uint8_t)CELL_GCM_PRIMITIVE_QUADS, 2100u, vdata);
	conc_want[1] = cellGcmSetNopCommandMeasureSize(0u, 20000u);
	conc_want[2] = cellGcmSetDrawArraysMeasureSize(0u, CELL_GCM_PRIMITIVE_QUADS, 0u, 5000u);
	conc_bad[0] = conc_bad[1] = 0;
	++rows;
	if (sys_ppu_thread_create(&tid, conc_entry, 0, 1000, 65536, SYS_PPU_THREAD_CREATE_JOINABLE, "measure-conc") != 0) {
		++bad;
		printf("GCM_MEASURE_FAIL concurrent: thread create failed\n");
		return;
	}
	conc_work(0);
	sys_ppu_thread_join(tid, &ret);
	if (conc_bad[0] || conc_bad[1] || conc_want[1] != 20000u) {
		++bad;
		printf("GCM_MEASURE_FAIL concurrent: %u + %u wrong counts (nop 20000 measured %u)\n", conc_bad[0], conc_bad[1], conc_want[1]);
	}
}

#ifdef CELL_GCM_DEBUG
/* libgcm_cmddbg: a check callback that itself measures must not be reached
 * while a Measure runs (it would wait on the scratch the outer Measure holds),
 * and checking must work again afterwards. */
static volatile unsigned dbg_calls;
static volatile uint32_t dbg_nested;

static void dbg_callback(uint32_t *cmd)
{
	(void)cmd;
	++dbg_calls;
	dbg_nested = cellGcmSetNopCommandMeasureSize(0u, 1u);
}

static void run_debug(void)
{
	uint32_t want, got;
	gCellGcmDebugCheckCallback = dbg_callback;
	cellGcmDebugCheckEnable(1);

	/* the writer with mode 0xff fails a rule: the callback runs (and measures) */
	reset(); dbg_calls = 0; dbg_nested = 0;
	cellGcmSetDrawBegin(&wctx, 0xffu);
	want = (uint32_t)(wctx.current - wbuf);
	++rows;
	if (!dbg_calls || dbg_nested != 1u) {
		++bad;
		printf("GCM_MEASURE_FAIL debug: writer check ran the callback %u times, nested Measure %u\n", dbg_calls, dbg_nested);
	}

	/* the same command measured: no rule checked, no callback, the writer's count */
	dbg_calls = 0;
	got = cellGcmSetDrawBeginMeasureSize(0u, 0xffu);
	reset(); cellGcmSetDrawBeginMeasure(&mctx, 0xffu);
	++rows;
	if (dbg_calls || got != want || (uint32_t)(mctx.current - (mbuf + 8)) != want) {
		++bad;
		printf("GCM_MEASURE_FAIL debug: Measure ran the callback %u times, MeasureSize %u, Measure %u, writer %u\n",
		       dbg_calls, got, (uint32_t)(mctx.current - (mbuf + 8)), want);
	}

	/* checking is back on this thread after the Measure */
	reset(); dbg_calls = 0;
	cellGcmSetDrawBegin(&wctx, 0xffu);
	++rows;
	if (!dbg_calls) {
		++bad;
		printf("GCM_MEASURE_FAIL debug: no check callback after a Measure (checking left off)\n");
	}
	cellGcmDebugCheckEnable(0);
	gCellGcmDebugCheckCallback = 0;
}
#endif

int main(void)
{
	run_battery();
	run_hand();
	run_variable();
	run_concurrent();
#ifdef CELL_GCM_DEBUG
	run_debug();
#endif
	printf("gcm-measure-battery: %u rows, %u bad\n", rows, bad);
	printf(bad ? "GCM_MEASURE_FAIL %u\n" : "GCM_MEASURE_OK\n", bad);
	return bad != 0;
}
