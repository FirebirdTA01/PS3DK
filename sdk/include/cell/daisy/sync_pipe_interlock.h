/* cell/daisy/sync_pipe_interlock.h - the 128 shared bytes between a
 * GatherPipe::OutPort, which counts its finished pops there, and the
 * ScatterPipe::InPort that must not run more than one queue length ahead of
 * them.  128-byte aligned, zero before the first constructor. */
#ifndef PS3TC_CELL_DAISY_SYNC_PIPE_INTERLOCK_H
#define PS3TC_CELL_DAISY_SYNC_PIPE_INTERLOCK_H

#include <cell/daisy/ato_qctl.h>

namespace cell {
namespace Daisy {

typedef volatile struct _AtomicInterlock {
	uint32_t popped;
	uint32_t reserved[31];
} AtomicInterlock __attribute__((aligned(128)));

class ScatterGatherInterlock {
public:
#ifdef __SPU__
	explicit ScatterGatherInterlock(uint64_t ea) : mLine(ea) {}
	uint32_t popped() { return mLine.read(0); }
	void countPop()
	{
		Increment f;
		mLine.update(f);
	}

private:
	struct Increment {
		bool operator()(volatile uint32_t *w) { w[0]++; return true; }
	};
	QueueControl::AtomicLine mLine;
#else
	explicit ScatterGatherInterlock(AtomicInterlock *area) : mWord(&area->popped) {}
	uint32_t popped() { return LockOps::load(mWord); }
	void countPop() { LockOps::add(mWord, 1); }

private:
	volatile uint32_t *mWord;
#endif
};

} /* namespace Daisy */
} /* namespace cell */

#endif /* PS3TC_CELL_DAISY_SYNC_PIPE_INTERLOCK_H */
