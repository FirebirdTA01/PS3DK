// One figure: work through the blend tree, then make world matrices of the pose.
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <string.h>
#include <sys/spu_thread.h>

#include <edge/anim/edgeanim_spu.h>

#include "../source/job.h"

enum { EVALUATION = 4096, TAG = 3 };

// As bytes: the vector types in it have constructors, and position-independent SPU
// code (-fpic, the default here) cannot have global variables with a constructor.
static uint8_t job_data[sizeof(Job)] __attribute__((aligned(128)));
static Job &job = *reinterpret_cast<Job *>(job_data);
static EdgeAnimSpuContext context;
static uint8_t skeleton_data[4096] __attribute__((aligned(16)));
static uint8_t storage[64 * 1024] __attribute__((aligned(128)));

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
    const uint32_t size = 3 * EVALUATION + job.poses * edgeAnimGetPoseSize(JOINTS, CHANNELS);
    if (skeleton->numJoints != JOINTS || skeleton->numUserChannels != CHANNELS || size > sizeof storage) return false;

    const uint32_t start = spu_readch(SPU_RdDec);
    edgeAnimSpuInitialize(&context, &job.context, 0, storage, size, JOINTS, CHANNELS, EVALUATION);
    edgeAnimProcessBlendTree(&context, uint16_t(job.root), job.branches, BRANCHES, job.leaves, LEAVES, skeleton, job.mirror,
                             job.mirror_pairs);
    const uint32_t middle = spu_readch(SPU_RdDec);
    EdgeAnimPoseInfo pose;
    edgeAnimPoseStackGetPose(&context, &pose, 0);
    edgeAnimLocalJointsToWorldMatrices3x4(job.world, pose.jointArray, &job.place, skeleton->jointLinkage, skeleton->numJointLinkages);
    job.ticks = start - middle;
    job.ticks_world = middle - spu_readch(SPU_RdDec);

    memcpy(job.joints, pose.jointArray, JOINTS * sizeof job.joints[0]);
    memcpy(job.channels, pose.userChannelArray, sizeof(float) * CHANNELS);
    memcpy(job.weights, pose.weightArray, JOINTS);
    memcpy(job.channel_weights, pose.userChannelWeightArray, CHANNELS);
    edgeAnimPoseStackPop(&context, 1);
    const bool ok = context.depth == 0;
    edgeAnimSpuFinalize(&context);
    return ok;
}

int main(uint64_t job_ea, uint64_t, uint64_t, uint64_t)
{
    spu_writech(SPU_WrDec, 0xffffffff);
    mfc_get(&job, job_ea, sizeof job, TAG, 0, 0);
    wait();
    job.failed = !run();
    mfc_put(&job, job_ea, sizeof job, TAG, 0, 0);
    wait();
    sys_spu_thread_exit(0);
    return 0;
}
