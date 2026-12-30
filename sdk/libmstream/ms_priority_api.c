/* libmstream: stream priority banks (batch 2).  See docs/sdk/libmstream.md.
 *
 * Each stream has a level (lower = more important; CELL_MS_PRIORITY_OFF keeps it
 * out of the ranking) and one of 32 banks.  Each bank has a stream limit and a
 * threshold; the mixer ranks the banks every period (ms_priority_update in
 * ms_core.c).  Out-of-range banks, limits and thresholds are refused with
 * CELL_MS_ERROR_INVAL (measured). */
#include <cell/mstream.h>

#include "ms_core.h"
#include "ms_lock.h"

extern ms_system ms_sys;
extern int ms_sys_live;
void ms_set_error(int err);

static ms_stream *prio_stream(int s)
{
	if (!ms_sys_live) {
		ms_set_error(CELL_MS_ERROR_WRONGSTATE);
		return 0;
	}
	if (s < 0 || s >= ms_sys.config.streams || ms_sys.streams[s].status == MS_ST_CLOSED) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return 0;
	}
	return &ms_sys.streams[s];
}

static int valid_bank(int bank)
{
	if (!ms_sys_live) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return 0; }
	if (bank < 0 || bank >= MS_PRIORITY_BANKS) { ms_set_error(CELL_MS_ERROR_INVAL); return 0; }
	return 1;
}

int cellMSStreamSetPriorityLevel(int ch, float priorityLevel)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = prio_stream(ch);
	if (!st) return -1;
	st->prio_level = priorityLevel;   /* not range-checked (measured) */
	return 0;
}

float cellMSStreamGetPriorityLevel(int ch)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = prio_stream(ch);
	return st ? st->prio_level : (float)CELL_MS_PRIORITY_OFF;
}

int cellMSStreamSetPriorityBank(int ch, const CELL_MS_PRIORITY_BANKS priorityBank)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = prio_stream(ch);
	if (!st || !valid_bank((int)priorityBank)) return -1;
	st->prio_bank = (int32_t)priorityBank;
	return 0;
}

int cellMSStreamGetPriorityBank(int ch)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = prio_stream(ch);
	return st ? st->prio_bank : -1;
}

int cellMSStreamSetPriorityBankThreshold(const CELL_MS_PRIORITY_BANKS priorityBank, float threshold)
{
	ms_set_error(0);
	MS_LOCKED();
	if (!valid_bank((int)priorityBank)) return -1;
	if (!(threshold >= 0.0f && threshold <= (float)CELL_MS_PRIORITY_MAX_THRESHOLD)) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return -1;
	}
	ms_sys.bank_threshold[priorityBank] = threshold;
	return 0;
}

float cellMSStreamGetPriorityBankThreshold(const CELL_MS_PRIORITY_BANKS priorityBank)
{
	ms_set_error(0);
	MS_LOCKED();
	return valid_bank((int)priorityBank) ? ms_sys.bank_threshold[priorityBank] : 0.0f;
}

int cellMSStreamSetPriorityBankMaxLimit(const CELL_MS_PRIORITY_BANKS priorityBank, int limit)
{
	MS_LOCKED();
	if (!valid_bank((int)priorityBank)) return -1;
	if (limit < 0 || limit > CELL_MS_PRIORITY_UNLIMITED) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return -1;
	}
	ms_sys.bank_limit[priorityBank] = limit;
	return 0;
}

int cellMSStreamGetPriorityBankMaxLimit(const CELL_MS_PRIORITY_BANKS priorityBank)
{
	ms_set_error(0);
	MS_LOCKED();
	return valid_bank((int)priorityBank) ? ms_sys.bank_limit[priorityBank] : -1;
}
