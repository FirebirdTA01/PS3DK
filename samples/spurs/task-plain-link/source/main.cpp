/*
 * task-plain-link - a SPURS task linked as an ordinary program at 0x3000.
 *
 * The task runs twice on one SPU and reports what it received: its argument,
 * whether its static constructor ran, whether its .bss was zero, and where the
 * program starts (below 0x3000 the local store belongs to the SPURS kernel).
 */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <sys/process.h>
#include <sys/timer.h>
#include <cell/spurs.h>

#include "result.h"
#include "plain_task_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static const unsigned kRuns = 2;
alignas(128) static volatile task_result g_result[kRuns];

static int run_tasks(cell::Spurs::Spurs *spurs)
{
	static const uint8_t priority[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
	auto *taskset = static_cast<cell::Spurs::Taskset *>(
		::aligned_alloc(CELL_SPURS_TASKSET_ALIGN, CELL_SPURS_TASKSET_SIZE));
	if (!taskset) { std::printf("  no memory for the taskset\n"); return 1; }
	int rc = cell::Spurs::Taskset::create(spurs, taskset, TASKSET_ARG, priority, 1);
	if (rc) { std::printf("  Taskset::create: %#x\n", rc); std::free(taskset); return 1; }

	int bad = 0;
	for (unsigned run = 0; run < kRuns; run++) {
		volatile task_result &r = g_result[run];
		CellSpursTaskArgument arg = { { 0, 0, 0, 0 } };
		arg.u32[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&r));
		arg.u32[2] = 1000 + run;
		CellSpursTaskId tid = 0;
		rc = taskset->createTask(&tid, plain_task_bin, nullptr, 0, nullptr, &arg);
		if (rc) { std::printf("  createTask: %#x\n", rc); bad++; break; }
		while (r.done != DONE_VALUE)
			sys_timer_usleep(100);
		const bool ok = r.number == 2 * (1000 + run) && r.constructed == CTOR_VALUE &&
			r.dirty == 0 && r.lowest == 0x3000 &&
			r.taskset_arg == TASKSET_ARG;
		std::printf("TASK_PLAIN_LINK %s run %u: number %u, constructor %#x, .bss %u bytes not zero, start %#x, taskset argument %#llx\n",
		            ok ? "PASS" : "FAIL", run, unsigned(r.number), unsigned(r.constructed),
		            unsigned(r.dirty), unsigned(r.lowest), static_cast<unsigned long long>(r.taskset_arg));
		bad += !ok;
	}
	rc = taskset->shutdown();
	if (!rc) rc = taskset->join();
	if (rc) { std::printf("  shutdown and join: %#x\n", rc); bad++; }
	std::free(taskset);
	return bad;
}

int main()
{
	std::printf("task-plain-link: start\n");
	cell::Spurs::SpursAttribute attr;
	int rc = cell::Spurs::SpursAttribute::initialize(&attr, 1, 100, 2, false);
	if (!rc) rc = attr.setNamePrefix("PlainTsk", 8);
	auto *spurs = new cell::Spurs::Spurs2;
	if (!rc) rc = cell::Spurs::Spurs2::initialize(spurs, &attr);
	if (rc) { std::printf("TASK_PLAIN_LINK FAIL: SPURS does not start: %#x\n", rc); return 1; }

	int bad = run_tasks(spurs);
	rc = spurs->finalize();
	if (rc) { std::printf("  finalize: %#x\n", rc); bad++; }
	delete spurs;
	std::printf("%s\n", bad ? "TASK_PLAIN_LINK FAIL" : "TASK_PLAIN_LINK ALL PASS");
	return bad ? 1 : 0;
}
