/* edge/libedgeanimtool/libedgeanimtool_skeleton.h - skeletons for libedgeanim.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_SKELETON_H
#define PS3DK_LIBEDGEANIMTOOL_SKELETON_H

#include <iostream>
#include <set>
#include <string>
#include <vector>
#include <edge/libedgeanimtool/libedgeanimtool_common.h>
#include <edge/libedgeanimtool/libedgeanimtool_bitstream.h>

namespace Edge {
namespace Tools {

struct UserChannelInfo {
    unsigned int  m_nodeNameHash;
    unsigned int  m_channelNameHash;
    unsigned char m_componentIndex;         /* 0 to 3; 0 for a single number */
    unsigned char m_flags;                  /* EDGE_ANIM_USER_CHANNEL_FLAG_..., without the component */
};

struct Skeleton {
    unsigned int m_locoJointIndex;
    unsigned int m_numJoints;
    unsigned int m_numUserChannels;
    std::vector<int>             m_parentIndices;           /* -1: none */
    std::vector<Joint>           m_basePose;
    std::vector<bool>            m_scaleCompensateFlags;    /* not the scale of the parent; empty: all false */
    std::vector<unsigned int>    m_jointNameHashes;
    std::vector<UserChannelInfo> m_userChannelInfoArray;
    BitStream                    m_customData;              /* written if there is no callback */

    Skeleton() : m_locoJointIndex(0), m_numJoints(0), m_numUserChannels(0) {}
};

/* Four joints at a time; the last one again fills a group.  A parent is in an earlier
   group than its children; -1: none.  */
struct HierachyQuad {
    int m_index[4];
    int m_indexParent[4];
};

/* INDEXTABLE: the place of each joint, 4 times the number of the quad plus the place in
   it.  JOINTLINKAGEWIDTH: 1, 2, 4, 8 or 16.  */
void BuildSimdHierarchy(std::vector<HierachyQuad> &hierachyQuads, std::vector<uint16_t> &indexTable,
                        const Skeleton &skeleton, unsigned int jointLinkageWidth = 4);
/* Only for the joints of a set, which has no gaps between its joints; the place of the
   others is 0xffff.  */
void BuildPartialSimdHierarchy(std::vector<HierachyQuad> &hierachyQuads, std::vector<uint16_t> &indexTable,
                               const Skeleton &skeleton, const std::set<int> &jointSet, unsigned int jointLinkageWidth = 4);

/* big-endian: for the PS3.  With a stream the name is for messages only.  */
void ExportSkeleton(const std::string skelBinFilename, const Skeleton &skeleton, bool bigEndian = true,
                    unsigned int jointLinkageWidth = 4, CustomDataCallback customDataCallback = 0, void *customData = 0);
void ExportSkeleton(std::string outputSkelFilename, std::ostream *pStream, const Skeleton &skeleton, bool bigEndian = true,
                    unsigned int jointLinkageWidth = 4, CustomDataCallback customDataCallback = 0, void *customData = 0);

/* A whole file in memory, in either byte order.  */
void ExtractSkeleton(const EdgeAnimSkeleton *pSkel, Skeleton &skeleton);

/* A text file with one channel in a line: node.attribute, node.attribute.x (or y, z, w),
   then, if needed, [clamp01], [minmax] or [clamp01, minmax].  */
void ParseUserChannels(const std::string filename, std::vector<Edge::Tools::UserChannelInfo> &userChannelInfoArray,
                       std::vector<std::string> *nodeNames = 0, std::vector<std::string> *channelNames = 0);

} // namespace Tools
} // namespace Edge

#endif
