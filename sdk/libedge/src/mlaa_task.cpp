// The SPURS task of the antialiasing.  It sleeps until a signal, then does one picture.
// While it waits only the stack is kept.
#include <cell/spurs/task.h>
#include <edge/post/edgepost_mlaa_memory_layout.h>
#include <spu_mfcio.h>
#include <string.h>

extern "C" int cellSpursWaitSignal(void);

namespace {

union {
    EdgePostInplaceTranposeMemoryLayout turn;
    EdgePostMlaaMemoryLayout pass;
} memory __attribute__((aligned(128)));

void wait()
{
    mfc_write_tag_mask(1);
    mfc_read_tag_status_all();
}

// Adds 1, or stores 0 if that makes END.  Returns if it did.
bool count(uint32_t ea, uint32_t end)
{
    uint32_t line[32] __attribute__((aligned(128)));
    bool ended;
    do {
        mfc_getllar(line, ea & ~127u, 0, 0);
        mfc_read_atomic_status();
        uint32_t &value = line[(ea & 127) / 4];
        ended = ++value == end;
        if (ended) value = 0;
        spu_dsync();
        mfc_putllc(line, ea & ~127u, 0, 0);
    } while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);
    return ended;
}

#ifdef MLAA_TEST_DELAY          // makes the gaps between the steps of the end wide
void delay() { for (volatile uint32_t i = 0; i < 20000; ++i) {} }
#else
void delay() {}
#endif

void meet(const EdgePostMlaaTaskParameters &p)
{
    if (!p.barrierAddress) return;
    cellSpursBarrierNotify(p.barrierAddress);
    cellSpursBarrierWait(p.barrierAddress);
}

void copy(const EdgePostMlaaTaskParameters &p)
{
    if (p.spuId || p.imageAddress == p.destAddress) return;
    uint32_t left = (uint32_t)p.imagePitch * p.imageHeight, at = 0;
    while (left) {
        const uint32_t now = left < 16384 ? left : 16384;
        mfc_get(memory.turn.TileBuffer[0], p.imageAddress + at, now, 0, 0, 0);
        mfc_putf(memory.turn.TileBuffer[0], p.destAddress + at, now, 0, 0, 0);
        wait();
        at += now;
        left -= now;
    }
}

} // namespace

extern "C" int cellSpursTaskMain(qword argument, uint64_t)
{
    const uint32_t ea = si_to_uint(argument);
    for (;;) {
        EdgePostMlaaTaskParameters p;
        cellSpursWaitSignal();
        mfc_get(&p, ea, sizeof p, 0, 0, 0);
        wait();
        if (p.mode & EDGE_POST_MLAA_MODE_EXIT_TASK) return kEdgePostMlaaTask_ExitCodeSuccess;
        if (p.mode & (EDGE_POST_MLAA_MODE_ENABLED | EDGE_POST_MLAA_MODE_SHOW_EDGES)) {
            edgePostTransposePass(&memory.turn, &p, 1, 2, 0);
            edgePostMlaaPass(&memory.pass, &p, 1, 0, 0);
            edgePostTransposePass(&memory.turn, &p, 0, 2, 0);
            edgePostMlaaPass(&memory.pass, &p, 0, 0, 0);
        } else {
            copy(p);
            meet(p);
        }
        // The next picture can be started as soon as the label is seen.  So first all
        // tasks must have left the last barrier, or the signal for the start and that of
        // the barrier would become one.  Then the last one writes the label, and only
        // then the picture counts as done, for edgePostMlaaWait.
        if (p.spuId) delay();
        if (!count(p.taskCounterAddress, p.taskCount)) continue;
        if (p.rsxLabelAddress) {
            uint32_t value[4] __attribute__((aligned(16)));
            value[(p.rsxLabelAddress & 15) / 4] = p.rsxLabelValue;
            mfc_put(&value[(p.rsxLabelAddress & 15) / 4], p.rsxLabelAddress, 4, 0, 0, 0);
            wait();
        }
        delay();
        count(p.pictureCounterAddress, 0);
    }
}
