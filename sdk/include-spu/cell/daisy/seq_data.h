/* cell/daisy/seq_data.h - TaggedData (SPU): an entry popped from a
 * ScatterPipe together with its entry number.  A GatherPipe pushes it into
 * the entry of the same number, so the order of the stream is kept although
 * several SPUs work on it. */
#ifndef PS3TC_CELL_DAISY_SEQ_DATA_H
#define PS3TC_CELL_DAISY_SEQ_DATA_H

#include <cell/daisy/daisy_defs.h>

namespace cell {
namespace Daisy {

template <typename tDataType>
class TaggedData {
public:
	volatile uint32_t mTag __attribute__((aligned(128)));
	volatile tDataType mContent __attribute__((aligned(128)));
	uint8_t mPadding[128 - sizeof(tDataType) % 128];
};

} /* namespace Daisy */
} /* namespace cell */

#endif /* PS3TC_CELL_DAISY_SEQ_DATA_H */
