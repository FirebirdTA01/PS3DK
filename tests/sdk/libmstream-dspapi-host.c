/* Host test of libmstream's effect calls (ms_dsp_api.c): slots, masks, loading. */
#include <cell/mstream.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ms_api.h"

ms_system ms_sys;
int ms_sys_live;
static int last_error;
void ms_set_error(int err) { last_error = err; }

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
/* the error the statement leaves, 0 for none */
#define ERROR_OF(x) (last_error = 0, (void)(x), last_error)

static int start(void *mem, int streams, int subs, int pages, int flags)
{
	const ms_config c = { streams, subs, pages, flags };
	return ms_system_init(&ms_sys, mem, &c);
}

static uint8_t elf[1024];
static void put(int at, uint32_t v) { for (int i = 0; i < 4; i++) elf[at + i] = (uint8_t)(v >> (24 - 8 * i)); }
static void program(void)   /* 256 bytes at 0, entry 0x20 */
{
	memcpy(elf, "\177ELF\1\2\1", 7);
	put(16, 2u << 16 | 23); put(24, 0x20); put(28, 52); put(40, 52u << 16 | 32); put(44, 1u << 16);
	put(52, 1); put(56, 0x100); put(52 + 16, 0x100); put(52 + 20, 0x100);
	memset(elf + 0x100, 0x11, 0x100);
}

int main(void)
{
	/* the caller's memory is enough at every size, also when it is only 16-byte aligned; the sanitizer
	 * sees a write outside it */
	static const int streams[] = { 1, 2, 63, 256, 511, 512 }, subs[] = { 0, 1, 31 };
	int bad = 0;
	for (int i = 0; i < 6; i++) for (int j = 0; j < 3; j++) for (int pages = 0; pages <= 7; pages++) for (int off = 0; off < 128; off += 48) {
		const ms_config c = { streams[i], subs[j], pages, 0 };
		const size_t need = (size_t)ms_needed_size(&c, 0);
		uint8_t *block = aligned_alloc(128, (need + (size_t)off + 127) & ~(size_t)127);
		uint8_t *mem = block + off;
		if (ms_system_init(&ms_sys, mem, &c) != 0) { bad++; printf("no room: %d streams %d subs %d pages\n", streams[i], subs[j], pages); free(block); continue; }
		const ms_slot *last = ms_bus_slots(&ms_sys, subs[j]) + MS_DSP_SLOTS;
		const uint8_t *masks_end = (const uint8_t *)(ms_sys.masks + (subs[j] + 1) * MS_DSP_SLOTS);
		bad += (uintptr_t)ms_sys.slots % 128 != 0 || (const uint8_t *)ms_sys.slots < ms_sys.needed + streams[i] || masks_end > mem + need;
		for (int p = 0; p < pages; p++) {
			const uint8_t *at = ms_sys.dsp.page[p].image;
			bad += (uintptr_t)at % 128 != 0 || at < (const uint8_t *)last || at + MS_DSP_PAGE_BYTES > (const uint8_t *)ms_sys.masks;
		}
		free(block);
	}
	CHECK(bad == 0);

	CHECK(ERROR_OF(cellMSCoreSetDSP(0, CELL_MS_DSP_SLOT_0, 1)) == CELL_MS_ERROR_WRONGSTATE && cellMSCoreGetDSPParamAddr(0, CELL_MS_DSP_SLOT_0) == 0);
	CHECK(ERROR_OF(cellMSDSPResetPage(0)) == CELL_MS_ERROR_WRONGSTATE && cellMSDSPLoadDSPFromMemory(elf, &(CellMSDSP){ 0 }, -1, -1) == -1);

	const ms_config c = { 4, 2, 2, 0 };
	void *mem = aligned_alloc(128, ((size_t)ms_needed_size(&c, 0) + 127) & ~(size_t)127);
	CHECK(start(mem, 4, 2, 2, 0) == 0);
	ms_sys_live = 1;

	/* every stream, open or not, and every bus has eight empty slots with a parameter block each */
	static const int channel[] = { 0, 3, CELL_MS_MASTER_BUS, CELL_MS_SUBBUS_1, CELL_MS_SUBBUS_2 };
	uint8_t *seen[40];
	int n = 0;
	for (int k = 0; k < 5; k++) for (int s = 0; s < 8; s++) {
		const CELL_MS_DSPSLOTS slot = (CELL_MS_DSPSLOTS)s;
		last_error = 0;
		CHECK(cellMSCoreGetDSPHandle(channel[k], slot) == CELL_MS_DSPOFF);
		uint8_t *p = cellMSCoreGetDSPParamAddr(channel[k], slot);
		CHECK(p && (uintptr_t)p % 128 == 0 && last_error == 0);
		memset(p, 16 * k + s + 1, MS_DSP_PARAM_BYTES);
		cellMSCoreSetDSP(channel[k], slot, 100 * k + s);
		cellMSCoreBypassDSP(channel[k], slot, s & 1 ? CELL_MS_BYPASSED : CELL_MS_NOTBYPASSED);
		seen[n++] = p;
	}
	int same = 1;
	for (int k = 0; k < 5; k++) for (int s = 0; s < 8; s++) {
		const uint8_t *p = seen[8 * k + s];
		for (int i = 0; i < MS_DSP_PARAM_BYTES; i++) same &= p[i] == 16 * k + s + 1;
		same &= cellMSCoreGetDSPHandle(channel[k], (CELL_MS_DSPSLOTS)s) == 100 * k + s && ((const ms_slot *)(const void *)p)->flags == (MS_SLOT_START | (s & 1 ? MS_SLOT_BYPASS : 0));
	}
	CHECK(same);   /* no block, handle or switch shares a byte with another */
	cellMSCoreBypassDSP(0, CELL_MS_DSP_SLOT_1, CELL_MS_NOTBYPASSED);
	CHECK(ms_stream_slots(&ms_sys, 0)[1].flags == MS_SLOT_START);

	/* numbers outside the tables */
	static const int none[] = { -1, 4, CELL_MS_SUBBUS_3, CELL_MS_BUS_FLAG | 0x40000000, (int)0x80000000u };
	for (int k = 0; k < 5; k++) {
		CHECK(ERROR_OF(cellMSCoreSetDSP(none[k], CELL_MS_DSP_SLOT_0, 1)) == CELL_MS_ERROR_INVAL);
		CHECK(ERROR_OF(cellMSCoreBypassDSP(none[k], CELL_MS_DSP_SLOT_0, CELL_MS_BYPASSED)) == CELL_MS_ERROR_INVAL);
		CHECK(cellMSCoreGetDSPParamAddr(none[k], CELL_MS_DSP_SLOT_0) == 0 && cellMSCoreGetDSPHandle(none[k], CELL_MS_DSP_SLOT_0) == CELL_MS_DSPOFF);
		CHECK(cellMSCoreGetMasks(none[k], CELL_MS_INMASK, CELL_MS_DSP_SLOT_0) == 0);
	}
	CHECK(ERROR_OF(cellMSCoreGetDSPHandle(0, (CELL_MS_DSPSLOTS)8)) == CELL_MS_ERROR_INVAL);

	/* opening a stream empties its slots and keeps the parameters */
	const int s = ms_stream_open(&ms_sys);
	CHECK(s == 0);
	for (int i = 0; i < 8; i++) CHECK(cellMSCoreGetDSPHandle(0, (CELL_MS_DSPSLOTS)i) == CELL_MS_DSPOFF && seen[i][100] == i + 1);
	CHECK(cellMSCoreGetDSPHandle(3, CELL_MS_DSP_SLOT_7) == 107);

	/* masks: a bus has them, a stream does not */
	for (int k = 2; k < 5; k++) for (int w = 0; w < 2; w++) for (int i = 0; i < 8; i++)
		CHECK(cellMSCoreGetMask(channel[k], (CELL_MS_DSPMASKS)w, CELL_MS_DSP_SLOT_3, i) == 1 << i);
	cellMSCoreSetMask(CELL_MS_SUBBUS_1, CELL_MS_OUTMASK, CELL_MS_DSP_SLOT_2, 7, (char)0xA5);
	CHECK(cellMSCoreGetMask(CELL_MS_SUBBUS_1, CELL_MS_OUTMASK, CELL_MS_DSP_SLOT_2, 7) == 0xA5);
	CHECK(cellMSCoreGetMask(CELL_MS_SUBBUS_1, CELL_MS_INMASK, CELL_MS_DSP_SLOT_2, 7) == 0x80 &&
	      cellMSCoreGetMask(CELL_MS_SUBBUS_1, CELL_MS_OUTMASK, CELL_MS_DSP_SLOT_3, 7) == 0x80 &&
	      cellMSCoreGetMask(CELL_MS_SUBBUS_2, CELL_MS_OUTMASK, CELL_MS_DSP_SLOT_2, 7) == 0x80 &&
	      cellMSCoreGetMask(CELL_MS_MASTER_BUS, CELL_MS_OUTMASK, CELL_MS_DSP_SLOT_2, 7) == 0x80);
	int others = 0;   /* no other bus, slot or direction changed */
	for (int k = 2; k < 5; k++) for (int w = 0; w < 2; w++) for (int i = 0; i < 8; i++)
		others += cellMSCoreGetMask(channel[k], (CELL_MS_DSPMASKS)w, (CELL_MS_DSPSLOTS)i, 7) != 0x80;
	CHECK(others == 1);
	static const char eight[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
	cellMSCoreSetMasks(CELL_MS_MASTER_BUS, CELL_MS_INMASK, CELL_MS_DSP_SLOT_7, eight);
	CHECK(!memcmp(cellMSCoreGetMasks(CELL_MS_MASTER_BUS, CELL_MS_INMASK, CELL_MS_DSP_SLOT_7), eight, 8));
	CHECK(ERROR_OF(cellMSCoreSetMask(0, CELL_MS_INMASK, CELL_MS_DSP_SLOT_0, 0, 1)) == CELL_MS_ERROR_INVALID_TYPE);
	CHECK(ERROR_OF(cellMSCoreSetMasks(0, CELL_MS_INMASK, CELL_MS_DSP_SLOT_0, eight)) == CELL_MS_ERROR_INVALID_TYPE);
	CHECK(ERROR_OF(cellMSCoreGetMask(0, CELL_MS_INMASK, CELL_MS_DSP_SLOT_0, 0)) == CELL_MS_ERROR_INVALID_TYPE && cellMSCoreGetMasks(0, CELL_MS_INMASK, CELL_MS_DSP_SLOT_0) == 0);
	CHECK(ERROR_OF(cellMSCoreSetMask(CELL_MS_MASTER_BUS, CELL_MS_INMASK, CELL_MS_DSP_SLOT_0, 8, 1)) == CELL_MS_ERROR_INVAL);
	CHECK(ERROR_OF(cellMSCoreSetMasks(CELL_MS_MASTER_BUS, CELL_MS_INMASK, CELL_MS_DSP_SLOT_0, 0)) == CELL_MS_ERROR_INVAL);

	/* loading through the interface */
	program();
	CellMSDSP d = { -9, -9, -9, -9 };
	CHECK(cellMSDSPLoadDSPFromMemory(elf, &d, CELL_MS_ALLOC_DSPHANDLE, (int)CELL_MS_ALLOC_PAGE) == 0 && d.handle == 0 && d.page == 0 && d.memoryUsed == 384 && d.memoryAvail == 0x3000 - 384);
	CHECK(cellMSDSPLoadDSPFromMemory(elf, &d, 9, 1) == 9 && d.handle == 9 && d.page == 1);
	const CellMSDSP before = d;
	CHECK(ERROR_OF(cellMSDSPLoadDSPFromMemory(elf, &d, 9, 0)) == CELL_MS_ERROR_RESOURCEUNAVAIL && ERROR_OF(cellMSDSPLoadDSPFromMemory(elf, &d, -1, 2)) == CELL_MS_ERROR_INVAL &&
	      ERROR_OF(cellMSDSPLoadDSPFromMemory(0, &d, -1, 0)) == CELL_MS_ERROR_INVAL && ERROR_OF(cellMSDSPLoadDSPFromMemory(elf + 1, &d, -1, 0)) == CELL_MS_ERROR_INVALIDELF &&
	      !memcmp(&d, &before, sizeof d));
	CHECK(ERROR_OF(cellMSDSPLoadDSPFromMemory(elf, 0, -1, 0)) == CELL_MS_ERROR_INVAL && cellMSDSPLoadDSPFromMemory(elf, &d, -1, 0) == 1);
	/* the same effect set again: the slot is off until it is turned on (measured) */
	cellMSCoreSetDSP(0, CELL_MS_DSP_SLOT_0, 9);
	cellMSCoreBypassDSP(0, CELL_MS_DSP_SLOT_0, CELL_MS_NOTBYPASSED);
	CHECK(ms_stream_slots(&ms_sys, 0)->flags == MS_SLOT_START);
	ms_stream_slots(&ms_sys, 0)->flags = 0;   /* as after the period in which it started */
	cellMSCoreSetDSP(0, CELL_MS_DSP_SLOT_0, 9);
	CHECK(ms_stream_slots(&ms_sys, 0)->flags == (MS_SLOT_START | MS_SLOT_BYPASS));
	CHECK(cellMSDSPResetPage(1) == 0 && cellMSCoreGetDSPHandle(0, CELL_MS_DSP_SLOT_0) == 9 && cellMSDSPLoadDSPFromMemory(elf, &d, 9, 1) == 9 && d.memoryUsed == 384);
	CHECK(cellMSDSPResetPage(2) == -1 && ERROR_OF(cellMSDSPResetPage(-1)) == CELL_MS_ERROR_INVAL);

	free(mem);
	printf("libmstream-dspapi: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
