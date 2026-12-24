/* edge/anim/edgeanim_structs.h - data of libedgeanim.  The same layout on both
   processors and on a host; addresses in main memory have 32 bits.

   A skeleton or an animation is one block of memory, aligned to 16 bytes, that
   can be loaded anywhere: each field named offset... counts from its own address
   (EDGE_OFFSET_GET_POINTER), 0 if there is nothing.  docs/edge-animation.md
   describes the format.  */
#ifndef PS3DK_EDGEANIM_STRUCTS_H
#define PS3DK_EDGEANIM_STRUCTS_H

#include <edge/edge_stdint.h>
#include <edge/edge_stdbool.h>
#include <edge/edge_assert.h>
#include <edge/anim/edgeanim_macros.h>

#define EDGE_ANIM_MAX_SPUS          6
#define EDGE_ANIM_EVAL_BUFFER_SIZE  (8 * 1024)

/* EdgeAnimPoseInfo.flags.  */
#define EDGE_ANIM_POSE_FLAG_JOINT_WEIGHTS_VALID      0x01U
#define EDGE_ANIM_POSE_FLAG_USER_CHAN_WEIGHTS_VALID  0x02U
#define EDGE_ANIM_POSE_FLAG_WEIGHT_ARRAY_VALID       0x03U
#define EDGE_ANIM_POSE_FLAG_USER_STATE               0x04U   /* of the program */

/* Goes with every index in a blend tree.  */
#define EDGE_ANIM_BLEND_TREE_INDEX_LEAF    0x8000U
#define EDGE_ANIM_BLEND_TREE_INDEX_BRANCH  0x4000U

/* User channels.  CLAMP01: 0 to 1 after a blend.  MINMAX: the sum is the
   larger one, the difference the smaller one.  CPT: the component's number.  */
#define EDGE_ANIM_USER_CHANNEL_FLAG_CLAMP01    0x01U
#define EDGE_ANIM_USER_CHANNEL_FLAG_MINMAX     0x02U
#define EDGE_ANIM_USER_CHANNEL_FLAG_DEFAULT0   0x04U
#define EDGE_ANIM_USER_CHANNEL_FLAG_CPT_BIT1   0x08U
#define EDGE_ANIM_USER_CHANNEL_FLAG_CPT_BIT0   0x10U
#define EDGE_ANIM_USER_CHANNEL_FLAG_CPT_SHIFT  0x03U

/* EdgeAnimAnimation.flags: which channels are packed to single bits; RAW_R:
   rotations are four floats, not 48 bits.  */
#define EDGE_ANIM_FLAG_BIT_PACKED_R  0x01U
#define EDGE_ANIM_FLAG_BIT_PACKED_T  0x02U
#define EDGE_ANIM_FLAG_BIT_PACKED_S  0x04U
#define EDGE_ANIM_FLAG_BIT_PACKED_U  0x08U
#define EDGE_ANIM_FLAG_RAW_R         0x10U

/* Flags of leaves and branches.  */
#define EDGE_ANIM_FLAG_MIRROR           0x01U
#define EDGE_ANIM_FLAG_POSE_FROM_MAIN   0x02U
#define EDGE_ANIM_FLAG_POSE_FROM_LOCAL  0x04U

/* Mirroring at x = 0, for joints with the y axis along the bone: one without a
   partner; a pair below a joint without partner; a pair below a pair.  */
#define EDGE_ANIM_MIRROR_SPEC_NON_PAIRED  0x881122b3U
#define EDGE_ANIM_MIRROR_SPEC_LINK        0xb8219203U
#define EDGE_ANIM_MIRROR_SPEC_PAIRED      0x08192233U

/* Filled by edgeAnimPpuInitialize.  */
typedef struct EDGE_ALIGNED(16) EdgeAnimPpuContext {
    struct ExternalPoseCache {
        uint32_t sizePoseCache;
        uint32_t eaPoseCache;
    } poseCacheArray[EDGE_ANIM_MAX_SPUS];
} EdgeAnimPpuContext;

/* Filled by edgeAnimSpuInitialize; userData is of the program.  */
typedef struct EDGE_ALIGNED_PS3(16) EdgeAnimSpuContext {
    uint32_t  spuId;
#ifdef __SPU__
    uint8_t  *evalScratch[3];           /* each with the user buffer behind it */
#else
    uint32_t  evalScratch[3];
#endif
    uint32_t  sizeEvalScratch;
    uint32_t  sizeUserScratch;
#ifdef __SPU__
    uint8_t  *lsPosesBase;
#else
    uint32_t  lsPosesBase;
#endif
    uint32_t  numLsPoses;
    uint32_t  externalPosesBase;
    uint32_t  numExternalPoses;
    uint32_t  sizePose;                 /* the sum of the next five */
    uint32_t  sizePoseJoints;
    uint32_t  sizePoseUserChannels;
    uint32_t  sizePoseJointWeights;
    uint32_t  sizePoseUserChannelWeights;
    uint32_t  sizePoseFlags;
    uint32_t  depth;                    /* poses on the stack */
    uint32_t  indexMruInLs;             /* the place of the top one */
    uint32_t  userData;
    uint8_t   pad[4];
} EdgeAnimSpuContext;

enum EdgeAnimSkeletonEncodingFlags {
    EDGE_ANIM_FLAG_SKELETON_SIMD_SHIFT_MASK = 0x0f      /* 2: linkages in groups of 1 << 2 */
};

typedef struct EDGE_ALIGNED_PS3(16) EdgeAnimSkeleton {
    uint32_t tag;                       /* edgeAnimGetSkelTag() */
    uint32_t sizeTotal;
    uint32_t sizeCustomData;
    uint32_t sizeNameHashes;
    uint16_t numJoints;
    uint16_t numUserChannels;
    uint16_t flags;
    uint16_t locomotionJointIndex;
    uint32_t offsetBasePose;            /* EdgeAnimJointTransform[numJoints] */
    uint32_t offsetJointLinkageMap;     /* uint16_t[numJoints]: the joint's place in jointLinkage */
    uint32_t offsetJointNameHashArray;
    uint32_t offsetUserChannelNameHashArray;
    uint32_t offsetUserChannelNodeNameHashArray;
    uint32_t offsetUserChannelFlagsArray;   /* uint8_t[numUserChannels] */
    uint32_t offsetCustomData;          /* EdgeAnimCustomDataTable */
    uint32_t pad1;
    uint32_t pad2;
    uint32_t numJointLinkages;          /* pairs; a multiple of four */
    uint16_t jointLinkage[0];           /* joint, parent; parents first, see the guide */
} EdgeAnimSkeleton;

typedef struct EDGE_ALIGNED_PS3(16) EdgeAnimAnimation {
    uint32_t tag;                       /* edgeAnimGetAnimTag() */
    float    duration;                  /* seconds */
    float    sampleFrequency;           /* frames per second */
    uint16_t sizeHeader;                /* for EdgeAnimBlendLeaf.animationHeaderSize */
    uint16_t numJoints;
    uint16_t numFrames;
    uint16_t numFrameSets;              /* the last one holds only the last frame */
    uint16_t evalBufferSizeRequired;
    uint16_t numConstRChannels;
    uint16_t numConstTChannels;
    uint16_t numConstSChannels;
    uint16_t numConstUserChannels;
    uint16_t numAnimRChannels;
    uint16_t numAnimTChannels;
    uint16_t numAnimSChannels;
    uint16_t numAnimUserChannels;
    uint16_t numUserChannels;
    uint32_t sizeJointsWeightArray;     /* 0: all weights are 1 */
    uint32_t flags;
    uint32_t pad0;
    uint32_t offsetJointsWeightArray;   /* counts from the start of the animation */
    uint32_t offsetFrameSetDmaArray;    /* size and offset from the start of the animation */
    uint32_t offsetFrameSetInfoArray;   /* EdgeAnimFrameSetInfo[numFrameSets] */
    uint32_t offsetConstRData;
    uint32_t offsetConstTData;
    uint32_t offsetConstSData;
    uint32_t offsetConstUserData;
    uint32_t offsetPackingSpecs;
    uint32_t offsetCustomData;
    uint32_t sizeCustomData;
    uint32_t offsetLocomotionDelta;     /* EdgeAnimJointTransform */
    uint16_t channelTables[0];
} EdgeAnimAnimation;

typedef struct EDGE_ALIGNED(16) EdgeAnimCustomDataTable {
    uint32_t numEntries;
    uint32_t offsetHashArray;
    uint32_t offsetEntrySizes;
    uint32_t offsetEntries;             /* offsets, each from its own address */
} EdgeAnimCustomDataTable;

typedef struct EDGE_ALIGNED(4) EdgeAnimFrameSetInfo {
    uint16_t baseFrame;
    uint16_t numIntraFrames;
} EdgeAnimFrameSetInfo;

/* Two joints that trade places, or the same one twice.  */
typedef struct EdgeAnimMirrorPair {
#ifdef __cplusplus
    EdgeAnimMirrorPair() {}
    EdgeAnimMirrorPair(uint16_t joint0, uint16_t joint1, uint32_t specification)
        : idx0(joint0), idx1(joint1), spec(specification) {}
#endif
    uint16_t idx0;
    uint16_t idx1;
    uint32_t spec;
} EdgeAnimMirrorPair;

typedef enum EdgeAnimMirrorSpecComponent {
    EDGE_ANIM_MIRROR_SPEC_SOURCE_X     = 0,
    EDGE_ANIM_MIRROR_SPEC_SOURCE_Y     = 1,
    EDGE_ANIM_MIRROR_SPEC_SOURCE_Z     = 2,
    EDGE_ANIM_MIRROR_SPEC_SOURCE_W     = 3,
    EDGE_ANIM_MIRROR_SPEC_SOURCE_NEG_X = 8,
    EDGE_ANIM_MIRROR_SPEC_SOURCE_NEG_Y = 9,
    EDGE_ANIM_MIRROR_SPEC_SOURCE_NEG_Z = 10,
    EDGE_ANIM_MIRROR_SPEC_SOURCE_NEG_W = 11
} EdgeAnimMirrorSpecComponent;

/* Which component each one comes from.  */
static inline uint32_t edgeAnimCreateMirrorPairSpec(
    EdgeAnimMirrorSpecComponent targetRotX, EdgeAnimMirrorSpecComponent targetRotY,
    EdgeAnimMirrorSpecComponent targetRotZ, EdgeAnimMirrorSpecComponent targetRotW,
    EdgeAnimMirrorSpecComponent targetTransX, EdgeAnimMirrorSpecComponent targetTransY,
    EdgeAnimMirrorSpecComponent targetTransZ)
{
    return (uint32_t)targetRotX << 28 | (uint32_t)targetTransX << 24 |
           (uint32_t)targetRotY << 20 | (uint32_t)targetTransY << 16 |
           (uint32_t)targetRotZ << 12 | (uint32_t)targetTransZ << 8 |
           (uint32_t)targetRotW << 4 | 3u;
}

/* The guide has a table of these.  */
typedef enum EdgeAnimBlendOp {
    EDGE_ANIM_BLENDOP_BLEND_LINEAR,
    EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_RIGHT,
    EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_LEFT,
    EDGE_ANIM_BLENDOP_COMPOSE_ADD_RIGHT,
    EDGE_ANIM_BLENDOP_COMPOSE_ADD_LEFT,
    EDGE_ANIM_BLENDOP_COMPOSE_SUB_RIGHT_FROM_LEFT,
    EDGE_ANIM_BLENDOP_COMPOSE_SUB_LEFT_FROM_RIGHT
} EdgeAnimBlendOp;

typedef struct EDGE_ALIGNED(4) EdgeAnimBlendBranch {
#ifdef __cplusplus
    EdgeAnimBlendBranch() {}
    EdgeAnimBlendBranch(EdgeAnimBlendOp blendOp, int16_t leftIndex, int16_t rightIndex,
                        float blendFactor, uint16_t flagBits = 0, uintptr_t user = 0)
        : operation((uint16_t)blendOp), left((uint16_t)leftIndex), right((uint16_t)rightIndex),
          flags(flagBits), alpha(blendFactor), userVal((uint32_t)user)
    {
        EDGE_ASSERT((flagBits & ~EDGE_ANIM_FLAG_MIRROR) == 0);
    }
#endif
    uint16_t operation;                 /* EdgeAnimBlendOp */
    uint16_t left;                      /* index and EDGE_ANIM_BLEND_TREE_INDEX_... */
    uint16_t right;
    uint16_t flags;                     /* EDGE_ANIM_FLAG_MIRROR */
    float    alpha;
    uint32_t userVal;
} EdgeAnimBlendBranch;

/* An animation at a time, or a pose that is ready.  */
typedef struct EDGE_ALIGNED(4) EdgeAnimBlendLeaf {
#ifdef __cplusplus
    EdgeAnimBlendLeaf() {}
    EdgeAnimBlendLeaf(EdgeAnimAnimation *animation, uint16_t headerSize, float time,
                      uint16_t flagBits = 0, uintptr_t user = 0)
        : animationHeaderEa((uint32_t)(uintptr_t)animation), animationHeaderSize(headerSize),
          flags(flagBits), evalTime(time), userVal((uint32_t)user)
    {
        EDGE_ASSERT((flagBits & ~EDGE_ANIM_FLAG_MIRROR) == 0);
    }
    EdgeAnimBlendLeaf(void *pose, uint16_t flagBits, uintptr_t user = 0)
        : poseAddr((uint32_t)(uintptr_t)pose), animationHeaderSize(0),
          flags(flagBits), evalTime(0), userVal((uint32_t)user)
    {
        EDGE_ASSERT(!(flagBits & EDGE_ANIM_FLAG_POSE_FROM_MAIN) != !(flagBits & EDGE_ANIM_FLAG_POSE_FROM_LOCAL));
    }
#endif
    union {
        uint32_t animationHeaderEa;
        uint32_t poseAddr;
    };
    uint16_t animationHeaderSize;       /* EdgeAnimAnimation.sizeHeader */
    uint16_t flags;
    float    evalTime;                  /* seconds */
    uint32_t userVal;
} EdgeAnimBlendLeaf;

#if defined(__PPU__) || defined(__SPU__)
/* Where a pose is, from edgeAnimPoseStackGetPose.  */
typedef struct EDGE_ALIGNED(16) EdgeAnimPoseInfo {
    struct EdgeAnimJointTransform *jointArray;
    uint8_t  *weightArray;
    float    *userChannelArray;
    uint8_t  *userChannelWeightArray;
    uint32_t *flags;                    /* EDGE_ANIM_POSE_FLAG_... */
    uint8_t   pad[12];
} EdgeAnimPoseInfo;

/* Commands that edgeAnimProcessBlendTree makes of a tree.  */
enum EdgeAnimCommandOp {
    EDGE_ANIM_CMD_END_LIST = 0,
    EDGE_ANIM_CMD_EVAL,                 /* leaf: into the top pose */
    EDGE_ANIM_CMD_PUSH_AND_EVAL,        /* leaf: into a new pose */
    EDGE_ANIM_CMD_BLEND_AND_POP,        /* branch: the top two become one */
    EDGE_ANIM_CMD_MIRROR,               /* the top pose */
    EDGE_ANIM_CMD_PUSH_POSE,            /* leaf: a pose that is ready */
    EDGE_ANIM_CMD_USER_COMMAND_START    /* from here on: the program's callback */
};

typedef struct EdgeAnimCommand {
    uint16_t command;
    uint16_t arg0;
    union {
        const EdgeAnimBlendLeaf   *leaf;
        const EdgeAnimBlendBranch *branch;
        uintptr_t                  user;
    };
} EdgeAnimCommand;
#endif

/* EDGE_BOOKMARK in libedgeanim.  */
enum {
    EDGE_BOOKMARK_ANIM_BASE = 0xEDA0,
    EDGE_BOOKMARK_ANIM_INITIALIZE,
    EDGE_BOOKMARK_ANIM_PROCESS_BLEND_TREE,
    EDGE_BOOKMARK_ANIM_PROCESS_COMMAND_LIST,
    EDGE_BOOKMARK_ANIM_COPY_BASE_POSE,
    EDGE_BOOKMARK_ANIM_EVALUATE,
    EDGE_BOOKMARK_ANIM_BLEND_JOINTS_SLERP,
    EDGE_BOOKMARK_ANIM_BLEND_JOINTS_ADDITIVE,
    EDGE_BOOKMARK_ANIM_LOCAL_JOINTS_TO_WORLD_JOINTS,
    EDGE_BOOKMARK_ANIM_WORLD_JOINTS_TO_LOCAL_JOINTS,
    EDGE_BOOKMARK_ANIM_JOINTS_TO_MATRICES_3X4,
    EDGE_BOOKMARK_ANIM_MATRICES_3X4_TO_JOINTS,
    EDGE_BOOKMARK_ANIM_JOINTS_TO_MATRICES_4X4,
    EDGE_BOOKMARK_ANIM_MATRICES_4X4_TO_JOINTS,
    EDGE_BOOKMARK_ANIM_EVAL_DECOMPRESS_TABLES,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_R,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_T,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_S,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_U,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_R_BITPACKED,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_T_BITPACKED,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_S_BITPACKED,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_U_BITPACKED,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_R,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_T,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_S,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_U,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_R_BITPACKED,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_T_BITPACKED,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_S_BITPACKED,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_U_BITPACKED,
    EDGE_BOOKMARK_ANIM_BLEND_USER_LINEAR,
    EDGE_BOOKMARK_ANIM_BLEND_USER_ADDITIVE,
    EDGE_BOOKMARK_ANIM_LOCAL_JOINTS_TO_WORLD_MATRICES_3X4,
    EDGE_BOOKMARK_ANIM_LOCAL_JOINTS_TO_WORLD_MATRICES_4X4,
    EDGE_BOOKMARK_ANIM_WORLD_MATRICES_3X4_TO_LOCAL_JOINTS,
    EDGE_BOOKMARK_ANIM_WORLD_MATRICES_4X4_TO_LOCAL_JOINTS,
    EDGE_BOOKMARK_ANIM_NBLEND_JOINTS_LINEAR,
    EDGE_BOOKMARK_ANIM_NBLEND_USER_LINEAR,
    EDGE_BOOKMARK_ANIM_NORMALIZE_JOINTS,
    EDGE_BOOKMARK_ANIM_NORMALIZE_USER,
    EDGE_BOOKMARK_ANIM_JOINTS_TO_DUAL_QUATS,
    EDGE_BOOKMARK_ANIM_DUAL_QUATS_TO_JOINTS,
    EDGE_BOOKMARK_ANIM_MATRICES_3X4_TO_DUAL_QUATS,
    EDGE_BOOKMARK_ANIM_COPY_JOINTS,
    EDGE_BOOKMARK_ANIM_MULTIPLY_JOINTS,
    EDGE_BOOKMARK_ANIM_MIRROR_JOINTS,
    EDGE_BOOKMARK_ANIM_EVAL_CONSTANT_R_RAW,
    EDGE_BOOKMARK_ANIM_EVAL_ANIMATED_R_RAW,
    EDGE_BOOKMARK_ANIM_BLEND_JOINTS_COMPOSITE,
    EDGE_BOOKMARK_ANIM_BLEND_USER_COMPOSITE
};

#endif
