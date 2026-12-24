/* The kernels of libedgeanim, for SPU and host.

   A joint is three vectors: rotation (x, y, z, w), translation, scale.  Joints
   are worked on in groups of four; arrays end at a multiple of four.  A missing
   array of weights (null) means 1 for each joint.  */
#ifndef PS3DK_EDGE_ANIM_CORE_H
#define PS3DK_EDGE_ANIM_CORE_H

#include "vec.h"

namespace ps3dk_anim {

enum class Relative { delta, add, subtract };
enum class Matrix { rows3, columns4 };      /* 3x4 by rows, 4x4 by columns */

void blend(vf *out, uint8_t *out_weights, const vf *left, const uint8_t *left_weights,
           const vf *right, const uint8_t *right_weights, float alpha, uint32_t n);
void blend_relative(vf *out, uint8_t *out_weights, const vf *base, const uint8_t *base_weights,
                    const vf *delta, const uint8_t *delta_weights, float alpha, Relative mode, uint32_t n);
/* FLAGS as in the skeleton; may be null.  */
void blend_user(vf *out, uint8_t *out_weights, const vf *left, const uint8_t *left_weights,
                const vf *right, const uint8_t *right_weights, const uint8_t *flags, float alpha, uint32_t n);
void blend_user_relative(vf *out, uint8_t *out_weights, const vf *base, const uint8_t *base_weights,
                         const vf *delta, const uint8_t *delta_weights, const uint8_t *flags, float alpha,
                         Relative mode, uint32_t n);

/* LINKAGE: pairs of joint and parent, parents first, no joint in the group of its
   parent.  Parent 0x4000 and up: the root.  0x8000: without the parent's scale.  */
void to_world(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count);
void to_local(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count);
void to_world_matrices(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count, Matrix form);
void matrices_to_local(vf *out, const vf *in, const vf *root, const uint16_t *linkage, uint32_t count, Matrix form);

void to_matrices(vf *out, const vf *in, uint32_t n, Matrix form);
void from_matrices(vf *out, const vf *in, uint32_t n, Matrix form);
void multiply_rows3(vf *out, const vf *a, const vf *b, uint32_t n);
void to_dual_quats(vf *out, const vf *in, uint32_t n);
void from_dual_quats(vf *out, const vf *in, uint32_t n);

struct MirrorPair { uint16_t a, b; uint32_t spec; };
void mirror(vf *joints, uint8_t *weights, const MirrorPair *pairs, uint32_t count);

/* The joints and channels that the animation ANIM changes.  FRAME_SET: the loaded
   frame set with the first frame of the next one behind it; INTRA: its frames
   between the first and that one; the time is FRAME + FRACTION frames from the
   first.  Both blocks as in the file; docs/edge-animation.md has the format.  */
void evaluate(vf *joints, float *user, const uint8_t *anim, const uint8_t *frame_set, uint32_t intra,
              uint32_t frame, float fraction);

} // namespace ps3dk_anim

#endif
