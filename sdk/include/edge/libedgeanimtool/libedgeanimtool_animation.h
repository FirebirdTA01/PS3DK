/* edge/libedgeanimtool/libedgeanimtool_animation.h - animations for libedgeanim.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_ANIMATION_H
#define PS3DK_LIBEDGEANIMTOOL_ANIMATION_H

#include <iostream>
#include <string>
#include <vector>
#include <edge/libedgeanimtool/libedgeanimtool_common.h>
#include <edge/libedgeanimtool/libedgeanimtool_bitstream.h>
#include <edge/libedgeanimtool/libedgeanimtool_bitpacking.h>
#include <edge/libedgeanimtool/libedgeanimtool_skeleton.h>

namespace Edge {
namespace Tools {

struct AnimationKeyframe {
    float  m_keyTime;                       /* seconds */
    Float4 m_keyData;                       /* a user channel has the first only */
};

/* Keys in the order of their times.  No keys: the joint keeps its base pose.  */
struct JointAnimation {
    unsigned int m_jointName;               /* its number in the skeleton; 0: the place in the array counts */
    float        m_jointWeight;             /* 0 to 1 */
    std::vector<AnimationKeyframe> m_rotationAnimation;
    std::vector<AnimationKeyframe> m_translationAnimation;
    std::vector<AnimationKeyframe> m_scaleAnimation;

    JointAnimation() : m_jointName(0), m_jointWeight(1) {}
};

struct UserChannelAnimation {
    unsigned int m_nodeName;                /* both 0: the place in the array counts */
    unsigned int m_channelName;
    float        m_weight;
    std::vector<AnimationKeyframe> m_animation;

    UserChannelAnimation() : m_nodeName(0), m_channelName(0), m_weight(1) {}
};

struct Animation {
    float        m_startTime;               /* seconds */
    float        m_endTime;
    float        m_period;                  /* from frame to frame */
    unsigned int m_numFrames;               /* with the first and the last one; 0: from the times */
    bool         m_enableLocoDelta;
    Float4       m_locoDeltaQuat;           /* from the start to the end */
    Float4       m_locoDeltaTrans;
    std::vector<JointAnimation>       m_jointAnimations;
    std::vector<UserChannelAnimation> m_userChannelAnimations;

    Animation() : m_startTime(0), m_endTime(0), m_period(1 / kDefaultSampleRate), m_numFrames(0), m_enableLocoDelta(false),
                  m_locoDeltaQuat(), m_locoDeltaTrans() {}
};

/* An animation in pieces before it is compressed.  The library works with
   CompressedFrameSet only; these are for programs that have their own way.  */
struct JointFrameSet {
    Float4 m_initialRData;
    Float4 m_initialTData;
    Float4 m_initialSData;
    unsigned int m_intraRFrame0;            /* the first key between the ends */
    unsigned int m_intraTFrame0;
    unsigned int m_intraSFrame0;
    unsigned int m_numIntraRFrames;
    unsigned int m_numIntraTFrames;
    unsigned int m_numIntraSFrames;
    std::vector<unsigned char> m_hasRFrame; /* for each frame: is there a key? */
    std::vector<unsigned char> m_hasTFrame;
    std::vector<unsigned char> m_hasSFrame;
};
struct UserChannelFrameSet {
    float m_initialData;
    unsigned int m_intraFrame0;
    unsigned int m_numIntraFrames;
    std::vector<unsigned char> m_hasFrame;
};
struct FrameSet {
    unsigned int m_baseFrame;
    unsigned int m_numIntraFrames;
    std::vector<JointFrameSet>       m_jointFrameSets;
    std::vector<UserChannelFrameSet> m_userChannelFrameSets;
};

enum EdgeAnimCompressionType {
    COMPRESSION_TYPE_NONE,                  /* floats */
    COMPRESSION_TYPE_SMALLEST_3,            /* 48 bits; rotations only */
    COMPRESSION_TYPE_BITPACKED              /* as few as the tolerance allows */
};

struct CompressionInfo {
    unsigned int m_maxEvalBufferSize;       /* of one animation on the SPU; frame sets fit into it */
    EdgeAnimCompressionType m_compressionTypeRotation;
    EdgeAnimCompressionType m_compressionTypeTranslation;
    EdgeAnimCompressionType m_compressionTypeScale;
    EdgeAnimCompressionType m_compressionTypeUser;
    /* For COMPRESSION_TYPE_BITPACKED.  */
    float m_defaultToleranceRotation;
    float m_defaultToleranceTranslation;
    float m_defaultToleranceScale;
    float m_defaultToleranceUser;
    std::vector<float> m_jointTolerancesRotation;       /* for each joint; empty: the default */
    std::vector<float> m_jointTolerancesTranslation;
    std::vector<float> m_jointTolerancesScale;
    std::vector<float> m_userChannelTolerances;

    CompressionInfo()
        : m_maxEvalBufferSize(EDGE_ANIM_EVAL_BUFFER_SIZE), m_compressionTypeRotation(COMPRESSION_TYPE_SMALLEST_3),
          m_compressionTypeTranslation(COMPRESSION_TYPE_NONE), m_compressionTypeScale(COMPRESSION_TYPE_NONE),
          m_compressionTypeUser(COMPRESSION_TYPE_NONE), m_defaultToleranceRotation(kDefaultTolerance),
          m_defaultToleranceTranslation(kDefaultTolerance), m_defaultToleranceScale(kDefaultTolerance),
          m_defaultToleranceUser(kDefaultTolerance) {}
};

/* The frames from one base frame to the next.  "Initial" is the base frame of all
   tracks; "intra" are the keys between, one track after the other; m_intraBits has a
   bit for each track and frame between, 1 for a key.  Of each kind (rotation,
   translation, scale, user) only the array of its compression is used.  */
struct CompressedFrameSet {
    unsigned int m_baseFrame;
    unsigned int m_numIntraFrames;
    std::vector<Float4>   m_initialRRaw;
    std::vector<uint64_t> m_initialRSmallest3;
    std::vector<Float4>   m_initialTRaw;
    std::vector<Float4>   m_initialSRaw;
    std::vector<float>    m_initialURaw;
    std::vector<uint8_t>  m_initialRBitpacked;
    std::vector<uint8_t>  m_initialTBitpacked;
    std::vector<uint8_t>  m_initialSBitpacked;
    std::vector<uint8_t>  m_initialUBitpacked;
    BitStream             m_intraBits;
    std::vector<Float4>   m_intraRRaw;
    std::vector<uint64_t> m_intraRSmallest3;
    std::vector<Float4>   m_intraTRaw;
    std::vector<Float4>   m_intraSRaw;
    std::vector<float>    m_intraURaw;
    std::vector<uint8_t>  m_intraRBitpacked;
    std::vector<uint8_t>  m_intraTBitpacked;
    std::vector<uint8_t>  m_intraSBitpacked;
    std::vector<uint8_t>  m_intraUBitpacked;

    CompressedFrameSet() : m_baseFrame(0), m_numIntraFrames(0) {}
};

struct CompressedAnimation {
    float        m_duration;
    float        m_sampleFrequency;
    unsigned int m_numJoints;
    unsigned int m_numUserChannels;
    unsigned int m_numFrames;
    unsigned int m_numFrameSets;            /* the last one has only the last frame */
    unsigned int m_evalBufferSizeRequired;
    bool         m_enableLocoDelta;
    Float4       m_locoDeltaQuat;
    Float4       m_locoDeltaTrans;
    BitStream    m_customData;              /* written if there is no callback */
    bool         m_enableWeights;           /* false: all are 1 */
    std::vector<uint8_t> m_jointWeights;    /* 0 to 255 */
    std::vector<uint8_t> m_userChannelWeights;
    unsigned int m_numConstRChannels;
    unsigned int m_numConstTChannels;
    unsigned int m_numConstSChannels;
    unsigned int m_numConstUChannels;
    unsigned int m_numAnimRChannels;
    unsigned int m_numAnimTChannels;
    unsigned int m_numAnimSChannels;
    unsigned int m_numAnimUChannels;
    CompressionInfo m_compressionInfo;
    /* If bit-packed: the first one is for all constant tracks, then one for each other track.  */
    std::vector<KeyframePackingSpec> m_packingSpecsR;
    std::vector<KeyframePackingSpec> m_packingSpecsT;
    std::vector<KeyframePackingSpec> m_packingSpecsS;
    std::vector<KeyframePackingSpec> m_packingSpecsU;
    std::vector<uint16_t> m_constRChannels; /* the joint or channel of each track */
    std::vector<uint16_t> m_constTChannels;
    std::vector<uint16_t> m_constSChannels;
    std::vector<uint16_t> m_constUChannels;
    std::vector<uint16_t> m_animRChannels;
    std::vector<uint16_t> m_animTChannels;
    std::vector<uint16_t> m_animSChannels;
    std::vector<uint16_t> m_animUChannels;
    std::vector<Float4>   m_constRRaw;
    std::vector<uint64_t> m_constRSmallest3;
    std::vector<Float4>   m_constTRaw;
    std::vector<Float4>   m_constSRaw;
    std::vector<float>    m_constURaw;
    std::vector<uint8_t>  m_constRBitpacked;
    std::vector<uint8_t>  m_constTBitpacked;
    std::vector<uint8_t>  m_constSBitpacked;
    std::vector<uint8_t>  m_constUBitpacked;
    std::vector<CompressedFrameSet> m_frameSets;

    CompressedAnimation()
        : m_duration(0), m_sampleFrequency(kDefaultSampleRate), m_numJoints(0), m_numUserChannels(0), m_numFrames(0),
          m_numFrameSets(0), m_evalBufferSizeRequired(0), m_enableLocoDelta(false), m_locoDeltaQuat(), m_locoDeltaTrans(),
          m_enableWeights(false), m_numConstRChannels(0), m_numConstTChannels(0), m_numConstSChannels(0),
          m_numConstUChannels(0), m_numAnimRChannels(0), m_numAnimTChannels(0), m_numAnimSChannels(0), m_numAnimUChannels(0) {}
};

/* The time from frame to frame that fits to all times.  HINTS are usual ones, such as
   1.0 / 30: the largest one that is not worse is taken instead.  */
float ComputePeriod(const std::vector<float> &keyTimes, const double *pHints = NULL, unsigned int hintCount = 0);

/* What must be added to the base to get ANIMATION, for EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_RIGHT
   and ..._LEFT.  With baseUsesFirstFrame the base is one pose.  */
void GenerateAdditiveAnimation(Animation &outputAnim, const Animation &baseAnimation, const Animation &animation,
                               const Skeleton &bindSkeleton, bool baseUsesFirstFrame);

/* optimizeOutput leaves out the keys that the evaluation gets right within the tolerance
   without them; the tolerance of the compression comes on top.  bigEndian: for the PS3.
   writeStats: also OUTPUTANIMFILENAME.txt.  With a stream the name is for that and for
   messages only.  */
void ExportAnimation(const std::string outputAnimFilename, const Animation &animation, const Skeleton &bindSkeleton,
                     bool bigEndian, bool writeStats, const CompressionInfo &compressionInfo, bool optimizeOutput = true,
                     float optimizerTolerance = kDefaultTolerance, CustomDataCallback customDataCallback = 0, void *customData = 0);
void ExportAnimation(const std::string outputAnimFilename, std::ostream *pStream, const Animation &animation,
                     const Skeleton &bindSkeleton, bool bigEndian, bool writeStats, const CompressionInfo &compressionInfo,
                     bool optimizeOutput = true, float optimizerTolerance = kDefaultTolerance,
                     CustomDataCallback customDataCallback = 0, void *customData = 0);
void ExportAnimation(const std::string outputAnimFilename, const CompressedAnimation &animation, bool bigEndian, bool writeStats,
                     CustomDataCallback customDataCallback = 0, void *customData = 0);
void ExportAnimation(const std::string outputAnimFilename, std::ostream *pStream, const CompressedAnimation &animation,
                     bool bigEndian, bool writeStats, CustomDataCallback customDataCallback = 0, void *customData = 0);

/* A whole file in memory, in either byte order.  */
void ExtractAnimation(const EdgeAnimAnimation *pAnim, const Skeleton &bindSkeleton, CompressedAnimation &animation);

} // namespace Tools
} // namespace Edge

#endif
