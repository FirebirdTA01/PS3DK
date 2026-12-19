/* cell/daisy/sync_pipe.h - ScatterPipe and GatherPipe: one stream is worked
 * on by several SPUs and comes back in its old order.
 *
 *   producer -> ScatterPipe::InPort   ScatterPipe::OutPort -> worker SPUs
 *   worker SPUs -> GatherPipe::InPort   GatherPipe::OutPort -> consumer
 *
 * A pop from the ScatterPipe tags the data with its entry number, and the
 * push to the GatherPipe uses the entry of that number.  Both queues have the
 * same tSize.  The GatherPipe's finished pops are counted in the shared
 * interlock, and the ScatterPipe takes no push more than tSize ahead of them.
 * The two worker ports are for the SPU only.
 *
 * The SPURS co-operative and event arguments are accepted; the ends poll. */
#ifndef PS3TC_CELL_DAISY_SYNC_PIPE_H
#define PS3TC_CELL_DAISY_SYNC_PIPE_H

#include <cell/daisy/pipe.h>
#include <cell/daisy/sync_pipe_interlock.h>
#ifdef __SPU__
#include <cell/daisy/seq_data.h>
#endif

namespace cell {
namespace Daisy {
namespace ScatterPipe {

template <class tBuffer, class tQueueControl, BufferMode tMode = COPY>
class InPort : public Pipe::InPort<tBuffer, tQueueControl, tMode>, public ScatterGatherInterlock {
	typedef Pipe::InPort<tBuffer, tQueueControl, tMode> Base;

public:
	typedef typename tBuffer::DataType Type;
	typedef typename tBuffer::DataType GlueDataType;

#ifdef __SPU__
	explicit InPort(tBuffer &buffer, tQueueControl &queueControl, uint64_t shmEa, uint64_t eaSignal = 0,
	                uint32_t (*fpGetId)(void) = 0, int (*fpWaitSignal)(void) = 0, int bookmarkId = 0)
		: Base(buffer, queueControl, bookmarkId), ScatterGatherInterlock(shmEa)
	{
		(void)eaSignal; (void)fpGetId; (void)fpWaitSignal;
	}
#else
	explicit InPort(tBuffer &buffer, tQueueControl &queueControl, AtomicInterlock *shmEa,
	                sys_spu_thread_t *ids = 0, unsigned int numSpus = 0, uint8_t spup = 0, int bookmarkId = 0)
		: Base(buffer, queueControl, bookmarkId), ScatterGatherInterlock(shmEa)
	{
		(void)ids; (void)numSpus; (void)spup;
	}
#endif
	const char *getClassName() { return "ScatterPipe::InPort"; }

	int tryBeginPush(Type *data) { this->requireCopy(); return beginGated(data, false); }
	int tryBeginPush() { this->requireReference(); return beginGated(0, false); }
	int beginPush(Type *data) { this->requireCopy(); return beginGated(data, true); }
	int beginPush() { this->requireReference(); return beginGated(0, true); }
	int push(Type *data)
	{
		const int ret = beginPush(data);
		return ret != CELL_OK ? ret : this->endPush();
	}

private:
	int beginGated(Type *data, bool wait)
	{
		for (;;) {
			this->mQueueControl.setGate(popped());
			const int ret = this->begin(data, false);
			if (ret != QUEUE_IS_BUSY || !wait)
				return ret;
			/* a signal tells nothing of the interlock: do not sleep on one */
			if (tQueueControl::sQueueControlType != QCTL_TYPE_SIGNAL_NOTIFICATION)
				this->mQueueControl.relax();
		}
	}
};

#ifdef __SPU__
template <class tBuffer, class tQueueControl>
class OutPort : public Pipe::OutPort<tBuffer, tQueueControl, COPY> {
	typedef Pipe::OutPort<tBuffer, tQueueControl, COPY> Base;

public:
	typedef typename tBuffer::DataType Type;
	typedef TaggedData<Type> GlueDataType;

	explicit OutPort(tBuffer &buffer, tQueueControl &queueControl, int bookmarkId = 0)
		: Base(buffer, queueControl, bookmarkId)
	{
	}
	const char *getClassName() { return "ScatterPipe::OutPort"; }

	int tryBeginPop(TaggedData<Type> *taggedData) { return beginTagged(taggedData, false); }
	int beginPop(TaggedData<Type> *taggedData) { return beginTagged(taggedData, true); }
	int pop(TaggedData<Type> *taggedData)
	{
		const int ret = beginPop(taggedData);
		return ret != CELL_OK ? ret : this->endPop();
	}

private:
	int beginTagged(TaggedData<Type> *taggedData, bool wait)
	{
		const int ret = this->begin((Type *)&taggedData->mContent, wait);
		if (ret == CELL_OK)
			taggedData->mTag = this->pendingNewest();
		return ret;
	}
};
#endif

} /* namespace ScatterPipe */

namespace GatherPipe {

#ifdef __SPU__
/* Entries are begun in the order the workers finish, and are published in the
 * order of their tags.  endPush and tryEndPush finish one entry whose turn it
 * is, not necessarily the oldest; the data of the oldest is free afterwards. */
template <class tBuffer, class tQueueControl>
class InPort : public Pipe::InPort<tBuffer, tQueueControl, COPY> {
	typedef Pipe::InPort<tBuffer, tQueueControl, COPY> Base;

public:
	typedef typename tBuffer::DataType Type;
	typedef TaggedData<Type> GlueDataType;

	explicit InPort(tBuffer &buffer, tQueueControl &queueControl, int bookmarkId = 0)
		: Base(buffer, queueControl, bookmarkId)
	{
	}
	const char *getClassName() { return "GatherPipe::InPort"; }

	int tryBeginPush(TaggedData<Type> *taggedData) { return beginTagged(taggedData, false); }
	int beginPush(TaggedData<Type> *taggedData) { return beginTagged(taggedData, true); }
	int tryEndPush() { return endInTurn(false); }
	int endPush() { return endInTurn(true); }
	int push(TaggedData<Type> *taggedData)
	{
		const int ret = beginPush(taggedData);
		return ret != CELL_OK ? ret : endPush();
	}

private:
	int beginTagged(TaggedData<Type> *taggedData, bool wait)
	{
		const PointerType entry = taggedData->mTag;

		if (this->pendingFull())
			return CELL_DAISY_ERROR_AGAIN;
		if (this->mHasSetAside && this->mSetAside == entry) {
			this->mHasSetAside = false;
		} else {
			int ret;
			while ((ret = this->mQueueControl.tryReserveAt(entry)) == QUEUE_IS_BUSY && wait)
				this->mQueueControl.relax();
			if (ret != CELL_OK)
				return ret;
		}
		this->mBuffer.copyIn(entry, (const Type *)&taggedData->mContent);
		this->pendingPush(entry);
		return CELL_OK;
	}
	int endInTurn(bool wait)
	{
		if (!this->hasPendingEntry())
			return CELL_DAISY_ERROR_NO_BEGIN;
		do {
			for (int i = 0; i < this->pendingCount(); i++) {
				const PointerType entry = this->pendingAt(i);
				if (!this->mQueueControl.isTurn(entry))
					continue;
				const PointerType oldest = this->pendingOldest();
				if (!wait && !(this->mBuffer.transferDone(entry) && this->mBuffer.transferDone(oldest)))
					return QUEUE_IS_BUSY;
				this->mBuffer.waitTransfer(entry);
				this->mBuffer.waitTransfer(oldest);
				this->mQueueControl.complete(entry);
				this->pendingDrop(i);
				return CELL_OK;
			}
		} while (wait);
		return QUEUE_IS_BUSY;
	}
};
#endif

template <class tBuffer, class tQueueControl, BufferMode tMode = COPY>
class OutPort : public Pipe::OutPort<tBuffer, tQueueControl, tMode>, public ScatterGatherInterlock {
	typedef Pipe::OutPort<tBuffer, tQueueControl, tMode> Base;

public:
	typedef typename tBuffer::DataType Type;
	typedef typename tBuffer::DataType GlueDataType;

#ifdef __SPU__
	explicit OutPort(tBuffer &buffer, tQueueControl &queueControl, uint64_t shmEa, uint64_t eaSignal = 0,
	                 int (*fpSendSignal)(uint64_t, uint32_t) = 0, int bookmarkId = 0)
		: Base(buffer, queueControl, bookmarkId), ScatterGatherInterlock(shmEa)
	{
		(void)eaSignal; (void)fpSendSignal;
	}
#else
	explicit OutPort(tBuffer &buffer, tQueueControl &queueControl, AtomicInterlock *shmEa, void *eaSignal = 0,
	                 int (*fpSendSignal)(void *, uint32_t) = 0, int bookmarkId = 0)
		: Base(buffer, queueControl, bookmarkId), ScatterGatherInterlock(shmEa)
	{
		(void)eaSignal; (void)fpSendSignal;
	}
#endif
	const char *getClassName() { return "GatherPipe::OutPort"; }

	int endPop() { return count(Base::endPop()); }
	int tryEndPop() { return count(Base::tryEndPop()); }
	int pop(Type *data)
	{
		const int ret = this->beginPop(data);
		return ret != CELL_OK ? ret : endPop();
	}

private:
	int count(int ret)
	{
		if (ret == CELL_OK)
			countPop();
		return ret;
	}
};

} /* namespace GatherPipe */
} /* namespace Daisy */
} /* namespace cell */

#endif /* PS3TC_CELL_DAISY_SYNC_PIPE_H */
