/* edge/anim/edgeanim_structs_ps3.h - joints of libedgeanim, in vectormath types
   for C++ and as floats for C.  */
#ifndef PS3DK_EDGEANIM_STRUCTS_PS3_H
#define PS3DK_EDGEANIM_STRUCTS_PS3_H

#include <edge/anim/edgeanim_macros.h>
#include <edge/anim/edgeanim_structs.h>

#ifdef __cplusplus
# include <vectormath/cpp/vectormath_aos.h>
# define EDGE_ANIM_QUAT_(name)    Vectormath::Aos::Quat name
# define EDGE_ANIM_POINT3_(name)  Vectormath::Aos::Point3 name
# define EDGE_ANIM_VECTOR4_(name) Vectormath::Aos::Vector4 name
#else
# define EDGE_ANIM_QUAT_(name)    float name[4] EDGE_ALIGNED(16)
# define EDGE_ANIM_POINT3_(name)  EDGE_ANIM_QUAT_(name)
# define EDGE_ANIM_VECTOR4_(name) EDGE_ANIM_QUAT_(name)
#endif

/* Scale first, then rotation, then translation.  The fourth element of
   translation and scale is 1.  */
typedef struct EDGE_ALIGNED(16) EdgeAnimJointTransform {
    EDGE_ANIM_QUAT_(rotation);
    EDGE_ANIM_POINT3_(translation);
    EDGE_ANIM_VECTOR4_(scale);
} EdgeAnimJointTransform;

typedef struct EDGE_ALIGNED(16) EdgeAnimDualQuatTransform {
    EDGE_ANIM_QUAT_(rotation);
    EDGE_ANIM_QUAT_(dual);              /* half of translation times rotation */
    EDGE_ANIM_VECTOR4_(scale);
} EdgeAnimDualQuatTransform;

#endif
