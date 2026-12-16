/* cell/daisy/stride_remote_buffer.h - Buffer::StrideRemote (SPU): entries
 * whose parts are apart in main memory, moved by list DMA.  An entry has
 * sizeof(tType) / tElementSize parts of tElementSize bytes, stride1 bytes
 * apart.  Entry n starts at
 *   bufferStartEa + n * stride2 + (n / repeatNumber) * (stride3 - stride2 * repeatNumber)
 * sizeof(tType) and tElementSize are multiples of 16 bytes, tElementSize is
 * at most 16 KB, and an entry has at most 2048 parts.  Tags are used as by
 * Buffer::Remote. */
#ifndef PS3TC_CELL_DAISY_STRIDE_REMOTE_BUFFER_H
#define PS3TC_CELL_DAISY_STRIDE_REMOTE_BUFFER_H

#include <cell/daisy/remote_buffer.h>

namespace cell {
namespace Daisy {
namespace Buffer {

template <typename tType, SizeType tSize, SizeType tElementSize>
class StrideRemote : public Remote<tType, tSize, NO_PARAMETER> {
	typedef Remote<tType, tSize, NO_PARAMETER> Base;

public:
	static const BufferType sBufferType = BUFFER_TYPE_STRIDE_REMOTE;

	explicit StrideRemote(uint64_t bufferStartEa, uint32_t dmaTag, SizeType repeatNumber,
	                      SizeType stride1, SizeType stride2, SizeType stride3,
	                      uint32_t dmaTagRangeMask = 0xffffffff)
		: Base(bufferStartEa, dmaTag, dmaTagRangeMask), mRepeat(repeatNumber),
		  mStride1(stride1), mStride2(stride2), mStride3(stride3)
	{
		clearLists();
	}

	/* memory as a raster of repeatNumber entries side by side: entry n is the
	 * tile n % repeatNumber of the row of tiles n / repeatNumber */
	explicit StrideRemote(uint64_t bufferStartEa, uint32_t dmaTag, SizeType repeatNumber,
	                      uint32_t dmaTagRangeMask = 0xffffffff)
		: Base(bufferStartEa, dmaTag, dmaTagRangeMask), mRepeat(repeatNumber),
		  mStride1(repeatNumber * tElementSize), mStride2(tElementSize),
		  mStride3(sizeof(tType) * repeatNumber)
	{
		clearLists();
	}

	void copyIn(PointerType pointer, const tType *data)
	{
		const uint64_t ea = entryEa(pointer);
		mfc_putl((volatile void *)data, ea, makeList(pointer, ea), sizeof(mList[0]), this->tagOf(pointer), 0, 0);
	}
	void copyOut(PointerType pointer, tType *data)
	{
		const uint64_t ea = entryEa(pointer);
		mfc_getl((volatile void *)data, ea, makeList(pointer, ea), sizeof(mList[0]), this->tagOf(pointer), 0, 0);
	}
	const char *getClassName() { return "Buffer::StrideRemote"; }

private:
	static const uint32_t sParts = sizeof(tType) / tElementSize;
	/* transfers that overlap; one more waits for the oldest list */
	static const uint32_t sLists = tSize < 8 ? tSize : 8;
	typedef char sElementCheck[(sizeof(tType) % 16 == 0 && sizeof(tType) % tElementSize == 0 &&
	                            tElementSize % 16 == 0 && tElementSize <= 16384 && sParts <= 2048) ? 1 : -1];

	void clearLists()
	{
		for (uint32_t i = 0; i < sLists; i++)
			mListTags[i] = 0;
	}
	uint64_t entryEa(PointerType pointer) const
	{
		const uint32_t n = pointer % tSize;
		const uint32_t row = n / mRepeat;
		return this->mEa + (uint64_t)(n - row * mRepeat) * mStride2 + (uint64_t)row * mStride3;
	}
	mfc_list_element_t *makeList(PointerType pointer, uint64_t ea)
	{
		const uint32_t i = pointer % sLists;
		uint32_t eal = (uint32_t)ea;

		/* the MFC reads a list until its transfer is done */
		if (mListTags[i]) {
			mfc_write_tag_mask(mListTags[i]);
			mfc_read_tag_status_all();
		}
		mListTags[i] = 1u << this->tagOf(pointer);
		for (uint32_t part = 0; part < sParts; part++, eal += mStride1) {
			mList[i][part].notify = 0;
			mList[i][part].reserved = 0;
			mList[i][part].size = tElementSize;
			mList[i][part].eal = eal & ~15u;
		}
		return mList[i];
	}

	SizeType mRepeat, mStride1, mStride2, mStride3;
	uint32_t mListTags[sLists];
	mfc_list_element_t mList[sLists][sParts] __attribute__((aligned(8)));
};

} /* namespace Buffer */
} /* namespace Daisy */
} /* namespace cell */

#endif /* PS3TC_CELL_DAISY_STRIDE_REMOTE_BUFFER_H */
