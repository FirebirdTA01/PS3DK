/* libmstream effects: the programs loaded into the pages, and the slots that use them.
 * No PS3 headers, so the host tests build it.
 *
 * An effect is a whole SPU program (ELF32, big-endian) that runs at any address.  It is
 * copied into one of up to seven 12 KiB pages in main memory as it will lie in local
 * store.  The SPU worker fetches what a load added; after a reset it starts the page again. */
#ifndef MS_DSP_H
#define MS_DSP_H
#include "ms_names.h"

#include <stdint.h>

#define MS_DSP_PAGE_BYTES   0x3000u
#define MS_DSP_MAX_PAGES    7
#define MS_DSP_PAGE_EFFECTS 16      /* most effects in one page (measured) */
#define MS_DSP_SLOTS        8
#define MS_DSP_PARAM_BYTES  248     /* what an effect may use of its parameter block */
#define MS_DSP_PARAM_STRIDE 256     /* from one slot's block to the next */
#define MS_DSP_OFF          (-1)
#define MS_DSP_ANY          (-1)    /* let the loader choose the handle or the page */

typedef struct ms_dsp_effect {
	int32_t handle;
	uint32_t used;       /* 0: this entry is free */
	uint32_t entry;      /* the setup function and the size, in bytes from the start of the page */
	uint32_t at, size;
} ms_dsp_effect;

typedef struct ms_dsp_page {
	uint8_t *image;      /* MS_DSP_PAGE_BYTES, 128-byte aligned */
	uint32_t used;       /* bytes, a multiple of 128 */
	uint32_t epoch;      /* changes with every reset */
	ms_dsp_effect effects[MS_DSP_PAGE_EFFECTS];
} ms_dsp_page;

typedef struct ms_dsp_pages {
	int32_t count;
	ms_dsp_page page[MS_DSP_MAX_PAGES];
} ms_dsp_pages;

#define MS_DSP_ERR_INVAL (-2)   /* no such page, or no image */
#define MS_DSP_ERR_FULL  (-3)   /* no room, or the handle is in use */
#define MS_DSP_ERR_IMAGE (-4)   /* not an SPU program that can be used here */

/* `memory`: count * MS_DSP_PAGE_BYTES, 128-byte aligned (may be 0 when count is 0). */
void ms_dsp_init(ms_dsp_pages *d, uint8_t *memory, int count);

/* Loads the program at `image` and returns 0 with its handle and page, or an error: then
 * nothing has changed. */
int ms_dsp_load(ms_dsp_pages *d, const uint8_t *image, int handle, int page, int *got_handle, int *got_page);

/* Forgets every effect of a page. */
int ms_dsp_reset(ms_dsp_pages *d, int page);

/* The loaded effect with this handle, and its page; 0 when there is none. */
const ms_dsp_effect *ms_dsp_find(const ms_dsp_pages *d, int handle, int *page);

#endif
