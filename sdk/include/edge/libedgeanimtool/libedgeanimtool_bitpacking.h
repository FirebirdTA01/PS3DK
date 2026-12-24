/* edge/libedgeanimtool/libedgeanimtool_bitpacking.h - numbers with few bits.

   A component has sign bits (0 or 1), exponent bits and mantissa bits.  Without
   exponent it is a fraction from -1 to 1.  With exponent there is no 0, only numbers
   near it.  A component has 32 bits at most.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_BITPACKING_H
#define PS3DK_LIBEDGEANIMTOOL_BITPACKING_H

#include <vector>
#include <edge/libedgeanimtool/libedgeanimtool_common.h>

namespace Edge {
namespace Tools {

class BitStream;
struct Animation;

struct ComponentPackingSpec {
    unsigned m_numSignBits;
    unsigned m_numExponentBits;             /* 15 at most */
    unsigned m_numMantissaBits;             /* 31 at most */

    ComponentPackingSpec() : m_numSignBits(0), m_numExponentBits(0), m_numMantissaBits(0) {}
    ComponentPackingSpec(unsigned s, unsigned e, unsigned m)
        : m_numSignBits(s), m_numExponentBits(e), m_numMantissaBits(m) {}

    unsigned GetNumBits() const { return m_numSignBits + m_numExponentBits + m_numMantissaBits; }
    /* The nearest number that the bits can be.  */
    unsigned Encode(float flt) const;
    float Decode(unsigned bits) const;
};

struct KeyframePackingSpec {
    ComponentPackingSpec m_componentSpecs[3];   /* a user channel has the first only */
    unsigned m_recomputeComponentIdx;           /* of a rotation: it is not stored */

    KeyframePackingSpec() : m_recomputeComponentIdx(3) {}
    explicit KeyframePackingSpec(unsigned packedSpec);

    unsigned GetNumBits() const
    {
        return m_componentSpecs[0].GetNumBits() + m_componentSpecs[1].GetNumBits() + m_componentSpecs[2].GetNumBits();
    }
    unsigned GetPackedSpec() const;             /* as in a file */
};

void BitCompressFloat(BitStream &bitStream, float v, const KeyframePackingSpec &spec);
void BitCompressVec3(BitStream &bitStream, const float *v, const KeyframePackingSpec &spec);
void BitCompressQuat(BitStream &bitStream, const float *q, const KeyframePackingSpec &spec);

/* The smallest description that keeps all keys within the tolerance.  A rotation is
   stored without one component; if that one cannot be exact enough again, LogWarning and
   a larger tolerance.

   One for all tracks with exactly one key.  */
void FindBestPackingSpecConstRotations(KeyframePackingSpec &spec, Animation &animation, float tolerance);
void FindBestPackingSpecConstTranslations(KeyframePackingSpec &spec, Animation &animation, float tolerance);
void FindBestPackingSpecConstScales(KeyframePackingSpec &spec, Animation &animation, float tolerance);
void FindBestPackingSpecConstUserChannels(KeyframePackingSpec &spec, Animation &animation, float tolerance);

/* One for each track with two keys or more, in the order of the joints or channels.
   TOLERANCES has one for each joint or channel; empty: kDefaultTolerance.  */
void FindBestPackingSpecRotations(std::vector<KeyframePackingSpec> &animSpecs, Animation &animation, std::vector<float> &tolerances);
void FindBestPackingSpecTranslations(std::vector<KeyframePackingSpec> &animSpecs, Animation &animation, std::vector<float> &tolerances);
void FindBestPackingSpecScales(std::vector<KeyframePackingSpec> &animSpecs, Animation &animation, std::vector<float> &tolerances);
void FindBestPackingSpecUserChannels(std::vector<KeyframePackingSpec> &animSpecs, Animation &animation, std::vector<float> &tolerances);

} // namespace Tools
} // namespace Edge

#endif
