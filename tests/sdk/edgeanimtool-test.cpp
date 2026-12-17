// libedgeanimtool: its files are read again with the kernels of libedgeanim, and
// compared with the animation that went in.
#include "anim_core.h"
#include <edge/libedgeanimtool/libedgeanimtool_animation.h>
#include <edge/libedgeanimtool/libedgeanimtool_argparser.h>
#include <edge/libedgeanimtool/libedgeanimtool_filewriter.h>
#include <edge/libedgeanimtool/libedgeanimtool_hashlist.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>

using namespace Edge::Tools;

namespace {

bool failed, any_failed;
#define EXPECT(condition) do { if (!(condition) && !failed) { failed = true; printf("  line %d: %s\n", __LINE__, #condition); } } while (0)
void result(const char *name)
{
    printf("%s: %s\n", name, failed ? "FAIL" : "PASS");
    any_failed |= failed;
    failed = false;
}

std::mt19937 engine(5);
uint32_t below(uint32_t n) { return (uint32_t)(engine() % n); }
float any(float a, float b) { return a + (b - a) * (float)(engine() >> 8) / 16777216.0f; }

std::string message;
int keep_message(const char *format, va_list args)
{
    char text[500];
    const int n = vsnprintf(text, sizeof text, format, args);
    message += text;
    return n;
}
// Does the library refuse it, with a message?
bool refuses(const std::function<void()> &action)
{
    message.clear();
    const LoggingFunc before = SetErrorLoggingFunc(keep_message);
    bool thrown = false;
    try {
        action();
    } catch (const std::runtime_error &e) {
        thrown = message.find(e.what()) != std::string::npos && message.find("libedgeanimtool: ") == 0;
    }
    SetErrorLoggingFunc(before);
    return thrown;
}

// A file for the kernels: aligned, and with marks behind it.
struct Block {
    explicit Block(const std::string &s) : size(s.size()), memory(new uint8_t[s.size() + 96])
    {
        at = (uint8_t *)(((uintptr_t)memory.get() + 15) & ~(uintptr_t)15);
        memcpy(at, s.data(), s.size());
        memset(at + s.size(), 0x5a, 80 - (size_t)(at - memory.get()));
    }
    uint32_t u16(uint32_t p) const { return (uint32_t)at[p] << 8 | at[p + 1]; }
    uint32_t u32(uint32_t p) const { return u16(p) << 16 | u16(p + 2); }
    size_t size;
    std::unique_ptr<uint8_t[]> memory;
    uint8_t *at;
};

// ---- Numbers ------------------------------------------------------------------------

struct Quat { double x, y, z, w; };
Quat times(const Quat &a, const Quat &b)
{
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
void turn(double *v, const Quat &q)
{
    const Quat r = times(times(q, { v[0], v[1], v[2], 0 }), { -q.x, -q.y, -q.z, q.w });
    v[0] = r.x, v[1] = r.y, v[2] = r.z;
}
Float4 rotation()
{
    Float4 q;
    float length = 0;
    for (unsigned i = 0; i < 4; ++i) length += (q[i] = any(-1, 1)) * q[i];
    for (unsigned i = 0; i < 4; ++i) q[i] /= sqrtf(length);
    return length > 0.01f ? q : rotation();
}
Float4 vector(float low, float high, unsigned n = 3)
{
    Float4 v = {};
    for (unsigned i = 0; i < n; ++i) v[i] = any(low, high);
    return v;
}

void numbers()
{
    for (int round = 0; round < 4000; ++round) {
        const unsigned s = below(2), e = below(9), m = e ? below(24 - s) : 1 + below(24);
        const ComponentPackingSpec spec(s, e, m);
        const double bias = e ? (double)((1u << (e - 1)) - 1) : 0;
        const double top = e ? std::ldexp(2 - std::ldexp(1, -(int)m), (int)((1u << e) - 1 - bias)) : 1, least = e ? std::ldexp(1, (int)-bias) : 0;
        const float v = round % 8 ? (s ? any(-1, 1) : any(0, 1)) * (float)std::min(top, 1e6) : 0;
        const double size = std::fabs((double)v);
        const double step = e ? std::ldexp(1, (size >= least ? std::ilogb(std::max(size, least)) : (int)-bias) - (int)m) : 1 / (double)((1u << m) - 1);
        const double limit = e && size < least ? least : step * 0.5000001 + size * 1.2e-7;
        const unsigned bits = spec.Encode(v);
        EXPECT(spec.GetNumBits() == s + e + m && (uint64_t)bits >> spec.GetNumBits() == 0);
        EXPECT(std::fabs((double)spec.Decode(bits) - v) <= limit);
        EXPECT(spec.Encode(spec.Decode(bits)) == bits || spec.Decode(bits) == 0);
        if (top < 1e30) EXPECT(std::fabs(spec.Decode(spec.Encode(1e30f)) - top) <= top * 1e-6);  // not larger than possible
        if (!s) EXPECT(spec.Decode(spec.Encode(-5)) == (float)least);
        KeyframePackingSpec k;
        k.m_componentSpecs[round % 3] = spec;
        k.m_recomputeComponentIdx = (unsigned)round & 3;
        const KeyframePackingSpec back(k.GetPackedSpec());
        EXPECT(back.GetPackedSpec() == k.GetPackedSpec() && back.GetNumBits() == k.GetNumBits() &&
               back.m_componentSpecs[round % 3].m_numMantissaBits == m && back.m_recomputeComponentIdx == ((unsigned)round & 3));
    }
    EXPECT(KeyframePackingSpec(0x0c412aacu).m_componentSpecs[0].m_numExponentBits == 1 && KeyframePackingSpec(0x0c412aacu).m_componentSpecs[0].m_numMantissaBits == 17);
    KeyframePackingSpec large;
    for (ComponentPackingSpec &c : large.m_componentSpecs) c = ComponentPackingSpec(1, 8, 23);
    EXPECT(large.GetNumBits() == 96 && KeyframePackingSpec(large.GetPackedSpec()).GetNumBits() == 96 && large.m_componentSpecs[0].Decode(large.m_componentSpecs[0].Encode(-0.1f)) == -0.1f);
    large.m_componentSpecs[2].m_numMantissaBits = 24;
    EXPECT(refuses([&] { large.GetPackedSpec(); }));

    for (int round = 0; round < 4000; ++round) {
        const Float4 q = rotation();
        float back[4], other[4] = { -q[0], -q[1], -q[2], -q[3] };
        DecompressQuat(back, CompressQuat(q.m_data));
        EXPECT(CompressQuat(q.m_data) >> 48 == 0 && VecAbsError(back, q.m_data) < 8e-5f);
        EXPECT(QuatAbsError(other, q.m_data) == 0 && VecAbsError(other, q.m_data) > 0.5f);

        // The matrix of a joint, by its axes.
        const Float4 t = vector(-9, 9);
        Float4 s = vector(0.2f, 3);
        if (round & 1) s[2] = -s[2];
        float m[16];
        for (unsigned c = 0; c < 3; ++c) {
            double axis[3] = { c == 0 ? s[0] : 0.0, c == 1 ? s[1] : 0.0, c == 2 ? s[2] : 0.0 };
            turn(axis, { q[0], q[1], q[2], q[3] });
            for (unsigned i = 0; i < 4; ++i) m[4 * c + i] = i < 3 ? (float)axis[i] : 0;
        }
        for (unsigned i = 0; i < 4; ++i) m[12 + i] = i < 3 ? t[i] : 1;
        const Joint j = MatrixToJoint(m);
        EXPECT(QuatAbsError(j.m_rotation.m_data, q.m_data) < 1e-5f);
        for (unsigned i = 0; i < 3; ++i) EXPECT(std::fabs(j.m_scale[i] - s[i]) < 1e-5f && j.m_translation[i] == t[i]);
    }
    const float flat[16] = { 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    EXPECT(refuses([&] { MatrixToJoint(flat); }));
    const float a = 2.5f, b = -1;
    EXPECT(FloatAbsError(&a, &b) == 3.5f);
    EXPECT(Reverse((uint8_t)0x12) == 0x12 && Reverse((uint16_t)0x1234) == 0x3412 && Reverse(0x12345678u) == 0x78563412u &&
           Reverse((int16_t)-2) == (int16_t)0xfeff && Reverse((uint64_t)1) == (uint64_t)1 << 56 && Reverse(Reverse(a)) == a);

    const double hints[] = { 1.0 / 25, 1.0 / 50, 1.0 / 100, 1.0 / 15, 1.0 / 30, 1.0 / 60, 1.0 / 120 };
    for (int round = 0; round < 300; ++round) {
        const double period = hints[round % 7], start = round % 3 ? 0 : below(50) * period;
        std::vector<float> times_;
        uint32_t frame = 0, divisor = 0;
        for (uint32_t i = 0; i < 4 + below(40); ++i) {
            times_.push_back((float)(start + frame * period));
            const uint32_t step = 1 + below(6);
            for (uint32_t x = divisor, y = step; ; std::swap(x, y)) {
                if (!y) { divisor = x; break; }
                x %= y;
            }
            frame += step;
        }
        // The last step is after the last time.
        divisor = 0;
        for (const float t : times_) {
            uint32_t x = divisor, y = (uint32_t)std::lround((t - times_[0]) / period);
            while (y) x %= y, std::swap(x, y);
            divisor = x;
        }
        const double want = divisor * period;
        EXPECT(std::fabs(ComputePeriod(times_) - want) < 1e-4 * want);
        if (divisor == 1) EXPECT(ComputePeriod(times_, hints, 7) == (float)period);
    }
    EXPECT(ComputePeriod({}) == 1 / 30.0f && ComputePeriod({ 3 }) == 1 / 30.0f);
    result("numbers");
}

// ---- Files, names, arguments ----------------------------------------------------------

struct Words : CustomDataTableEntry {
    std::vector<uint32_t> words;
    unsigned hash, alignment;
    void ExportData(FileWriter &f) const { for (const uint32_t w : words) f.Write(w); }
    unsigned int GetDataAlignment() const { return alignment; }
    unsigned int GetHashValue() const { return hash; }
};

std::string text_file(const std::string &text)
{
    const std::string name = std::string(getenv("TEST_TMP") ? getenv("TEST_TMP") : ".") + "/text";
    std::ofstream(name.c_str(), std::ios::binary) << text;
    return name;
}

void files()
{
    for (const bool big : { true, false }) {
        std::stringstream s(std::ios::in | std::ios::out | std::ios::binary);
        FileWriter f(&s, big);
        f.WriteOffset32("later");
        f.WriteOffset16("later", "here");
        f.WriteOffset32("nowhere");
        f.Label("here", 8);
        f.Write((uint16_t)0x1234);
        f.Write(1.0f);
        f.Label("later", 16);
        f.WriteOffset32("here");
        EXPECT(f.GetLabelOffset("here") == 16 && f.GetLabelOffset("later") == 32 && f.GetLabelOffset("none") == -1 && f.GetPos() == 36);
        f.PatchOffsets();
        EXPECT(f.GetPos() == 36);
        const std::string d = s.str();
        const std::string want = big ? std::string("\0\0\0\x20\0\x10\0\0\0\0\0\0\0\0\0\0\x12\x34\x3f\x80\0\0", 22) + std::string(10, '\0') + "\xff\xff\xff\xf0"
                                     : std::string("\x20\0\0\0\x10\0\0\0\0\0\0\0\0\0\0\0\x34\x12\0\0\x80\x3f", 22) + std::string(10, '\0') + "\xf0\xff\xff\xff";
        EXPECT(d == want);
    }
    const std::string id = FileWriter::GetUUID(), other = FileWriter::GetUUID();
    EXPECT(id != other && id.size() == 36 && id[14] == '4' && id[8] == '-' && std::string("89ab").find(id[19]) != std::string::npos);
    EXPECT(refuses([] { FileWriter f("/no/such/folder/file", true); }));

    BitStream bits;
    bits.Write(5, 3);
    bits.Write(0x123456789abcdef0u, 64);
    bits.ByteAlign();
    bits.Write(0x7fff, 8);
    std::stringstream s;
    FileWriter f(&s, true);
    WriteBitStreamToFile(bits, f);
    EXPECT(bits.GetBufferSize() == 10 && s.str() == std::string("\xa2\x46\x8a\xcf\x13\x57\x9b\xde\x00\xff", 10));

    // Data of the program, found again by the functions for the PS3.
    Words first, second;
    first.words = { 1, 2, 3 }, first.hash = GenerateNameHash("first"), first.alignment = 4;
    second.words = { 77 }, second.hash = GenerateNameHash("second"), second.alignment = 32;
    CustomDataTable table;
    table.m_CustomDataEntries = { &first, &second };
    std::stringstream t(std::ios::in | std::ios::out | std::ios::binary);
    FileWriter w(&t, false);
    ExportCustomDataTable(w, &table);
    const Block b(t.str());
    const EdgeAnimCustomDataTable *const c = (const EdgeAnimCustomDataTable *)b.at;
    const uint32_t *const one = (const uint32_t *)edgeAnimCustomDataChunk(c, first.hash), *const two = (const uint32_t *)edgeAnimCustomDataChunk(c, second.hash);
    EXPECT(one && two && one[2] == 3 && two[0] == 77 && ((const uint8_t *)two - b.at) % 32 == 0 && !edgeAnimCustomDataChunk(c, 5));
    const uint32_t *const sizes = EDGE_OFFSET_GET_POINTER(const uint32_t, c->offsetEntrySizes);
    EXPECT(c->numEntries == 2 && sizes[0] == 12 && sizes[1] == 4);

    // Names.
    EXPECT(GenerateNameHash("Frown") == edgeAnimGenerateNameHash("Frown") && GenerateNameHash(std::string("Frown")) == edgeAnimGenerateNameHash("Frown"));
    const size_t count = GetNameHashList().m_HashListEntries.size();
    EXPECT(count == 3 && GetNameHashList().m_HashListEntries[2].m_hashString == "Frown");
    const EdgeAnimNameHashFunc same = [](const char *) { return 9u; };
    EXPECT(SetNameHashFunc(same) == NULL && GenerateNameHash("a") == 9 && GenerateNameHash("b") == 9);
    SetNameHashClashError(true);
    EXPECT(GenerateNameHash("a") == 9 && refuses([] { GenerateNameHash("b"); }) && refuses([] { GenerateNameHash("c"); }));
    SetNameHashClashError(false);
    EXPECT(SetNameHashFunc() == same && GetNameHashList().m_HashListEntries.empty());

    // Messages.
    message.clear();
    EXPECT(SetInfoLoggingFunc(keep_message) == NULL && SetWarningLoggingFunc(keep_message) == NULL);
    EXPECT(LogInfo("%d,", 12) == 3 && LogWarning("%s", "w") == 1 && message == "12,w");
    EXPECT(SetInfoLoggingFunc(NULL) == keep_message && SetWarningLoggingFunc(NULL) == keep_message);

    const auto parse = [](ArgParser &p, std::vector<std::string> args) {
        std::vector<char *> argv(1, (char *)"tool");
        for (std::string &a : args) argv.push_back(&a[0]);
        p.AddToken("in", 2);
        p.AddToken("fast", 0);
        return p.ParseArguments((int)argv.size(), argv.data());
    };
    ArgParser good, unknown, short_;
    EXPECT(parse(good, { "-fast", "-in", "a", "-b" }) && good.ArgumentExists("fast") && good.GetSubArgument("in", 1) == "-b" &&
           good.GetSubArgument("in", 2).empty() && good.GetSubArgument("in", -1).empty() && !good.ArgumentExists("out"));
    EXPECT(!parse(unknown, { "-slow" }) && !parse(short_, { "-in", "a" }) && !unknown.ArgumentExists("slow"));

    std::vector<UserChannelInfo> infos;
    std::vector<std::string> nodes, channels;
    ParseUserChannels(text_file("faceShapes.frown\r\n\n  lambert1.color.z [clamp01]\nsomething.else.y [clamp01, minmax]\na.b.c.w\nc.x\n"), infos, &nodes, &channels);
    EXPECT(infos.size() == 5 && (nodes == std::vector<std::string>{ "faceShapes", "lambert1", "something", "a.b", "c" }) &&
           (channels == std::vector<std::string>{ "frown", "color", "else", "c", "x" }));
    if (infos.size() == 5)
        EXPECT(infos[0].m_flags == 0 && infos[1].m_flags == 1 && infos[1].m_componentIndex == 2 && infos[2].m_flags == 3 &&
               infos[2].m_componentIndex == 1 && infos[3].m_componentIndex == 3 && infos[4].m_componentIndex == 0 &&
               infos[1].m_nodeNameHash == edgeAnimGenerateNameHash("lambert1") && infos[1].m_channelNameHash == edgeAnimGenerateNameHash("color"));
    for (const char *const wrong : { "node", "a.b [clamp01", "a.b [fast]", ".b", "a." })
        EXPECT(refuses([&] { ParseUserChannels(text_file(wrong), infos); }));
    EXPECT(refuses([&] { ParseUserChannels("/no/such/file", infos); }));
    result("files, names and arguments");
}

// ---- Skeletons ------------------------------------------------------------------------

Skeleton skeleton(uint32_t joints, uint32_t channels, bool identity = false)
{
    Skeleton s;
    s.m_numJoints = joints;
    s.m_numUserChannels = channels;
    s.m_locoJointIndex = joints ? below(joints) : 0;
    std::vector<uint32_t> order(joints);            // children can have smaller numbers
    for (uint32_t i = 0; i < joints; ++i) order[i] = i;
    std::shuffle(order.begin(), order.end(), engine);
    s.m_parentIndices.assign(joints, -1);
    const uint32_t chain = below(3);
    for (uint32_t i = 1; i < joints; ++i)
        s.m_parentIndices[order[i]] = below(12) == 0 ? -1 : (int)order[chain == 0 ? i - 1 : chain == 1 ? below(i) : i / 2];
    for (uint32_t i = 0; i < joints; ++i) {
        Joint j = { rotation(), vector(-3, 3), vector(0.5f, 2) };
        if (identity) j.m_rotation = { { { 0, 0, 0, 1 } } }, j.m_translation = {}, j.m_scale = { { { 1, 1, 1, 1 } } };
        j.m_translation[3] = j.m_scale[3] = 1;
        s.m_basePose.push_back(j);
        s.m_scaleCompensateFlags.push_back(below(4) == 0);
        s.m_jointNameHashes.push_back(GenerateNameHash("joint" + std::to_string(i)));
    }
    for (uint32_t i = 0; i < channels; ++i)
        s.m_userChannelInfoArray.push_back({ GenerateNameHash("node" + std::to_string(i / 4)), GenerateNameHash("color"), (unsigned char)(i % 4), (unsigned char)below(4) });
    return s;
}

std::string file_of(const Skeleton &s, bool big, uint32_t group = 4, CustomDataCallback callback = 0, void *data = 0)
{
    std::stringstream t(std::ios::in | std::ios::out | std::ios::binary);
    ExportSkeleton("skeleton", &t, s, big, group, callback, data);
    return t.str();
}

void skeletons()
{
    for (int round = 0; round < 200; ++round) {
        const Skeleton s = skeleton(round == 0 ? 0 : 1 + below(70), below(9));
        const uint32_t width = round < 100 ? 4 : 1u << below(5);
        std::vector<HierachyQuad> quads;
        std::vector<uint16_t> places;
        BuildSimdHierarchy(quads, places, s, width);
        const auto joint = [&](uint32_t p) { return quads[p / 4].m_index[p % 4]; };
        EXPECT(places.size() == s.m_numJoints);
        for (uint32_t j = 0; j < s.m_numJoints; ++j) {
            const uint32_t p = places[j];
            const int parent = s.m_parentIndices[j];
            EXPECT(p < 4 * quads.size() && joint(p) == (int)j && quads[p / 4].m_indexParent[p % 4] == parent);
            EXPECT(parent < 0 || places[(size_t)parent] / width < p / width);
        }
        for (uint32_t p = 0; p < 4 * quads.size(); ++p) {       // each group only once the same joint, or the last one again
            const uint32_t first = places[(size_t)joint(p)];
            EXPECT(first <= p && (first == p || p - first < std::max(width, 4u)));
        }

        // Part of it: a joint and all below.
        if (s.m_numJoints) {
            std::set<int> some;
            const int top = (int)below(s.m_numJoints);
            for (int j = 0; j < (int)s.m_numJoints; ++j)
                for (int p = j; p >= 0; p = s.m_parentIndices[(size_t)p])
                    if (p == top) some.insert(j);
            BuildPartialSimdHierarchy(quads, places, s, some, width);
            for (int j = 0; j < (int)s.m_numJoints; ++j) {
                const uint32_t p = places[(size_t)j];
                EXPECT((p == 0xffff) != (some.count(j) == 1));
                if (p == 0xffff) continue;
                EXPECT(joint(p) == j && (j == top || places[(size_t)s.m_parentIndices[(size_t)j]] / width < p / width));
            }
        }

        // The file for a program on this computer.
        const std::string little = file_of(s, false, width), big = file_of(s, true, width);
        const Block b(little);
        const EdgeAnimSkeleton *const f = (const EdgeAnimSkeleton *)b.at;
        EXPECT(f->tag == edgeAnimGetSkelTag() && f->sizeTotal == little.size() && f->numJoints == s.m_numJoints && f->locomotionJointIndex == s.m_locoJointIndex &&
               1u << f->flags == width && f->numUserChannels == s.m_numUserChannels);
        for (uint32_t j = 0; j < s.m_numJoints; ++j) {
            EXPECT(edgeAnimSkeletonGetJointIndexByName(f, ("joint" + std::to_string(j)).c_str()) == (int)j);
            EXPECT(edgeAnimSkeletonGetJointParent(f, (int)j) == s.m_parentIndices[j]);
            EXPECT(edgeAnimSkeletonGetScaleCompensationFlag(f, (int)j) == s.m_scaleCompensateFlags[j]);
        }
        for (uint32_t i = 0; i < s.m_numUserChannels; ++i) {
            const std::string node = "node" + std::to_string(i / 4);
            EXPECT(edgeAnimSkeletonGetUserChannelIndexByNameAndComponent(f, node.c_str(), "color", (uint8_t)(i % 4)) == (int)i);
            EXPECT((EDGE_OFFSET_GET_POINTER(const uint8_t, f->offsetUserChannelFlagsArray)[i] & 7) == s.m_userChannelInfoArray[i].m_flags);
        }
        // World joints with the kernel of the SPU, from this order of the joints.
        if (s.m_numJoints && width >= 4) {
            const size_t room = (s.m_numJoints + 3) / 4 * 4;
            std::vector<Joint> local(room + 1), world(room + 1);
            Joint *const l = (Joint *)(((uintptr_t)local.data() + 15) & ~(uintptr_t)15), *const o = (Joint *)(((uintptr_t)world.data() + 15) & ~(uintptr_t)15);
            alignas(16) Joint root = { { { { 0, 0, 0, 1 } } }, { { { 0, 0, 0, 1 } } }, { { { 1, 1, 1, 1 } } } };
            for (uint32_t j = 0; j < s.m_numJoints; ++j) {
                l[j] = s.m_basePose[j];
                l[j].m_scale = { { { 1, 1, 1, 1 } } };
            }
            ps3dk_anim::to_world((vf *)o, (const vf *)l, (const vf *)&root, f->jointLinkage, f->numJointLinkages);
            for (uint32_t j = 0; j < s.m_numJoints; ++j) {
                double v[3] = { 0, 0, 0 };
                for (int p = (int)j; p >= 0; p = s.m_parentIndices[(size_t)p]) {
                    const Joint &a = s.m_basePose[(size_t)p];
                    turn(v, { a.m_rotation[0], a.m_rotation[1], a.m_rotation[2], a.m_rotation[3] });
                    for (unsigned i = 0; i < 3; ++i) v[i] += a.m_translation[i];
                }
                for (unsigned i = 0; i < 3; ++i) EXPECT(std::fabs(v[i] - o[j].m_translation[i]) < 2e-4);
            }
        }
        // Back, from both byte orders.
        Skeleton again, other;
        const Block g(big);
        ExtractSkeleton(f, again);
        ExtractSkeleton((const EdgeAnimSkeleton *)g.at, other);
        EXPECT(file_of(again, true, width) == big && file_of(other, false, width) == little && again.m_parentIndices == s.m_parentIndices &&
               other.m_scaleCompensateFlags == s.m_scaleCompensateFlags);
    }
    // Data of the program, by a callback and after a way through the structure.
    Words words;
    words.words = { 11, 12 }, words.hash = 99, words.alignment = 16;
    CustomDataTable table;
    table.m_CustomDataEntries = { &words };
    Skeleton s = skeleton(9, 3);
    const std::string little = file_of(s, false, 4, ExportCustomDataTable, &table);
    const Block b(little);
    const EdgeAnimSkeleton *const f = (const EdgeAnimSkeleton *)b.at;
    const uint32_t *const found = (const uint32_t *)edgeAnimCustomDataChunk(EDGE_OFFSET_GET_POINTER(const EdgeAnimCustomDataTable, f->offsetCustomData), 99);
    EXPECT(found && found[1] == 12 && f->sizeCustomData == 48);
    EXPECT((const uint8_t *)EDGE_OFFSET_GET_POINTER(const uint8_t, f->offsetJointNameHashArray) - b.at + f->sizeNameHashes <= (ptrdiff_t)f->sizeTotal);
    Skeleton again;
    ExtractSkeleton(f, again);
    EXPECT(file_of(again, false) == little);

    s.m_parentIndices = { 1, 2, 0, -1, 3, 3, 3, 3, 3 };
    EXPECT(refuses([&] { file_of(s, true); }));
    s.m_parentIndices[0] = 9;
    EXPECT(refuses([&] { file_of(s, true); }));
    s.m_parentIndices[0] = -1;
    EXPECT(refuses([&] { file_of(s, true, 3); }) && !refuses([&] { file_of(s, true); }));
    s.m_basePose.pop_back();
    EXPECT(refuses([&] { file_of(s, true); }));
    EXPECT(refuses([&] { ExportSkeleton("/no/such/folder/file", skeleton(3, 0)); }));
    const uint32_t wrong[16] = {};
    EXPECT(refuses([&] { ExtractSkeleton((const EdgeAnimSkeleton *)wrong, s); }));
    result("skeletons");
}

// ---- Animations -----------------------------------------------------------------------

Float4 value_at(const std::vector<AnimationKeyframe> &keys, double time, bool turns, const Float4 &rest)
{
    if (keys.empty()) return rest;
    size_t i = 0;
    while (i + 1 < keys.size() && keys[i + 1].m_keyTime <= time) ++i;
    if (i + 1 == keys.size() || time <= keys[0].m_keyTime) return keys[i].m_keyData;
    const Float4 &a = keys[i].m_keyData, &b = keys[i + 1].m_keyData;
    const double f = (time - keys[i].m_keyTime) / ((double)keys[i + 1].m_keyTime - keys[i].m_keyTime);
    double wa = 1 - f, wb = f;
    if (turns) {
        const double dot = (double)a[0] * b[0] + (double)a[1] * b[1] + (double)a[2] * b[2] + (double)a[3] * b[3];
        const double angle = std::acos(std::min(1.0, std::fabs(dot)));
        if (angle > 1e-4) wa = std::sin(wa * angle) / std::sin(angle), wb = std::sin(wb * angle) / std::sin(angle);
        if (dot < 0) wb = -wb;
    }
    Float4 v;
    for (unsigned k = 0; k < 4; ++k) v[k] = (float)(a[k] * wa + b[k] * wb);
    return v;
}

// Between two rotations that are almost half a turn apart, rounding decides which way
// is the shorter one.  CLEAR: how far from that the two must be.
bool clear_way(const std::vector<AnimationKeyframe> &keys, double time, double clear)
{
    for (size_t i = 0; i + 1 < keys.size(); ++i)
        if (time > keys[i].m_keyTime && time < keys[i + 1].m_keyTime) {
            double dot = 0;
            for (unsigned k = 0; k < 4; ++k) dot += (double)keys[i].m_keyData[k] * keys[i + 1].m_keyData[k];
            if (std::fabs(dot) < clear) return false;
        }
    return true;
}

constexpr float PERIOD = 1 / 30.0f;

// KIND: 0 none, 1 one key, 2 the same value in all keys, 3 keys at some frames, 4 slow
// waves with a key in each frame, 5 keys between the frames.
std::vector<AnimationKeyframe> keys(uint32_t kind, uint32_t frames, float start, uint32_t what, const Float4 &rest)
{
    std::vector<AnimationKeyframe> out;
    const auto value = [&] { return what == 0 ? rotation() : what == 1 ? vector(-20, 20) : what == 2 ? vector(0.3f, 3) : vector(-1, 1, 1); };
    if (kind == 0) return out;
    const Float4 first = below(3) ? value() : rest, axis = value();
    if (kind == 1 || frames == 1) return { { start, first } };
    const float speed = any(0.01f, 0.2f);
    for (uint32_t f = 0; f < frames; ++f) {
        if (kind == 3 && f && f + 1 < frames && below(3)) continue;
        if (kind == 5 && below(2)) continue;
        Float4 v = kind == 2 ? first : value();
        if (kind == 4) {
            const float s = sinf(speed * (float)f);
            if (what == 0) {
                const float n = sqrtf(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
                for (unsigned i = 0; i < 3; ++i) v[i] = axis[i] / n * sinf(s);
                v[3] = cosf(s);
            } else {
                for (unsigned i = 0; i < 4; ++i) v[i] = first[i] + s * 0.2f * axis[i];
            }
        }
        out.push_back({ start + ((float)f + (kind == 5 ? 0.4f : 0)) * PERIOD, v });
    }
    if (out.empty()) out.push_back({ start, first });
    return out;
}

Animation animation(const Skeleton &s, uint32_t frames, bool whole_frames, float start)
{
    Animation a;
    a.m_startTime = start;
    a.m_endTime = start + (float)(frames - 1) * PERIOD;
    a.m_period = PERIOD;
    const bool weights = below(2);
    const auto kind = [&] { return below(whole_frames ? 5 : 6); };
    Float4 zero = {};
    for (uint32_t i = 0; i < s.m_numJoints; ++i) {
        if (below(6) == 0) continue;
        JointAnimation j;
        j.m_jointName = s.m_jointNameHashes[i];
        j.m_jointWeight = weights ? any(0, 1) : 1;
        j.m_rotationAnimation = keys(kind(), frames, start, 0, s.m_basePose[i].m_rotation);
        j.m_translationAnimation = keys(kind(), frames, start, 1, s.m_basePose[i].m_translation);
        j.m_scaleAnimation = keys(kind(), frames, start, 2, s.m_basePose[i].m_scale);
        a.m_jointAnimations.push_back(j);
    }
    std::shuffle(a.m_jointAnimations.begin(), a.m_jointAnimations.end(), engine);
    for (uint32_t i = 0; i < s.m_numUserChannels; ++i) {
        UserChannelAnimation u;
        u.m_weight = weights ? any(0, 1) : 1;
        u.m_animation = keys(kind(), frames, start, 3, zero);
        a.m_userChannelAnimations.push_back(u);
    }
    return a;
}

// Evaluates a file as a job does it.
struct Pose {
    std::vector<float> memory, channels;
    float *joints, *user;
};
Pose evaluate(const Block &b, const Skeleton &s, double time)
{
    Pose p;
    const size_t n = (s.m_numJoints + 4) / 4 * 4, u = (s.m_numUserChannels + 4) / 4 * 4;
    p.memory.resize(12 * n + 4);
    p.channels.resize(u + 4);
    p.joints = (float *)(((uintptr_t)p.memory.data() + 15) & ~(uintptr_t)15);
    p.user = (float *)(((uintptr_t)p.channels.data() + 15) & ~(uintptr_t)15);
    for (uint32_t j = 0; j < s.m_numJoints; ++j) memcpy(p.joints + 12 * j, &s.m_basePose[j], 48);
    const uint32_t info = 0x3c + b.u32(0x3c), places = 0x38 + b.u32(0x38), frame = (uint32_t)time;
    uint32_t set = 0;
    while (set + 2 < b.u16(0x12) && frame >= b.u16(info + 4 * (set + 1))) ++set;
    const uint32_t size = b.u32(places + 8 * set), from = b.u32(places + 8 * set + 4), header = b.u16(0x0c);
    EXPECT(header + b.u32(0x28) + size <= b.u16(0x14) && header % 16 == 0 && size % 16 == 0 && from % 16 == 0 && from + size <= b.size);
    // Only what the job loads.
    const Block head(std::string((const char *)b.at, header)), load(std::string((const char *)b.at + from, size));
    ps3dk_anim::evaluate((vf *)p.joints, p.user, head.at, load.at, b.u16(info + 4 * set + 2), frame - b.u16(info + 4 * set), (float)(time - frame));
    return p;
}

std::string file_of(const Animation &a, const Skeleton &s, const CompressionInfo &info, bool big, bool optimize, float tolerance,
                    CustomDataCallback callback = 0, void *data = 0)
{
    std::stringstream t(std::ios::in | std::ios::out | std::ios::binary);
    ExportAnimation("animation", &t, a, s, big, false, info, optimize, tolerance, callback, data);
    return t.str();
}
std::string file_of(const CompressedAnimation &c, bool big)
{
    std::stringstream t(std::ios::in | std::ios::out | std::ios::binary);
    ExportAnimation("animation", &t, c, big, false);
    return t.str();
}

// The largest errors of rotation, translation, scale and user channels.
void errors(float (&worst)[4], const Pose &p, const Animation &a, const Skeleton &s, double time, double clear = 0.01)
{
    std::vector<const JointAnimation *> of(s.m_numJoints);
    for (const JointAnimation &j : a.m_jointAnimations)
        for (uint32_t i = 0; i < s.m_numJoints; ++i)
            if (s.m_jointNameHashes[i] == j.m_jointName) of[i] = &j;
    const JointAnimation none;
    const auto more = [](float &to, float x) { to = std::isfinite(x) ? std::max(to, x) : INFINITY; };
    for (uint32_t i = 0; i < s.m_numJoints; ++i) {
        const JointAnimation &j = of[i] ? *of[i] : none;
        if (clear_way(j.m_rotationAnimation, time, clear))
            more(worst[0], QuatAbsError(p.joints + 12 * i, value_at(j.m_rotationAnimation, time, true, s.m_basePose[i].m_rotation).m_data));
        for (int k = 1; k < 3; ++k) {
            const Float4 want = value_at(k == 1 ? j.m_translationAnimation : j.m_scaleAnimation, time, false, k == 1 ? s.m_basePose[i].m_translation : s.m_basePose[i].m_scale);
            for (unsigned c = 0; c < 3; ++c) more(worst[k], std::fabs(p.joints[12 * i + 4 * (unsigned)k + c] - want[c]));
            EXPECT(p.joints[12 * i + 4 * (unsigned)k + 3] == 1);
        }
    }
    const Float4 zero = {};
    for (uint32_t i = 0; i < s.m_numUserChannels; ++i) {
        const Float4 want = i < a.m_userChannelAnimations.size() ? value_at(a.m_userChannelAnimations[i].m_animation, time, false, zero) : zero;
        more(worst[3], std::fabs(p.user[i] - want[0]));
    }
}

void animations()
{
    size_t bytes[2][3] = {};
    float worst_share = 0;
    for (int round = 0; round < 240; ++round) {
        const Skeleton s = skeleton(round == 0 ? 0 : 1 + below(40), below(10));
        const uint32_t frames = round % 10 == 0 ? 1 : round % 10 == 1 ? 2 : 2 + below(150);
        const bool whole = round % 4 != 0, optimize = round % 3 != 0;
        const float tolerance = round % 2 ? 0.001f : 0.02f, start = round % 5 ? 0 : any(-3, 3);
        Animation a = animation(s, frames, whole, start);
        if (round % 7 == 0) {
            a.m_enableLocoDelta = true;
            a.m_locoDeltaQuat = rotation(), a.m_locoDeltaTrans = vector(-3, 3);
        }
        for (int form = 0; form < 3; ++form) {
            CompressionInfo info;
            info.m_maxEvalBufferSize = 4096 + 16 * below(2000);
            float limit[4] = { form == 0 ? 1e-5f : 1e-4f, 1e-4f, 1e-5f, 1e-5f };
            if (form == 0) info.m_compressionTypeRotation = COMPRESSION_TYPE_NONE;
            if (form == 2) {
                info.m_compressionTypeRotation = info.m_compressionTypeTranslation = info.m_compressionTypeScale = info.m_compressionTypeUser = COMPRESSION_TYPE_BITPACKED;
                info.m_defaultToleranceRotation = limit[0] = 0.003f;
                info.m_defaultToleranceTranslation = limit[1] = 0.04f;
                info.m_jointTolerancesScale.assign(s.m_numJoints, limit[2] = 0.005f);
                info.m_userChannelTolerances.assign(s.m_numUserChannels, limit[3] = 0.002f);
            }
            std::string big, warned;
            try {
                message.clear();
                SetWarningLoggingFunc(keep_message);
                big = file_of(a, s, info, true, optimize, tolerance);
                SetWarningLoggingFunc(NULL);
                EXPECT(message.empty());
            } catch (const std::runtime_error &e) {
                printf("  %s\n", e.what());
                EXPECT(false);
                return;
            }
            bytes[optimize][form] += big.size();
            const Block b(big);
            EXPECT(b.u16(0x14) <= info.m_maxEvalBufferSize && b.u16(0x10) == frames && big.size() % 16 == 0);
            if (frames > 2) EXPECT(b.u16(0x12) >= 2);
            for (int i = 0; i < 12; ++i) {
                // Between two frames only if the keys are at frames.
                double time = i == 0 ? 0 : i == 1 ? frames - 1 : below(frames);
                if (whole && time < frames - 1) time += any(0, 0.999f);
                const Pose p = evaluate(b, s, time);
                float worst[4] = {};
                errors(worst, p, a, s, start + time * (double)PERIOD, form == 2 ? 0.5 : 0.01);
                for (int k = 0; k < 4; ++k) {
                    const float allowed = limit[k] + (optimize ? tolerance : 0) + (k == 1 ? 1e-4f : 2e-5f) + (whole ? 0 : 3e-4f);
                    worst_share = std::max(worst_share, worst[k] / allowed);
                    if (!(worst[k] <= allowed * 1.2f)) printf("  kind %d: %g, allowed %g (round %d, form %d)\n", k, worst[k], allowed, round, form);
                    EXPECT(worst[k] <= allowed * 1.2f);
                }
            }
            // To the structure and back, in both byte orders.
            CompressedAnimation c, d;
            ExtractAnimation((const EdgeAnimAnimation *)b.at, s, c);
            EXPECT(file_of(c, true) == big && c.m_evalBufferSizeRequired == b.u16(0x14) && c.m_numFrameSets == c.m_frameSets.size());
            const std::string little = file_of(c, false);
            const Block l(little);
            ExtractAnimation((const EdgeAnimAnimation *)l.at, s, d);
            EXPECT(little.size() == big.size() && file_of(d, true) == big && little == file_of(a, s, info, false, optimize, tolerance));
            const EdgeAnimAnimation *const f = (const EdgeAnimAnimation *)l.at;
            EXPECT(f->tag == edgeAnimGetAnimTag() && std::fabs(f->duration - (float)(frames - 1) * PERIOD) < 1e-5f && f->sampleFrequency == 30);
            if (f->sizeJointsWeightArray)
                for (const JointAnimation &j : a.m_jointAnimations)
                    for (uint32_t i = 0; i < s.m_numJoints; ++i)
                        if (s.m_jointNameHashes[i] == j.m_jointName) EXPECT(l.at[f->offsetJointsWeightArray + i] == (uint8_t)lroundf(255 * j.m_jointWeight));
            if (a.m_enableLocoDelta) {
                const float *const loco = EDGE_OFFSET_GET_POINTER(const float, f->offsetLocomotionDelta);
                EXPECT(loco && !memcmp(loco, &a.m_locoDeltaQuat, 16) && !memcmp(loco + 4, &a.m_locoDeltaTrans, 12) && loco[8] == 1);
            } else {
                EXPECT(!f->offsetLocomotionDelta);
            }
        }
    }
    printf("  240 animations: %zu KB as floats, %zu KB with 48 bit rotations, %zu KB bit-packed\n", (bytes[0][0] + bytes[1][0]) >> 10,
           (bytes[0][1] + bytes[1][1]) >> 10, (bytes[0][2] + bytes[1][2]) >> 10);
    printf("  the largest error is %.2f of the allowed one\n", worst_share);
    result("animations");
}

// What is smaller, and what is refused.
void choices()
{
    // A slow wave, a line, and a joint that stays in its base pose.
    Skeleton s = skeleton(3, 1, true);
    Animation a;
    a.m_endTime = 10;
    a.m_numFrames = 301;
    a.m_jointAnimations.resize(3);
    for (int f = 0; f <= 300; ++f) {
        const float t = (float)f * PERIOD, w = 0.5f * sinf(t);
        a.m_jointAnimations[0].m_rotationAnimation.push_back({ t, { { { sinf(w), 0, 0, cosf(w) } } } });
        a.m_jointAnimations[1].m_translationAnimation.push_back({ t, { { { t, -2 * t, 3, 0 } } } });
        a.m_jointAnimations[2].m_rotationAnimation.push_back({ t, { { { 0, 0, 0, -1 } } } });
        a.m_jointAnimations[2].m_scaleAnimation.push_back({ t, { { { 2, 2, 2, 0 } } } });
    }
    CompressionInfo info;
    const std::string all = file_of(a, s, info, true, false, 0), few = file_of(a, s, info, true, true, 0.001f);
    const Block b(few);
    // Constant: the scale.  Moving: one rotation, one translation.  Nothing of the base pose.
    EXPECT(b.u16(0x16) == 0 && b.u16(0x18) == 0 && b.u16(0x1a) == 1 && b.u16(0x1e) == 1 && b.u16(0x20) == 1 && b.u16(0x22) == 0 && b.u16(0x24) == 0);
    EXPECT(all.size() > 5000 && few.size() < 700);
    printf("  a wave and a line of 10 seconds: %zu bytes with all keys, %zu without those that are not needed\n", all.size(), few.size());

    info.m_compressionTypeRotation = info.m_compressionTypeTranslation = COMPRESSION_TYPE_BITPACKED;
    info.m_defaultToleranceTranslation = 0.05f;
    EXPECT(file_of(a, s, info, true, false, 0).size() < all.size() / 2);
    // Each component is almost 0 in one of the keys: none can be left out without a loss.
    Animation hard;
    hard.m_jointAnimations.resize(1);
    for (unsigned i = 0; i < 4; ++i) {
        Float4 q = { { { 0.5f, 0.5f, 0.5f, 0.5f } } };
        q[i] = 1e-4f, q[(i + 1) % 4] = sqrtf(0.5f);
        hard.m_jointAnimations[0].m_rotationAnimation.push_back({ (float)i, q });
    }
    std::vector<KeyframePackingSpec> hard_specs;
    std::vector<float> exact(1, 1e-6f);
    message.clear();
    SetWarningLoggingFunc(keep_message);
    FindBestPackingSpecRotations(hard_specs, hard, exact);
    EXPECT(message.find("the tolerance is") != std::string::npos && hard_specs.size() == 1);
    message.clear();
    a.m_numFrames = 12;
    file_of(a, s, CompressionInfo(), true, false, 0);
    EXPECT(message.find("m_numFrames") != std::string::npos);
    SetWarningLoggingFunc(NULL);
    a.m_numFrames = 300;

    // The public searches.
    KeyframePackingSpec spec;
    std::vector<KeyframePackingSpec> specs;
    std::vector<float> none, three(3, 0.1f), two(2, 0.1f);
    FindBestPackingSpecRotations(specs, a, none);
    EXPECT(specs.size() == 2 && specs[1].GetNumBits() == 0);
    FindBestPackingSpecScales(specs, a, three);
    EXPECT(specs.size() == 1);
    FindBestPackingSpecTranslations(specs, a, three);
    EXPECT(specs.size() == 1 && specs[0].GetNumBits() > 10);
    EXPECT(refuses([&] { FindBestPackingSpecTranslations(specs, a, two); }));
    FindBestPackingSpecConstRotations(spec, a, 0.001f);
    EXPECT(spec.GetNumBits() == 0);
    FindBestPackingSpecConstTranslations(spec, a, 0.001f);
    FindBestPackingSpecConstScales(spec, a, 0.001f);
    FindBestPackingSpecConstUserChannels(spec, a, 0.001f);
    FindBestPackingSpecUserChannels(specs, a, none);
    EXPECT(specs.empty());

    // Files with a name, data of the program, and text about it.
    Words words;
    words.words = { 5 }, words.hash = 3, words.alignment = 16;
    CustomDataTable table;
    table.m_CustomDataEntries = { &words };
    const std::string name = text_file("");
    const auto read = [](const std::string &n) {
        std::ifstream f(n.c_str(), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    };
    ExportAnimation(name, a, s, false, true, CompressionInfo(), true, 0.001f, ExportCustomDataTable, &table);
    const Block named(read(name));
    const EdgeAnimAnimation *const f = (const EdgeAnimAnimation *)named.at;
    const uint32_t *const found = (const uint32_t *)edgeAnimCustomDataChunk(EDGE_OFFSET_GET_POINTER(const EdgeAnimCustomDataTable, f->offsetCustomData), 3);
    EXPECT(found && *found == 5 && read(name + ".txt").find("rotations: 0, 1, ") != std::string::npos);
    CompressedAnimation c;
    ExtractAnimation(f, s, c);
    EXPECT(file_of(c, false) == read(name));
    ExportSkeleton(name, s);
    EXPECT(read(name) == file_of(s, true));
    ExportAnimation(name, c, false, false);
    EXPECT(read(name) == file_of(c, false));

    const auto fails = [&](const std::function<void(Animation &, CompressionInfo &, Skeleton &)> &change) {
        Animation x = a;
        CompressionInfo i;
        Skeleton k = s;
        change(x, i, k);
        return refuses([&] { file_of(x, k, i, true, true, 0.001f); });
    };
    EXPECT(!fails([](Animation &, CompressionInfo &, Skeleton &) {}));
    EXPECT(fails([](Animation &, CompressionInfo &i, Skeleton &) { i.m_maxEvalBufferSize = 256; }));
    EXPECT(fails([](Animation &, CompressionInfo &i, Skeleton &) { i.m_compressionTypeScale = COMPRESSION_TYPE_SMALLEST_3; }));
    EXPECT(fails([](Animation &, CompressionInfo &i, Skeleton &) { i.m_compressionTypeTranslation = COMPRESSION_TYPE_BITPACKED, i.m_jointTolerancesTranslation.assign(1, 1.0f); }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_period = 0; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_period = 1e-5f; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_endTime = -1; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_jointAnimations[0].m_rotationAnimation[4].m_keyTime = 0; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_jointAnimations[0].m_rotationAnimation[4].m_keyData = {}; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_jointAnimations[1].m_translationAnimation[4].m_keyData[1] = NAN; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_jointAnimations[1].m_jointName = 1234; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &k) { x.m_jointAnimations[1].m_jointName = k.m_jointNameHashes[0]; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_jointAnimations[1].m_jointWeight = 1.5f; }));
    EXPECT(fails([](Animation &x, CompressionInfo &, Skeleton &) { x.m_jointAnimations.resize(4); }));
    EXPECT(fails([](Animation &, CompressionInfo &, Skeleton &k) { k.m_basePose.pop_back(); }));
    EXPECT(refuses([&] { ExtractAnimation(f, skeleton(2, 1), c); }));
    c.m_constSRaw.clear();
    EXPECT(refuses([&] { file_of(c, true); }));
    result("choices and wrong arguments");
}

// What cannot be in a file stops with a message about it.
void refusals()
{
    const auto says = [](const char *text, const std::function<void()> &action) {
        const bool good = refuses(action) && message.find(text) != std::string::npos;
        if (!good) printf("  no \"%s\", but \"%s\"\n", text, message.c_str());
        return good;
    };
    const Skeleton s = skeleton(6, 2);
    Animation a = animation(s, 40, true, 0);
    a.m_jointAnimations.resize(1);
    a.m_jointAnimations[0].m_jointName = s.m_jointNameHashes[3];
    a.m_jointAnimations[0].m_rotationAnimation = { { 0, rotation() }, { 1, rotation() } };
    a.m_jointAnimations[0].m_translationAnimation = { { 0, vector(5, 6) } };
    a.m_jointAnimations[0].m_scaleAnimation.clear();
    a.m_userChannelAnimations.clear();
    a.m_endTime = 1;
    CompressionInfo info;
    info.m_compressionTypeRotation = COMPRESSION_TYPE_BITPACKED;

    // Skeletons.
    const auto skeleton_says = [&](const char *text, const std::function<void(Skeleton &)> &change) {
        Skeleton x = s;
        change(x);
        return says(text, [&] { file_of(x, true); });
    };
    EXPECT(skeleton_says("joints and", [](Skeleton &x) { x = Skeleton(); x.m_numJoints = 0x8000; }));
    EXPECT(skeleton_says("locomotion joint", [](Skeleton &x) { x.m_locoJointIndex = 0x10000; }));
    EXPECT(skeleton_says("the component 4", [](Skeleton &x) { x.m_userChannelInfoArray[1].m_componentIndex = 4; }));
    EXPECT(says("no stream", [&] { ExportSkeleton("x", (std::ostream *)0, s, true); }));
    std::vector<HierachyQuad> quads;
    std::vector<uint16_t> places;
    for (const int joint : { -1, 6 })
        EXPECT(says("there is no joint", [&] { BuildPartialSimdHierarchy(quads, places, s, std::set<int>{ joint }); }));
    Skeleton chain = skeleton(1, 0, true);          // each joint needs a group of its own
    chain.m_numJoints = 9000;
    chain.m_basePose.resize(9000, chain.m_basePose[0]);
    chain.m_jointNameHashes.resize(9000);
    chain.m_scaleCompensateFlags.resize(9000);
    for (int i = 1; i < 9000; ++i) chain.m_parentIndices.push_back(i - 1);
    EXPECT(says("one after the other", [&] { file_of(chain, true, 16); }) && !refuses([&] { file_of(chain, true, 4); }));
    std::string file = file_of(s, true);
    file[0x40] = 0x12;                              // the first joint
    Skeleton back;
    EXPECT(says("names joint", [&] { ExtractSkeleton((const EdgeAnimSkeleton *)Block(file).at, back); }));
    std::vector<UserChannelInfo> infos;
    EXPECT(says("no ] at the end", [&] { ParseUserChannels(text_file("a.b [clamp01"), infos); }));

    // Animations.
    const auto animation_says = [&](const char *text, const std::function<void(Animation &)> &change) {
        Animation x = a;
        change(x);
        return says(text, [&] { file_of(x, s, info, true, true, 0.001f); });
    };
    EXPECT(!refuses([&] { file_of(a, s, info, true, true, 0.001f); }));
    EXPECT(animation_says("65535 are possible", [](Animation &x) { x.m_endTime = 2300; }));
    Skeleton other = s;                             // the first animation by its name, the second by its place
    other.m_userChannelInfoArray[1].m_nodeNameHash = 77;
    Animation twice = a;
    twice.m_userChannelAnimations.resize(2);
    twice.m_userChannelAnimations[0].m_nodeName = 77;
    twice.m_userChannelAnimations[0].m_channelName = other.m_userChannelInfoArray[1].m_channelNameHash;
    EXPECT(says("user channel 1 has two", [&] { file_of(twice, other, info, true, true, 0.001f); }));
    EXPECT(says("the tolerance -1", [&] { file_of(a, s, info, true, true, -1); }));
    EXPECT(says("no stream", [&] { ExportAnimation("x", (std::ostream *)0, a, s, true, false, info); }));
    EXPECT(says("not a finite number", [] { ComputePeriod({ 0, 1, NAN }); }));
    EXPECT(says("not a finite number", [&] {
        Animation x = a;
        x.m_jointAnimations[0].m_translationAnimation[0].m_keyData[0] = INFINITY;
        KeyframePackingSpec spec;
        FindBestPackingSpecConstTranslations(spec, x, 0.1f);
    }));
    // More room than a file can ask for is no error.
    Animation noise = a;
    noise.m_jointAnimations[0].m_rotationAnimation.clear();
    noise.m_endTime = 20000 * PERIOD;
    for (int i = 0; i <= 20000; ++i) noise.m_jointAnimations[0].m_rotationAnimation.push_back({ (float)i * PERIOD, rotation() });
    CompressionInfo large;
    large.m_maxEvalBufferSize = 1 << 20;
    const Block sets(file_of(noise, s, large, true, false, 0));
    EXPECT(sets.u16(0x14) > 0xf000 && sets.u16(0x12) == 3);

    // The smallest buffer that is enough, and one a little smaller, also for one frame.
    for (const uint32_t frames : { 1u, 2u, 90u }) {
        Animation x = a;
        x.m_endTime = (float)(frames - 1) * PERIOD;
        CompressionInfo tight = info;
        tight.m_maxEvalBufferSize = 4096;
        const uint32_t whole = Block(file_of(x, s, tight, true, true, 0.001f)).u16(0x14);
        uint32_t least = 4096;                      // all frame sets with two frames only
        while (least > 16 && !refuses([&] { tight.m_maxEvalBufferSize = least - 16; file_of(x, s, tight, true, true, 0.001f); })) least -= 16;
        EXPECT(message.find("evaluation buffer is too small") != std::string::npos);
        tight.m_maxEvalBufferSize = least;
        EXPECT(Block(file_of(x, s, tight, true, true, 0.001f)).u16(0x14) <= least && least <= whole && least > 128);
        if (frames < 3) EXPECT(least == whole);
    }

    EXPECT(says("the scale 0", [&] {
        Animation zero = a, delta;
        zero.m_jointAnimations[0].m_scaleAnimation = { { 0, { { { 1, 0, 1, 0 } } } } };
        GenerateAdditiveAnimation(delta, zero, a, s, false);
    }));

    // Compressed animations that a program has changed.
    CompressedAnimation good;
    const Block source(file_of(a, s, info, true, false, 0));
    ExtractAnimation((const EdgeAnimAnimation *)source.at, s, good);
    const auto compressed_says = [&](const char *text, const std::function<void(CompressedAnimation &)> &change) {
        CompressedAnimation x = good;
        change(x);
        return says(text, [&] { file_of(x, true); });
    };
    EXPECT(good.m_numAnimRChannels == 1 && good.m_numConstTChannels == 1 && good.m_frameSets.size() == 2 && !refuses([&] { file_of(good, true); }));
    EXPECT(compressed_says("values in an array", [](CompressedAnimation &x) { x.m_constTRaw.push_back(Float4()); }));
    EXPECT(compressed_says("number of tracks", [](CompressedAnimation &x) { ++x.m_numConstTChannels; }));
    EXPECT(compressed_says("packing descriptions", [](CompressedAnimation &x) { x.m_packingSpecsR.pop_back(); }));
    EXPECT(compressed_says("a track belongs to", [](CompressedAnimation &x) { x.m_animRChannels[0] = 6; }));
    EXPECT(compressed_says("places of its keys", [](CompressedAnimation &x) { x.m_frameSets[0].m_intraBits.Write(0, 8); }));
    EXPECT(compressed_says("frame sets", [](CompressedAnimation &x) { x.m_frameSets.pop_back(); x.m_numFrameSets = 1; }));
    EXPECT(compressed_says("joints", [](CompressedAnimation &x) { x.m_numFrames = 0; }));
    EXPECT(compressed_says("one weight for each", [](CompressedAnimation &x) { x.m_enableWeights = true; x.m_jointWeights.clear(); }));
    EXPECT(compressed_says("the header of an animation", [](CompressedAnimation &x) {
        x.m_numJoints = 8192;
        x.m_numConstTChannels = 6000;
        x.m_constTChannels.assign(6000, 1);
        x.m_constTRaw.assign(6000, Float4());
        x.m_jointWeights.assign(8192, 255);
    }));
    EXPECT(compressed_says("bytes for its evaluation", [](CompressedAnimation &x) {
        x.m_numJoints = 8192;
        x.m_numConstTChannels = 4200;
        x.m_constTChannels.assign(4200, 1);
        x.m_constTRaw.assign(4200, Float4());
        x.m_enableWeights = true;
        x.m_jointWeights.assign(8192, 1);
        x.m_userChannelWeights.assign(x.m_numUserChannels, 1);
    }));
    EXPECT(compressed_says("is too large", [](CompressedAnimation &x) {
        const uint32_t keys = 5000, first = x.m_frameSets[0].m_baseFrame;
        x.m_numFrames = keys + 2;
        CompressedFrameSet &f = x.m_frameSets[0];
        f.m_numIntraFrames = keys;
        f.m_intraBits = BitStream();
        for (uint32_t i = 0; i < keys; ++i) f.m_intraBits.Write(1, 1);
        x.m_frameSets[1].m_baseFrame = first + keys + 1;
        x.m_compressionInfo.m_compressionTypeRotation = COMPRESSION_TYPE_NONE;
        f.m_initialRRaw.assign(1, Float4()), f.m_intraRRaw.assign(keys, Float4()), x.m_frameSets[1].m_initialRRaw.assign(1, Float4());
    }));
    EXPECT(says("no stream", [&] { ExportAnimation("x", (std::ostream *)0, good, true, false); }));
    uint32_t wrong[32] = {};
    EXPECT(says("not an animation", [&] { ExtractAnimation((const EdgeAnimAnimation *)wrong, s, good); }));
    file.assign((const char *)source.at, source.size);
    memset(&file[0x50], 0, 4);
    EXPECT(says("no packing descriptions", [&] { ExtractAnimation((const EdgeAnimAnimation *)Block(file).at, s, good); }));

    // Streams and labels.
    EXPECT(says("65 bits", [] { BitStream().Write(0, 65); }));
    EXPECT(says("no stream", [] { FileWriter f((std::ostream *)0, true); }));
    EXPECT(says("cannot align", [] { std::stringstream t; FileWriter(&t, true).Align(0); }));
    EXPECT(says("more than 16 bits", [] {
        std::stringstream t(std::ios::in | std::ios::out | std::ios::binary);
        FileWriter f(&t, true);
        f.WriteOffset16("far");
        f.Label("far", 0x8000);
        f.PatchOffsets();
    }));
    EXPECT(says("no table", [] { std::stringstream t; FileWriter f(&t, true); ExportCustomDataTable(f, 0); }));
#ifdef __linux__
    EXPECT(says("cannot write", [&] { ExportSkeleton("/dev/full", s); }));
    EXPECT(says("cannot write", [] { FileWriter f("/dev/full", true); f.Write(1u); f.Close(); }));
#endif
    result("refusals");
}

// base + delta is the animation, with the kernel of the SPU.
void additive()
{
    for (int round = 0; round < 60; ++round) {
        const Skeleton s = skeleton(1 + below(20), below(5));
        const bool first_frame = round & 1;
        const uint32_t frames = 2 + below(60);
        const Animation base = animation(s, frames, true, round % 3 ? 0 : 1.5f);
        Animation a = animation(s, frames, true, 0), delta;
        GenerateAdditiveAnimation(delta, base, a, s, first_frame);
        CompressionInfo info;
        info.m_compressionTypeRotation = COMPRESSION_TYPE_NONE;
        info.m_maxEvalBufferSize = 60000;
        const Block db(file_of(delta, s, info, true, false, 0)), bb(file_of(base, s, info, true, false, 0));
        for (int i = 0; i < 8; ++i) {
            const uint32_t frame = below(frames);
            const Pose d = evaluate(db, s, frame), b = evaluate(bb, s, first_frame ? 0 : frame);
            Pose sum = b;
            sum.joints = (float *)(((uintptr_t)sum.memory.data() + 15) & ~(uintptr_t)15);
            sum.user = (float *)(((uintptr_t)sum.channels.data() + 15) & ~(uintptr_t)15);
            alignas(16) uint8_t weights[64], out[64];
            memset(weights, 255, sizeof weights);
            ps3dk_anim::blend_relative((vf *)sum.joints, out, (const vf *)b.joints, weights, (const vf *)d.joints, weights, 1, ps3dk_anim::Relative::delta, s.m_numJoints);
            for (uint32_t u = 0; u < s.m_numUserChannels; ++u) sum.user[u] = b.user[u] + d.user[u];
            for (uint32_t j = 0; j < s.m_numJoints; ++j) sum.joints[12 * j + 7] = sum.joints[12 * j + 11] = 1;
            float worst[4] = {};
            errors(worst, sum, a, s, frame * (double)PERIOD);
            EXPECT(worst[0] < 2e-4f && worst[1] < 2e-4f && worst[2] < 1e-4f && worst[3] < 2e-5f);
        }
        // In place.
        Animation same = base;
        GenerateAdditiveAnimation(same, same, a, s, first_frame);
        EXPECT(file_of(same, s, info, true, false, 0) == std::string((const char *)db.at, db.size));
    }
    // Far from 0 the times are coarse: all keys of the animation must stay.
    for (const float start : { 0.0f, 10000.0f, 200000.0f }) {
        const Skeleton s = skeleton(1, 0, true);
        const float period = 1 / 32.0f;
        Animation base, a, delta;
        a.m_startTime = start, a.m_endTime = start + 4 * period, a.m_period = period;
        a.m_jointAnimations.resize(1);
        for (int i = 0; i < 5; ++i) a.m_jointAnimations[0].m_translationAnimation.push_back({ start + (float)i * period, { { { (float)(i & 1), 0, 0, 0 } } } });
        base.m_endTime = 4 * period, base.m_period = period;
        base.m_jointAnimations.resize(1);
        base.m_jointAnimations[0].m_translationAnimation = { { 0, { { { 1, 1, 1, 0 } } } }, { 4 * period, { { { 1, 1, 1, 0 } } } } };
        base.m_jointAnimations[0].m_rotationAnimation = { { 0, rotation() }, { 4 * period, rotation() } };
        for (const bool first_frame : { false, true }) {
            GenerateAdditiveAnimation(delta, base, a, s, first_frame);
            const std::vector<AnimationKeyframe> &moves = delta.m_jointAnimations[0].m_translationAnimation;
            EXPECT(moves.size() == 5 && delta.m_jointAnimations[0].m_rotationAnimation.size() == (first_frame ? 1 : 5));
            for (size_t i = 0; i < moves.size(); ++i)
                EXPECT(moves[i].m_keyTime == start + (float)i * period && moves[i].m_keyData[0] == (float)(i & 1) - 1);
        }
    }
    // A base far from 0 and a key between two frames: the keys of the base stay.
    for (const float base_start : { 0.0f, 10000.0f, 200000.0f }) {
        const Skeleton s = skeleton(1, 0, true);
        const float period = 1 / 32.0f;
        Animation base, a, delta;
        base.m_startTime = base_start, base.m_endTime = base_start + 2 * period, base.m_period = period;
        a.m_endTime = 2 * period, a.m_period = period;
        base.m_jointAnimations.resize(1), a.m_jointAnimations.resize(1);
        for (int i = 0; i < 3; ++i) {
            const float time = base_start + (float)i * period, peak = (float)(i & 1);
            base.m_jointAnimations[0].m_translationAnimation.push_back({ time, { { { peak, 0, 0, 0 } } } });
            base.m_jointAnimations[0].m_scaleAnimation.push_back({ time, { { { 1 + peak, 1, 1, 0 } } } });
        }
        a.m_jointAnimations[0].m_translationAnimation = { { 1.25f * period, { { { 0, 0, 0, 0 } } } } };
        a.m_jointAnimations[0].m_scaleAnimation = { { 1.25f * period, { { { 1, 1, 1, 0 } } } } };
        GenerateAdditiveAnimation(delta, base, a, s, false);
        CompressionInfo info;
        info.m_maxEvalBufferSize = 4096;
        const Block file(file_of(delta, s, info, true, false, 0));
        for (uint32_t f = 0; f < 3; ++f) {
            const Pose d = evaluate(file, s, f);
            EXPECT(std::fabs(d.joints[4] + (float)(f & 1)) < 1e-5f && std::fabs(d.joints[8] - (f & 1 ? 0.5f : 1.0f)) < 1e-5f);
        }
    }
    result("additive animations");
}

} // namespace

int main()
{
    setvbuf(stdout, NULL, _IONBF, 0);
    files();
    numbers();
    skeletons();
    animations();
    choices();
    refusals();
    additive();
    return any_failed;
}
