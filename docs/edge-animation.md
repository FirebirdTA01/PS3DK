# Animation on the SPU (`libedgeanim`)

`<edge/anim/edgeanim_spu.h>` makes the pose of a skeleton on an SPU.  It can

- evaluate compressed animations at any time,
- blend them in a tree: a share of each, one on top of another, the sum or the
  difference,
- mirror a pose, so that one animation serves the left and the right side,
- turn the result into world joints, matrices or dual quaternions, for example for
  the skinning of `libedgegeom` (`docs/edge-geometry.md`).

Use it when many figures move, or when a figure mixes several animations.  For one
door that opens, calculate the matrix on the PPU.

The sample `samples/spu/hello-edge-anim` writes a skeleton and animations, blends
and mirrors them, and checks the poses against the PPU.

## A figure

```cpp
EdgeAnimBlendLeaf leaves[] = {
    EdgeAnimBlendLeaf(walk, walk->sizeHeader, seconds),
    EdgeAnimBlendLeaf(run, run->sizeHeader, seconds),
    EdgeAnimBlendLeaf(wave, wave->sizeHeader, seconds) };
const int LEAF = EDGE_ANIM_BLEND_TREE_INDEX_LEAF, BRANCH = EDGE_ANIM_BLEND_TREE_INDEX_BRANCH;
EdgeAnimBlendBranch branches[] = {
    EdgeAnimBlendBranch(EDGE_ANIM_BLENDOP_BLEND_LINEAR, LEAF | 0, LEAF | 1, how_fast),
    EdgeAnimBlendBranch(EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_RIGHT, BRANCH | 0, LEAF | 2, how_much) };
```

The PPU fills these; the animations are addresses in main memory.  On the SPU, with
the tree and the skeleton in local store:

```cpp
EdgeAnimSpuContext ctx;
edgeAnimSpuInitialize(&ctx, &ppu_context, spu_id, storage, sizeof storage, joints, channels);
edgeAnimProcessBlendTree(&ctx, BRANCH | 1, branches, 2, leaves, 3, skeleton);

EdgeAnimPoseInfo pose;
edgeAnimPoseStackGetPose(&ctx, &pose, 0);
edgeAnimLocalJointsToWorldMatrices3x4(matrices, pose.jointArray, &place, skeleton->jointLinkage,
                                      skeleton->numJointLinkages);
edgeAnimPoseStackPop(&ctx);
edgeAnimSpuFinalize(&ctx);
```

Link `-ledgeanim` on the SPU and, for `<edge/anim/edgeanim_ppu.h>`, on the PPU.

`storage` holds three evaluation buffers and at least three poses
(`edgeAnimGetPoseSize`).  An animation names the buffer that it needs in
`evalBufferSizeRequired`; the default is 8 KB.  A tree that needs more poses at once
moves the lowest ones to main memory.  `edgeAnimPpuInitialize` gives it that memory;
without it the context can be null.  All leaves of a branch on the left are done
before those on the right, so a tree whose branches are on the left needs two poses,
however long it is.

Arrays of joints and matrices need room for a multiple of four.

## Time

Measured on the PS3 for one SPU, from `samples/spu/hello-edge-anim` (17 joints):

| | SPU cycles for a joint |
|---|---|
| evaluate, rotations as floats | 596 |
| evaluate, 48 bit rotations | 616 |
| evaluate, bit-packed | 745 |
| a tree of three animations, with its transfers | 2335 |
| world matrices | 111 |

A figure of 17 joints with three blended animations takes about 13 microseconds.

## Operations

`a` is the left pose, `b` the right one; weights are 0 to 255 for 0 to 1.

| Operation | Pose | Weight |
|---|---|---|
| `BLEND_LINEAR` | from `a` to `b` by `alpha`; the weights change the share | the blend of both |
| `BLEND_ADD_DELTA_RIGHT` | `a`, and `alpha` times the weight of `b` of the way to `a + b` | of `a` |
| `COMPOSE_ADD_RIGHT` | `a + b` | the sum, 1 at most |
| `COMPOSE_SUB_RIGHT_FROM_LEFT` | `a - b` | the sum, 0 if one side has none |

The other three are the same with the sides exchanged.  `a + b` multiplies rotations
(`a` times `b`) and scales and adds translations, so that `(a - b) + b` is `a`.  A
joint with weight 0 has no value: in a blend and in a sum the other side counts
alone.  An animation to be added
must hold only the difference; make it with `COMPOSE_SUB`, or give weight 0 to the
joints that it does not move.

User channels are single numbers that go with a pose, such as the opening of a mouth
or the fade of a light.  They are blended in the same way.

## Mirroring

`EDGE_ANIM_FLAG_MIRROR` in a leaf or branch mirrors the pose at x = 0.  Each
`EdgeAnimMirrorPair` names two joints that trade places, or one joint twice, and how
their axes change.  If all joints have the axes of the world in the base pose, all
pairs are `EDGE_ANIM_MIRROR_SPEC_NON_PAIRED`.  For joints with the y axis along the
bone there are three constants; `edgeAnimCreateMirrorPairSpec` makes any other.

## Files

Skeletons and animations have the established format, version 06, so existing files
work.  `libedgeanimtool` writes both ("Files from a tool").

Numbers are big-endian.  `<edge/anim/edgeanim_structs.h>` has the headers.  An offset
counts from its own address, except for those of weights and frame sets: these count
from the start of the file.

**Skeleton.**  The header, then pairs of joint and parent in groups of four: a parent
is in an earlier group than its children, and the last joint of a group again fills
it.  Parent 0x7fff is none; bit 15 leaves out the scale of the parent.  Then the base
pose, which counts for every joint that an animation does not move.

**Animation.**  After the header:

1. Tables with the joint or channel of each track: constant rotations, translations,
   scales and user channels, then the moving ones in the same order.  The number of
   joints (or channels) fills each table to a multiple of 4, the first one of 8.
2. The constant values, the packing, the first frame and the number of frames
   between the ends of each frame set, and the size and offset of each frame set.
3. Weights of the joints and channels, if they are not all 1.
4. The frame sets, each aligned to 16 bytes.

A frame set has eight 16-bit sizes of its sections; the first value of each moving
track; one bit for each track and each frame between, 1 if there is a key; and the
keys, track after track.  The order is always rotation, translation, scale, user
channel.  Its last keys are the first values of the next set, which is loaded with
it.  The last set is only the last frame.

| Values | Form |
|---|---|
| rotation | 48 bits: sign of the largest component, 15 bits for each of the others ((x - 16383) * sqrt(2) / 32767), 2 bits for the place of the largest |
| rotation, `EDGE_ANIM_FLAG_RAW_R` | 4 floats |
| translation, scale, user channel | 3, 3 and 1 floats |
| any, `EDGE_ANIM_FLAG_BIT_PACKED_...` | by a description of the track, up to 32 bits for each component |

A description has 10 bits for each of three components: 1 for a sign, 4 for the size
of the exponent, 5 for that of the mantissa.  Without exponent the value is a fraction
in two's complement, divided by 2^mantissa - 1.  With exponent it is
1.mantissa * 2^(e - (2^(size - 1) - 1)), and there is no zero.  The last two bits of
the description name the component of a rotation that is left out; it is positive.
Constant tracks of one kind share one description.

## Files from a tool

`libedgeanimtool` turns a skeleton and keys into these files.  Use it in the program that
converts your models; a program on the PS3 can use it for animations that it makes while
it runs.  It does not read the files of a modelling program: your tool does that.

On your computer, with any C++17 compiler:

```cmake
add_subdirectory($ENV{PS3DK}/share/edgeanimtool edgeanimtool)
target_link_libraries(my-tool PRIVATE edgeanimtool)
```

For the PPU link `-ledgeanimtool` and build with exceptions.

```cpp
#include <edge/libedgeanimtool/libedgeanimtool_animation.h>
#include <edge/libedgeanimtool/libedgeanimtool_hashlist.h>
using namespace Edge::Tools;

Skeleton s;         // joints: names, parents, base pose
Animation a;        // for each joint: keys of rotation, translation, scale
...
ExportSkeleton("eel.skel", s);
CompressionInfo info;
info.m_compressionTypeRotation = COMPRESSION_TYPE_BITPACKED;
info.m_defaultToleranceRotation = 0.001f;
ExportAnimation("eel.anim", a, s, true, false, info, true, 0.001f);
```

- **Errors** are messages (`SetErrorLoggingFunc`) and a `std::runtime_error`.
- **Keys** can be at any time.  If they are not at frames, the frames get keys in their
  place.  `ComputePeriod` finds the time of a frame from the times of the keys.
- **Optimize** (the last but one argument of the example) leaves out each key that the
  ones beside it give again within the tolerance.  A track that never changes becomes one
  value, and one that stays in the base pose is not in the file.
- **Compression.**  Start with 48 bit rotations, the default.  Bit-packed files are the
  smallest and have the error that you allow, for all or for each joint; playing them
  takes a little more SPU time, and making them takes the longest.  With
  `COMPRESSION_TYPE_NONE` the rotations are floats, mostly to find out whether an error
  comes from the compression.
- **Tolerances** are differences of the numbers in the file.  An error of a joint also
  moves all joints below it: give the hips and the back smaller ones than the fingers.
- **`m_maxEvalBufferSize`** is the evaluation buffer of your SPU program, 8 KB if you do
  not say otherwise.  The library cuts the animation into frame sets that fit into it.
- **Additive animations.**  `GenerateAdditiveAnimation` makes the difference of two
  animations for `BLEND_ADD_DELTA`.  It holds all joints; those that do not differ cost a
  few bytes.  The base must not have a scale of 0.
- **Your own data** goes into a file with `ExportCustomDataTable`, and the program finds
  it with `edgeAnimCustomDataChunk`.
- **Names** are stored as numbers (`GenerateNameHash`).  With `SetNameHashClashError(true)`
  two names with the same number are an error.

Files for a program on your computer: `bigEndian` = false.  `ExtractAnimation` and
`ExtractSkeleton` read files of both kinds again.

The sample `samples/spu/hello-edge-animtool` makes files in all forms and plays them on an
SPU.  Ten seconds of 22 joints at 30 frames a second, with an error of about 0.001:

| Form | Size | One pose, one SPU of the PS3 | Made on the PS3 in |
|---|---|---|---|
| keys in memory | 213108 bytes | | |
| rotations as floats, keys left out | 28448 bytes | 4.3 us | 0.06 s |
| 48 bit rotations, keys left out | 12160 bytes | 5.3 us | 0.06 s |
| bit-packed, keys left out | 6800 bytes | 7.2 us | 2.8 s |
| the difference to a second animation (the head looks around), bit-packed | 656 bytes | 11.5 us with the first one | 0.7 s |

## Not included

Blends of more than two poses at once (`edgeAnimNBlend...`) and composite blends.

## Test

`tests/sdk/edgeanim-pose-test.sh` compares the mathematics and the evaluation of 160
random animations in all forms with plain versions in double precision.
`tests/sdk/edgeanimtool-test.sh` plays 240 random animations from `libedgeanimtool` with
the same evaluation code and compares them with their keys.
