// Evaluates an animation at the times of the job, with or without another one on top.
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <string.h>
#include <sys/spu_thread.h>

#include <edge/anim/edgeanim_spu.h>

#include "../source/job.h"

enum { TAG = 3, POSES = 3 };

static Job job;
static EdgeAnimSpuContext context;
// As bytes: the vector types in it have constructors, and position-independent SPU
// code (-fpic, the default here) cannot have global variables with a constructor.
static uint8_t pose_data[sizeof(Pose)] __attribute__((aligned(128)));
static uint8_t skeleton_data[4096] __attribute__((aligned(16)));
static uint8_t storage[3 * BUFFER + 16 * 1024] __attribute__((aligned(128)));

static void wait()
{
    mfc_write_tag_mask(1u << TAG);
    mfc_read_tag_status_all();
}

static bool run()
{
    const EdgeAnimSkeleton *const skeleton = reinterpret_cast<const EdgeAnimSkeleton *>(skeleton_data);
    if (job.skeleton_size > sizeof skeleton_data) return false;
    mfc_get(skeleton_data, job.skeleton, job.skeleton_size, TAG, 0, 0);
    wait();
    const uint32_t size = 3 * BUFFER + POSES * edgeAnimGetPoseSize(JOINTS, CHANNELS);
    if (skeleton->numJoints != JOINTS || skeleton->numUserChannels != CHANNELS || size > sizeof storage) return false;

    edgeAnimSpuInitialize(&context, 0, 0, storage, size, JOINTS, CHANNELS, BUFFER);
    Pose &out = *reinterpret_cast<Pose *>(pose_data);
    for (uint32_t i = 0; i < TIMES; ++i) {
        EdgeAnimBlendLeaf leaves[2];
        EdgeAnimBlendBranch branch(EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_RIGHT, EDGE_ANIM_BLEND_TREE_INDEX_LEAF | 0,
                                   EDGE_ANIM_BLEND_TREE_INDEX_LEAF | 1, 1.0f);
        for (EdgeAnimBlendLeaf &leaf : leaves) {
            leaf.animationHeaderEa = &leaf == leaves ? job.animation : job.delta;
            leaf.animationHeaderSize = uint16_t(&leaf == leaves ? job.header_size : job.delta_header_size);
            leaf.flags = 0;
            leaf.evalTime = job.times[i];
            leaf.userVal = 0;
        }
        const uint32_t start = spu_readch(SPU_RdDec);
        if (job.delta) edgeAnimProcessBlendTree(&context, EDGE_ANIM_BLEND_TREE_INDEX_BRANCH | 0, &branch, 1, leaves, 2, skeleton);
        else edgeAnimProcessBlendTree(&context, EDGE_ANIM_BLEND_TREE_INDEX_LEAF | 0, 0, 0, leaves, 1, skeleton);
        job.ticks += start - spu_readch(SPU_RdDec);

        EdgeAnimPoseInfo pose;
        edgeAnimPoseStackGetPose(&context, &pose, 0);
        memcpy(out.joints, pose.jointArray, JOINTS * sizeof out.joints[0]);
        memcpy(out.channels, pose.userChannelArray, CHANNELS * sizeof out.channels[0]);
        edgeAnimPoseStackPop(&context, 1);
        mfc_put(&out, job.poses + i * sizeof out, sizeof out, TAG, 0, 0);
        wait();
    }
    edgeAnimSpuFinalize(&context);
    return true;
}

int main(uint64_t job_ea, uint64_t, uint64_t, uint64_t)
{
    spu_writech(SPU_WrDec, 0xffffffff);
    mfc_get(&job, job_ea, sizeof job, TAG, 0, 0);
    wait();
    job.ticks = 0;
    job.failed = !run();
    mfc_put(&job, job_ea, sizeof job, TAG, 0, 0);
    wait();
    sys_spu_thread_exit(0);
    return 0;
}
