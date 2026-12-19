// libedgeanimtool: skeletons.
#include "animtool.h"
#include <edge/libedgeanimtool/libedgeanimtool_hashlist.h>
#include <algorithm>
#include <fstream>

using namespace ps3dk_animtool;

namespace {

constexpr uint32_t MOST_JOINTS = 0x3fff, NO_PARENT = 0x7fff, NO_SCALE_OF_PARENT = 0x8000;
constexpr uint32_t HEADER = 0x40;

void check(const Skeleton &s)
{
    const size_t n = s.m_numJoints;
    if (n > MOST_JOINTS || s.m_numUserChannels > 0xffff) fail("a skeleton has %u joints and %u user channels", s.m_numJoints, s.m_numUserChannels);
    if (s.m_parentIndices.size() != n || s.m_basePose.size() != n || s.m_jointNameHashes.size() != n ||
        (!s.m_scaleCompensateFlags.empty() && s.m_scaleCompensateFlags.size() != n) || s.m_userChannelInfoArray.size() != s.m_numUserChannels)
        fail("an array of a skeleton has not one entry for each of %u joints or %u user channels", s.m_numJoints, s.m_numUserChannels);
    if (s.m_locoJointIndex > 0xffff) fail("the locomotion joint has the number %u", s.m_locoJointIndex);
    for (size_t j = 0; j < n; ++j)
        if (s.m_parentIndices[j] < -1 || s.m_parentIndices[j] >= (int)n) fail("joint %u has the parent %d", (unsigned)j, s.m_parentIndices[j]);
}

struct Link { int joint, parent; };

// Groups of WIDTH joints.  Of the joints whose parents are done, those with the longest
// chain of children come first: they would hold up the others.
std::vector<Link> links(std::vector<uint16_t> &places, const Skeleton &s, const std::vector<bool> &wanted, uint32_t width)
{
    if (!width || width > 16 || width & (width - 1)) fail("groups of %u joints are not possible", width);
    const uint32_t n = (uint32_t)s.m_parentIndices.size();
    std::vector<uint32_t> length(n, 0);
    for (uint32_t j = 0; j < n; ++j) {
        uint32_t steps = 1;
        for (int p = (int)j; p >= 0 && length[(size_t)p] < steps; p = s.m_parentIndices[(size_t)p]) {
            if (steps > n) fail("the parents of joint %u are a circle", j);
            length[(size_t)p] = steps++;
        }
    }
    places.assign(n, 0xffff);
    std::vector<uint32_t> ready;
    std::vector<std::vector<uint32_t>> children(n);
    for (uint32_t j = 0; j < n; ++j) {
        if (!wanted[j]) continue;
        const int p = s.m_parentIndices[j];
        if (p >= 0 && wanted[(size_t)p]) children[(size_t)p].push_back(j);
        else ready.push_back(j);
    }
    std::vector<Link> out;
    while (!ready.empty()) {
        std::sort(ready.begin(), ready.end(), [&](uint32_t a, uint32_t b) { return length[a] != length[b] ? length[a] > length[b] : a < b; });
        const uint32_t count = std::min((uint32_t)ready.size(), width);
        const std::vector<uint32_t> group(ready.begin(), ready.begin() + count);
        ready.erase(ready.begin(), ready.begin() + count);
        for (uint32_t i = 0; i < width; ++i) {
            const uint32_t j = group[std::min(i, count - 1)];
            if (i < count) {
                places[j] = (uint16_t)out.size();
                ready.insert(ready.end(), children[j].begin(), children[j].end());
            }
            out.push_back({ (int)j, s.m_parentIndices[j] });
        }
        if (out.size() > 0xfff0) fail("a skeleton has too many joints one after the other");
    }
    while (out.size() % 4) out.push_back(out.back());
    return out;
}

void quads(std::vector<HierachyQuad> &to, const std::vector<Link> &from)
{
    to.resize(from.size() / 4);
    for (size_t i = 0; i < from.size(); ++i) {
        to[i / 4].m_index[i % 4] = from[i].joint;
        to[i / 4].m_indexParent[i % 4] = from[i].parent;
    }
}

Image image(const Skeleton &s, bool big, uint32_t group, CustomDataCallback callback, void *data)
{
    check(s);
    std::vector<uint16_t> places;
    const std::vector<Link> pairs = links(places, s, std::vector<bool>(s.m_numJoints, true), group);
    Image f(big);
    f.data.resize(HEADER);
    f.set(0x00, edgeAnimGetSkelTag(), 4);
    f.set(0x0c, 4 * s.m_numJoints + 8 * s.m_numUserChannels, 4);
    f.set(0x10, s.m_numJoints, 2);
    f.set(0x12, s.m_numUserChannels, 2);
    uint32_t shift = 0;
    while (1u << shift < group) ++shift;
    f.set(0x14, shift, 2);
    f.set(0x16, s.m_locoJointIndex, 2);
    f.set(0x3c, pairs.size(), 4);
    for (const Link &l : pairs) {
        const bool alone = !s.m_scaleCompensateFlags.empty() && s.m_scaleCompensateFlags[(size_t)l.joint];
        f.u16((uint32_t)l.joint);
        f.u16((l.parent < 0 ? NO_PARENT : (uint32_t)l.parent) | (alone ? NO_SCALE_OF_PARENT : 0));
    }
    f.offset_to_here(0x18);
    for (const Joint &j : s.m_basePose) {
        for (unsigned i = 0; i < 4; ++i) f.f32(j.m_rotation[i]);
        for (unsigned i = 0; i < 4; ++i) f.f32(i < 3 ? j.m_translation[i] : 1);
        for (unsigned i = 0; i < 4; ++i) f.f32(i < 3 ? j.m_scale[i] : 1);
    }
    if (s.m_numUserChannels) {
        f.offset_to_here(0x2c);
        for (const UserChannelInfo &u : s.m_userChannelInfoArray) {
            if (u.m_componentIndex > 3) fail("a user channel has the component %u", u.m_componentIndex);
            f.u8((u.m_flags & 7u) | (uint32_t)u.m_componentIndex << EDGE_ANIM_USER_CHANNEL_FLAG_CPT_SHIFT);
        }
        f.pad(4);
    }
    f.offset_to_here(0x1c);
    for (const uint16_t p : places) f.u16(p);
    f.pad(16);
    f.set(0x08, add_custom_data(f, 0x30, s.m_customData, callback, data), 4);
    // The names are last: a program that does not need them does not load them.
    if (s.m_numJoints) f.offset_to_here(0x20);
    for (const unsigned int h : s.m_jointNameHashes) f.u32(h);
    if (s.m_numUserChannels) {
        f.offset_to_here(0x28);
        for (const UserChannelInfo &u : s.m_userChannelInfoArray) f.u32(u.m_nodeNameHash);
        f.offset_to_here(0x24);
        for (const UserChannelInfo &u : s.m_userChannelInfoArray) f.u32(u.m_channelNameHash);
    }
    f.pad(16);
    f.set(0x04, f.at(), 4);
    return f;
}

std::string trimmed(const std::string &s)
{
    const size_t from = s.find_first_not_of(" \t\r"), to = s.find_last_not_of(" \t\r");
    return from == std::string::npos ? std::string() : s.substr(from, to - from + 1);
}

} // namespace

namespace Edge {
namespace Tools {

void BuildSimdHierarchy(std::vector<HierachyQuad> &to, std::vector<uint16_t> &places, const Skeleton &s, unsigned int width)
{
    check(s);
    quads(to, links(places, s, std::vector<bool>(s.m_numJoints, true), width));
}
void BuildPartialSimdHierarchy(std::vector<HierachyQuad> &to, std::vector<uint16_t> &places, const Skeleton &s,
                               const std::set<int> &joints, unsigned int width)
{
    check(s);
    std::vector<bool> wanted(s.m_numJoints, false);
    for (const int j : joints) {
        if (j < 0 || j >= (int)s.m_numJoints) fail("there is no joint %d", j);
        wanted[(size_t)j] = true;
    }
    quads(to, links(places, s, wanted, width));
}

void ExportSkeleton(const std::string name, const Skeleton &s, bool big, unsigned int width, CustomDataCallback callback, void *data)
{
    write_file(name, nullptr, image(s, big, width, callback, data));
}
void ExportSkeleton(std::string name, std::ostream *stream, const Skeleton &s, bool big, unsigned int width, CustomDataCallback callback,
                    void *data)
{
    if (!stream) fail("ExportSkeleton: no stream for %s", name.c_str());
    write_file(name, stream, image(s, big, width, callback, data));
}

void ExtractSkeleton(const EdgeAnimSkeleton *file, Skeleton &s)
{
    const uint8_t *const bytes = (const uint8_t *)file;
    const View f = { bytes, bytes && bytes[0] == 'E' };
    if (!file || f.u32(0) != edgeAnimGetSkelTag()) fail("this is not a skeleton of version 06");
    s = Skeleton();
    const uint32_t n = s.m_numJoints = f.u16(0x10), u = s.m_numUserChannels = f.u16(0x12);
    s.m_locoJointIndex = f.u16(0x16);
    s.m_parentIndices.assign(n, -1);
    s.m_scaleCompensateFlags.assign(n, false);
    for (uint32_t i = 0; i < f.u32(0x3c); ++i) {
        const uint32_t j = f.u16(HEADER + 4 * i), parent = f.u16(HEADER + 4 * i + 2), number = parent & 0x7fff;
        if (j >= n || (number < 0x4000 && number >= n)) fail("a skeleton names joint %u as child or parent %u", j, number);
        s.m_parentIndices[j] = number < 0x4000 ? (int)number : -1;
        s.m_scaleCompensateFlags[j] = (parent & NO_SCALE_OF_PARENT) != 0;
    }
    s.m_basePose.resize(n);
    for (uint32_t j = 0, at = f.target(0x18); j < n; ++j)
        for (Float4 *part : { &s.m_basePose[j].m_rotation, &s.m_basePose[j].m_translation, &s.m_basePose[j].m_scale })
            for (unsigned i = 0; i < 4; ++i, at += 4) (*part)[i] = f.f32(at);
    const uint32_t joints = f.target(0x20), channels = f.target(0x24), nodes = f.target(0x28), flags = f.target(0x2c);
    for (uint32_t j = 0; j < n; ++j) s.m_jointNameHashes.push_back(joints ? f.u32(joints + 4 * j) : 0);
    for (uint32_t i = 0; i < u; ++i) {
        const uint32_t flag = flags ? bytes[flags + i] : 0;
        s.m_userChannelInfoArray.push_back({ nodes ? f.u32(nodes + 4 * i) : 0, channels ? f.u32(channels + 4 * i) : 0,
            (unsigned char)(flag >> EDGE_ANIM_USER_CHANNEL_FLAG_CPT_SHIFT & 3), (unsigned char)(flag & 7) });
    }
    if (const uint32_t custom = f.target(0x30))
        for (uint32_t i = 0; i < f.u32(0x08); ++i) s.m_customData.Write(bytes[custom + i], 8);
}

void ParseUserChannels(const std::string name, std::vector<UserChannelInfo> &infos, std::vector<std::string> *nodes,
                       std::vector<std::string> *channels)
{
    std::ifstream file(name.c_str());
    if (!file) fail("cannot read %s", name.c_str());
    infos.clear();
    if (nodes) nodes->clear();
    if (channels) channels->clear();
    std::string line;
    for (unsigned number = 1; std::getline(file, line); ++number) {
        std::string path = trimmed(line), flags;
        if (path.empty()) continue;
        const size_t bracket = path.find('[');
        if (bracket != std::string::npos) {
            if (path.back() != ']') fail("%s:%u: no ] at the end", name.c_str(), number);
            flags = path.substr(bracket + 1, path.size() - bracket - 2) + ",";
            path = trimmed(path.substr(0, bracket));
        }
        UserChannelInfo info = { 0, 0, 0, 0 };
        for (size_t from = 0, to; (to = flags.find(',', from)) != std::string::npos; from = to + 1) {
            const std::string flag = trimmed(flags.substr(from, to - from));
            if (flag == "clamp01") info.m_flags |= EDGE_ANIM_USER_CHANNEL_FLAG_CLAMP01;
            else if (flag == "minmax") info.m_flags |= EDGE_ANIM_USER_CHANNEL_FLAG_MINMAX;
            else if (!flag.empty()) fail("%s:%u: there is no flag \"%s\"", name.c_str(), number, flag.c_str());
        }
        size_t dot = path.rfind('.');
        // A single letter after a second point is the component.
        if (dot != std::string::npos && dot + 2 == path.size() && path.rfind('.', dot - 1) != std::string::npos && dot > 0) {
            const size_t component = std::string("xyzw").find(path[dot + 1]);
            if (component != std::string::npos) {
                info.m_componentIndex = (unsigned char)component;
                path.resize(dot);
                dot = path.rfind('.');
            }
        }
        if (dot == std::string::npos || dot == 0 || dot + 1 == path.size()) fail("%s:%u: this is not node.attribute", name.c_str(), number);
        const std::string node = path.substr(0, dot), channel = path.substr(dot + 1);
        info.m_nodeNameHash = GenerateNameHash(node);
        info.m_channelNameHash = GenerateNameHash(channel);
        infos.push_back(info);
        if (nodes) nodes->push_back(node);
        if (channels) channels->push_back(channel);
    }
}

} // namespace Tools
} // namespace Edge
