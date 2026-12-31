/* libmstream effect calls: loading effect programs, the eight slots of every stream
 * and bus, and the channel masks of the buses.  The rules are measured. */
#include <string.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_lock.h"

_Static_assert(CELL_MS_DSP_PAGESIZE == MS_DSP_PAGE_BYTES, "page size");
_Static_assert(CELL_MS_DSPOFF == MS_DSP_OFF && CELL_MS_ALLOC_DSPHANDLE == MS_DSP_ANY, "handles");

static int fail(int err)
{
	ms_set_error(err);
	return -1;
}

static int load_error(int rc)
{
	return fail(rc == MS_DSP_ERR_INVAL ? CELL_MS_ERROR_INVAL : rc == MS_DSP_ERR_FULL ? CELL_MS_ERROR_RESOURCEUNAVAIL :
	            CELL_MS_ERROR_INVALIDELF);
}

int cellMSDSPLoadDSPFromMemory(const void *DSPEffect, CellMSDSP *user, const int handle, const int page)
{
	ms_set_error(0);
	MS_LOCKED();
	int got, at;
	if (!ms_sys_live) return fail(CELL_MS_ERROR_WRONGSTATE);
	if (!user) return fail(CELL_MS_ERROR_INVAL);
	const int rc = ms_dsp_load(&ms_sys.dsp, DSPEffect, handle, page, &got, &at);
	if (rc != 0) return load_error(rc);   /* *user stays as it was */
	user->memoryUsed = (int)ms_sys.dsp.page[at].used;
	user->memoryAvail = (int)(MS_DSP_PAGE_BYTES - ms_sys.dsp.page[at].used);
	user->handle = got;
	user->page = at;
	return got;
}

/* The worker fetches the pages by itself, without the lock: an effect is not taken away under it. */
int cellMSDSPResetPage(const int pageNum)
{
	ms_set_error(0);
	MS_LOCKED_WHEN_FREE(&ms_sys.fx_busy);
	if (!ms_sys_live) return fail(CELL_MS_ERROR_WRONGSTATE);
	return ms_dsp_reset(&ms_sys.dsp, pageNum) == 0 ? 0 : fail(CELL_MS_ERROR_INVAL);
}

/* The slot of a stream (open or closed) or a bus; 0 with the error set when there is none. */
static ms_slot *slot_of(int chNo, int slot)
{
	if (!ms_sys_live) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return 0; }
	const int is_bus = chNo >= 0 && (chNo & CELL_MS_BUS_FLAG);
	const int n = is_bus ? chNo & ~CELL_MS_BUS_FLAG : chNo;
	if (n < 0 || (is_bus ? n > ms_sys.config.subs : n >= ms_sys.config.streams) || slot < 0 || slot >= MS_DSP_SLOTS) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return 0;
	}
	return (is_bus ? ms_bus_slots(&ms_sys, n) : ms_stream_slots(&ms_sys, n)) + slot;
}

void cellMSCoreSetDSP(int chNo, const CELL_MS_DSPSLOTS slot, const int dspHandle)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_slot *s = slot_of(chNo, (int)slot);
	if (!s) return;
	s->handle = dspHandle;
	/* also when it is the same effect again: it starts anew, and not before
	 * cellMSCoreBypassDSP turns the slot on (measured) */
	s->flags |= MS_SLOT_START | MS_SLOT_BYPASS;
}

void cellMSCoreBypassDSP(int chNo, const CELL_MS_DSPSLOTS slot, const CELL_MS_BYPASS bypass)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_slot *s = slot_of(chNo, (int)slot);
	if (!s) return;
	if (bypass != CELL_MS_NOTBYPASSED) s->flags |= MS_SLOT_BYPASS;
	else s->flags &= ~MS_SLOT_BYPASS;
}

int cellMSCoreGetDSPHandle(int chNo, const CELL_MS_DSPSLOTS slot)
{
	ms_set_error(0);
	MS_LOCKED();
	const ms_slot *s = slot_of(chNo, (int)slot);
	return s ? s->handle : CELL_MS_DSPOFF;
}

void *cellMSCoreGetDSPParamAddr(int chNo, const CELL_MS_DSPSLOTS slot)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_slot *s = slot_of(chNo, (int)slot);
	return s ? s->param : 0;
}

/* ---- masks: only a bus has them ---- */

static char *masks_of(int chNo, CELL_MS_DSPMASKS which, CELL_MS_DSPSLOTS slot)
{
	if (!slot_of(chNo, (int)slot)) return 0;
	if (!(chNo & CELL_MS_BUS_FLAG) || (which != CELL_MS_INMASK && which != CELL_MS_OUTMASK)) {
		ms_set_error(CELL_MS_ERROR_INVALID_TYPE);
		return 0;
	}
	return ms_sys.masks[(chNo & ~CELL_MS_BUS_FLAG) * MS_DSP_SLOTS + (int)slot][which];
}

static int valid_call(int n)
{
	if (n >= 0 && n < MS_CHANNELS) return 1;
	ms_set_error(CELL_MS_ERROR_INVAL);
	return 0;
}

void cellMSCoreSetMask(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot, const int maskSlot,
                       const char bitMask)
{
	ms_set_error(0);
	MS_LOCKED();
	char *m = masks_of(chNo, dspMask, dspSlot);
	if (m && valid_call(maskSlot)) m[maskSlot] = bitMask;
}

int cellMSCoreGetMask(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot, const int maskSlot)
{
	ms_set_error(0);
	MS_LOCKED();
	const char *m = masks_of(chNo, dspMask, dspSlot);
	return m && valid_call(maskSlot) ? (unsigned char)m[maskSlot] : 0;
}

void cellMSCoreSetMasks(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot, const char *bitMasks)
{
	ms_set_error(0);
	MS_LOCKED();
	char *m = masks_of(chNo, dspMask, dspSlot);
	if (!m) return;
	if (!bitMasks) { ms_set_error(CELL_MS_ERROR_INVAL); return; }
	memcpy(m, bitMasks, MS_CHANNELS);
}

char *cellMSCoreGetMasks(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot)
{
	ms_set_error(0);
	MS_LOCKED();
	return masks_of(chNo, dspMask, dspSlot);
}
