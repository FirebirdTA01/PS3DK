/* edge/anim/edgeanim_common.h - names, joints and pose sizes of skeletons, for
   both processors.  All these functions are inline.  */
#ifndef PS3DK_EDGEANIM_COMMON_H
#define PS3DK_EDGEANIM_COMMON_H

#include <stddef.h>
#include <edge/edge_assert.h>
#include <edge/anim/edgeanim_structs.h>

typedef unsigned int (*EdgeAnimNameHashFunc)(const char *name);

static inline unsigned int edgeAnimGetAnimTag(void) { return 0x45413036u; }    /* EA06 */
static inline unsigned int edgeAnimGetSkelTag(void) { return 0x45533036u; }    /* ES06 */

/* Both addresses are aligned to 16 bytes.  */
#ifdef _MSC_VER                                 /* for tools */
#include <string.h>
static inline void edgeAnimCopyQuadwords(void *dst, const void *src, size_t qwc) { memcpy(dst, src, 16 * qwc); }
static inline void edgeAnimZeroQuadwords(void *dst, size_t qwc) { memset(dst, 0, 16 * qwc); }
#else
static inline void edgeAnimCopyQuadwords(void *dst, const void *src, size_t qwc)
{
    typedef uint32_t quadword __attribute__((__vector_size__(16), __may_alias__));
    quadword *to = (quadword *)dst;
    const quadword *from = (const quadword *)src;

    EDGE_ASSERT(EDGE_IS_ALIGNED(dst, 16) && EDGE_IS_ALIGNED(src, 16));
    while (qwc-- > 0)
        *to++ = *from++;
}

static inline void edgeAnimZeroQuadwords(void *dst, size_t qwc)
{
    typedef uint32_t quadword __attribute__((__vector_size__(16), __may_alias__));
    const quadword zero = { 0, 0, 0, 0 };
    quadword *to = (quadword *)dst;

    EDGE_ASSERT(EDGE_IS_ALIGNED(dst, 16));
    while (qwc-- > 0)
        *to++ = zero;
}
#endif

/* The hash of joints, channels and custom data: CRC-32 without the last
   inversion.  */
static inline unsigned int edgeAnimGenerateNameHash(const char *name)
{
    unsigned int crc = 0xffffffffu;
    int bit;

    for (; name && *name; ++name) {
        crc ^= (unsigned char)*name;
        for (bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc;
}

/* A pose: joints (one more than the skeleton has, rounded up to four), user
   channels (the same), weights of the joints, weights of the channels, flags.  */
static inline uint32_t _edgeAnimSizePoseJoints(uint32_t numJoints) { return (numJoints + 4) / 4 * 4 * 48; }
static inline uint32_t _edgeAnimSizePoseChannels(uint32_t numUserChannels) { return (numUserChannels + 4) / 4 * 16; }
static inline uint32_t _edgeAnimSizePoseWeights(uint32_t count) { return (count + 3) / 4 * 4; }

static inline uint32_t edgeAnimGetPoseSize(uint32_t numJoints, uint32_t numUserChannels)
{
    const uint32_t weights = _edgeAnimSizePoseWeights(numJoints) + _edgeAnimSizePoseWeights(numUserChannels);
    return _edgeAnimSizePoseJoints(numJoints) + _edgeAnimSizePoseChannels(numUserChannels) + (weights + 15) / 16 * 16 + 16;
}

static inline void _edgeAnimCheckSkeleton(const EdgeAnimSkeleton *skeleton)
{
    EDGE_ASSERT(skeleton && EDGE_IS_ALIGNED(skeleton, 16));
    EDGE_ASSERT(skeleton->tag == edgeAnimGetSkelTag());
    (void)skeleton;
}

/* These return -1 if there is none.  */
static inline int edgeAnimSkeletonGetJointIndexByHash(const EdgeAnimSkeleton *skeleton, unsigned int jointHash)
{
    const uint32_t *hashes;
    int i;

    _edgeAnimCheckSkeleton(skeleton);
    hashes = EDGE_OFFSET_GET_POINTER(const uint32_t, skeleton->offsetJointNameHashArray);
    for (i = 0; i < skeleton->numJoints; ++i)
        if (hashes[i] == jointHash)
            return i;
    return -1;
}

static inline int edgeAnimSkeletonGetJointIndexByName(const EdgeAnimSkeleton *skeleton, const char *jointName)
{
    EDGE_ASSERT(jointName);
    return edgeAnimSkeletonGetJointIndexByHash(skeleton, edgeAnimGenerateNameHash(jointName));
}

/* The component that a channel stands for, 0 to 3.  */
static inline int edgeAnimSkeletonGetUserChannelComponent(const EdgeAnimSkeleton *skeleton, int index)
{
    const uint8_t *flags;

    _edgeAnimCheckSkeleton(skeleton);
    EDGE_ASSERT(index >= 0 && index < skeleton->numUserChannels);
    flags = EDGE_OFFSET_GET_POINTER(const uint8_t, skeleton->offsetUserChannelFlagsArray);
    return flags ? flags[index] >> EDGE_ANIM_USER_CHANNEL_FLAG_CPT_SHIFT & 3 : 0;
}

/* COMPONENT below 0: any.  */
static inline int _edgeAnimFindUserChannel(const EdgeAnimSkeleton *skeleton, unsigned int nodeHash,
    unsigned int nameHash, int component)
{
    const uint32_t *nodes, *names;
    int i;

    _edgeAnimCheckSkeleton(skeleton);
    nodes = EDGE_OFFSET_GET_POINTER(const uint32_t, skeleton->offsetUserChannelNodeNameHashArray);
    names = EDGE_OFFSET_GET_POINTER(const uint32_t, skeleton->offsetUserChannelNameHashArray);
    for (i = 0; i < skeleton->numUserChannels; ++i)
        if (nodes[i] == nodeHash && names[i] == nameHash &&
            (component < 0 || edgeAnimSkeletonGetUserChannelComponent(skeleton, i) == component))
            return i;
    return -1;
}

static inline int edgeAnimSkeletonGetUserChannelIndexByHash(const EdgeAnimSkeleton *skeleton,
    unsigned int userChannelNodeNameHash, unsigned int userChannelNameHash)
{
    return _edgeAnimFindUserChannel(skeleton, userChannelNodeNameHash, userChannelNameHash, -1);
}

static inline int edgeAnimSkeletonGetUserChannelIndexByName(const EdgeAnimSkeleton *skeleton,
    const char *userChannelNodeName, const char *userChannelName)
{
    EDGE_ASSERT(userChannelName);
    return _edgeAnimFindUserChannel(skeleton, edgeAnimGenerateNameHash(userChannelNodeName),
                                    edgeAnimGenerateNameHash(userChannelName), -1);
}

#ifdef __cplusplus
# define EDGE_ANIM_OR_(value) = value
#else
# define EDGE_ANIM_OR_(value)
#endif

static inline int edgeAnimSkeletonGetUserChannelIndexByHashAndComponent(const EdgeAnimSkeleton *skeleton,
    unsigned int userChannelNodeNameHash, unsigned int userChannelNameHash, uint8_t component EDGE_ANIM_OR_(0))
{
    return _edgeAnimFindUserChannel(skeleton, userChannelNodeNameHash, userChannelNameHash, component);
}

static inline int edgeAnimSkeletonGetUserChannelIndexByNameAndComponent(const EdgeAnimSkeleton *skeleton,
    const char *userChannelNodeName, const char *userChannelName, uint8_t component EDGE_ANIM_OR_(0))
{
    EDGE_ASSERT(userChannelName);
    return _edgeAnimFindUserChannel(skeleton, edgeAnimGenerateNameHash(userChannelNodeName),
                                    edgeAnimGenerateNameHash(userChannelName), component);
}

/* The pair of joint INDEX in jointLinkage.  ALIGN: the first one of its group,
   to start or stop a conversion there.  */
static inline uint16_t edgeAnimSkeletonGetJointLinkageIndex(const EdgeAnimSkeleton *skeleton, int index,
    bool align EDGE_ANIM_OR_(false))
{
    const uint16_t *map;
    unsigned int group;

    _edgeAnimCheckSkeleton(skeleton);
    EDGE_ASSERT(index >= 0 && index < skeleton->numJoints);
    map = EDGE_OFFSET_GET_POINTER(const uint16_t, skeleton->offsetJointLinkageMap);
    EDGE_ASSERT(map && map[index] < skeleton->numJointLinkages);
    group = align ? 1u << (skeleton->flags & EDGE_ANIM_FLAG_SKELETON_SIMD_SHIFT_MASK) : 1u;
    return (uint16_t)(map[index] / group * group);
}

/* -1: the joint has no parent.  */
static inline int edgeAnimSkeletonGetJointParent(const EdgeAnimSkeleton *skeleton, int index)
{
    const int parent = skeleton->jointLinkage[2 * edgeAnimSkeletonGetJointLinkageIndex(skeleton, index, false) + 1] & 0x7fff;
    return parent >= 0x4000 ? -1 : parent;
}

/* Is the scale of the parent not passed on to this joint?  */
static inline bool edgeAnimSkeletonGetScaleCompensationFlag(const EdgeAnimSkeleton *skeleton, int index)
{
    return (skeleton->jointLinkage[2 * edgeAnimSkeletonGetJointLinkageIndex(skeleton, index, false) + 1] & 0x8000) != 0;
}

/* Null if there is none.  */
static inline void *edgeAnimCustomDataChunk(const EdgeAnimCustomDataTable *pCustomDataTable, uint32_t chunkHash)
{
    const uint32_t *hashes, *entries;
    uint32_t i;

    EDGE_ASSERT(pCustomDataTable);
    hashes = EDGE_OFFSET_GET_POINTER(const uint32_t, pCustomDataTable->offsetHashArray);
    entries = EDGE_OFFSET_GET_POINTER(const uint32_t, pCustomDataTable->offsetEntries);
    for (i = 0; i < pCustomDataTable->numEntries; ++i)
        if (hashes[i] == chunkHash)
            return EDGE_OFFSET_GET_POINTER(void, entries[i]);
    return 0;
}

#endif
