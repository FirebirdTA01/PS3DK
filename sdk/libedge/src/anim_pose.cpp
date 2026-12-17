// The stack of poses, and blend trees.
#include <edge/anim/edgeanim_spu.h>
#include <spu_mfcio.h>
#include <string.h>

#include "anim_core.h"

using namespace ps3dk_anim;

namespace {

// A tag that someone else uses too only makes a wait longer.
enum { TAG_POSE = 22, TAG_LOAD = 23, TAG_USER = 26 };       // the last two: one for each buffer

void transfer(void *ls, uint32_t ea, uint32_t size, uint32_t tag, uint32_t command)
{
    for (uint8_t *p = (uint8_t *)ls; size > 0;) {
        const uint32_t part = size < 16384 ? size : 16384;
        spu_mfcdma32(p, ea, part, tag, command);
        p += part;
        ea += part;
        size -= part;
    }
}

void wait(uint32_t tags)
{
    mfc_write_tag_mask(tags);
    mfc_read_tag_status_all();
}

void move_pose(void *ls, uint32_t ea, uint32_t size, uint32_t command)
{
    transfer(ls, ea, size, TAG_POSE, command);
    wait(1 << TAG_POSE);
}

// Pose number N from the bottom is at place N % numLsPoses, if it is one of the
// top numLsPoses; else in main memory.
uint8_t *place_of(const EdgeAnimSpuContext *ctx, uint32_t number)
{
    return ctx->lsPosesBase + number % ctx->numLsPoses * ctx->sizePose;
}

uint32_t weights_size(const EdgeAnimSpuContext *ctx)
{
    return EDGE_ALIGN(ctx->sizePoseJointWeights + ctx->sizePoseUserChannelWeights, 16);
}

} // namespace

void edgeAnimSpuInitialize(EdgeAnimSpuContext *ctx, const EdgeAnimPpuContext *ppuContext, uint32_t spuId,
    void *lsStorage, uint32_t sizeLsStorage, uint32_t numJoints, uint32_t numUserChannels,
    uint32_t maxSizeEvalBuffer, uint32_t maxSizeUserBuffer)
{
    EDGE_BOOKMARK(EDGE_BOOKMARK_ANIM_INITIALIZE);
    EDGE_ASSERT(spuId < EDGE_ANIM_MAX_SPUS);
    EDGE_ASSERT(EDGE_IS_ALIGNED(lsStorage, 16));
    memset(ctx, 0, sizeof *ctx);
    ctx->spuId = spuId;
    ctx->sizeEvalScratch = EDGE_ALIGN(maxSizeEvalBuffer, 16);
    ctx->sizeUserScratch = EDGE_ALIGN(maxSizeUserBuffer, 16);
    uint8_t *p = (uint8_t *)lsStorage;
    for (int i = 0; i < 3; ++i, p += ctx->sizeEvalScratch + ctx->sizeUserScratch) ctx->evalScratch[i] = p;

    ctx->sizePoseJoints = _edgeAnimSizePoseJoints(numJoints);
    ctx->sizePoseUserChannels = _edgeAnimSizePoseChannels(numUserChannels);
    ctx->sizePoseJointWeights = _edgeAnimSizePoseWeights(numJoints);
    ctx->sizePoseUserChannelWeights = _edgeAnimSizePoseWeights(numUserChannels);
    ctx->sizePoseFlags = 16;
    ctx->sizePose = edgeAnimGetPoseSize(numJoints, numUserChannels);

    ctx->lsPosesBase = p;
    const uint32_t used = p - (uint8_t *)lsStorage;
    ctx->numLsPoses = sizeLsStorage > used ? (sizeLsStorage - used) / ctx->sizePose : 0;
    EDGE_ASSERT_MSG(ctx->numLsPoses >= 3, ("edgeAnimSpuInitialize: %u bytes are needed, %u are there\n",
                                           (unsigned)(used + 3 * ctx->sizePose), (unsigned)sizeLsStorage));
    if (ppuContext) {
        ctx->externalPosesBase = ppuContext->poseCacheArray[spuId].eaPoseCache;
        ctx->numExternalPoses = ppuContext->poseCacheArray[spuId].sizePoseCache / ctx->sizePose;
    }
}

void edgeAnimSpuFinalize(EdgeAnimSpuContext *)
{
    edgeAnimWaitForCallbackDmas();
}

void edgeAnimWaitForCallbackDmas(void)
{
    wait(7 << TAG_USER);
}

void edgeAnimPoseStackPush(EdgeAnimSpuContext *ctx, unsigned int count)
{
    for (; count > 0; --count, ++ctx->depth) {
        ctx->indexMruInLs = ctx->depth % ctx->numLsPoses;
        if (ctx->depth < ctx->numLsPoses) continue;
        const uint32_t lowest = ctx->depth - ctx->numLsPoses;
        EDGE_ASSERT_MSG(lowest < ctx->numExternalPoses, ("edgeAnimPoseStackPush: no room for pose %u\n", (unsigned)ctx->depth));
        move_pose(place_of(ctx, lowest), ctx->externalPosesBase + lowest * ctx->sizePose, ctx->sizePose, MFC_PUT_CMD);
    }
}

void edgeAnimPoseStackPop(EdgeAnimSpuContext *ctx, unsigned int count)
{
    EDGE_ASSERT(count <= ctx->depth);
    for (; count > 0; --count) {
        --ctx->depth;
        if (ctx->depth < ctx->numLsPoses) continue;
        const uint32_t lowest = ctx->depth - ctx->numLsPoses;
        move_pose(place_of(ctx, lowest), ctx->externalPosesBase + lowest * ctx->sizePose, ctx->sizePose, MFC_GET_CMD);
    }
    ctx->indexMruInLs = ctx->depth ? (ctx->depth - 1) % ctx->numLsPoses : 0;
}

void edgeAnimPoseStackEmpty(EdgeAnimSpuContext *ctx)
{
    ctx->depth = 0;
    ctx->indexMruInLs = 0;
}

unsigned int edgeAnimPoseStackGetPose(EdgeAnimSpuContext *ctx, EdgeAnimPoseInfo *pose, unsigned int depth)
{
    EDGE_ASSERT(depth < ctx->depth && depth < ctx->numLsPoses);
    uint8_t *p = place_of(ctx, ctx->depth - 1 - depth);
    const unsigned int place = (p - ctx->lsPosesBase) / ctx->sizePose;
    pose->jointArray = (EdgeAnimJointTransform *)p;
    pose->userChannelArray = (float *)(p += ctx->sizePoseJoints);
    pose->weightArray = p += ctx->sizePoseUserChannels;
    pose->userChannelWeightArray = p + ctx->sizePoseJointWeights;
    pose->flags = (uint32_t *)(p + weights_size(ctx));
    return place;
}

namespace {

// The weights of a pose without any: all 1.
void fill_weights(const EdgeAnimSpuContext *ctx, const EdgeAnimPoseInfo &pose, uint32_t valid)
{
    if (!(valid & EDGE_ANIM_POSE_FLAG_JOINT_WEIGHTS_VALID)) memset(pose.weightArray, 255, ctx->sizePoseJointWeights);
    if (!(valid & EDGE_ANIM_POSE_FLAG_USER_CHAN_WEIGHTS_VALID)) memset(pose.userChannelWeightArray, 255, ctx->sizePoseUserChannelWeights);
    *pose.flags |= EDGE_ANIM_POSE_FLAG_WEIGHT_ARRAY_VALID;
}

// What a command has loaded, from the second stage on.
struct Loaded {
    const EdgeAnimAnimation *anim;
    const uint8_t *weights, *frame_set;
    uint32_t intra, frame;
    float fraction;
};

// The header is there: find the time, and load the frame set and the weights.
void load_frames(const EdgeAnimSpuContext *ctx, const EdgeAnimBlendLeaf *leaf, const EdgeAnimSkeleton *skeleton,
                 Loaded &l, uint32_t buffer)
{
    wait(1 << (TAG_LOAD + buffer));
    const EdgeAnimAnimation *const anim = l.anim = (const EdgeAnimAnimation *)ctx->evalScratch[buffer];
    EDGE_ASSERT_MSG(anim->tag == edgeAnimGetAnimTag(), ("libedgeanim: no animation at 0x%08x\n", (unsigned)leaf->animationHeaderEa));
    EDGE_ASSERT(anim->numJoints == skeleton->numJoints && anim->numUserChannels == skeleton->numUserChannels);
    EDGE_ASSERT(anim->numFrameSets >= 2);
    (void)skeleton;

    const float last = anim->numFrames - 1;
    float time = leaf->evalTime > 0 ? leaf->evalTime : 0;
    time = (time < anim->duration ? time : anim->duration) * anim->sampleFrequency;
    if (!(time < last)) time = last;
    const uint32_t frame = (uint32_t)time;
    l.fraction = time - (float)frame;

    const EdgeAnimFrameSetInfo *info = EDGE_OFFSET_GET_POINTER(const EdgeAnimFrameSetInfo, anim->offsetFrameSetInfoArray);
    const uint32_t *entry = EDGE_OFFSET_GET_POINTER(const uint32_t, anim->offsetFrameSetDmaArray);     // size, offset
    for (uint32_t left = anim->numFrameSets - 2; left > 0 && frame >= info[1].baseFrame; --left) ++info, entry += 2;
    l.intra = info->numIntraFrames;
    l.frame = frame - info->baseFrame;

    uint8_t *p = ctx->evalScratch[buffer] + EDGE_ALIGN(leaf->animationHeaderSize, 16);
    l.weights = nullptr;
    if (anim->sizeJointsWeightArray) {
        l.weights = p;
        EDGE_ASSERT(anim->sizeJointsWeightArray == weights_size(ctx));
        transfer(p, leaf->animationHeaderEa + anim->offsetJointsWeightArray, weights_size(ctx), TAG_LOAD + buffer, MFC_GET_CMD);
        p += weights_size(ctx);
    }
    l.frame_set = p;
    EDGE_ASSERT_MSG(p + entry[0] <= ctx->evalScratch[buffer] + ctx->sizeEvalScratch,
                    ("libedgeanim: the evaluation buffer needs %u bytes\n", (unsigned)anim->evalBufferSizeRequired));
    transfer(p, leaf->animationHeaderEa + entry[1], entry[0], TAG_LOAD + buffer, MFC_GET_CMD);
}

void evaluate_leaf(EdgeAnimSpuContext *ctx, const EdgeAnimSkeleton *skeleton, const Loaded &l, uint32_t buffer)
{
    EdgeAnimPoseInfo pose;
    edgeAnimPoseStackGetPose(ctx, &pose, 0);
    edgeAnimCopyQuadwords(pose.jointArray, EDGE_OFFSET_GET_POINTER(const void, skeleton->offsetBasePose), 3 * skeleton->numJoints);
    edgeAnimZeroQuadwords(pose.userChannelArray, ctx->sizePoseUserChannels / 16);
    wait(1 << (TAG_LOAD + buffer));
    evaluate((vf *)pose.jointArray, pose.userChannelArray, (const uint8_t *)l.anim, l.frame_set, l.intra, l.frame, l.fraction);
    *pose.flags = 0;
    if (l.weights) edgeAnimCopyQuadwords(pose.weightArray, l.weights, weights_size(ctx) / 16);
    fill_weights(ctx, pose, l.weights ? EDGE_ANIM_POSE_FLAG_WEIGHT_ARRAY_VALID : 0);
}

void copy_pose(EdgeAnimSpuContext *ctx, const EdgeAnimBlendLeaf *leaf)
{
    EdgeAnimPoseInfo pose;
    edgeAnimPoseStackGetPose(ctx, &pose, 0);
    if (leaf->flags & EDGE_ANIM_FLAG_POSE_FROM_MAIN) move_pose(pose.jointArray, leaf->poseAddr, ctx->sizePose, MFC_GET_CMD);
    else edgeAnimCopyQuadwords(pose.jointArray, (const void *)leaf->poseAddr, ctx->sizePose / 16);
    fill_weights(ctx, pose, *pose.flags);
}

} // namespace

void edgeAnimBlendPose(EdgeAnimSpuContext *ctx, unsigned int poseDestDepth, unsigned int poseLeftDepth,
    unsigned int poseRightDepth, EdgeAnimBlendOp blendOp, float alpha, const EdgeAnimSkeleton *skeleton)
{
    // Operations in pairs, the second one with the sides exchanged.
    const bool exchange = blendOp == EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_LEFT || blendOp == EDGE_ANIM_BLENDOP_COMPOSE_ADD_LEFT ||
                          blendOp == EDGE_ANIM_BLENDOP_COMPOSE_SUB_LEFT_FROM_RIGHT;
    EDGE_ASSERT((unsigned)blendOp <= EDGE_ANIM_BLENDOP_COMPOSE_SUB_LEFT_FROM_RIGHT);
    EdgeAnimPoseInfo to, a, b;
    edgeAnimPoseStackGetPose(ctx, &to, poseDestDepth);
    edgeAnimPoseStackGetPose(ctx, &a, exchange ? poseRightDepth : poseLeftDepth);
    edgeAnimPoseStackGetPose(ctx, &b, exchange ? poseLeftDepth : poseRightDepth);
    const uint32_t joints = skeleton->numJoints, channels = skeleton->numUserChannels;
    const uint32_t state = (*a.flags | *b.flags) & EDGE_ANIM_POSE_FLAG_USER_STATE;
    const uint8_t *const flags = EDGE_OFFSET_GET_POINTER(const uint8_t, skeleton->offsetUserChannelFlagsArray);
    if (blendOp == EDGE_ANIM_BLENDOP_BLEND_LINEAR) {
        EDGE_BOOKMARK(EDGE_BOOKMARK_ANIM_BLEND_JOINTS_SLERP);
        blend((vf *)to.jointArray, to.weightArray, (const vf *)a.jointArray, a.weightArray,
              (const vf *)b.jointArray, b.weightArray, alpha, joints);
        blend_user((vf *)to.userChannelArray, to.userChannelWeightArray, (const vf *)a.userChannelArray, a.userChannelWeightArray,
                   (const vf *)b.userChannelArray, b.userChannelWeightArray, flags, alpha, channels);
    } else {
        EDGE_BOOKMARK(EDGE_BOOKMARK_ANIM_BLEND_JOINTS_ADDITIVE);
        const Relative mode = blendOp <= EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_LEFT ? Relative::delta :
                              blendOp <= EDGE_ANIM_BLENDOP_COMPOSE_ADD_LEFT ? Relative::add : Relative::subtract;
        blend_relative((vf *)to.jointArray, to.weightArray, (const vf *)a.jointArray, a.weightArray,
                       (const vf *)b.jointArray, b.weightArray, alpha, mode, joints);
        blend_user_relative((vf *)to.userChannelArray, to.userChannelWeightArray, (const vf *)a.userChannelArray, a.userChannelWeightArray,
                            (const vf *)b.userChannelArray, b.userChannelWeightArray, flags, alpha, mode, channels);
    }
    *to.flags = EDGE_ANIM_POSE_FLAG_WEIGHT_ARRAY_VALID | state;
}

// Command I is in stage -2 while I - 2 is worked on, and in stage -1 one later:
// its transfers run during the work on the two before it.  It has buffer I % 3.
void edgeAnimProcessCommandList(EdgeAnimSpuContext *ctx, const EdgeAnimCommand *commandList, const EdgeAnimSkeleton *skeleton,
    const EdgeAnimMirrorPair *mirrorPairs, uint32_t numMirrorPairs, const EdgeAnimBranchCallback branchCallback,
    const EdgeAnimLeafCallback leafCallback, const EdgeAnimUserCallback userCallback)
{
    EDGE_BOOKMARK(EDGE_BOOKMARK_ANIM_PROCESS_COMMAND_LIST);
    EDGE_ASSERT(skeleton->tag == edgeAnimGetSkelTag());
    EDGE_ASSERT(edgeAnimGetPoseSize(skeleton->numJoints, skeleton->numUserChannels) == ctx->sizePose);
    Loaded loaded[3];
    int count = 0;
    while (commandList[count].command != EDGE_ANIM_CMD_END_LIST) ++count;

    for (int now = -2; now < count; ++now) {
        for (int stage = -2; stage <= 0; ++stage) {
            const int i = now - stage;
            if (i < 0 || i >= count) continue;
            const EdgeAnimCommand *const c = commandList + i;
            const uint32_t buffer = i % 3, tag = TAG_USER + buffer;
            void *const scratch = ctx->sizeUserScratch ? ctx->evalScratch[buffer] + ctx->sizeEvalScratch : nullptr;
            const EdgeAnimAnimation *anim = nullptr;
            switch (c->command) {
            case EDGE_ANIM_CMD_EVAL:
            case EDGE_ANIM_CMD_PUSH_AND_EVAL:
                if (stage == -2) {
                    EDGE_ASSERT(c->leaf->animationHeaderSize <= ctx->sizeEvalScratch);
                    transfer(ctx->evalScratch[buffer], c->leaf->animationHeaderEa, EDGE_ALIGN(c->leaf->animationHeaderSize, 16),
                             TAG_LOAD + buffer, MFC_GET_CMD);
                } else if (stage == -1) {
                    load_frames(ctx, c->leaf, skeleton, loaded[buffer], buffer);
                } else {
                    if (c->command == EDGE_ANIM_CMD_PUSH_AND_EVAL) edgeAnimPoseStackPush(ctx, 1);
                    EDGE_BOOKMARK(EDGE_BOOKMARK_ANIM_EVALUATE);
                    evaluate_leaf(ctx, skeleton, loaded[buffer], buffer);
                    anim = loaded[buffer].anim;
                }
                if (leafCallback) leafCallback(ctx, c->leaf, anim, skeleton, stage, tag, scratch);
                break;
            case EDGE_ANIM_CMD_PUSH_POSE:
                if (stage == 0) {
                    edgeAnimPoseStackPush(ctx, 1);
                    copy_pose(ctx, c->leaf);
                }
                if (leafCallback) leafCallback(ctx, c->leaf, nullptr, skeleton, stage, tag, scratch);
                break;
            case EDGE_ANIM_CMD_BLEND_AND_POP:
                if (stage == 0) {
                    edgeAnimBlendPose(ctx, 1, 1, 0, (EdgeAnimBlendOp)c->branch->operation, c->branch->alpha, skeleton);
                    edgeAnimPoseStackPop(ctx, 1);
                }
                if (branchCallback) branchCallback(ctx, c->branch, skeleton, stage, tag, scratch);
                break;
            case EDGE_ANIM_CMD_MIRROR:
                if (stage == 0) {
                    EDGE_BOOKMARK(EDGE_BOOKMARK_ANIM_MIRROR_JOINTS);
                    EdgeAnimPoseInfo pose;
                    edgeAnimPoseStackGetPose(ctx, &pose, 0);
                    mirror((vf *)pose.jointArray, pose.weightArray, (const MirrorPair *)mirrorPairs, numMirrorPairs);
                }
                break;
            default:
                EDGE_ASSERT_MSG(userCallback, ("libedgeanim: command %u and no function for it\n", (unsigned)c->command));
                if (userCallback) userCallback(ctx, c, skeleton, stage, tag, scratch);
            }
        }
    }
}

namespace {

struct Tree {
    const EdgeAnimBlendBranch *branches;
    const EdgeAnimBlendLeaf *leaves;
    uint32_t num_branches, num_leaves;

    // Null for a leaf.
    const EdgeAnimBlendBranch *branch(uint32_t index) const
    {
        const uint32_t kind = index & (EDGE_ANIM_BLEND_TREE_INDEX_LEAF | EDGE_ANIM_BLEND_TREE_INDEX_BRANCH);
        EDGE_ASSERT(kind == EDGE_ANIM_BLEND_TREE_INDEX_LEAF || kind == EDGE_ANIM_BLEND_TREE_INDEX_BRANCH);
        if (kind == EDGE_ANIM_BLEND_TREE_INDEX_LEAF) return nullptr;
        EDGE_ASSERT((index & 0x3fff) < num_branches);
        return branches + (index & 0x3fff);
    }
    // At most: with a mirror command for each.
    uint32_t count(uint32_t index) const
    {
        const EdgeAnimBlendBranch *const b = branch(index);
        return b ? 2 + count(b->left) + count(b->right) : 2;
    }
    EdgeAnimCommand *write(EdgeAnimCommand *c, uint32_t index) const
    {
        uint32_t flags;
        if (const EdgeAnimBlendBranch *const b = branch(index)) {
            c = write(write(c, b->left), b->right);
            c->command = EDGE_ANIM_CMD_BLEND_AND_POP;
            c->branch = b;
            flags = b->flags;
        } else {
            EDGE_ASSERT((index & 0x3fff) < num_leaves);
            const EdgeAnimBlendLeaf *const l = leaves + (index & 0x3fff);
            flags = l->flags;
            c->command = flags & (EDGE_ANIM_FLAG_POSE_FROM_MAIN | EDGE_ANIM_FLAG_POSE_FROM_LOCAL) ? EDGE_ANIM_CMD_PUSH_POSE
                                                                                                  : EDGE_ANIM_CMD_PUSH_AND_EVAL;
            c->leaf = l;
        }
        ++c;
        if (flags & EDGE_ANIM_FLAG_MIRROR) (c++)->command = EDGE_ANIM_CMD_MIRROR;
        return c;
    }
};

} // namespace

void edgeAnimProcessBlendTree(EdgeAnimSpuContext *ctx, const uint16_t rootIndex, const EdgeAnimBlendBranch *blendBranches,
    unsigned int numBranches, const EdgeAnimBlendLeaf *blendLeaves, unsigned int numLeaves, const EdgeAnimSkeleton *skeleton,
    const EdgeAnimMirrorPair *mirrorPairs, uint32_t numMirrorPairs, const EdgeAnimBranchCallback branchCallback,
    const EdgeAnimLeafCallback leafCallback)
{
    EDGE_BOOKMARK(EDGE_BOOKMARK_ANIM_PROCESS_BLEND_TREE);
    const Tree tree = { blendBranches, blendLeaves, numBranches, numLeaves };
    EdgeAnimCommand *const list = (EdgeAnimCommand *)__builtin_alloca((tree.count(rootIndex) + 1) * sizeof(EdgeAnimCommand));
    tree.write(list, rootIndex)->command = EDGE_ANIM_CMD_END_LIST;
    edgeAnimProcessCommandList(ctx, list, skeleton, mirrorPairs, numMirrorPairs, branchCallback, leafCallback, nullptr);
}
