/* edge/libedgeanimtool/libedgeanimtool_common.h - vectors, joints, byte order and errors of
   libedgeanimtool.  docs/edge-animation.md is the guide.

   A wrong argument, a wrong file or a full disk: LogError, then std::runtime_error.  */
/* Quaternions are x, y, z, w.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_COMMON_H
#define PS3DK_LIBEDGEANIMTOOL_COMMON_H

#include <stdexcept>
#include <vector>
#include <edge/edge_stdint.h>
#include <edge/anim/edgeanim_structs.h>
#include <edge/libedgeanimtool/libedgeanimtool_logging.h>

#define EDGESTRINGIFY_(x) #x
#define EDGESTRINGIFY(x)  EDGESTRINGIFY_(x)

/* Throws if the condition is false; always.  */
#define EDGEERROR(condition) do { if (!(condition)) EDGEERROR_F(); } while (0)
#define EDGEERROR_F()        throw std::runtime_error(__FILE__ "(" EDGESTRINGIFY(__LINE__) ")")

/* EDGE_OFFSET_GET_POINTER for a file in either byte order; needs a variable
   bigEndian and Reverse in scope.  */
#define EDGE_OFFSET_BIG_ENDIAN_GET_POINTER(type, offset) \
    ((offset) ? (type *)((intptr_t)&(offset) + (intptr_t)(Reverse(offset, bigEndian))) : (type *)0)

namespace Edge {
namespace Tools {

class FileWriter;

/* Writes data of the program to the end of a file.  */
typedef void (*CustomDataCallback)(FileWriter &fileWriter, void *customData);

const float kDefaultTolerance = 0.001f;
const float kDefaultSampleRate = 30.0f;     /* frames per second */

struct Float4 {
    union {
        float    m_data[4];
        uint32_t m_udata[4];
    };
    const float &operator[](unsigned int i) const { return m_data[i]; }
    float &operator[](unsigned int i) { return m_data[i]; }
};

/* From the joint to its parent: scale, then rotation, then translation.  */
struct Joint {
    Float4 m_rotation;
    Float4 m_translation;
    Float4 m_scale;
};

/* The other byte order.  */
template <typename T> inline T Reverse(const T &v)
{
    T to;
    for (unsigned int i = 0; i < sizeof(T); ++i) ((unsigned char *)&to)[i] = ((const unsigned char *)&v)[sizeof(T) - 1 - i];
    return to;
}
inline Float4 Reverse(const Float4 &a)
{
    Float4 to;
    for (unsigned int i = 0; i < 4; ++i) to.m_udata[i] = Reverse(a.m_udata[i]);
    return to;
}
/* Between the byte order of this processor and that of a file.  */
template <typename T> inline T Reverse(T &val, bool bigEndian)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return bigEndian ? val : Reverse((const T &)val);
#else
    return bigEndian ? Reverse((const T &)val) : val;
#endif
}

/* 48 bits: the largest component is left out, the others have 15 bits.  */
uint64_t CompressQuat(const float *q);
void DecompressQuat(float *pRes, uint64_t q);

/* The largest difference of a component.  For rotations q and -q are the same.  */
float FloatAbsError(const float *pVa, const float *pVb);
float VecAbsError(const float *pVa, const float *pVb);
float QuatAbsError(const float *pQa, const float *pQb);

/* Four columns of four floats: the x, y and z axis and the position, as in
   libedgeanim.  Shear is lost; a mirrored matrix gets a negative z scale.  */
Joint MatrixToJoint(const float *pMatrix4x4);

} // namespace Tools
} // namespace Edge

#endif
