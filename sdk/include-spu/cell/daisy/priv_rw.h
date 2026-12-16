/* cell/daisy/priv_rw.h - QueueControl::PrivateMemoryReader and
 * PrivateMemoryWriter (SPU): with Buffer::Remote or Buffer::StrideRemote a
 * port reads or writes tSize entries of main memory in order.  No other SPU
 * takes part, so nothing is synchronised.  After the last entry a reader's
 * begin returns TERMINATED.  A writer must not begin a push after its last
 * entry: that is an assertion, and with NDEBUG it starts over at entry 0. */
#ifndef PS3TC_CELL_DAISY_PRIV_RW_H
#define PS3TC_CELL_DAISY_PRIV_RW_H

#include <cell/daisy/qctl.h>

namespace cell {
namespace Daisy {
namespace QueueControl {

template <SizeType tSize, QueueIO tQueueIO>
class PrivateMemory : public Abstract<tSize, tQueueIO> {
public:
	static const QueueControlType sQueueControlType = QCTL_TYPE_PRIVATE_MEMORY;

	PrivateMemory() : mNext(0) {}

	int tryReserve(PointerType *entry)
	{
		if (mNext == tSize) {
			if (tQueueIO == OUTPUT)
				return TERMINATED;
			assert(!"PrivateMemoryWriter: more pushes than entries");
			mNext = 0;
		}
		*entry = mNext++;
		return CELL_OK;
	}
	int tryReserveAt(PointerType entry) { return entry < tSize ? (int)CELL_OK : (int)TERMINATED; }
	bool isTurn(PointerType) { return true; }
	void complete(PointerType) {}
	int terminate() { return CELL_OK; }
	bool hasUnfinishedConsumer() { return false; }
	bool isOutOfOrder() { return false; }
	void relax() {}

private:
	PointerType mNext;
};

template <SizeType tSize>
class PrivateMemoryReader : public PrivateMemory<tSize, OUTPUT> {
public:
	explicit PrivateMemoryReader() {}
	const char *getClassName() { return "QueueControl::PrivateMemoryReader"; }
};

template <SizeType tSize>
class PrivateMemoryWriter : public PrivateMemory<tSize, INPUT> {
public:
	explicit PrivateMemoryWriter() {}
	const char *getClassName() { return "QueueControl::PrivateMemoryWriter"; }
};

} /* namespace QueueControl */
} /* namespace Daisy */
} /* namespace cell */

#endif /* PS3TC_CELL_DAISY_PRIV_RW_H */
