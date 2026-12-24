/* edge/libedgeanimtool/libedgeanimtool_bitstream.h - bits one after the other, the most
   significant one of each byte first.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_BITSTREAM_H
#define PS3DK_LIBEDGEANIMTOOL_BITSTREAM_H

#include <vector>
#include <edge/edge_stdint.h>

namespace Edge {
namespace Tools {

class BitStream {
public:
    BitStream() : m_curBitCount(0) {}

    /* The lowest bits of DATA, 64 at most, the most significant one first: 32 of them
       at the start of a byte are a big-endian number.  */
    void Write(uint64_t data, unsigned int numBits);
    /* Zeros to the end of the byte.  */
    void ByteAlign() { m_curBitCount = 0; }

    /* Also counts a byte that is not full.  */
    size_t GetBufferSize() const { return m_buffer.size(); }
    unsigned char GetByte(unsigned i) const { return m_buffer[i]; }

private:
    std::vector<unsigned char> m_buffer;
    unsigned int m_curBitCount;             /* of the last byte; 0: full */
};

} // namespace Tools
} // namespace Edge

#endif
