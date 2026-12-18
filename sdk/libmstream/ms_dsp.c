/* libmstream effects: loading programs into pages (see ms_dsp.h). */
#include <string.h>
#include "ms_dsp.h"

/* ELF32, big-endian, read by the byte: the same on the PPU and on a test host */
#define EM_SPU  23
#define PT_LOAD 1
static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }

/* Walks the loadable segments.  With `to` 0 it only measures: *low is the first address, rounded
 * down to 128, and *size the bytes from there to the end plus 16 (measured), rounded up to 128.  The
 * program's .bss counts, so that the next effect in the page cannot lie on it.  Returns 0, or -1 for a program that cannot
 * be used; the interface passes no length, so the offsets in the file itself have to be trusted. */
static int segments(const uint8_t *elf, uint32_t *low, uint32_t *size, uint8_t *to)
{
	static const uint8_t ident[6] = { 0x7f, 'E', 'L', 'F', 1 /* 32-bit */, 2 /* big-endian */ };
	if (memcmp(elf, ident, sizeof ident) != 0 || be16(elf + 18) != EM_SPU || be16(elf + 42) < 32) return -1;
	const uint8_t *ph = elf + be32(elf + 28);
	const uint32_t step = be16(elf + 42), count = be16(elf + 44);
	uint32_t lo = UINT32_MAX, hi = 0;
	for (uint32_t i = 0; i < count; i++, ph += step) {
		if (be32(ph) != PT_LOAD || be32(ph + 20) == 0) continue;
		const uint32_t at = be32(ph + 8), in_file = be32(ph + 16), in_memory = be32(ph + 20);
		if (to) {
			memcpy(to + (at - *low), elf + be32(ph + 4), in_file);   /* the rest of the page is already 0 */
			continue;
		}
		if (in_file > in_memory || at >= 0x40000u || in_memory > 0x40000u - at) return -1;
		if (at < lo) lo = at;
		if (at + in_memory > hi) hi = at + in_memory;
	}
	if (to) return 0;
	if (hi == 0) return -1;
	*low = lo & ~127u;
	*size = ((hi - *low) + 16u + 127u) & ~127u;
	return 0;
}

void ms_dsp_init(ms_dsp_pages *d, uint8_t *memory, int count)
{
	memset(d, 0, sizeof *d);
	d->count = count;
	for (int i = 0; i < count; i++) d->page[i].image = memory + (size_t)i * MS_DSP_PAGE_BYTES;
	if (count) memset(memory, 0, (size_t)count * MS_DSP_PAGE_BYTES);
}

const ms_dsp_effect *ms_dsp_find(const ms_dsp_pages *d, int handle, int *page)
{
	for (int p = 0; p < d->count; p++)
		for (int i = 0; i < MS_DSP_PAGE_EFFECTS; i++) {
			const ms_dsp_effect *e = &d->page[p].effects[i];
			if (e->used && e->handle == handle) { if (page) *page = p; return e; }
		}
	return 0;
}

static ms_dsp_effect *room(ms_dsp_page *p, uint32_t size)
{
	if (size > MS_DSP_PAGE_BYTES - p->used) return 0;
	for (int i = 0; i < MS_DSP_PAGE_EFFECTS; i++) if (!p->effects[i].used) return &p->effects[i];
	return 0;
}

int ms_dsp_load(ms_dsp_pages *d, const uint8_t *image, int handle, int page, int *got_handle, int *got_page)
{
	uint32_t low, size;
	if (!image || page < MS_DSP_ANY || page >= d->count) return MS_DSP_ERR_INVAL;
	if (segments(image, &low, &size, 0) != 0) return MS_DSP_ERR_IMAGE;
	const uint32_t entry = be32(image + 24) - low;
	if (entry >= size) return MS_DSP_ERR_IMAGE;

	ms_dsp_effect *e = 0;
	int at = page == MS_DSP_ANY ? 0 : page;
	const int end = page == MS_DSP_ANY ? d->count : page + 1;
	while (at < end && !(e = room(&d->page[at], size))) at++;
	if (!e) return MS_DSP_ERR_FULL;
	if (handle == MS_DSP_ANY) {   /* the lowest free number (measured) */
		handle = 0;
		while (ms_dsp_find(d, handle, 0)) handle++;
	} else if (ms_dsp_find(d, handle, 0)) {
		return MS_DSP_ERR_FULL;
	}

	ms_dsp_page *p = &d->page[at];
	(void)segments(image, &low, &size, p->image + p->used);
	*e = (ms_dsp_effect){ handle, 1, p->used + entry, p->used, size };
	p->used += size;
	p->version++;
	*got_handle = handle;
	*got_page = at;
	return 0;
}

int ms_dsp_reset(ms_dsp_pages *d, int page)
{
	if (page < 0 || page >= d->count) return MS_DSP_ERR_INVAL;
	ms_dsp_page *p = &d->page[page];
	memset(p->effects, 0, sizeof p->effects);
	memset(p->image, 0, MS_DSP_PAGE_BYTES);
	p->used = 0;
	p->version++;
	return 0;
}
