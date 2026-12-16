/* cell/daisy/shm_rw.h - QueueControl::SharedMemoryReader and
 * SharedMemoryWriter (SPU): as the private ones of priv_rw.h, but several
 * SPUs share the tSize entries and each entry goes to exactly one of them.
 * lockEa is 128 bytes, 128-byte aligned and zero before the first
 * constructor; every reader (or every writer) of the memory gives the same.
 * The entries may complete in any order. */
#ifndef PS3TC_CELL_DAISY_SHM_RW_H
#define PS3TC_CELL_DAISY_SHM_RW_H

#include <cell/daisy/ato_qctl.h>

namespace cell {
namespace Daisy {
namespace QueueControl {

template <SizeType tSize, QueueIO tQueueIO>
class SharedMemory : public Abstract<tSize, tQueueIO> {
public:
	static const QueueControlType sQueueControlType = QCTL_TYPE_SHARED_MEMORY;

	explicit SharedMemory(uint64_t lockEa) : mLine(lockEa) {}
	explicit SharedMemory() : mLine(0) {}

	int tryReserve(PointerType *entry)
	{
		TakeNext f = { entry };
		return mLine.update(f) ? CELL_OK : TERMINATED;
	}
	int tryReserveAt(PointerType entry) { return entry < tSize ? (int)CELL_OK : (int)TERMINATED; }
	bool isTurn(PointerType) { return true; }
	void complete(PointerType) {}
	int terminate() { return CELL_OK; }
	bool hasUnfinishedConsumer() { return false; }
	bool isOutOfOrder() { return false; }
	void relax() {}

private:
	struct TakeNext {
		PointerType *entry;
		bool operator()(volatile uint32_t *w)
		{
			const int word = tQueueIO == INPUT ? ATO_RESERVED_PUSH : ATO_RESERVED_POP;
			const PointerType n = w[word];
			if (tQueueIO == OUTPUT && n == tSize)
				return false;
			assert(n < tSize); /* a writer: more pushes than entries */
			*entry = n % tSize;
			w[word] = n + 1;
			return true;
		}
	};
	AtomicLine mLine;
};

template <SizeType tSize>
class SharedMemoryReader : public SharedMemory<tSize, OUTPUT> {
public:
	explicit SharedMemoryReader(uint64_t lockEa) : SharedMemory<tSize, OUTPUT>(lockEa) {}
	/* usable once another one is assigned to it */
	explicit SharedMemoryReader() {}
	const char *getClassName() { return "QueueControl::SharedMemoryReader"; }
};

template <SizeType tSize>
class SharedMemoryWriter : public SharedMemory<tSize, INPUT> {
public:
	explicit SharedMemoryWriter(uint64_t lockEa) : SharedMemory<tSize, INPUT>(lockEa) {}
	/* usable once another one is assigned to it */
	explicit SharedMemoryWriter() {}
	const char *getClassName() { return "QueueControl::SharedMemoryWriter"; }
};

} /* namespace QueueControl */
} /* namespace Daisy */
} /* namespace cell */

#endif /* PS3TC_CELL_DAISY_SHM_RW_H */
