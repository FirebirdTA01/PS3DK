/* Host test of libmstream's effect loader (ms_dsp.c): pages, handles, errors and the copied image. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ms_dsp.h"

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v & 0xffff); }

/* An SPU program linked at `base`: `code` bytes of 0x11, and at base + code + 0x100 a data
 * segment of 64 bytes of 0x22 followed by `bss` bytes that are not in the file. */
static uint8_t elf[0x8000];
static uint32_t whole;
static const uint8_t *program(uint32_t base, uint32_t code, uint32_t bss)
{
	memset(elf, 0xee, sizeof elf);
	memset(elf, 0, 52);
	memcpy(elf, "\177ELF\1\2\1", 7);
	put16(elf + 16, 2); put16(elf + 18, 23); put32(elf + 24, base + 16); put32(elf + 28, 52);
	put16(elf + 42, 32); put16(elf + 44, 3);
	uint8_t *ph = elf + 52;
	memset(ph, 0, 96);
	put32(ph, 1); put32(ph + 4, 0x200); put32(ph + 8, base); put32(ph + 16, code); put32(ph + 20, code);
	ph += 32;
	put32(ph, 1); put32(ph + 4, 0x200 + code); put32(ph + 8, base + code + 0x100); put32(ph + 16, 64); put32(ph + 20, 64 + bss);
	ph += 32;
	put32(ph, 4); put32(ph + 8, 0x30000); put32(ph + 16, 32); put32(ph + 20, 32);   /* a note: not loaded */
	memset(elf + 0x200, 0x11, code); memset(elf + 0x200 + code, 0x22, 64);
	whole = code + 0x100 + 64 + bss;
	return elf;
}

static uint8_t *memory;
static ms_dsp_pages d, before;
static uint8_t image_before[MS_DSP_MAX_PAGES * MS_DSP_PAGE_BYTES];
static int handle, page;
static void fresh(int count) { memset(memory, 0xcc, MS_DSP_MAX_PAGES * MS_DSP_PAGE_BYTES); ms_dsp_init(&d, memory, count); }
static int load(const uint8_t *image, int h, int p) { handle = page = -9; return ms_dsp_load(&d, image, h, p, &handle, &page); }

/* a load that has to fail, and to change nothing */
static int refused(const uint8_t *image, int h, int p, int error)
{
	before = d; memcpy(image_before, memory, sizeof image_before);
	return load(image, h, p) == error && handle == -9 && page == -9 && !memcmp(&before, &d, sizeof d) && !memcmp(image_before, memory, sizeof image_before);
}

static int all(const uint8_t *p, int v, size_t n) { while (n--) if (*p++ != v) return 0; return 1; }

int main(void)
{
	memory = aligned_alloc(128, MS_DSP_MAX_PAGES * MS_DSP_PAGE_BYTES);

	/* the image as it lies in local store, for a program linked at 0 and one linked elsewhere */
	for (uint32_t base = 0; base <= 0x1080; base += 0x1080) {
		fresh(3);
		CHECK(load(program(base, 0x180, 300), -1, -1) == 0 && handle == 0 && page == 0);
		const ms_dsp_effect *e = ms_dsp_find(&d, 0, &page);
		CHECK(e && page == 0 && e->at == 0 && e->entry == 16 && e->size == ((whole + 16 + 127) & ~127u) && d.page[0].used == e->size);
		CHECK(all(memory, 0x11, 0x180) && all(memory + 0x180, 0, 0x100) && all(memory + 0x280, 0x22, 64) && all(memory + 0x2c0, 0, MS_DSP_PAGE_BYTES - 0x2c0));
		CHECK(load(elf, -1, -1) == 0 && handle == 1 && page == 0);
		e = ms_dsp_find(&d, 1, 0);
		CHECK(e && e->at == e->size && e->entry == e->at + 16 && d.page[0].used == 2 * e->size && all(memory + e->at, 0x11, 0x180));
		CHECK(d.page[0].epoch == 0 && d.page[1].epoch == 0);   /* a load leaves what is there */
	}

	/* the next effect in a page lies behind the first one's .bss */
	fresh(1);
	CHECK(load(program(0, 0x100, 0x400), -1, -1) == 0 && load(elf, -1, -1) == 0);
	CHECK(all(memory + 0x240, 0, 0x400) && ms_dsp_find(&d, 1, 0)->at >= 0x640 && all(memory + ms_dsp_find(&d, 1, 0)->at, 0x11, 0x100));

	/* sizes are 16 bytes more, rounded up to 128: one byte below, at and above the boundary */
	for (int extra = -1; extra <= 1; extra++) {
		fresh(1);
		CHECK(load(program(0, 0x100, (uint32_t)(48 + extra)), -1, -1) == 0 && whole == (uint32_t)(0x270 + extra) && d.page[0].used == (extra > 0 ? 0x300u : 0x280u));
	}

	/* a page filled to the last byte, then one that does not fit */
	fresh(2);
	CHECK(load(program(0, 0x100, 0x2000 - 0x250), -1, -1) == 0 && d.page[0].used == 0x2000);
	CHECK(load(program(0, 0x100, 0x1000 - 0x250), -1, -1) == 0 && page == 0 && d.page[0].used == MS_DSP_PAGE_BYTES);
	CHECK(refused(program(0, 0x100, 0), -1, 0, MS_DSP_ERR_FULL));
	CHECK(load(elf, -1, -1) == 0 && page == 1 && handle == 2);
	CHECK(refused(program(0, 0x100, MS_DSP_PAGE_BYTES - 0x250 + 1), -1, -1, MS_DSP_ERR_FULL));

	/* handles: the lowest free one, or any the caller names; no handle twice */
	fresh(3);
	(void)program(0, 0x100, 0);
	CHECK(load(elf, 5, -1) == 0 && handle == 5 && page == 0);
	CHECK(refused(elf, 5, 2, MS_DSP_ERR_FULL));
	CHECK(load(elf, 0, 1) == 0 && handle == 0 && page == 1);
	CHECK(load(elf, -1, 2) == 0 && handle == 1 && page == 2);
	CHECK(load(elf, 256, 2) == 0 && handle == 256);
	CHECK(refused(elf, -1, 3, MS_DSP_ERR_INVAL) && refused(elf, -1, -2, MS_DSP_ERR_INVAL) && refused(0, -1, 0, MS_DSP_ERR_INVAL));

	/* a reset page forgets its handles and bytes, and its handles are used again */
	const uint32_t epoch = d.page[2].epoch;
	CHECK(ms_dsp_reset(&d, 2) == 0 && d.page[2].used == 0 && d.page[2].epoch == epoch + 1 && all(d.page[2].image, 0, MS_DSP_PAGE_BYTES));
	CHECK(!ms_dsp_find(&d, 1, 0) && !ms_dsp_find(&d, 256, 0) && ms_dsp_find(&d, 0, 0) && ms_dsp_find(&d, 5, 0));
	CHECK(load(elf, -1, 2) == 0 && handle == 1 && ms_dsp_find(&d, 1, 0)->at == 0 && d.page[2].epoch == epoch + 1);
	CHECK(ms_dsp_reset(&d, 3) == MS_DSP_ERR_INVAL && ms_dsp_reset(&d, -1) == MS_DSP_ERR_INVAL);

	/* sixteen effects in a page, however small */
	fresh(2);
	(void)program(0, 0x40, 0);
	for (int i = 0; i < 2 * MS_DSP_PAGE_EFFECTS; i++) CHECK(load(elf, -1, -1) == 0 && handle == i && page == i / MS_DSP_PAGE_EFFECTS);
	CHECK(refused(elf, -1, -1, MS_DSP_ERR_FULL));

	/* no pages at all */
	ms_dsp_init(&d, 0, 0);
	CHECK(load(elf, -1, -1) == MS_DSP_ERR_FULL && load(elf, -1, 0) == MS_DSP_ERR_INVAL);

	/* programs that cannot be used */
	fresh(1);
	static const struct { int at; uint32_t v; } wrong[] = {
		{ 0, 0 }, { 4, 0x02020100 } /* 64-bit */, { 4, 0x01010100 } /* little-endian */, { 16, 2u << 16 | 21 } /* PPU */,
		{ 24, 0x3000 } /* entry outside */, { 52 + 20, 0x80 } /* more in the file than in memory */,
		{ 52 + 8, 0x40000 }, { 52 + 20, 0x40001 }, { 52 + 20, 0xffffffff }, { 40, 52u << 16 | 8 } /* short headers */,
	};
	for (size_t i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
		(void)program(0, 0x100, 0);
		put32(elf + wrong[i].at, wrong[i].v);
		if (!refused(elf, -1, -1, MS_DSP_ERR_IMAGE)) { failures++; printf("FAIL wrong program %d accepted\n", (int)i); }
		checks++;
	}
	(void)program(0, 0x100, 0); put16(elf + 44, 0); put32(elf + 24, 0xffffff90u);   /* no segments at all */
	CHECK(refused(elf, -1, -1, MS_DSP_ERR_IMAGE));

	printf("libmstream-dsp: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
