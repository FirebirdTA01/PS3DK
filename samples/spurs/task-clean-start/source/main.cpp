/*
 * task-clean-start - a SPURS task starts with a .bss of zeros and can print.
 *
 * One SPU runs the same task three times.  The task fills its .bss at the end,
 * so the second run sees at once when nobody clears it.  The TASKSTART lines
 * come from the SPU, through spu_printf.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <sys/process.h>
#include <sys/spu_thread_group.h>
#include <sys/timer.h>

#include <cell/spurs.h>
#include <spu_printf.h>

#include "../common/result.h"
#include "clean_task_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static const unsigned int kNumSpu            = 1;   /* every run on the same SPU */
static const int          kPpuThreadPriority = 2;
static const int          kSpuThreadPriority = 100;
static const char         kNamePrefix[]      = "CleanTsk";
static const uint8_t      kTaskPriority[8]   = { 1, 1, 1, 1, 1, 1, 1, 1 };
static const unsigned     kRuns              = 3;

alignas(128) static volatile task_result g_result[kRuns];

static bool init_spurs(cell::Spurs::Spurs2 *spurs)
{
    cell::Spurs::SpursAttribute attr;
    int rc = cell::Spurs::SpursAttribute::initialize(
        &attr, kNumSpu, kSpuThreadPriority, kPpuThreadPriority, false);
    if (rc) { std::printf("  SpursAttribute::initialize: %#x\n", rc); return false; }

    rc = attr.setNamePrefix(kNamePrefix, std::strlen(kNamePrefix));
    if (rc) { std::printf("  setNamePrefix: %#x\n", rc); return false; }

    rc = attr.setSpuThreadGroupType(SYS_SPU_THREAD_GROUP_TYPE_EXCLUSIVE_NON_CONTEXT);
    if (rc) { std::printf("  setSpuThreadGroupType: %#x\n", rc); return false; }

    rc = attr.enableSpuPrintfIfAvailable();
    if (rc) { std::printf("  enableSpuPrintfIfAvailable: %#x\n", rc); return false; }

    rc = cell::Spurs::Spurs2::initialize(spurs, &attr);
    if (rc) { std::printf("  Spurs2::initialize: %#x\n", rc); return false; }
    std::printf("  Spurs2::initialize ok\n");
    return true;
}

static int run_tasks(cell::Spurs::Spurs *spurs)
{
    cell::Spurs::Taskset *taskset = static_cast<cell::Spurs::Taskset *>(
        ::aligned_alloc(CELL_SPURS_TASKSET_ALIGN, CELL_SPURS_TASKSET_SIZE));
    if (!taskset) { std::printf("  aligned_alloc(Taskset): FAILED\n"); return 1; }
    int rc = cell::Spurs::Taskset::create(spurs, taskset, 0, kTaskPriority, 1);
    if (rc) { std::printf("  Taskset::create: %#x\n", rc); std::free(taskset); return 1; }

    int bad = 0;
    for (unsigned run = 0; run < kRuns; run++) {
        volatile task_result &r = g_result[run];
        CellSpursTaskArgument arg = { { 0, 0, 0, 0 } };
        arg.u32[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&r));
        arg.u32[1] = run;
        CellSpursTaskLsPattern pattern = { { 0, 0, 0, 0 } };
        CellSpursTaskId tid = 0;
        rc = taskset->createTask(&tid, clean_task_bin, nullptr, 0, &pattern, &arg);
        if (rc) { std::printf("  createTask: %#x\n", rc); bad++; break; }
        while (r.done != DONE_VALUE)
            sys_timer_usleep(100);
        const bool ok = r.dirty == 0 && r.small_one == 0 && r.value == DATA_VALUE;
        std::printf("task-clean-start: %s run %u: .bss %u bytes not zero, variable %#x, .data %#x\n",
                    ok ? "PASS" : "FAIL", run, static_cast<unsigned>(r.dirty),
                    static_cast<unsigned>(r.small_one), static_cast<unsigned>(r.value));
        bad += !ok;
    }
    rc = taskset->shutdown();
    if (!rc) rc = taskset->join();
    if (rc) { std::printf("  shutdown and join: %#x\n", rc); bad++; }
    std::free(taskset);
    return bad;
}

int main(void)
{
    std::printf("task-clean-start: start\n");
    int rc = spu_printf_initialize(999, 0);
    if (rc) { std::printf("  spu_printf_initialize: %#x\n", rc); return 1; }

    cell::Spurs::Spurs2 *spurs = new cell::Spurs::Spurs2;
    if (!init_spurs(spurs)) { std::printf("task-clean-start: FAIL\n"); return 1; }
    int bad = run_tasks(spurs);
    rc = spurs->finalize();
    if (rc) { std::printf("  finalize: %#x\n", rc); bad++; }
    delete spurs;
    spu_printf_finalize();
    std::printf("%s\n", bad ? "task-clean-start: FAIL" : "TASKSTART_ALL_PASS");
    return bad ? 1 : 0;
}
