// The functions of <edge/anim/edgeanim_spu.h> that work on arrays.
#include <edge/anim/edgeanim_spu.h>

#include "anim_core.h"

using namespace ps3dk_anim;

#define OUT(p) ((vf *)(p))
#define IN(p)  ((const vf *)(p))

static Relative relative(EdgeAnimRelativeBlendMode mode)
{
    EDGE_ASSERT(mode == EDGE_ANIM_RELATIVE_BLEND_ADD_DELTA || mode == EDGE_ANIM_RELATIVE_COMPOSE_ADD ||
                mode == EDGE_ANIM_RELATIVE_COMPOSE_SUB);
    return mode == EDGE_ANIM_RELATIVE_BLEND_ADD_DELTA ? Relative::delta :
           mode == EDGE_ANIM_RELATIVE_COMPOSE_ADD ? Relative::add : Relative::subtract;
}

void edgeAnimBlendJointsLinear(EdgeAnimJointTransform *outputJoints, uint8_t *outputWeights,
    const EdgeAnimJointTransform *leftJoints, const uint8_t *leftWeights,
    const EdgeAnimJointTransform *rightJoints, const uint8_t *rightWeights, float alpha, unsigned int count)
{
    blend(OUT(outputJoints), outputWeights, IN(leftJoints), leftWeights, IN(rightJoints), rightWeights, alpha, count);
}

void edgeAnimBlendJointsRelative(EdgeAnimJointTransform *outputJoints, uint8_t *outputWeights,
    const EdgeAnimJointTransform *leftJoints, const uint8_t *leftWeights,
    const EdgeAnimJointTransform *rightJoints, const uint8_t *rightWeights, float alpha,
    EdgeAnimRelativeBlendMode blendMode, unsigned int count)
{
    blend_relative(OUT(outputJoints), outputWeights, IN(leftJoints), leftWeights, IN(rightJoints), rightWeights, alpha, relative(blendMode), count);
}

void edgeAnimBlendUserLinear(float *outputChannels, uint8_t *outputWeights,
    const float *leftChannels, const uint8_t *leftWeights,
    const float *rightChannels, const uint8_t *rightWeights, const uint8_t *channelFlags, float alpha, unsigned int count)
{
    blend_user(OUT(outputChannels), outputWeights, IN(leftChannels), leftWeights, IN(rightChannels), rightWeights,
               channelFlags, alpha, count);
}

void edgeAnimBlendUserRelative(float *outputChannels, uint8_t *outputWeights,
    const float *leftChannels, const uint8_t *leftWeights,
    const float *rightChannels, const uint8_t *rightWeights, const uint8_t *channelFlags, float alpha,
    EdgeAnimRelativeBlendMode blendMode, unsigned int count)
{
    blend_user_relative(OUT(outputChannels), outputWeights, IN(leftChannels), leftWeights, IN(rightChannels), rightWeights,
                        channelFlags, alpha, relative(blendMode), count);
}

void edgeAnimLocalJointsToWorldJoints(EdgeAnimJointTransform *outputJoints, const EdgeAnimJointTransform *inputJoints,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count)
{
    to_world(OUT(outputJoints), IN(inputJoints), IN(rootJoint), jointLinkage, count);
}

void edgeAnimWorldJointsToLocalJoints(EdgeAnimJointTransform *outputJoints, const EdgeAnimJointTransform *inputJoints,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count)
{
    to_local(OUT(outputJoints), IN(inputJoints), IN(rootJoint), jointLinkage, count);
}

void edgeAnimLocalJointsToWorldMatrices3x4(void *outputMatrices, const EdgeAnimJointTransform *inputJoints,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count)
{
    to_world_matrices(OUT(outputMatrices), IN(inputJoints), IN(rootJoint), jointLinkage, count, Matrix::rows3);
}

void edgeAnimWorldMatrices3x4ToLocalJoints(EdgeAnimJointTransform *outputJoints, const void *inputMatrices,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count)
{
    matrices_to_local(OUT(outputJoints), IN(inputMatrices), IN(rootJoint), jointLinkage, count, Matrix::rows3);
}

void edgeAnimJointsToMatrices3x4(void *outputMatrices, const EdgeAnimJointTransform *inputJoints, unsigned int count)
{
    to_matrices(OUT(outputMatrices), IN(inputJoints), count, Matrix::rows3);
}

void edgeAnimMatrices3x4ToJoints(EdgeAnimJointTransform *outputJoints, const void *inputMatrices, unsigned int count)
{
    from_matrices(OUT(outputJoints), IN(inputMatrices), count, Matrix::rows3);
}

void edgeAnimLocalJointsToWorldMatrices4x4(void *outputMatrices, const EdgeAnimJointTransform *inputJoints,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count)
{
    to_world_matrices(OUT(outputMatrices), IN(inputJoints), IN(rootJoint), jointLinkage, count, Matrix::columns4);
}

void edgeAnimWorldMatrices4x4ToLocalJoints(EdgeAnimJointTransform *outputJoints, const void *inputMatrices,
    const EdgeAnimJointTransform *rootJoint, const unsigned short *jointLinkage, unsigned int count)
{
    matrices_to_local(OUT(outputJoints), IN(inputMatrices), IN(rootJoint), jointLinkage, count, Matrix::columns4);
}

void edgeAnimJointsToMatrices4x4(void *outputMatrices, const EdgeAnimJointTransform *inputJoints, unsigned int count)
{
    to_matrices(OUT(outputMatrices), IN(inputJoints), count, Matrix::columns4);
}

void edgeAnimMatrices4x4ToJoints(EdgeAnimJointTransform *outputJoints, const void *inputMatrices, unsigned int count)
{
    from_matrices(OUT(outputJoints), IN(inputMatrices), count, Matrix::columns4);
}

void edgeAnimMultiplyMatrices3x4(void *outputMatrices, const void *leftMatrices, const void *rightMatrices, unsigned int count)
{
    multiply_rows3(OUT(outputMatrices), IN(leftMatrices), IN(rightMatrices), count);
}

void edgeAnimJointsToDualQuats(EdgeAnimDualQuatTransform *outputDQs, const EdgeAnimJointTransform *inputJoints, unsigned int count)
{
    to_dual_quats(OUT(outputDQs), IN(inputJoints), count);
}

void edgeAnimDualQuatsToJoints(EdgeAnimJointTransform *outputJoints, const EdgeAnimDualQuatTransform *inputDQs, unsigned int count)
{
    from_dual_quats(OUT(outputJoints), IN(inputDQs), count);
}

void edgeAnimMatrices3x4ToDualQuats(EdgeAnimDualQuatTransform *outputDQs, const void *inputMatrices, unsigned int count)
{
    from_matrices(OUT(outputDQs), IN(inputMatrices), count, Matrix::rows3);
    to_dual_quats(OUT(outputDQs), IN(outputDQs), count);
}

void _edgeAnimEvaluate(EdgeAnimJointTransform *outputJoints, float *outputUserChannels, const EdgeAnimAnimation *animHeader,
    const void *frameSetData, uint32_t intraFrameCount, uint32_t frameInteger, float frameFraction)
{
    evaluate(OUT(outputJoints), outputUserChannels, (const uint8_t *)animHeader, (const uint8_t *)frameSetData,
             intraFrameCount, frameInteger, frameFraction);
}

void _edgeAnimMirrorJoints(EdgeAnimJointTransform *joints, uint8_t *weights, const EdgeAnimMirrorPair *mirrorSpec, unsigned int count)
{
    mirror(OUT(joints), weights, (const MirrorPair *)mirrorSpec, count);
}
