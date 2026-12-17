/* edge/anim/edgeanim_spu.h - poses on the SPU (libedgeanim.a): evaluate
   compressed animations, blend them, mirror them, and make world joints or
   matrices of the result.

   Poses are on a stack in the local store.  edgeAnimProcessBlendTree leaves its
   result on the top.  All arrays are aligned to 16 bytes (weights: to 4) and
   have room for a number of elements that is a multiple of four.  Input and
   output can be the same array, except for matrices and between spaces.

   Guide: docs/edge-animation.md.  */
#ifndef PS3DK_EDGEANIM_SPU_H
#define PS3DK_EDGEANIM_SPU_H

#include <stdint.h>
#include <stdbool.h>
#include <edge/anim/edgeanim_structs_ps3.h>
#include <edge/anim/edgeanim_common.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Blend trees ---- */

/* Functions of the program, called for each leaf, branch or own command in the
   stages -2, -1 and 0.  Stages -2 and -1 are for transfers with DMATAG into the
   user buffer; in stage 0 the new pose is on the top of the stack.  ANIM is null
   before stage 0, the user buffer is null if it has no size.  */
typedef void (*EdgeAnimLeafCallback)(EdgeAnimSpuContext *spuContext, const EdgeAnimBlendLeaf *const leaf,
    const EdgeAnimAnimation *anim, const EdgeAnimSkeleton *const skel, const int pipelineStage,
    const unsigned int dmaTag, void *userScratchBuffer);
typedef void (*EdgeAnimBranchCallback)(EdgeAnimSpuContext *spuContext, const EdgeAnimBlendBranch *const branch,
    const EdgeAnimSkeleton *const skel, const int pipelineStage, const unsigned int dmaTag, void *userScratchBuffer);
typedef void (*EdgeAnimUserCallback)(EdgeAnimSpuContext *spuContext, const EdgeAnimCommand *const cmd,
    const EdgeAnimSkeleton *const skel, const int pipelineStage, const unsigned int dmaTag, void *userScratchBuffer);

/* LSSTORAGE: at least three times the size of a pose, an evaluation buffer and a
   user buffer.  More makes a deeper stack.  SPUID: 0 to 5, different on each SPU
   that works at the same time with the same PPU context.  */
void edgeAnimSpuInitialize(EdgeAnimSpuContext *spuContext, const EdgeAnimPpuContext *ppuContext, uint32_t spuId,
    void *lsStorage, uint32_t sizeLsStorage, uint32_t numJoints, uint32_t numUserChannels,
    uint32_t maxSizeEvalBuffer EDGE_ANIM_OR_(EDGE_ANIM_EVAL_BUFFER_SIZE), uint32_t maxSizeUserBuffer EDGE_ANIM_OR_(0));
void edgeAnimSpuFinalize(EdgeAnimSpuContext *spuContext);

/* ROOTINDEX: index and EDGE_ANIM_BLEND_TREE_INDEX_...  Pushes one pose.  */
void edgeAnimProcessBlendTree(EdgeAnimSpuContext *spuContext, const uint16_t rootIndex,
    const EdgeAnimBlendBranch *blendBranches, unsigned int numBranches,
    const EdgeAnimBlendLeaf *blendLeaves, unsigned int numLeaves, const EdgeAnimSkeleton *skeleton,
    const EdgeAnimMirrorPair *mirrorPairs EDGE_ANIM_OR_(0), uint32_t numMirrorPairs EDGE_ANIM_OR_(0),
    const EdgeAnimBranchCallback branchCallback EDGE_ANIM_OR_(0),
    const EdgeAnimLeafCallback leafCallback EDGE_ANIM_OR_(0));
void edgeAnimProcessCommandList(EdgeAnimSpuContext *spuContext, const EdgeAnimCommand *commandList,
    const EdgeAnimSkeleton *skeleton,
    const EdgeAnimMirrorPair *mirrorPairs EDGE_ANIM_OR_(0), uint32_t numMirrorPairs EDGE_ANIM_OR_(0),
    const EdgeAnimBranchCallback branchCallback EDGE_ANIM_OR_(0),
    const EdgeAnimLeafCallback leafCallback EDGE_ANIM_OR_(0),
    const EdgeAnimUserCallback userCallback EDGE_ANIM_OR_(0));

/* Waits for all transfers with the tags of the callbacks.  */
void edgeAnimWaitForCallbackDmas(void);

/* ---- The stack of poses ---- */

/* A new pose has no defined content.  Poses that do not fit go to the memory of
   the PPU context, the lowest first, and come back with pop.  */
void edgeAnimPoseStackPush(EdgeAnimSpuContext *spuContext, unsigned int count EDGE_ANIM_OR_(1));
void edgeAnimPoseStackPop(EdgeAnimSpuContext *spuContext, unsigned int count EDGE_ANIM_OR_(1));
void edgeAnimPoseStackEmpty(EdgeAnimSpuContext *spuContext);
/* DEPTH 0 is the top; the pose has to be in the local store: the top three
   always are.  Returns its place there.  */
unsigned int edgeAnimPoseStackGetPose(EdgeAnimSpuContext *spuContext, EdgeAnimPoseInfo *pose, unsigned int depth);
void edgeAnimBlendPose(EdgeAnimSpuContext *spuContext, unsigned int poseDestDepth, unsigned int poseLeftDepth,
    unsigned int poseRightDepth, EdgeAnimBlendOp blendOp, float alpha, const EdgeAnimSkeleton *skeleton);

/* ---- Blending ---- */

/* RELATIVE_BLEND_ADD_DELTA: the left one plus ALPHA times the right one.
   COMPOSE: the whole sum or difference, without ALPHA.  */
typedef enum EdgeAnimRelativeBlendMode {
    EDGE_ANIM_RELATIVE_BLEND_ADD_DELTA = 0x000,
    EDGE_ANIM_RELATIVE_COMPOSE_ADD     = 0x010,
    EDGE_ANIM_RELATIVE_COMPOSE_SUB     = 0x011,
    EDGE_ANIM_RELATIVE_NONE            = 0x100
} EdgeAnimRelativeBlendMode;

/* Weights: 255 is 1, 0 is a joint without a value.  Null for an input: all 1.  */
void edgeAnimBlendJointsLinear(EdgeAnimJointTransform *outputJoints, uint8_t *outputWeights,
    const EdgeAnimJointTransform *leftJoints, const uint8_t *leftWeights,
    const EdgeAnimJointTransform *rightJoints, const uint8_t *rightWeights, float alpha, unsigned int count);
void edgeAnimBlendJointsRelative(EdgeAnimJointTransform *outputJoints, uint8_t *outputWeights,
    const EdgeAnimJointTransform *leftJoints, const uint8_t *leftWeights,
    const EdgeAnimJointTransform *rightJoints, const uint8_t *rightWeights, float alpha,
    EdgeAnimRelativeBlendMode blendMode, unsigned int count);
void edgeAnimBlendUserLinear(float *outputChannels, uint8_t *outputWeights,
    const float *leftChannels, const uint8_t *leftWeights, const float *rightChannels, const uint8_t *rightWeights,
    const uint8_t *channelFlags, float alpha, unsigned int count);
void edgeAnimBlendUserRelative(float *outputChannels, uint8_t *outputWeights,
    const float *leftChannels, const uint8_t *leftWeights, const float *rightChannels, const uint8_t *rightWeights,
    const uint8_t *channelFlags, float alpha, EdgeAnimRelativeBlendMode blendMode, unsigned int count);

/* ---- Local and world space ---- */

/* JOINTLINKAGE and COUNT: jointLinkage and numJointLinkages of the skeleton.
   A scale that differs per axis is exact only with matrices.  */
void edgeAnimLocalJointsToWorldJoints(EdgeAnimJointTransform *outputJoints, const EdgeAnimJointTransform *inputJoints,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count);
void edgeAnimLocalJointsToWorldMatrices3x4(void *outputMatrices, const EdgeAnimJointTransform *inputJoints,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count);
void edgeAnimLocalJointsToWorldMatrices4x4(void *outputMatrices, const EdgeAnimJointTransform *inputJoints,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count);
void edgeAnimWorldJointsToLocalJoints(EdgeAnimJointTransform *outputJoints, const EdgeAnimJointTransform *inputJoints,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count);
void edgeAnimWorldMatrices3x4ToLocalJoints(EdgeAnimJointTransform *outputJoints, const void *inputMatrices,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count);
void edgeAnimWorldMatrices4x4ToLocalJoints(EdgeAnimJointTransform *outputJoints, const void *inputMatrices,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count);

/* ---- Other forms ---- */

/* 3x4: three rows with the translation at the end, as libedgegeom takes them.
   4x4: four columns, Vectormath::Aos::Matrix4 and Transform3.  */
void edgeAnimJointsToMatrices4x4(void *outputMatrices, const EdgeAnimJointTransform *inputJoints, unsigned int count);
void edgeAnimMatrices4x4ToJoints(EdgeAnimJointTransform *outputJoints, const void *inputMatrices, unsigned int count);
void edgeAnimJointsToMatrices3x4(void *outputMatrices, const EdgeAnimJointTransform *inputJoints, unsigned int count);
void edgeAnimMatrices3x4ToJoints(EdgeAnimJointTransform *outputJoints, const void *inputMatrices, unsigned int count);
void edgeAnimMultiplyMatrices3x4(void *outputMatrices, const void *leftMatrices, const void *rightMatrices,
    unsigned int count);
void edgeAnimDualQuatsToJoints(EdgeAnimJointTransform *outputJoints, const EdgeAnimDualQuatTransform *inputDQs,
    unsigned int count);
void edgeAnimJointsToDualQuats(EdgeAnimDualQuatTransform *outputDQs, const EdgeAnimJointTransform *inputJoints,
    unsigned int count);
void edgeAnimMatrices3x4ToDualQuats(EdgeAnimDualQuatTransform *outputDQs, const void *inputMatrices,
    unsigned int count);

/* ---- Parts of the blend tree ---- */

/* The joints and channels that the animation has; the others stay as they are.
   FRAMEINTEGER counts from the start of the frame set, which is in memory
   together with the first frame of the next one.  */
void _edgeAnimEvaluate(EdgeAnimJointTransform *outputJoints, float *outputUserChannels,
    const EdgeAnimAnimation *animHeader, const void *frameSetData, uint32_t intraFrameCount,
    uint32_t frameInteger, float frameFraction);
void _edgeAnimMirrorJoints(EdgeAnimJointTransform *joints, uint8_t *weights, const EdgeAnimMirrorPair *mirrorSpec,
    unsigned int count);

#ifdef __cplusplus
}
#endif

#endif
