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

void add_one(uint32_t ea)
{
    uint32_t line[32] __attribute__((aligned(128)));
    do {
        mfc_getllar(line, ea & ~127u, 0, 0);
        mfc_read_atomic_status();
        ++line[(ea & 127) / 4];
        spu_dsync();
        mfc_putllc(line, ea & ~127u, 0, 0);
    } while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);
}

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
        // All SPUs have written all.
        if (p.rsxLabelAddress) {
            uint32_t value[4] __attribute__((aligned(16)));
            value[(p.rsxLabelAddress & 15) / 4] = p.rsxLabelValue;
            mfc_put(&value[(p.rsxLabelAddress & 15) / 4], p.rsxLabelAddress, 4, 0, 0, 0);
            wait();
        }
        if (p.taskCounterAddress) add_one(p.taskCounterAddress);
    }
}
