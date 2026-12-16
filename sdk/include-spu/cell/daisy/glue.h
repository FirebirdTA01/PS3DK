/* cell/daisy/glue.h - Glue (SPU): moves a stream's data through a callback
 * into the next stream.  step() does what is possible now: it finishes and
 * starts pops and pushes and calls the callback at most once.
 *
 * TWO_PORT: callback(out, in).  ONE_PORT: callback(inout), both types of one
 * size.  Without a callback the data is passed through.  A ScatterPipe's
 * OutPort and a GatherPipe's InPort give the callback a TaggedData; a
 * TWO_PORT callback copies mTag itself.
 *
 * With several OutPorts or several InPorts (not both) the ports take turns.
 * tOutPortBufferCount and tInPortBufferCount are the numbers of entries kept
 * here; a REFERENCE port needs none, its entries are used in place.  One copy
 * remains: from a ONE_PORT buffer into a REFERENCE InPort.
 *
 * When every OutPort has TERMINATED and everything is pushed, the InPorts are
 * terminated and step() returns TERMINATED.  STALL repeats the step until it
 * could do something; it does not sleep, because the port that moves next is
 * not known. */
#ifndef PS3TC_CELL_DAISY_GLUE_H
#define PS3TC_CELL_DAISY_GLUE_H

#include <cell/daisy/sync_pipe.h>

namespace cell {
namespace Daisy {

/* ports on the side of a Glue that has several */
static const int MAX_PORTS = 6;

namespace GlueDetail {

/* where a port's data is: a buffer here (COPY) or the entry (REFERENCE) */
template <class tPort, BufferMode tMode = tPort::sBufferMode>
struct Access {
	typedef typename tPort::GlueDataType Data;
	static int pop(tPort &port, Data *buffer, Data **data)
	{
		*data = buffer;
		return port.tryBeginPop(buffer);
	}
	static int push(tPort &port, Data *data) { return port.tryBeginPush(data); }
	static Data *entry(tPort &, Data *buffer) { return buffer; }
};
template <class tPort>
struct Access<tPort, REFERENCE> {
	typedef typename tPort::GlueDataType Data;
	static int pop(tPort &port, Data *, Data **data)
	{
		const int ret = port.tryBeginPop();
		if (ret == CELL_OK)
			*data = (Data *)port.getCurrentReference();
		return ret;
	}
	static int push(tPort &port, Data *) { return port.tryBeginPush(); }
	static Data *entry(tPort &port, Data *) { return (Data *)port.getCurrentReference(); }
};

} /* namespace GlueDetail */

template <class tOutPort, class tInPort, GlueMode tMode = TWO_PORT,
          SizeType tOutPortBufferCount = 1, SizeType tInPortBufferCount = 1>
class Glue {
public:
	typedef typename tOutPort::GlueDataType OutPortDataType;
	typedef typename tInPort::GlueDataType InPortDataType;

	explicit Glue(void (*callback)(InPortDataType *, const OutPortDataType *), int bookmarkId = 0)
		: mTwo(callback), mOne(0) { init(bookmarkId); }
	explicit Glue(void (*callback)(OutPortDataType *), int bookmarkId = 0)
		: mTwo(0), mOne(callback) { init(bookmarkId); }
	explicit Glue(int bookmarkId = 0) : mTwo(0), mOne(0) { init(bookmarkId); }

	int addOutPort(tOutPort &outPort)
	{
		if (mOuts == MAX_PORTS || (mOuts == 1 && (mIns > 1 || sOnePair)))
			return CELL_DAISY_ERROR_INVALID_PORT_ATTACH;
		mEnded[mOuts] = false;
		mOut[mOuts++] = &outPort;
		return CELL_OK;
	}
	int addInPort(tInPort &inPort)
	{
		if (mIns == MAX_PORTS || (mIns == 1 && (mOuts > 1 || sOnePair)))
			return CELL_DAISY_ERROR_INVALID_PORT_ATTACH;
		mIn[mIns++] = &inPort;
		return CELL_OK;
	}

	int step(BlockMode mode = NOT_STALL)
	{
		int ret;
		do
			ret = stepOnce();
		while (ret == QUEUE_IS_BUSY && mode == STALL);
		return ret;
	}

private:
	static const bool sOutReference = tOutPort::sBufferMode == REFERENCE;
	static const bool sInReference = tInPort::sBufferMode == REFERENCE;
	/* the popped entry itself is calculated on and pushed from */
	static const bool sOnePair = tMode == ONE_PORT && sOutReference;
	static const SizeType sItems = tOutPortBufferCount < 15 ? tOutPortBufferCount : 15;
	static const SizeType sOutBuffers = sOutReference ? 1 : sItems;
	static const SizeType sInBuffers = (tMode == ONE_PORT || sInReference) ? 1 : tInPortBufferCount;
	typedef char sModeCheck[(!(sOnePair && sInReference) &&
	                         (tMode != ONE_PORT || sizeof(OutPortDataType) == sizeof(InPortDataType))) ? 1 : -1];
	typedef GlueDetail::Access<tOutPort> Out;
	typedef GlueDetail::Access<tInPort> In;

	enum ItemState { FREE, POPPING, READY, CALCULATED, PUSHING };
	struct Item {
		ItemState state;
		int port;                  /* the OutPort it is from, then the InPort it goes to */
		OutPortDataType *data;
		PointerType entry;         /* PUSHING: the entry in the InPort */
	};

	void init(int bookmarkId)
	{
		(void)bookmarkId;
		mOuts = mIns = mNextOut = mNextIn = 0;
		mFirst = mItemCount = 0;
		mNextBuffer = 0;
		mError = CELL_OK;
		mDone = false;
		for (SizeType i = 0; i < sItems; i++)
			mItem[i].state = FREE;
		for (SizeType i = 0; i < sInBuffers; i++)
			mBufferUsed[i] = false;
	}
	Item &item(SizeType i) { return mItem[(mFirst + i) % sItems]; }

	int stepOnce()
	{
		if (mOuts == 0 || mIns == 0)
			return CELL_DAISY_ERROR_STAT;
		if (mDone)
			return TERMINATED;

		mError = CELL_OK;
		bool moved = endPushes();
		moved |= releaseItems();
		moved |= startPops();
		moved |= endPops();
		moved |= calculateAndPush();
		if (mError != CELL_OK)
			return mError;
		if (moved)
			return CELL_OK;
		if (mItemCount == 0 && allEnded() && !pushPending()) {
			for (int i = 0; i < mIns; i++)
				mIn[i]->terminate();
			mDone = true;
			return TERMINATED;
		}
		return QUEUE_IS_BUSY;
	}

	bool allEnded()
	{
		for (int i = 0; i < mOuts; i++)
			if (!mEnded[i])
				return false;
		return true;
	}
	bool pushPending()
	{
		for (int i = 0; i < mIns; i++)
			if (mIn[i]->hasPendingEntry())
				return true;
		return false;
	}

	bool endPushes()
	{
		bool moved = false;
		for (int i = 0; i < mIns; i++)
			while (mIn[i]->hasPendingEntry() && mIn[i]->tryEndPush() == CELL_OK)
				moved = true;
		return moved;
	}

	/* ONE_PORT pushes from the item: it is free when that transfer is done */
	bool releaseItems()
	{
		bool moved = false;
		while (mItemCount && item(0).state == PUSHING && mIn[item(0).port]->isTransferDone(item(0).entry)) {
			if (sOnePair && mOut[0]->tryEndPop() != CELL_OK)
				break;
			dropFirst();
			moved = true;
		}
		return moved;
	}
	void dropFirst()
	{
		item(0).state = FREE;
		mFirst = (mFirst + 1) % sItems;
		mItemCount--;
	}

	bool startPops()
	{
		bool moved = false;
		int tries = 0;
		while (mItemCount < sItems && tries < mOuts) {
			const int port = mNextOut;
			mNextOut = (mNextOut + 1) % mOuts;
			tries++;
			if (mEnded[port])
				continue;
			Item &to = item(mItemCount);
			const SizeType buffer = sOutReference ? 0 : (mFirst + mItemCount) % sItems;
			const int ret = Out::pop(*mOut[port], (OutPortDataType *)&mOutBuffer[buffer], &to.data);
			if (ret == CELL_OK) {
				to.state = POPPING;
				to.port = port;
				mItemCount++;
				tries = 0;
				moved = true;
			} else if (ret == TERMINATED) {
				mEnded[port] = true;
				moved = true;
			} else if (ret != QUEUE_IS_BUSY && ret != (int)CELL_DAISY_ERROR_AGAIN) {
				mError = ret;
			}
		}
		return moved;
	}

	/* a copied item leaves its stream at once, an entry used in place stays */
	bool endPops()
	{
		bool moved = false;
		for (SizeType i = 0; i < mItemCount; i++) {
			if (item(i).state != POPPING)
				continue;
			if (!sOutReference && mOut[item(i).port]->tryEndPop() != CELL_OK)
				break;
			item(i).state = READY;
			moved = true;
		}
		return moved;
	}

	/* the first item that is not being pushed yet */
	Item *nextItem()
	{
		for (SizeType i = 0; i < mItemCount; i++)
			if (item(i).state != PUSHING)
				return &item(i);
		return 0;
	}

	bool calculateAndPush()
	{
		Item *from = nextItem();
		if (!from || from->state == POPPING)
			return false;
		return tMode == ONE_PORT ? pushFromItem(*from) : pushFromBuffer(*from);
	}

	bool pushFromItem(Item &from)
	{
		bool moved = false;
		if (from.state == READY) {
			if (mOne)
				mOne(from.data);
			from.state = CALCULATED;
			moved = true;
		}
		const int port = startPush((InPortDataType *)from.data);
		if (port < 0)
			return moved;
		if (sInReference) {
			memcpy((void *)In::entry(*mIn[port], 0), (const void *)from.data, sizeof(InPortDataType));
			from.state = PUSHING;
			from.port = port;
			from.entry = mIn[port]->getNewestEntry();
			mIn[port]->tryEndPush();
			return true;
		}
		from.state = PUSHING;
		from.port = port;
		from.entry = mIn[port]->getNewestEntry();
		return true;
	}

	bool pushFromBuffer(Item &from)
	{
		bool moved = false;
		int port = -1;
		InPortDataType *to;

		if (sInReference) {
			port = startPush(0);
			if (port < 0)
				return false;
			to = In::entry(*mIn[port], 0);
			calculate(to, from.data);
			mIn[port]->tryEndPush();
			return dropCalculated(), true;
		}
		to = (InPortDataType *)&mInBuffer[sInReference || tMode == ONE_PORT ? 0 : mNextBuffer];
		if (from.state == READY) {
			if (mBufferUsed[mNextBuffer]) {
				if (!mIn[mBufferPort[mNextBuffer]]->isTransferDone(mBufferEntry[mNextBuffer]))
					return false;
				mBufferUsed[mNextBuffer] = false;
			}
			calculate(to, from.data);
			from.state = CALCULATED;
			moved = true;
		}
		port = startPush(to);
		if (port < 0)
			return moved;
		mBufferUsed[mNextBuffer] = true;
		mBufferPort[mNextBuffer] = port;
		mBufferEntry[mNextBuffer] = mIn[port]->getNewestEntry();
		mNextBuffer = (mNextBuffer + 1) % sInBuffers;
		dropCalculated();
		return true;
	}
	void dropCalculated()
	{
		if (sOutReference)
			mOut[item(0).port]->endPop();
		dropFirst();
	}

	void calculate(InPortDataType *to, const OutPortDataType *from)
	{
		if (mTwo)
			mTwo(to, from);
		else
			memcpy((void *)to, (const void *)from,
			       sizeof(*to) < sizeof(*from) ? sizeof(*to) : sizeof(*from));
	}

	/* begin a push on the next InPort that takes it; its number, or -1 */
	int startPush(InPortDataType *data)
	{
		for (int tries = 0; tries < mIns; tries++) {
			const int port = mNextIn;
			mNextIn = (mNextIn + 1) % mIns;
			const int ret = In::push(*mIn[port], data);
			if (ret == CELL_OK)
				return port;
			if (ret != QUEUE_IS_BUSY && ret != (int)CELL_DAISY_ERROR_AGAIN)
				mError = ret;
		}
		return -1;
	}

	template <class T> struct Aligned {
		uint8_t bytes[sizeof(T)] __attribute__((aligned(128)));
	};
	struct Nothing { uint8_t bytes[16] __attribute__((aligned(16))); };
	template <bool tUsed, class T> struct Storage { typedef Aligned<T> Type; };
	template <class T> struct Storage<false, T> { typedef Nothing Type; };

	void (*mTwo)(InPortDataType *, const OutPortDataType *);
	void (*mOne)(OutPortDataType *);
	tOutPort *mOut[MAX_PORTS];
	tInPort *mIn[MAX_PORTS];
	bool mEnded[MAX_PORTS];
	int mOuts, mIns, mNextOut, mNextIn;
	Item mItem[sItems];
	SizeType mFirst, mItemCount;
	bool mBufferUsed[sInBuffers];
	int mBufferPort[sInBuffers];
	PointerType mBufferEntry[sInBuffers];
	SizeType mNextBuffer;
	int mError;
	bool mDone;
	typename Storage<!sOutReference, OutPortDataType>::Type mOutBuffer[sOutBuffers];
	typename Storage<tMode == TWO_PORT && !sInReference, InPortDataType>::Type mInBuffer[sInBuffers];
};

} /* namespace Daisy */
} /* namespace cell */

#endif /* PS3TC_CELL_DAISY_GLUE_H */
