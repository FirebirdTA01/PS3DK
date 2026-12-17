// The functions of anim_core.h with plain names, for edgeanim-pose-test.py, and
// the writer of the sample.
#include "anim_core.h"
#include "../../samples/spu/hello-edge-anim/source/anim_file.h"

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


// TRACKS: kind, index, frames (1: constant), spec for each.  Returns the size.
uint32_t anim_write(uint8_t *out, uint32_t room, const uint32_t *head, float rate, const uint32_t *constant_spec, const uint8_t *weights,
                    uint32_t n_weights, const uint32_t *tracks, uint32_t count, const float *values, const uint8_t *keys)
{
    anim_file::Clip c = {};
    c.joints = (uint16_t)head[0], c.channels = (uint16_t)head[1], c.frames = (uint16_t)head[2], c.set_frames = (uint16_t)head[3];
    c.flags = head[4], c.rate = rate;
    std::copy_n(constant_spec, 4, c.constant_spec);
    c.weights.assign(weights, weights + n_weights);
    for (; count > 0; --count, tracks += 4) {
        anim_file::Track t = { (anim_file::Kind)tracks[0], (uint16_t)tracks[1], {}, {}, tracks[3] };
        const uint32_t size = tracks[2] * (uint32_t)anim_file::width(t.kind);
        t.values.assign(values, values + size), values += size;
        if (tracks[2] > 1) t.keys.assign(keys, keys + tracks[2]), keys += tracks[2];
        c.tracks.push_back(t);
    }
    const auto file = anim_file::animation(c);
    if (file.size() <= room) std::copy(file.begin(), file.end(), out);
    return (uint32_t)file.size();
}

}
