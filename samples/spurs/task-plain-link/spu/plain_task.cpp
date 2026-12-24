/* The task.  Returning from cellSpursMain ends it. */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <cell/spurs/task.h>

#include "../source/result.h"

extern "C" char __executable_start;

struct Constructed {
	uint32_t value;
	Constructed() : value(CTOR_VALUE) {}
};

static Constructed constructed;
static volatile uint8_t zeros[5000];
static task_result result;

void cellSpursMain(qword argTask, uint64_t argTaskset)
{
	const vec_uint4 arg = (vec_uint4)argTask;

	uint32_t dirty = 0;
	for (unsigned i = 0; i < sizeof zeros; i++) {
		dirty += zeros[i] != 0;
		zeros[i] = 0xff;
	}
	result.done = DONE_VALUE;
	result.number = spu_extract(arg, 2) * 2;
	result.constructed = constructed.value;
	result.dirty = dirty;
	result.lowest = (uint32_t)(uintptr_t)&__executable_start;
	result.taskset_arg = argTaskset;

	mfc_put(&result, spu_extract(arg, 0), sizeof result, 0, 0, 0);
	mfc_write_tag_mask(1);
	mfc_read_tag_status_all();
}
