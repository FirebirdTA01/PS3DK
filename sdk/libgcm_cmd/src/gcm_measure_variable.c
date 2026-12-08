/* Measure forms for the variable-size GCM commands (and the commands whose
 * writer is not a fixed BEGIN/stores/END shape; the fixed-size ones are in
 * gcm_measure.c, generated).
 *
 * cellGcm<X>Measure(ctx, ...) advances ctx->current by the number of words
 * cellGcm<X>(ctx, ...) would write, and cellGcm<X>MeasureSize(n, ...) returns
 * n plus that number.  Neither writes the caller's buffer, calls the caller's
 * callback, or changes begin/end; a *Pointer form leaves *pointer unchanged.
 * Neither can fail: no memory is allocated.
 *
 * How: the writer itself runs against a private counting context whose buffer
 * is one static scratch and whose callback adds the words written so far and
 * rewinds, so the count is exactly what the writer emits for those arguments
 * (including packet splitting).  The counting context keeps the caller's
 * current pointer modulo 16 bytes, because the *AlignedPointer forms pad to a
 * 16-byte boundary.  One thread measures at a time; another waits for the
 * scratch.  A linked profiler ignores the writers run while measuring, and in
 * libgcm_cmddbg no rule is checked and no check callback runs (so a callback
 * cannot reenter a Measure while it holds the scratch).
 *
 * A single reservation larger than the scratch is counted and refused: every
 * writer that can make one (the Pointer and AlignedPointer forms, inline
 * transfers, vertex-program constants and parameter blocks, perf-mon markers,
 * NopCommand) reserves exactly the words it then writes, as its last
 * reservation, and returns without writing when refused.  The three
 * DrawInline*AlignedPointer writers reserve the most padding up front rather
 * than the padding they write, so their counts are computed instead
 * (ms_inline_aligned_words).  The battery checks counts past the scratch size
 * against the writers.
 *
 * Finish, Flush, SetFlip and SetWaitFlip are firmware calls or need a live
 * GPU context, so their counts are constants (2, 0, 19 and 4 words; the
 * SetWaitFlip words are a wait on label 1 for value 0).
 *
 * Arguments the writer itself refuses (for example a zero count) count as
 * what the writer emits for them, usually 0. */

#include <stdint.h>
#undef PS3TC_PROF_AUTO
#include <cell/gcm.h>
#include <sys/ppu_thread.h>
#include <sys/timer.h>

/* Holds the largest reservation a writer makes before a later one: one
 * inline packet (2047 data words + header) or one vertex-program upload
 * (512 instructions), with room for the 16-byte residue. */
#define MS_SCRATCH_WORDS 8192u

static uint32_t ms_scratch[MS_SCRATCH_WORDS] __attribute__((aligned(16)));
static int ms_scratch_busy;

/* The profiler (libps3dkprof), when linked, ignores the GCM writers this
 * thread runs while a Measure is in progress: the counting context's writes
 * are not the application's commands.  Weak: libgcm_cmd does not need it. */
extern void ps3dk_prof__measure_enter(void) __attribute__((weak));
extern void ps3dk_prof__measure_leave(void) __attribute__((weak));

#ifdef CELL_GCM_DEBUG
/* libgcm_cmddbg (this file is built there with CELL_GCM_DEBUG): the checker
 * skips this thread while measuring (src/debug/gcm_debug.c). */
void ps3tc_gcm_debug_measure_enter(void);
void ps3tc_gcm_debug_measure_leave(void);
#define MS_DEBUG_ENTER() ps3tc_gcm_debug_measure_enter()
#define MS_DEBUG_LEAVE() ps3tc_gcm_debug_measure_leave()
#else
#define MS_DEBUG_ENTER() ((void)0)
#define MS_DEBUG_LEAVE() ((void)0)
#endif

typedef struct ms_shadow {
	CellGcmContextData c; /* first member: the callback receives &c */
	uint32_t counted;
} ms_shadow;

static int32_t ms_callback(CellGcmContextData *c, uint32_t count)
{
	ms_shadow *m = (ms_shadow *)c;
	m->counted += (uint32_t)(c->current - c->begin);
	c->current = c->begin;
	if (count <= (uint32_t)(c->end - c->begin))
		return 0;
	/* larger than the scratch: the writer's last reservation, exactly the
	 * words it would write; count them and refuse (it writes nothing) */
	m->counted += count;
	return -1;
}

/* Take the scratch: yield while another thread holds it, then sleep briefly
 * so a waiter never starves a lower-priority holder. */
static void ms_lock(void)
{
	unsigned spins = 0;
	while (__atomic_exchange_n(&ms_scratch_busy, 1, __ATOMIC_ACQUIRE) != 0) {
		if (++spins < 16u)
			sys_ppu_thread_yield();
		else
			sys_timer_usleep(20);
	}
}

/* user: the caller's context (NULL for MeasureSize: residue 0). */
static void ms_open(ms_shadow *m, const CellGcmContextData *user)
{
	/* current is a 32-bit effective address in both data models */
	uint32_t residue = user ? (((uint32_t)user->current & 15u) >> 2) : 0u;

	if (ps3dk_prof__measure_enter)
		ps3dk_prof__measure_enter();
	MS_DEBUG_ENTER();
	ms_lock();
	m->counted = 0;
	m->c.begin = ms_scratch + residue;
	m->c.current = m->c.begin;
	m->c.end = ms_scratch + MS_SCRATCH_WORDS;
	m->c.callback = ms_callback;
}

static uint32_t ms_close(ms_shadow *m)
{
	uint32_t total = m->counted + (uint32_t)(m->c.current - m->c.begin);
	__atomic_store_n(&ms_scratch_busy, 0, __ATOMIC_RELEASE);
	MS_DEBUG_LEAVE();
	if (ps3dk_prof__measure_leave)
		ps3dk_prof__measure_leave();
	return total;
}

/* The words a DrawInline*AlignedPointer writer emits at current: 0 to 3 zero
 * pad words so the data after the one header word starts 16-byte aligned,
 * the header, then count data words. */
static uint32_t ms_inline_aligned_words(uint32_t current, uint32_t count)
{
	uint32_t pad = 4u - (((current + 4u) & 15u) >> 2);
	if (pad == 4u)
		pad = 0;
	return pad + 1u + count;
}

void cellGcmFinishMeasure(CellGcmContextData *thisContext, uint32_t ref)
{
	(void)ref;
	thisContext->current += 2u;
}

uint32_t cellGcmFinishMeasureSize(uint32_t thisContext, uint32_t ref)
{
	(void)ref;
	return thisContext + 2u;
}

void cellGcmFlushMeasure(CellGcmContextData *thisContext)
{
	thisContext->current += 0u;
}

uint32_t cellGcmFlushMeasureSize(uint32_t thisContext)
{
	return thisContext + 0u;
}

void cellGcmInlineTransferMeasure(CellGcmContextData *thisContext, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords, uint8_t location)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmInlineTransfer(&ms.c, dstOffset, srcAdr, sizeInWords, location);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmInlineTransferMeasureSize(uint32_t thisContext, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords, uint8_t location)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmInlineTransfer(&ms.c, dstOffset, srcAdr, sizeInWords, location);
	return thisContext + ms_close(&ms);
}

void cellGcmSetClearSurfaceMeasure(CellGcmContextData *thisContext, uint32_t mask)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetClearSurface(&ms.c, mask);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetClearSurfaceMeasureSize(uint32_t thisContext, uint32_t mask)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetClearSurface(&ms.c, mask);
	return thisContext + ms_close(&ms);
}

void cellGcmSetConvertSwizzleFormatMeasure(CellGcmContextData *thisContext, uint32_t dstOffset, uint32_t dstWidth, uint32_t dstHeight, uint32_t dstX, uint32_t dstY, uint32_t srcOffset, uint32_t srcPitch, uint32_t srcX, uint32_t srcY, uint32_t width, uint32_t height, uint32_t bytesPerPixel, uint32_t mode)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetConvertSwizzleFormat(&ms.c, dstOffset, dstWidth, dstHeight, dstX, dstY, srcOffset, srcPitch, srcX, srcY, width, height, bytesPerPixel, mode);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetConvertSwizzleFormatMeasureSize(uint32_t thisContext, uint32_t dstOffset, uint32_t dstWidth, uint32_t dstHeight, uint32_t dstX, uint32_t dstY, uint32_t srcOffset, uint32_t srcPitch, uint32_t srcX, uint32_t srcY, uint32_t width, uint32_t height, uint32_t bytesPerPixel, uint32_t mode)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetConvertSwizzleFormat(&ms.c, dstOffset, dstWidth, dstHeight, dstX, dstY, srcOffset, srcPitch, srcX, srcY, width, height, bytesPerPixel, mode);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawArraysMeasure(CellGcmContextData *thisContext, uint32_t type, uint32_t start, uint32_t count)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetDrawArrays(&ms.c, type, start, count);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawArraysMeasureSize(uint32_t thisContext, uint32_t type, uint32_t start, uint32_t count)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetDrawArrays(&ms.c, type, start, count);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawBeginMeasure(CellGcmContextData *thisContext, uint32_t type)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetDrawBegin(&ms.c, type);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawBeginMeasureSize(uint32_t thisContext, uint32_t type)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetDrawBegin(&ms.c, type);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawEndMeasure(CellGcmContextData *thisContext)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetDrawEnd(&ms.c);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawEndMeasureSize(uint32_t thisContext)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetDrawEnd(&ms.c);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawIndexArrayMeasure(CellGcmContextData *thisContext, uint8_t mode, uint32_t count, uint8_t type, uint8_t location, uint32_t indicies)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetDrawIndexArray(&ms.c, mode, count, type, location, indicies);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawIndexArrayMeasureSize(uint32_t thisContext, uint8_t mode, uint32_t count, uint8_t type, uint8_t location, uint32_t indicies)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetDrawIndexArray(&ms.c, mode, count, type, location, indicies);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawInlineArrayMeasure(CellGcmContextData *thisContext, uint8_t mode, uint32_t count, const void *data)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetDrawInlineArray(&ms.c, mode, count, data);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawInlineArrayMeasureSize(uint32_t thisContext, uint8_t mode, uint32_t count, const void *data)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetDrawInlineArray(&ms.c, mode, count, data);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawInlineArrayAlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	thisContext->current += ms_inline_aligned_words((uint32_t)thisContext->current, count);
}

void cellGcmSetDrawInlineArrayPointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetDrawInlineArrayPointer(&ms.c, count, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawInlineArrayPointerMeasureSize(uint32_t thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, 0);
	cellGcmSetDrawInlineArrayPointer(&ms.c, count, &ms_unused_pointer);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawInlineIndexArray16Measure(CellGcmContextData *thisContext, uint8_t mode, uint32_t start, uint32_t count, const uint16_t *data)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetDrawInlineIndexArray16(&ms.c, mode, start, count, data);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawInlineIndexArray16MeasureSize(uint32_t thisContext, uint8_t mode, uint32_t start, uint32_t count, const uint16_t *data)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetDrawInlineIndexArray16(&ms.c, mode, start, count, data);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawInlineIndexArray16AlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	thisContext->current += ms_inline_aligned_words((uint32_t)thisContext->current, count);
}

void cellGcmSetDrawInlineIndexArray16PointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetDrawInlineIndexArray16Pointer(&ms.c, count, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawInlineIndexArray16PointerMeasureSize(uint32_t thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, 0);
	cellGcmSetDrawInlineIndexArray16Pointer(&ms.c, count, &ms_unused_pointer);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawInlineIndexArray32Measure(CellGcmContextData *thisContext, uint8_t mode, uint32_t start, uint32_t count, const uint32_t *data)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetDrawInlineIndexArray32(&ms.c, mode, start, count, data);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawInlineIndexArray32MeasureSize(uint32_t thisContext, uint8_t mode, uint32_t start, uint32_t count, const uint32_t *data)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetDrawInlineIndexArray32(&ms.c, mode, start, count, data);
	return thisContext + ms_close(&ms);
}

void cellGcmSetDrawInlineIndexArray32AlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	thisContext->current += ms_inline_aligned_words((uint32_t)thisContext->current, count);
}

void cellGcmSetDrawInlineIndexArray32PointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetDrawInlineIndexArray32Pointer(&ms.c, count, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetDrawInlineIndexArray32PointerMeasureSize(uint32_t thisContext, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, 0);
	cellGcmSetDrawInlineIndexArray32Pointer(&ms.c, count, &ms_unused_pointer);
	return thisContext + ms_close(&ms);
}

void cellGcmSetFlipMeasure(CellGcmContextData *thisContext, uint8_t id)
{
	(void)id;
	thisContext->current += 19u;
}

uint32_t cellGcmSetFlipMeasureSize(uint32_t thisContext, uint8_t id)
{
	(void)id;
	return thisContext + 19u;
}

void cellGcmSetFragmentProgramMeasure(CellGcmContextData *thisContext, CGprogram prog, uint32_t offset)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetFragmentProgram(&ms.c, prog, offset);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetFragmentProgramMeasureSize(uint32_t thisContext, CGprogram prog, uint32_t offset)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetFragmentProgram(&ms.c, prog, offset);
	return thisContext + ms_close(&ms);
}

void cellGcmSetFragmentProgramControlMeasure(CellGcmContextData *thisContext, CGprogram prog, uint8_t controlTxp, uint8_t reserved0, uint8_t reserved1)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetFragmentProgramControl(&ms.c, prog, controlTxp, reserved0, reserved1);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetFragmentProgramControlMeasureSize(uint32_t thisContext, CGprogram prog, uint8_t controlTxp, uint8_t reserved0, uint8_t reserved1)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetFragmentProgramControl(&ms.c, prog, controlTxp, reserved0, reserved1);
	return thisContext + ms_close(&ms);
}

void cellGcmSetFragmentProgramLoadMeasure(CellGcmContextData *thisContext, const CellCgbFragmentProgramConfiguration *conf)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetFragmentProgramLoad(&ms.c, conf);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetFragmentProgramLoadMeasureSize(uint32_t thisContext, const CellCgbFragmentProgramConfiguration *conf)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetFragmentProgramLoad(&ms.c, conf);
	return thisContext + ms_close(&ms);
}

void cellGcmSetFragmentProgramLoadLocationMeasure(CellGcmContextData *thisContext, const CellCgbFragmentProgramConfiguration *conf, uint32_t location)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetFragmentProgramLoadLocation(&ms.c, conf, location);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetFragmentProgramLoadLocationMeasureSize(uint32_t thisContext, const CellCgbFragmentProgramConfiguration *conf, uint32_t location)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetFragmentProgramLoadLocation(&ms.c, conf, location);
	return thisContext + ms_close(&ms);
}

void cellGcmSetFragmentProgramOffsetMeasure(CellGcmContextData *thisContext, CGprogram prog, uint32_t offset, uint32_t location)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetFragmentProgramOffset(&ms.c, prog, offset, location);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetFragmentProgramOffsetMeasureSize(uint32_t thisContext, CGprogram prog, uint32_t offset, uint32_t location)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetFragmentProgramOffset(&ms.c, prog, offset, location);
	return thisContext + ms_close(&ms);
}

void cellGcmSetFragmentProgramParameterMeasure(CellGcmContextData *thisContext, CGprogram prog, CGparameter param, const float *values, uint32_t addrOffset)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetFragmentProgramParameter(&ms.c, prog, param, values, addrOffset);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetFragmentProgramParameterMeasureSize(uint32_t thisContext, CGprogram prog, CGparameter param, const float *values, uint32_t addrOffset)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetFragmentProgramParameter(&ms.c, prog, param, values, addrOffset);
	return thisContext + ms_close(&ms);
}

void cellGcmSetFragmentProgramParameterPointerMeasure(CellGcmContextData *thisContext, CGprogram prog, CGparameter param, uint32_t offset, uint32_t srcOffset)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetFragmentProgramParameterPointer(&ms.c, prog, param, offset, srcOffset);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetFragmentProgramParameterPointerMeasureSize(uint32_t thisContext, CGprogram prog, CGparameter param, uint32_t offset, uint32_t srcOffset)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetFragmentProgramParameterPointer(&ms.c, prog, param, offset, srcOffset);
	return thisContext + ms_close(&ms);
}

void cellGcmSetInlineTransferMeasure(CellGcmContextData *thisContext, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetInlineTransfer(&ms.c, dstOffset, srcAdr, sizeInWords);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetInlineTransferMeasureSize(uint32_t thisContext, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetInlineTransfer(&ms.c, dstOffset, srcAdr, sizeInWords);
	return thisContext + ms_close(&ms);
}

void cellGcmSetInlineTransferAlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t offset, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetInlineTransferAlignedPointer(&ms.c, offset, count, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

void cellGcmSetInlineTransferPointerMeasure(CellGcmContextData *thisContext, uint32_t offset, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetInlineTransferPointer(&ms.c, offset, count, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetInlineTransferPointerMeasureSize(uint32_t thisContext, uint32_t offset, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, 0);
	cellGcmSetInlineTransferPointer(&ms.c, offset, count, &ms_unused_pointer);
	return thisContext + ms_close(&ms);
}

void cellGcmSetNopCommandMeasure(CellGcmContextData *thisContext, uint32_t count)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetNopCommand(&ms.c, count);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetNopCommandMeasureSize(uint32_t thisContext, uint32_t count)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetNopCommand(&ms.c, count);
	return thisContext + ms_close(&ms);
}

void cellGcmSetPerfMonMarkerMeasure(CellGcmContextData *thisContext, const char *szString)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetPerfMonMarker(&ms.c, szString);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetPerfMonMarkerMeasureSize(uint32_t thisContext, const char *szString)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetPerfMonMarker(&ms.c, szString);
	return thisContext + ms_close(&ms);
}

void cellGcmSetPerfMonPushMarkerMeasure(CellGcmContextData *thisContext, const char *szString)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetPerfMonPushMarker(&ms.c, szString);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetPerfMonPushMarkerMeasureSize(uint32_t thisContext, const char *szString)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetPerfMonPushMarker(&ms.c, szString);
	return thisContext + ms_close(&ms);
}

void cellGcmSetPointSizeMeasure(CellGcmContextData *thisContext, float size)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetPointSize(&ms.c, size);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetPointSizeMeasureSize(uint32_t thisContext, float size)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetPointSize(&ms.c, size);
	return thisContext + ms_close(&ms);
}

void cellGcmSetPolygonStipplePatternMeasure(CellGcmContextData *thisContext, const uint32_t pattern[32])
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetPolygonStipplePattern(&ms.c, pattern);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetPolygonStipplePatternMeasureSize(uint32_t thisContext, const uint32_t pattern[32])
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetPolygonStipplePattern(&ms.c, pattern);
	return thisContext + ms_close(&ms);
}

void cellGcmSetRenderEnableMeasure(CellGcmContextData *thisContext, uint32_t enable, uint32_t offset)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetRenderEnable(&ms.c, enable, offset);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetRenderEnableMeasureSize(uint32_t thisContext, uint32_t enable, uint32_t offset)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetRenderEnable(&ms.c, enable, offset);
	return thisContext + ms_close(&ms);
}

void cellGcmSetReportMeasure(CellGcmContextData *thisContext, uint8_t type, uint32_t index)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetReport(&ms.c, type, index);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetReportMeasureSize(uint32_t thisContext, uint8_t type, uint32_t index)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetReport(&ms.c, type, index);
	return thisContext + ms_close(&ms);
}

void cellGcmSetSkipNopMeasure(CellGcmContextData *thisContext, uint32_t count)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetSkipNop(&ms.c, count);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetSkipNopMeasureSize(uint32_t thisContext, uint32_t count)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetSkipNop(&ms.c, count);
	return thisContext + ms_close(&ms);
}

void cellGcmSetSurfaceMeasure(CellGcmContextData *thisContext, const CellGcmSurface *surface)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetSurface(&ms.c, surface);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetSurfaceMeasureSize(uint32_t thisContext, const CellGcmSurface *surface)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetSurface(&ms.c, surface);
	return thisContext + ms_close(&ms);
}

void cellGcmSetSurfaceWindowMeasure(CellGcmContextData *thisContext, const CellGcmSurface *surface, uint32_t origin, uint32_t pixelCenter)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetSurfaceWindow(&ms.c, surface, origin, pixelCenter);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetSurfaceWindowMeasureSize(uint32_t thisContext, const CellGcmSurface *surface, uint32_t origin, uint32_t pixelCenter)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetSurfaceWindow(&ms.c, surface, origin, pixelCenter);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureMeasure(CellGcmContextData *thisContext, uint8_t index, const CellGcmTexture *texture)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTexture(&ms.c, index, texture);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureMeasureSize(uint32_t thisContext, uint8_t index, const CellGcmTexture *texture)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTexture(&ms.c, index, texture);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureAddressMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureAddress(&ms.c, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureAddressMeasureSize(uint32_t thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureAddress(&ms.c, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureAddressAnisoBiasMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureAddressAnisoBias(&ms.c, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureAddressAnisoBiasMeasureSize(uint32_t thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureAddressAnisoBias(&ms.c, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureAddressAnisoBiasRemapMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias, uint8_t signedRemap)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureAddressAnisoBiasRemap(&ms.c, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias, signedRemap);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureAddressAnisoBiasRemapMeasureSize(uint32_t thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias, uint8_t signedRemap)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureAddressAnisoBiasRemap(&ms.c, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias, signedRemap);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureBorderMeasure(CellGcmContextData *thisContext, uint8_t index, const CellGcmTexture *texture, uint8_t border)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureBorder(&ms.c, index, texture, border);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureBorderMeasureSize(uint32_t thisContext, uint8_t index, const CellGcmTexture *texture, uint8_t border)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureBorder(&ms.c, index, texture, border);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureControlMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureControl(&ms.c, index, enable, minlod, maxlod, maxaniso);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureControlMeasureSize(uint32_t thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureControl(&ms.c, index, enable, minlod, maxlod, maxaniso);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureControlAlphaKillMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso, uint8_t alphakill)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureControlAlphaKill(&ms.c, index, enable, minlod, maxlod, maxaniso, alphakill);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureControlAlphaKillMeasureSize(uint32_t thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso, uint8_t alphakill)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureControlAlphaKill(&ms.c, index, enable, minlod, maxlod, maxaniso, alphakill);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureFilterMeasure(CellGcmContextData *thisContext, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureFilter(&ms.c, index, bias, min, mag, conv);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureFilterMeasureSize(uint32_t thisContext, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureFilter(&ms.c, index, bias, min, mag, conv);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureFilterSignedMeasure(CellGcmContextData *thisContext, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv, uint8_t as, uint8_t rs, uint8_t gs, uint8_t bs)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureFilterSigned(&ms.c, index, bias, min, mag, conv, as, rs, gs, bs);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureFilterSignedMeasureSize(uint32_t thisContext, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv, uint8_t as, uint8_t rs, uint8_t gs, uint8_t bs)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureFilterSigned(&ms.c, index, bias, min, mag, conv, as, rs, gs, bs);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureOptimizationMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t slope, uint8_t iso, uint8_t aniso)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureOptimization(&ms.c, index, slope, iso, aniso);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureOptimizationMeasureSize(uint32_t thisContext, uint8_t index, uint8_t slope, uint8_t iso, uint8_t aniso)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureOptimization(&ms.c, index, slope, iso, aniso);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTextureRemapMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t remap)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTextureRemap(&ms.c, index, remap);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTextureRemapMeasureSize(uint32_t thisContext, uint8_t index, uint32_t remap)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTextureRemap(&ms.c, index, remap);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTimeStampMeasure(CellGcmContextData *thisContext, uint32_t index)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTimeStamp(&ms.c, index);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTimeStampMeasureSize(uint32_t thisContext, uint32_t index)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTimeStamp(&ms.c, index);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTransferDataMeasure(CellGcmContextData *thisContext, uint8_t mode, uint32_t dst, uint32_t outpitch, uint32_t src, uint32_t inpitch, uint32_t linelength, uint32_t linecount)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTransferData(&ms.c, mode, dst, outpitch, src, inpitch, linelength, linecount);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTransferDataMeasureSize(uint32_t thisContext, uint8_t mode, uint32_t dst, uint32_t outpitch, uint32_t src, uint32_t inpitch, uint32_t linelength, uint32_t linecount)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTransferData(&ms.c, mode, dst, outpitch, src, inpitch, linelength, linecount);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTransferImageMeasure(CellGcmContextData *thisContext, uint8_t mode, uint32_t dstOffset, uint32_t dstPitch, uint32_t dstX, uint32_t dstY, uint32_t srcOffset, uint32_t srcPitch, uint32_t srcX, uint32_t srcY, uint32_t width, uint32_t height, uint32_t bytesPerPixel)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTransferImage(&ms.c, mode, dstOffset, dstPitch, dstX, dstY, srcOffset, srcPitch, srcX, srcY, width, height, bytesPerPixel);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTransferImageMeasureSize(uint32_t thisContext, uint8_t mode, uint32_t dstOffset, uint32_t dstPitch, uint32_t dstX, uint32_t dstY, uint32_t srcOffset, uint32_t srcPitch, uint32_t srcX, uint32_t srcY, uint32_t width, uint32_t height, uint32_t bytesPerPixel)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTransferImage(&ms.c, mode, dstOffset, dstPitch, dstX, dstY, srcOffset, srcPitch, srcX, srcY, width, height, bytesPerPixel);
	return thisContext + ms_close(&ms);
}

void cellGcmSetTransferReportDataMeasure(CellGcmContextData *thisContext, uint32_t offset, uint32_t index, uint32_t count)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetTransferReportData(&ms.c, offset, index, count);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetTransferReportDataMeasureSize(uint32_t thisContext, uint32_t offset, uint32_t index, uint32_t count)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetTransferReportData(&ms.c, offset, index, count);
	return thisContext + ms_close(&ms);
}

void cellGcmSetUpdateFragmentProgramParameterMeasure(CellGcmContextData *thisContext, uint32_t offset)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetUpdateFragmentProgramParameter(&ms.c, offset);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetUpdateFragmentProgramParameterMeasureSize(uint32_t thisContext, uint32_t offset)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetUpdateFragmentProgramParameter(&ms.c, offset);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexProgramMeasure(CellGcmContextData *thisContext, CGprogram prog, void *ucode)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgram(&ms.c, prog, ucode);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexProgramMeasureSize(uint32_t thisContext, CGprogram prog, void *ucode)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexProgram(&ms.c, prog, ucode);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexProgramConstantsMeasure(CellGcmContextData *thisContext, uint32_t start, uint32_t count, const float *data)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramConstants(&ms.c, start, count, data);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexProgramConstantsMeasureSize(uint32_t thisContext, uint32_t start, uint32_t count, const float *data)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexProgramConstants(&ms.c, start, count, data);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexProgramConstantsAlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t start, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramConstantsAlignedPointer(&ms.c, start, count, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

void cellGcmSetVertexProgramConstantsPointerMeasure(CellGcmContextData *thisContext, uint32_t start, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramConstantsPointer(&ms.c, start, count, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexProgramConstantsPointerMeasureSize(uint32_t thisContext, uint32_t start, uint32_t count, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, 0);
	cellGcmSetVertexProgramConstantsPointer(&ms.c, start, count, &ms_unused_pointer);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexProgramLoadMeasure(CellGcmContextData *thisContext, const CellCgbVertexProgramConfiguration *conf, const void *ucode)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramLoad(&ms.c, conf, ucode);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexProgramLoadMeasureSize(uint32_t thisContext, const CellCgbVertexProgramConfiguration *conf, const void *ucode)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexProgramLoad(&ms.c, conf, ucode);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexProgramLoadSlotMeasure(CellGcmContextData *thisContext, uint32_t loadSlot, uint32_t instCount, const void *ucode)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramLoadSlot(&ms.c, loadSlot, instCount, ucode);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexProgramLoadSlotMeasureSize(uint32_t thisContext, uint32_t loadSlot, uint32_t instCount, const void *ucode)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexProgramLoadSlot(&ms.c, loadSlot, instCount, ucode);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexProgramParameterMeasure(CellGcmContextData *thisContext, CGparameter param, const float *values)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramParameter(&ms.c, param, values);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexProgramParameterMeasureSize(uint32_t thisContext, CGparameter param, const float *values)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexProgramParameter(&ms.c, param, values);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexProgramParameterBlockMeasure(CellGcmContextData *thisContext, uint32_t baseConst, uint32_t constCount, const float *values)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramParameterBlock(&ms.c, baseConst, constCount, values);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexProgramParameterBlockMeasureSize(uint32_t thisContext, uint32_t baseConst, uint32_t constCount, const float *values)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexProgramParameterBlock(&ms.c, baseConst, constCount, values);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexProgramParameterBlockAlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t baseConst, uint32_t constCount, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramParameterBlockAlignedPointer(&ms.c, baseConst, constCount, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

void cellGcmSetVertexProgramParameterBlockPointerMeasure(CellGcmContextData *thisContext, uint32_t baseConst, uint32_t constCount, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, thisContext);
	cellGcmSetVertexProgramParameterBlockPointer(&ms.c, baseConst, constCount, &ms_unused_pointer);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexProgramParameterBlockPointerMeasureSize(uint32_t thisContext, uint32_t baseConst, uint32_t constCount, void **pointer)
{
	(void)pointer;
	ms_shadow ms;
	void *ms_unused_pointer = 0;
	ms_open(&ms, 0);
	cellGcmSetVertexProgramParameterBlockPointer(&ms.c, baseConst, constCount, &ms_unused_pointer);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexTextureMeasure(CellGcmContextData *thisContext, uint8_t index, const CellGcmTexture *texture)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexTexture(&ms.c, index, texture);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexTextureMeasureSize(uint32_t thisContext, uint8_t index, const CellGcmTexture *texture)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexTexture(&ms.c, index, texture);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexTextureAddressMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexTextureAddress(&ms.c, index, wraps, wrapt);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexTextureAddressMeasureSize(uint32_t thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexTextureAddress(&ms.c, index, wraps, wrapt);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexTextureBorderColorMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t color)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexTextureBorderColor(&ms.c, index, color);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexTextureBorderColorMeasureSize(uint32_t thisContext, uint8_t index, uint32_t color)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexTextureBorderColor(&ms.c, index, color);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexTextureControlMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexTextureControl(&ms.c, index, enable, minlod, maxlod);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexTextureControlMeasureSize(uint32_t thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexTextureControl(&ms.c, index, enable, minlod, maxlod);
	return thisContext + ms_close(&ms);
}

void cellGcmSetVertexTextureFilterMeasure(CellGcmContextData *thisContext, uint8_t index, uint16_t bias)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetVertexTextureFilter(&ms.c, index, bias);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetVertexTextureFilterMeasureSize(uint32_t thisContext, uint8_t index, uint16_t bias)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetVertexTextureFilter(&ms.c, index, bias);
	return thisContext + ms_close(&ms);
}

void cellGcmSetWaitFlipMeasure(CellGcmContextData *thisContext)
{
	thisContext->current += 4u;
}

uint32_t cellGcmSetWaitFlipMeasureSize(uint32_t thisContext)
{
	return thisContext + 4u;
}

void cellGcmSetWaitLabelMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t value)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetWaitLabel(&ms.c, index, value);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetWaitLabelMeasureSize(uint32_t thisContext, uint8_t index, uint32_t value)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetWaitLabel(&ms.c, index, value);
	return thisContext + ms_close(&ms);
}

void cellGcmSetWriteBackEndLabelMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t value)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetWriteBackEndLabel(&ms.c, index, value);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetWriteBackEndLabelMeasureSize(uint32_t thisContext, uint8_t index, uint32_t value)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetWriteBackEndLabel(&ms.c, index, value);
	return thisContext + ms_close(&ms);
}

void cellGcmSetWriteCommandLabelMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t value)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetWriteCommandLabel(&ms.c, index, value);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetWriteCommandLabelMeasureSize(uint32_t thisContext, uint8_t index, uint32_t value)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetWriteCommandLabel(&ms.c, index, value);
	return thisContext + ms_close(&ms);
}

void cellGcmSetWriteTextureLabelMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t value)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmSetWriteTextureLabel(&ms.c, index, value);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmSetWriteTextureLabelMeasureSize(uint32_t thisContext, uint8_t index, uint32_t value)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmSetWriteTextureLabel(&ms.c, index, value);
	return thisContext + ms_close(&ms);
}

void cellGcmTransferDataMeasure(CellGcmContextData *thisContext, uint32_t dst, uint32_t dstPitch, uint32_t src, uint32_t srcPitch, uint32_t bytesPerRow, uint32_t rowCount)
{
	ms_shadow ms;
	ms_open(&ms, thisContext);
	cellGcmTransferData(&ms.c, dst, dstPitch, src, srcPitch, bytesPerRow, rowCount);
	thisContext->current += ms_close(&ms);
}

uint32_t cellGcmTransferDataMeasureSize(uint32_t thisContext, uint32_t dst, uint32_t dstPitch, uint32_t src, uint32_t srcPitch, uint32_t bytesPerRow, uint32_t rowCount)
{
	ms_shadow ms;
	ms_open(&ms, 0);
	cellGcmTransferData(&ms.c, dst, dstPitch, src, srcPitch, bytesPerRow, rowCount);
	return thisContext + ms_close(&ms);
}
