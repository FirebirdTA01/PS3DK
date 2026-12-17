// The functions of anim_core.h with plain names, for edgeanim-pose-test.py.
#include "anim_core.h"

using namespace ps3dk_anim;

extern "C" {

void anim_blend(void *out, uint8_t *ow, const void *a, const uint8_t *aw, const void *b, const uint8_t *bw, float alpha, uint32_t n)
{
    blend((vf *)out, ow, (const vf *)a, aw, (const vf *)b, bw, alpha, n);
}
void anim_blend_relative(void *out, uint8_t *ow, const void *a, const uint8_t *aw, const void *b, const uint8_t *bw, float alpha,
                         uint32_t mode, uint32_t n)
{
    blend_relative((vf *)out, ow, (const vf *)a, aw, (const vf *)b, bw, alpha, (Relative)mode, n);
}
void anim_blend_user(void *out, uint8_t *ow, const void *a, const uint8_t *aw, const void *b, const uint8_t *bw, const uint8_t *flags,
                     float alpha, uint32_t mode, uint32_t n)
{
    if (mode == 3) blend_user((vf *)out, ow, (const vf *)a, aw, (const vf *)b, bw, flags, alpha, n);
    else blend_user_relative((vf *)out, ow, (const vf *)a, aw, (const vf *)b, bw, flags, alpha, (Relative)mode, n);
}
// WHAT: 0 joints, 1 matrices of three rows, 2 matrices of four columns.
void anim_space(void *out, const void *in, const void *root, const uint16_t *linkage, uint32_t count, uint32_t what, uint32_t local)
{
    vf *const o = (vf *)out;
    const vf *const i = (const vf *)in, *const r = (const vf *)root;
    if (!what) (local ? to_local : to_world)(o, i, r, linkage, count);
    else (local ? matrices_to_local : to_world_matrices)(o, i, r, linkage, count, (Matrix)(what - 1));
}
void anim_convert(void *out, const void *in, uint32_t n, uint32_t what)
{
    vf *const o = (vf *)out;
    const vf *const i = (const vf *)in;
    if (what < 2) to_matrices(o, i, n, (Matrix)what);
    else if (what < 4) from_matrices(o, i, n, (Matrix)(what - 2));
    else if (what == 4) to_dual_quats(o, i, n);
    else from_dual_quats(o, i, n);
}
void anim_multiply(void *out, const void *a, const void *b, uint32_t n) { multiply_rows3((vf *)out, (const vf *)a, (const vf *)b, n); }
void anim_mirror(void *joints, uint8_t *weights, const void *pairs, uint32_t count)
{
    mirror((vf *)joints, weights, (const MirrorPair *)pairs, count);
}
void anim_evaluate(void *joints, float *user, const uint8_t *anim, const uint8_t *frame_set, uint32_t intra, uint32_t frame, float fraction)
{
    evaluate((vf *)joints, user, anim, frame_set, intra, frame, fraction);
}

}
