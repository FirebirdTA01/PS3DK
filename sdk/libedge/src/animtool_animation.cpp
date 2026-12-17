// libedgeanimtool: animations.  docs/edge-animation.md has the format.
#include "animtool.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>

using namespace ps3dk_animtool;

namespace {

constexpr uint32_t HEADER = 0x60, SET_HEADER = 16, LONGEST_SEGMENT = 512;
constexpr float SAME = 1e-6f;

// ---- Curves -------------------------------------------------------------------------

// As the evaluation does it.
void between(Float4 &to, const Float4 &a, const Float4 &b, double f, Kind kind)
{
    double wa = 1 - f, wb = f;
    if (kind == ROTATION) {
        double dot = 0;
        for (unsigned i = 0; i < 4; ++i) dot += (double)a[i] * b[i];
        const double sign = dot < 0 ? -1 : 1, angle = std::acos(std::min(1.0, dot * sign));
        if (angle > 1e-4) {
            wa = std::sin(wa * angle) / std::sin(angle);
            wb = std::sin(wb * angle) / std::sin(angle);
        }
        wb *= sign;
    }
    Float4 r;
    for (unsigned i = 0; i < 4; ++i) r[i] = (float)(a[i] * wa + b[i] * wb);
    to = r;
}

bool near(const Float4 &a, const Float4 &b, Kind kind, float limit)
{
    if (kind == ROTATION) return QuatAbsError(a.m_data, b.m_data) <= limit;
    for (unsigned i = 0; i < width(kind); ++i)
        if (!(std::fabs(a[i] - b[i]) <= limit)) return false;
    return true;
}

Float4 make(float x, float y, float z, float w)
{
    Float4 v;
    v[0] = x, v[1] = y, v[2] = z, v[3] = w;
    return v;
}

Float4 checked(const AnimationKeyframe &k, Kind kind)
{
    Float4 v = k.m_keyData;
    double length = 0;
    for (unsigned i = 0; i < 4; ++i) {
        if (i >= width(kind)) v[i] = 0;
        else if (!std::isfinite(v[i])) fail("the key at %g seconds is not a finite number", k.m_keyTime);
        length += (double)v[i] * v[i];
    }
    if (kind == ROTATION) {
        if (!(length > 1e-12)) fail("the rotation at %g seconds has no direction", k.m_keyTime);
        for (unsigned i = 0; i < 4; ++i) v[i] = (float)(v[i] / std::sqrt(length));
    }
    return v;
}

// The value at a time; before the first key and after the last one it stays the same.
class Curve {
public:
    Curve(const std::vector<AnimationKeyframe> &keys, Kind kind) : kind(kind), keys(keys)
    {
        for (size_t i = 0; i < keys.size(); ++i) {
            if (!std::isfinite(keys[i].m_keyTime) || (i && keys[i].m_keyTime < keys[i - 1].m_keyTime))
                fail("the keys are not in the order of their times, at %g seconds", keys[i].m_keyTime);
            values.push_back(checked(keys[i], kind));
        }
    }
    Float4 at(double time) const
    {
        const size_t next = (size_t)(std::upper_bound(keys.begin(), keys.end(), time,
            [](double t, const AnimationKeyframe &k) { return t < k.m_keyTime; }) - keys.begin());
        if (next == 0) return values.front();
        if (next == keys.size()) return values.back();
        const double from = keys[next - 1].m_keyTime, to = keys[next].m_keyTime;
        Float4 v;
        between(v, values[next - 1], values[next], (time - from) / (to - from), kind);
        return v;
    }
    const Kind kind;
    const std::vector<AnimationKeyframe> &keys;
    std::vector<Float4> values;
};

// One value for each frame, or one only: constant.
struct Track {
    uint16_t index;
    std::vector<Float4> values;
    std::vector<uint8_t> stored;
    KeyframePackingSpec spec;
    bool moving() const { return values.size() > 1; }
};

Track sampled(const Curve &curve, uint32_t index, const Animation &a, uint32_t frames)
{
    Track t = { (uint16_t)index, std::vector<Float4>(frames), std::vector<uint8_t>(frames, 0), KeyframePackingSpec() };
    for (uint32_t f = 0; f < frames; ++f) t.values[f] = curve.at(a.m_startTime + (double)f * a.m_period);
    bool between_frames = false;
    for (size_t i = 0; i < curve.keys.size() && a.m_period > 0; ++i) {
        const double place = ((double)curve.keys[i].m_keyTime - a.m_startTime) / a.m_period, frame = std::round(place);
        if (frame < 0 || frame >= frames) continue;
        if (std::fabs(place - frame) > 0.01) {
            between_frames = true;
            continue;
        }
        t.values[(size_t)frame] = curve.values[i];
        t.stored[(size_t)frame] = 1;
    }
    if (between_frames) std::fill(t.stored.begin(), t.stored.end(), 1);
    t.stored.front() = t.stored.back() = 1;
    return t;
}

// Keeps only the keys that are needed for an error up to LIMIT.
void reduce(Track &t, Kind kind, float limit)
{
    const uint32_t last = (uint32_t)t.values.size() - 1;
    const auto good = [&](uint32_t a, uint32_t b) {
        for (uint32_t f = a + 1; f < b; ++f) {
            Float4 v;
            between(v, t.values[a], t.values[b], (double)(f - a) / (b - a), kind);
            if (!near(v, t.values[f], kind, limit)) return false;
        }
        return true;
    };
    std::fill(t.stored.begin(), t.stored.end(), 0);
    t.stored[0] = 1;
    for (uint32_t from = 0; from < last;) {
        uint32_t to = from + 1;
        while (to < last && to - from < LONGEST_SEGMENT && good(from, to + 1)) ++to;
        t.stored[to] = 1;
        from = to;
    }
}

// The frames without a key get the value that the evaluation will find there.  So a
// frame set can begin at any frame, and the curve stays the same.
void follow_keys(Track &t, Kind kind)
{
    for (uint32_t from = 0, f = 1; f < t.values.size(); ++f) {
        if (!t.stored[f]) continue;
        for (uint32_t i = from + 1; i < f; ++i) between(t.values[i], t.values[from], t.values[f], (double)(i - from) / (f - from), kind);
        from = f;
    }
}

// ---- The four kinds -----------------------------------------------------------------

// The arrays of one kind, so that the code is there once.
template <typename C> struct Parts {
    C &c;
    auto &still(int k) const { return k == 0 ? c.m_constRChannels : k == 1 ? c.m_constTChannels : k == 2 ? c.m_constSChannels : c.m_constUChannels; }
    auto &moving(int k) const { return k == 0 ? c.m_animRChannels : k == 1 ? c.m_animTChannels : k == 2 ? c.m_animSChannels : c.m_animUChannels; }
    auto &stills(int k) const { return k == 0 ? c.m_numConstRChannels : k == 1 ? c.m_numConstTChannels : k == 2 ? c.m_numConstSChannels : c.m_numConstUChannels; }
    auto &movings(int k) const { return k == 0 ? c.m_numAnimRChannels : k == 1 ? c.m_numAnimTChannels : k == 2 ? c.m_numAnimSChannels : c.m_numAnimUChannels; }
    auto &specs(int k) const { return k == 0 ? c.m_packingSpecsR : k == 1 ? c.m_packingSpecsT : k == 2 ? c.m_packingSpecsS : c.m_packingSpecsU; }
    auto &type(int k) const
    {
        auto &i = c.m_compressionInfo;
        return k == 0 ? i.m_compressionTypeRotation : k == 1 ? i.m_compressionTypeTranslation : k == 2 ? i.m_compressionTypeScale : i.m_compressionTypeUser;
    }
};
template <typename C> Parts<C> parts(C &c) { return { c }; }

struct Values {
    std::vector<Float4>   *raw;
    std::vector<uint64_t> *smallest3;
    std::vector<float>    *single;
    std::vector<uint8_t>  *packed;
};
Values constant_values(CompressedAnimation &c, int k)
{
    switch (k) {
    case 0: return { &c.m_constRRaw, &c.m_constRSmallest3, nullptr, &c.m_constRBitpacked };
    case 1: return { &c.m_constTRaw, nullptr, nullptr, &c.m_constTBitpacked };
    case 2: return { &c.m_constSRaw, nullptr, nullptr, &c.m_constSBitpacked };
    default: return { nullptr, nullptr, &c.m_constURaw, &c.m_constUBitpacked };
    }
}
Values initial_values(CompressedFrameSet &s, int k)
{
    switch (k) {
    case 0: return { &s.m_initialRRaw, &s.m_initialRSmallest3, nullptr, &s.m_initialRBitpacked };
    case 1: return { &s.m_initialTRaw, nullptr, nullptr, &s.m_initialTBitpacked };
    case 2: return { &s.m_initialSRaw, nullptr, nullptr, &s.m_initialSBitpacked };
    default: return { nullptr, nullptr, &s.m_initialURaw, &s.m_initialUBitpacked };
    }
}
Values intra_values(CompressedFrameSet &s, int k)
{
    switch (k) {
    case 0: return { &s.m_intraRRaw, &s.m_intraRSmallest3, nullptr, &s.m_intraRBitpacked };
    case 1: return { &s.m_intraTRaw, nullptr, nullptr, &s.m_intraTBitpacked };
    case 2: return { &s.m_intraSRaw, nullptr, nullptr, &s.m_intraSBitpacked };
    default: return { nullptr, nullptr, &s.m_intraURaw, &s.m_intraUBitpacked };
    }
}

uint32_t bits_of(Kind kind, EdgeAnimCompressionType type, const KeyframePackingSpec &spec)
{
    return type == COMPRESSION_TYPE_BITPACKED ? spec.GetNumBits() : type == COMPRESSION_TYPE_SMALLEST_3 ? 48 : 32 * width(kind);
}

// Adds values in the form of their kind; bit-packed ones after finish().
class Adder {
public:
    Adder(const Values &to, Kind kind, EdgeAnimCompressionType type) : to(to), kind(kind), type(type) {}
    void add(const Float4 &v, const KeyframePackingSpec &spec)
    {
        if (type == COMPRESSION_TYPE_BITPACKED) put_packed(bits, kind, v.m_data, spec);
        else if (type == COMPRESSION_TYPE_SMALLEST_3) to.smallest3->push_back(CompressQuat(v.m_data));
        else if (kind == USER) to.single->push_back(v[0]);
        else to.raw->push_back(v);
    }
    void finish()
    {
        for (size_t i = 0; i < bits.GetBufferSize(); ++i) to.packed->push_back(bits.GetByte((unsigned)i));
    }
private:
    Values to;
    Kind kind;
    EdgeAnimCompressionType type;
    BitStream bits;
};

// ---- Files --------------------------------------------------------------------------

// The vectors of a const structure are only read.
void write_values(Image &f, const Values &v, Kind kind, EdgeAnimCompressionType type, uint64_t count, uint64_t bits)
{
    size_t there;
    if (type == COMPRESSION_TYPE_BITPACKED) {
        there = v.packed->size(), count = (bits + 7) / 8;
        f.add(*v.packed);
    } else if (type == COMPRESSION_TYPE_SMALLEST_3) {
        there = v.smallest3->size();
        for (const uint64_t q : *v.smallest3)           // the same in both byte orders
            for (int shift = 40; shift >= 0; shift -= 8) f.u8((uint32_t)(q >> shift & 0xff));
    } else if (kind == USER) {
        there = v.single->size();
        for (const float x : *v.single) f.f32(x);
    } else {
        there = v.raw->size();
        for (const Float4 &x : *v.raw)
            for (unsigned i = 0; i < width(kind); ++i) f.f32(x[i]);
    }
    if (there != count) fail("a compressed animation has %u values in an array, %u are needed", (unsigned)there, (unsigned)count);
}

bool packed(const CompressedAnimation &c, int k) { return parts(c).type(k) == COMPRESSION_TYPE_BITPACKED; }

void check_types(const CompressedAnimation &c)
{
    static const char *const names[] = { "rotations", "translations", "scales", "user channels" };
    for (int k = 0; k < 4; ++k) {
        const EdgeAnimCompressionType type = parts(c).type(k);
        if ((unsigned)type > COMPRESSION_TYPE_BITPACKED || (type == COMPRESSION_TYPE_SMALLEST_3 && k != ROTATION))
            fail("compression type %d is not possible for %s", (int)type, names[k]);
    }
}

void check(const CompressedAnimation &c)
{
    const auto p = parts(c);
    check_types(c);
    if (c.m_numJoints > 0x3fff || c.m_numUserChannels > 0xffff || c.m_numFrames < 1 || c.m_numFrames > 0xffff)
        fail("an animation has %u joints, %u user channels and %u frames", c.m_numJoints, c.m_numUserChannels, c.m_numFrames);
    for (int k = 0; k < 4; ++k) {
        if (p.still(k).size() != p.stills(k) || p.moving(k).size() != p.movings(k)) fail("the number of tracks of a compressed animation is wrong");
        if (packed(c, k) && p.specs(k).size() != 1 + (size_t)p.movings(k)) fail("a compressed animation needs %u packing descriptions", 1 + p.movings(k));
        const uint32_t most = k == USER ? c.m_numUserChannels : c.m_numJoints;
        for (const auto *table : { &p.still(k), &p.moving(k) })
            for (const uint16_t i : *table)
                if (i >= most) fail("a track belongs to joint or channel %u of %u", i, most);
    }
    if (c.m_enableWeights && (c.m_jointWeights.size() != c.m_numJoints || c.m_userChannelWeights.size() != c.m_numUserChannels))
        fail("a compressed animation has not one weight for each joint and user channel");
}

uint32_t weights_size(const CompressedAnimation &c)
{
    return c.m_enableWeights ? align(align(c.m_numJoints, 4) + align(c.m_numUserChannels, 4), 16) : 0;
}

// All before the weights.  PLACES: where the sizes and places of the frame sets go.
Image header(const CompressedAnimation &source, bool big, uint32_t *places)
{
    CompressedAnimation &c = const_cast<CompressedAnimation &>(source);     // for constant_values; nothing is changed
    const auto p = parts(source);
    Image f(big);
    f.u32(edgeAnimGetAnimTag());
    f.f32(c.m_duration);
    f.f32(c.m_sampleFrequency);
    for (const uint32_t x : { 0u, c.m_numJoints, c.m_numFrames, (uint32_t)c.m_frameSets.size(), 0u }) f.u16(x);
    for (int k = 0; k < 4; ++k) f.u16(p.stills(k));
    for (int k = 0; k < 4; ++k) f.u16(p.movings(k));
    f.u16(c.m_numUserChannels);
    f.u32(weights_size(c));
    uint32_t flags = p.type(0) == COMPRESSION_TYPE_NONE ? EDGE_ANIM_FLAG_RAW_R : 0;
    for (int k = 0; k < 4; ++k) flags |= (uint32_t)packed(c, k) << k;
    f.u32(flags);
    f.data.resize(HEADER);
    for (int table = 0; table < 8; ++table) {
        const int k = table & 3;
        for (const uint16_t i : table < 4 ? p.still(k) : p.moving(k)) f.u16(i);
        while (f.at() % (table ? 8 : 16)) f.u16(k == USER ? c.m_numUserChannels : c.m_numJoints);
    }
    for (int k = 0; k < 4; ++k) {
        if (!p.stills(k)) continue;
        f.pad(4);
        f.offset_to_here(0x40 + 4 * (uint32_t)k);
        const uint64_t bits = packed(c, k) ? (uint64_t)p.stills(k) * p.specs(k)[0].GetNumBits() : 0;
        write_values(f, constant_values(c, k), (Kind)k, p.type(k), p.stills(k), bits);
    }
    f.pad(4);
    if (flags & 15) {
        f.offset_to_here(0x50);
        for (int k = 0; k < 4; ++k)
            for (uint32_t i = 0; i <= p.movings(k); ++i) f.u32((packed(c, k) ? p.specs(k)[i] : KeyframePackingSpec()).GetPackedSpec());
    }
    f.offset_to_here(0x3c);
    for (const CompressedFrameSet &s : c.m_frameSets) {
        f.u16(s.m_baseFrame);
        f.u16(s.m_numIntraFrames);
    }
    f.offset_to_here(0x38);
    *places = f.at();
    f.data.resize(f.data.size() + 8 * c.m_frameSets.size());
    if (c.m_enableLocoDelta) {
        f.pad(16);
        f.offset_to_here(0x5c);
        for (unsigned i = 0; i < 4; ++i) f.f32(c.m_locoDeltaQuat[i]);
        for (unsigned i = 0; i < 4; ++i) f.f32(i < 3 ? c.m_locoDeltaTrans[i] : 1);
        for (unsigned i = 0; i < 4; ++i) f.f32(1);
    }
    f.pad(16);
    return f;
}

// Where the sections of a frame set end.  SIZES has the bytes of: the first keys of the
// four kinds, the bits, the keys between.  The last set has only the first four.
struct Layout { uint32_t end[9]; };
Layout layout(const uint64_t (&sizes)[9])
{
    Layout l;
    uint64_t at = SET_HEADER;
    for (int i = 0; i < 9; ++i) {
        at += sizes[i];
        if (i == SCALE || i == 5 + SCALE) at = (at + 3) / 4 * 4;
        if (i == 8) at = (at + 15) / 16 * 16;
        l.end[i] = (uint32_t)std::min<uint64_t>(at, 0xfffffff0u);
    }
    return l;
}
uint32_t first_keys_size(const Layout &l) { return align(l.end[3], 16); }

uint64_t initial_bits(const CompressedAnimation &c, int k)
{
    const auto p = parts(c);
    uint64_t bits = 0;
    for (uint32_t i = 0; i < p.movings(k); ++i)
        bits += bits_of((Kind)k, p.type(k), packed(c, k) ? p.specs(k)[1 + i] : KeyframePackingSpec());
    return bits;
}

Image image(const CompressedAnimation &c, bool big, CustomDataCallback callback, void *data)
{
    check(c);
    const auto p = parts(c);
    const size_t sets = c.m_frameSets.size();
    if (sets < 2 || sets > 0xffff || c.m_numFrameSets != sets) fail("an animation has %u frame sets", (unsigned)sets);
    uint32_t places, tracks = 0, largest = 0;
    Image f = header(c, big, &places);
    const uint32_t head = f.at();
    if (head > 0xffff) fail("the header of an animation has %u bytes", head);
    f.set(0x0c, head, 2);
    if (c.m_enableWeights) {
        f.set(0x34, head, 4);
        f.add(c.m_jointWeights);
        f.pad(4);
        f.add(c.m_userChannelWeights);
        f.pad(16);
    }
    for (int k = 0; k < 4; ++k) tracks += p.movings(k);
    for (size_t n = 0; n < sets; ++n) {
        CompressedFrameSet &s = const_cast<CompressedFrameSet &>(c.m_frameSets[n]);
        const bool end = n + 1 == sets;
        const uint32_t next = end ? c.m_numFrames : c.m_frameSets[n + 1].m_baseFrame;
        if ((end && s.m_baseFrame != c.m_numFrames - 1) || s.m_baseFrame + s.m_numIntraFrames + 1 != next + (c.m_numFrames == 1 && !end))
            fail("frame set %u has the frames %u to %u", (unsigned)n, s.m_baseFrame, s.m_baseFrame + s.m_numIntraFrames);
        const uint64_t frames = s.m_numIntraFrames;
        const uint64_t flags = (tracks * frames + 7) / 8;
        if (s.m_intraBits.GetBufferSize() != flags)
            fail("frame set %u has %u bytes with the places of its keys, not %u", (unsigned)n, (unsigned)s.m_intraBits.GetBufferSize(), (unsigned)flags);

        Image b(big);
        b.data.resize(SET_HEADER);
        uint32_t from = b.at();
        const auto close = [&](uint32_t number, uint32_t alignment) {
            b.pad(alignment);
            if (b.at() - from > 0xffff) fail("frame set %u is too large", (unsigned)n);
            b.set(2 * number, b.at() - from, 2);
            from = b.at();
        };
        for (int k = 0; k < 4; ++k) {
            write_values(b, initial_values(s, k), (Kind)k, p.type(k), p.movings(k), packed(c, k) ? initial_bits(c, k) : 0);
            close((uint32_t)k, k == SCALE ? 4 : k == USER && end ? 16 : 1);
        }
        const uint32_t first = align(b.at(), 16);
        if (!end) {
            for (size_t i = 0; i < s.m_intraBits.GetBufferSize(); ++i) b.u8(s.m_intraBits.GetByte((unsigned)i));
            from = b.at();
            uint64_t bit = 0;
            for (int k = 0; k < 4; ++k) {
                uint64_t keys = 0, bits = 0;
                for (uint32_t t = 0; t < p.movings(k); ++t)
                    for (uint64_t i = 0; i < frames; ++i, ++bit) {
                        if (!(s.m_intraBits.GetByte((unsigned)(bit / 8)) >> (7 - bit % 8) & 1)) continue;
                        ++keys;
                        if (packed(c, k)) bits += p.specs(k)[1 + t].GetNumBits();
                    }
                write_values(b, intra_values(s, k), (Kind)k, p.type(k), keys, bits);
                close(4 + (uint32_t)k, k == SCALE ? 4 : k == USER ? 16 : 1);
            }
        }
        // The last keys of a set are the first ones of the next: both are loaded.
        const uint32_t place = places + 8 * (uint32_t)n;
        if (n) {
            uint32_t size = 0;
            for (int i = 0; i < 4; ++i) size = size << 8 | f.data[place - 8 + (uint32_t)i];
            size += first;
            largest = std::max(largest, size);
            for (int i = 0; i < 4; ++i) f.data[place - 8 + (uint32_t)i] = (uint8_t)(size >> (24 - 8 * i));
        }
        // The size is big-endian in both byte orders.
        if (!end)
            for (int i = 0; i < 4; ++i) f.data[place + (uint32_t)i] = (uint8_t)(b.at() >> (24 - 8 * i));
        f.set(place + 4, f.at(), 4);
        f.add(b.data);
    }
    const uint32_t needed = head + weights_size(c) + largest;
    if (needed > 0xffff) fail("an animation needs %u bytes for its evaluation; make the frame sets smaller", needed);
    f.set(0x14, needed, 2);
    f.set(0x58, add_custom_data(f, 0x54, c.m_customData, callback, data), 4);
    return f;
}

// ---- Compression --------------------------------------------------------------------

struct Source { Kind kind; uint32_t index; const std::vector<AnimationKeyframe> *keys; };

// The joint or channel of an entry, by its name or its place.
uint32_t joint_of(const JointAnimation &j, size_t place, const Skeleton &s)
{
    if (place < s.m_numJoints && (!j.m_jointName || s.m_jointNameHashes[place] == j.m_jointName)) return (uint32_t)place;
    for (uint32_t i = 0; i < s.m_numJoints && j.m_jointName; ++i)
        if (s.m_jointNameHashes[i] == j.m_jointName) return i;
    fail("the skeleton has no joint for entry %u with the name 0x%08x", (unsigned)place, j.m_jointName);
}
// Components of a channel have the same names, and the order of the skeleton.
uint32_t channel_of(const UserChannelAnimation &u, size_t place, const Skeleton &s, const std::vector<bool> &taken)
{
    const auto same = [&](size_t i) {
        return s.m_userChannelInfoArray[i].m_nodeNameHash == u.m_nodeName && s.m_userChannelInfoArray[i].m_channelNameHash == u.m_channelName;
    };
    if (place < s.m_numUserChannels && ((!u.m_nodeName && !u.m_channelName) || same(place))) return (uint32_t)place;
    for (uint32_t i = 0; i < s.m_numUserChannels; ++i)
        if (same(i) && !taken[i]) return i;
    fail("the skeleton has no user channel for entry %u with the names 0x%08x 0x%08x", (unsigned)place, u.m_nodeName, u.m_channelName);
}

uint8_t weight(float w)
{
    if (!(w >= 0 && w <= 1)) fail("the weight %g is not from 0 to 1", w);
    return (uint8_t)std::lround(w * 255);
}

void check(const Skeleton &s)
{
    if (s.m_basePose.size() != s.m_numJoints || s.m_jointNameHashes.size() != s.m_numJoints || s.m_userChannelInfoArray.size() != s.m_numUserChannels)
        fail("an array of the skeleton has not one entry for each joint or user channel");
}

uint32_t frames_of(const Animation &a)
{
    const double length = (double)a.m_endTime - a.m_startTime;
    if (!std::isfinite(length) || length < 0 || !(a.m_period > 0) || !std::isfinite(a.m_period))
        fail("an animation goes from %g to %g seconds with %g seconds for each frame", a.m_startTime, a.m_endTime, a.m_period);
    const double frames = std::round(length / a.m_period) + 1;
    if (frames > 0xffff) fail("an animation has %.0f frames, 65535 are possible", frames);
    if (a.m_numFrames && a.m_numFrames != frames && a.m_numFrames + 1 != frames)
        LogWarning("libedgeanimtool: m_numFrames is %u, the times make %.0f frames\n", a.m_numFrames, frames);
    return (uint32_t)frames;
}

// Cuts the animation into frame sets, each one as long as the evaluation buffer allows.
std::vector<uint32_t> base_frames(CompressedAnimation &c, const std::vector<Track> (&moving)[4], uint32_t frames)
{
    const auto p = parts(c);
    uint64_t sizes[9] = {};
    uint32_t tracks = 0;
    std::vector<uint64_t> until[4];             // bits of all keys before a frame
    for (int k = 0; k < 4; ++k) {
        sizes[k] = (initial_bits(c, k) + 7) / 8;
        tracks += (uint32_t)moving[k].size();
        until[k].assign(frames + 1, 0);
        for (uint32_t f = 0; f < frames; ++f) {
            until[k][f + 1] = until[k][f];
            for (size_t t = 0; t < moving[k].size(); ++t)
                if (moving[k][t].stored[f]) until[k][f + 1] += bits_of((Kind)k, p.type(k), moving[k][t].spec);
        }
    }
    const uint32_t room = std::min(c.m_compressionInfo.m_maxEvalBufferSize, 0xfff0u) & ~15u;
    const auto needs = [&](uint32_t a, uint32_t b) {
        sizes[4] = ((uint64_t)tracks * (b - a - 1) + 7) / 8;
        for (int k = 0; k < 4; ++k) sizes[5 + k] = (until[k][b] - until[k][a + 1] + 7) / 8;
        const Layout l = layout(sizes);
        return l.end[8] + first_keys_size(l);
    };
    std::vector<uint32_t> bases;
    for (size_t count = 2;;) {                  // the header grows with the number of sets
        c.m_frameSets.assign(count, CompressedFrameSet());
        uint32_t places;
        const uint32_t other = header(c, true, &places).at() + weights_size(c);
        bases.assign(1, 0);
        const auto check = [&](uint32_t size) {
            if (size > room) fail("the evaluation buffer is too small: %u bytes, at least %u are needed", room, size);
        };
        if (frames == 1) {
            check(other + needs(0, 1));
            return { 0, 0 };
        }
        while (bases.back() != frames - 1) {
            const uint32_t a = bases.back();
            uint32_t b = a + 1;
            check(other + needs(a, b));
            while (b + 1 < frames && other + needs(a, b + 1) <= room) ++b;
            bases.push_back(b);
        }
        if (bases.size() <= count) return bases;
        count = bases.size();
        if (count > 0xffff) fail("an animation needs too many frame sets");
    }
}

void compress(CompressedAnimation &c, const Animation &a, const Skeleton &skeleton, const CompressionInfo &info, bool optimize, float limit)
{
    check(skeleton);
    const uint32_t frames = frames_of(a);
    if (optimize && !(limit >= 0)) fail("the tolerance %g is not possible", limit);
    c = CompressedAnimation();
    c.m_compressionInfo = info;
    check_types(c);
    c.m_sampleFrequency = 1 / a.m_period;
    if (std::fabs(c.m_sampleFrequency - std::round(c.m_sampleFrequency)) < 1e-4f * c.m_sampleFrequency)
        c.m_sampleFrequency = std::round(c.m_sampleFrequency);      // 1 / (1 / 30.0f) is not 30
    c.m_duration = (float)((double)(frames - 1) / c.m_sampleFrequency);
    c.m_numJoints = skeleton.m_numJoints;
    c.m_numUserChannels = skeleton.m_numUserChannels;
    c.m_numFrames = frames;
    c.m_enableLocoDelta = a.m_enableLocoDelta;
    c.m_locoDeltaQuat = a.m_locoDeltaQuat;
    c.m_locoDeltaTrans = a.m_locoDeltaTrans;

    // Which track belongs to which joint.
    std::vector<Source> sources;
    std::vector<bool> joints(c.m_numJoints, false), channels(c.m_numUserChannels, false);
    c.m_jointWeights.assign(c.m_numJoints, 255);
    c.m_userChannelWeights.assign(c.m_numUserChannels, 255);
    for (size_t i = 0; i < a.m_jointAnimations.size(); ++i) {
        const JointAnimation &j = a.m_jointAnimations[i];
        const uint32_t index = joint_of(j, i, skeleton);
        if (joints[index]) fail("joint %u has two animations", index);
        joints[index] = true;
        c.m_jointWeights[index] = weight(j.m_jointWeight);
        sources.push_back({ ROTATION, index, &j.m_rotationAnimation });
        sources.push_back({ TRANSLATION, index, &j.m_translationAnimation });
        sources.push_back({ SCALE, index, &j.m_scaleAnimation });
    }
    for (size_t i = 0; i < a.m_userChannelAnimations.size(); ++i) {
        const UserChannelAnimation &u = a.m_userChannelAnimations[i];
        const uint32_t index = channel_of(u, i, skeleton, channels);
        if (channels[index]) fail("user channel %u has two animations", index);
        channels[index] = true;
        c.m_userChannelWeights[index] = weight(u.m_weight);
        sources.push_back({ USER, index, &u.m_animation });
    }
    std::sort(sources.begin(), sources.end(), [](const Source &x, const Source &y) {
        return x.kind != y.kind ? x.kind < y.kind : x.index < y.index;
    });
    for (const auto *w : { &c.m_jointWeights, &c.m_userChannelWeights })
        for (const uint8_t x : *w) c.m_enableWeights |= x != 255;

    // Constant tracks, and none at all for what the base pose has anyway.
    std::vector<Track> still[4], moving[4];
    for (const Source &s : sources) {
        if (s.keys->empty()) continue;
        Track t = sampled(Curve(*s.keys, s.kind), s.index, a, frames);
        const float same = optimize ? std::max(limit, SAME) : SAME;
        Float4 base = make(0, 0, 0, 0);
        if (s.kind != USER) {
            const Joint &j = skeleton.m_basePose[s.index];
            base = s.kind == ROTATION ? j.m_rotation : s.kind == TRANSLATION ? j.m_translation : j.m_scale;
        }
        bool constant = true, as_base = true;
        for (const Float4 &v : t.values) {
            constant = constant && near(v, t.values[0], s.kind, same);
            as_base = as_base && near(v, base, s.kind, same);
        }
        if (as_base) continue;
        if (constant) t.values.resize(1);
        else {
            if (optimize) reduce(t, s.kind, limit);
            follow_keys(t, s.kind);
        }
        (constant ? still : moving)[s.kind].push_back(std::move(t));
    }

    const std::vector<float> *const tolerances[4] = { &info.m_jointTolerancesRotation, &info.m_jointTolerancesTranslation,
                                                      &info.m_jointTolerancesScale, &info.m_userChannelTolerances };
    const float defaults[4] = { info.m_defaultToleranceRotation, info.m_defaultToleranceTranslation, info.m_defaultToleranceScale,
                                info.m_defaultToleranceUser };
    const auto p = parts(c);
    for (int k = 0; k < 4; ++k) {
        p.stills(k) = (unsigned)still[k].size();
        p.movings(k) = (unsigned)moving[k].size();
        for (const Track &t : still[k]) p.still(k).push_back(t.index);
        for (const Track &t : moving[k]) p.moving(k).push_back(t.index);
        if (p.type(k) == COMPRESSION_TYPE_BITPACKED) {
            const auto tolerance = [&](const Track &t) {
                if (tolerances[k]->empty()) return defaults[k];
                if (t.index >= tolerances[k]->size()) fail("there is no tolerance for joint or channel %u", t.index);
                return (*tolerances[k])[t.index];
            };
            std::vector<Sample> samples;
            for (const Track &t : still[k]) samples.push_back({ t.values[0].m_data, tolerance(t) });
            p.specs(k).push_back(best_packing((Kind)k, samples));
            for (Track &t : moving[k]) {
                samples.clear();
                for (const Float4 &v : t.values) samples.push_back({ v.m_data, tolerance(t) });
                p.specs(k).push_back(t.spec = best_packing((Kind)k, samples));
            }
        }
        Adder add(constant_values(c, k), (Kind)k, p.type(k));
        for (const Track &t : still[k]) add.add(t.values[0], p.specs(k).empty() ? t.spec : p.specs(k)[0]);
        add.finish();
    }
    check(c);

    const std::vector<uint32_t> bases = base_frames(c, moving, frames);
    c.m_numFrameSets = (unsigned)bases.size();
    c.m_frameSets.assign(bases.size(), CompressedFrameSet());
    for (size_t n = 0; n < bases.size(); ++n) {
        CompressedFrameSet &s = c.m_frameSets[n];
        const uint32_t from = s.m_baseFrame = bases[n], to = n + 1 < bases.size() ? bases[n + 1] : from;
        s.m_numIntraFrames = to > from ? to - from - 1 : 0;
        for (int k = 0; k < 4; ++k) {
            Adder first(initial_values(s, k), (Kind)k, p.type(k)), intra(intra_values(s, k), (Kind)k, p.type(k));
            for (const Track &t : moving[k]) {
                first.add(t.values[from], t.spec);
                for (uint32_t f = from + 1; f < to; ++f) {
                    s.m_intraBits.Write(t.stored[f], 1);
                    if (t.stored[f]) intra.add(t.values[f], t.spec);
                }
            }
            first.finish();
            intra.finish();
        }
    }
    const Image f = image(c, true, nullptr, nullptr);
    c.m_evalBufferSizeRequired = (unsigned)(f.data[0x14] << 8 | f.data[0x15]);
}

void write_stats(const std::string &name, const Image &f, const CompressedAnimation &c)
{
    std::ofstream out((name + ".txt").c_str());
    const auto p = parts(c);
    const char *const names[] = { "rotations", "translations", "scales", "user channels" };
    const char *const types[] = { "floats", "48 bits", "bit-packed" };
    size_t keys[4] = {};
    for (const CompressedFrameSet &s : c.m_frameSets) {
        uint64_t bit = 0;
        for (int k = 0; k < 4; ++k)
            for (uint64_t i = 0; i < (uint64_t)p.movings(k) * s.m_numIntraFrames; ++i, ++bit)
                keys[k] += s.m_intraBits.GetByte((unsigned)(bit / 8)) >> (7 - bit % 8) & 1;
    }
    out << name << ": " << f.data.size() << " bytes\n\n"
        << "seconds                " << c.m_duration << "\nframes for each second " << c.m_sampleFrequency << "\nframes                 " << c.m_numFrames
        << "\nframe sets             " << c.m_frameSets.size() << "\njoints                 " << c.m_numJoints << "\nuser channels          "
        << c.m_numUserChannels << "\nevaluation buffer      " << (f.big ? f.data[0x14] << 8 | f.data[0x15] : f.data[0x15] << 8 | f.data[0x14])
        << " bytes\nheader                 " << (f.big ? f.data[0x0c] << 8 | f.data[0x0d] : f.data[0x0d] << 8 | f.data[0x0c])
        << " bytes\n\nkind: constant tracks, moving tracks, keys between the ends of frame sets, form\n";
    for (int k = 0; k < 4; ++k)
        out << names[k] << ": " << p.stills(k) << ", " << p.movings(k) << ", " << keys[k] << ", " << types[p.type(k)] << "\n";
    if (!out.flush()) fail("cannot write %s.txt", name.c_str());
}

void export_compressed(const std::string &name, std::ostream *stream, const CompressedAnimation &c, bool big, bool stats,
                       CustomDataCallback callback, void *data)
{
    const Image f = image(c, big, callback, data);
    write_file(name, stream, f);
    if (stats) write_stats(name, f, c);
}

// ---- Additive animations ------------------------------------------------------------

Float4 difference(const Float4 &base, const Float4 &v, Kind kind)
{
    Float4 d;
    if (kind == ROTATION) {                     // conj(base) * v, as base * delta is the sum on the PS3
        const float x = -base[0], y = -base[1], z = -base[2], w = base[3];
        return make(w * v[0] + x * v[3] + y * v[2] - z * v[1], w * v[1] - x * v[2] + y * v[3] + z * v[0],
                    w * v[2] + x * v[1] - y * v[0] + z * v[3], w * v[3] - x * v[0] - y * v[1] - z * v[2]);
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (i >= width(kind)) d[i] = 0;
        else if (kind != SCALE) d[i] = v[i] - base[i];
        else if (base[i] == 0) fail("the base of an additive animation has the scale 0");
        else d[i] = v[i] / base[i];
    }
    return d;
}

// One track: at the times of all keys.  Without keys a side has the value REST.
// With a moving base the difference of rotations and the quotient of scales do not go
// straight from key to key: these get a key at each frame.
std::vector<AnimationKeyframe> difference(const std::vector<AnimationKeyframe> &base, const std::vector<AnimationKeyframe> &keys,
                                          const Float4 &rest, Kind kind, float base_start, float start, float end, float period, uint32_t frames, bool first_frame)
{
    const std::vector<AnimationKeyframe> one(1, { start, rest });
    const Curve b(base.empty() ? one : base, kind), a(keys.empty() ? one : keys, kind);
    // All times of the animation.  Those from the base differ by rounding, also if they
    // mean the same key; near one that is there already they are left out.
    std::set<float> times;
    for (const AnimationKeyframe &k : keys) times.insert(k.m_keyTime);
    const float largest = std::max({ std::fabs(start), std::fabs(end), std::fabs(base_start) });
    const float near = std::min(period / 4, 4 * (std::nextafter(largest, INFINITY) - largest));
    const auto add = [&](double time) {
        const float t = std::clamp((float)time, start, end);
        const auto after = times.lower_bound(t);
        if ((after == times.end() || *after - t > near) && (after == times.begin() || t - *std::prev(after) > near)) times.insert(t);
    };
    if (!first_frame)
        for (const AnimationKeyframe &k : base) add((double)k.m_keyTime - base_start + start);
    if (!first_frame && base.size() > 1 && (kind == ROTATION || kind == SCALE))
        for (uint32_t f = 0; f < frames; ++f) add((double)start + f * (double)period);
    if (times.empty()) times.insert(start);
    std::vector<AnimationKeyframe> out;
    for (const float t : times) {
        const Float4 from = b.at(first_frame ? (double)base_start : (double)t - start + base_start);
        out.push_back({ t, difference(from, a.at(t), kind) });
    }
    return out;
}

} // namespace

namespace Edge {
namespace Tools {

float ComputePeriod(const std::vector<float> &times, const double *hints, unsigned int hint_count)
{
    std::vector<double> t;
    for (const float x : times) {
        if (!std::isfinite(x)) fail("ComputePeriod: a time is not a finite number");
        t.push_back(x);
    }
    std::sort(t.begin(), t.end());
    if (t.empty() || t.back() == t.front()) return 1 / kDefaultSampleRate;
    const double largest = std::max(std::fabs(t.front()), std::fabs(t.back())), rounding = std::max(largest * 2.4e-7, 1e-9);
    const double first = t.front();
    for (double &x : t) x -= first;
    const auto error = [&](double period) {
        double worst = 0;
        for (const double x : t) worst = std::max(worst, std::fabs(x - std::round(x / period) * period));
        return worst;
    };
    // The greatest common divisor; after each step all times before are multiples again.
    const double least = std::max(t.back() / 65534, 8 * rounding);
    double period = 0;
    for (const double x : t) {
        if (x <= 2 * rounding) continue;
        double a = period ? period : x, b = period ? std::fabs(x - std::round(x / period) * period) : 0;
        const double limit = std::max(least, 4 * rounding * (period ? x / period * 0.01 + 1 : 1));
        while (b > limit) {
            const double rest = std::fabs(a - std::round(a / b) * b);
            a = b;
            b = rest;
        }
        // The best one for all times until here.
        double above = 0, below = 0;
        for (const double y : t) {
            if (y > x) break;
            const double n = std::round(y / a);
            above += y * n;
            below += n * n;
        }
        period = above / below;
    }
    if (!period) return 1 / kDefaultSampleRate;
    const double worst = std::max(error(period), 2 * rounding);
    double best = 0;
    for (unsigned int i = 0; i < hint_count; ++i)
        if (hints[i] > best && error(hints[i]) <= worst) best = hints[i];
    return (float)(best > 0 ? best : period);
}

void GenerateAdditiveAnimation(Animation &to, const Animation &base, const Animation &a, const Skeleton &skeleton, bool first_frame)
{
    check(skeleton);
    const uint32_t frames = frames_of(a);
    Animation d;
    d.m_startTime = a.m_startTime;
    d.m_endTime = a.m_endTime;
    d.m_period = a.m_period;
    d.m_numFrames = a.m_numFrames;
    const auto subtract = [&](const std::vector<AnimationKeyframe> &b, const std::vector<AnimationKeyframe> &v, const Float4 &rest, Kind kind) {
        return difference(b, v, rest, kind, base.m_startTime, a.m_startTime, a.m_endTime, a.m_period, frames, first_frame);
    };
    std::vector<const JointAnimation *> jb(skeleton.m_numJoints), ja(skeleton.m_numJoints);
    for (size_t i = 0; i < base.m_jointAnimations.size(); ++i) jb[joint_of(base.m_jointAnimations[i], i, skeleton)] = &base.m_jointAnimations[i];
    for (size_t i = 0; i < a.m_jointAnimations.size(); ++i) ja[joint_of(a.m_jointAnimations[i], i, skeleton)] = &a.m_jointAnimations[i];
    // All joints: one without a track would get the base pose of the skeleton as delta.
    const JointAnimation none;
    for (uint32_t i = 0; i < skeleton.m_numJoints; ++i) {
        const JointAnimation &x = jb[i] ? *jb[i] : none, &y = ja[i] ? *ja[i] : none;
        const Joint &rest = skeleton.m_basePose[i];
        JointAnimation j;
        j.m_jointName = skeleton.m_jointNameHashes[i];
        j.m_jointWeight = y.m_jointWeight;
        j.m_rotationAnimation = subtract(x.m_rotationAnimation, y.m_rotationAnimation, rest.m_rotation, ROTATION);
        j.m_translationAnimation = subtract(x.m_translationAnimation, y.m_translationAnimation, rest.m_translation, TRANSLATION);
        j.m_scaleAnimation = subtract(x.m_scaleAnimation, y.m_scaleAnimation, rest.m_scale, SCALE);
        d.m_jointAnimations.push_back(std::move(j));
    }
    std::vector<const UserChannelAnimation *> channels[2];
    for (int side = 0; side < 2; ++side) {
        const auto &list = (side ? a : base).m_userChannelAnimations;
        channels[side].resize(skeleton.m_numUserChannels);
        std::vector<bool> taken(skeleton.m_numUserChannels, false);
        for (size_t i = 0; i < list.size(); ++i) {
            const uint32_t c = channel_of(list[i], i, skeleton, taken);
            taken[c] = true;
            channels[side][c] = &list[i];
        }
    }
    const UserChannelAnimation silent;
    for (uint32_t i = 0; i < skeleton.m_numUserChannels; ++i) {
        const UserChannelAnimation &x = channels[0][i] ? *channels[0][i] : silent, &y = channels[1][i] ? *channels[1][i] : silent;
        UserChannelAnimation u;
        u.m_nodeName = skeleton.m_userChannelInfoArray[i].m_nodeNameHash;
        u.m_channelName = skeleton.m_userChannelInfoArray[i].m_channelNameHash;
        u.m_weight = y.m_weight;
        u.m_animation = subtract(x.m_animation, y.m_animation, make(0, 0, 0, 0), USER);
        d.m_userChannelAnimations.push_back(std::move(u));
    }
    if (a.m_enableLocoDelta) {
        d.m_enableLocoDelta = true;
        const bool moves = base.m_enableLocoDelta && !first_frame;
        d.m_locoDeltaQuat = moves ? difference(base.m_locoDeltaQuat, a.m_locoDeltaQuat, ROTATION) : a.m_locoDeltaQuat;
        d.m_locoDeltaTrans = moves ? difference(base.m_locoDeltaTrans, a.m_locoDeltaTrans, TRANSLATION) : a.m_locoDeltaTrans;
    }
    to = std::move(d);                          // it can be one of the two
}

void ExportAnimation(const std::string name, std::ostream *stream, const Animation &a, const Skeleton &skeleton, bool big, bool stats,
                     const CompressionInfo &info, bool optimize, float tolerance, CustomDataCallback callback, void *data)
{
    if (!stream) fail("ExportAnimation: no stream for %s", name.c_str());
    CompressedAnimation c;
    compress(c, a, skeleton, info, optimize, tolerance);
    export_compressed(name, stream, c, big, stats, callback, data);
}
void ExportAnimation(const std::string name, const Animation &a, const Skeleton &skeleton, bool big, bool stats, const CompressionInfo &info,
                     bool optimize, float tolerance, CustomDataCallback callback, void *data)
{
    CompressedAnimation c;
    compress(c, a, skeleton, info, optimize, tolerance);
    export_compressed(name, nullptr, c, big, stats, callback, data);
}
void ExportAnimation(const std::string name, std::ostream *stream, const CompressedAnimation &c, bool big, bool stats,
                     CustomDataCallback callback, void *data)
{
    if (!stream) fail("ExportAnimation: no stream for %s", name.c_str());
    export_compressed(name, stream, c, big, stats, callback, data);
}
void ExportAnimation(const std::string name, const CompressedAnimation &c, bool big, bool stats, CustomDataCallback callback, void *data)
{
    export_compressed(name, nullptr, c, big, stats, callback, data);
}

void ExtractAnimation(const EdgeAnimAnimation *file, const Skeleton &skeleton, CompressedAnimation &c)
{
    const uint8_t *const bytes = (const uint8_t *)file;
    const View f = { bytes, bytes && bytes[0] == 'E' };
    if (!file || f.u32(0) != edgeAnimGetAnimTag()) fail("this is not an animation of version 06");
    c = CompressedAnimation();
    const auto p = parts(c);
    c.m_duration = f.f32(4);
    c.m_sampleFrequency = f.f32(8);
    c.m_numJoints = f.u16(0x0e);
    c.m_numFrames = f.u16(0x10);
    c.m_numFrameSets = f.u16(0x12);
    c.m_compressionInfo.m_maxEvalBufferSize = c.m_evalBufferSizeRequired = f.u16(0x14);
    c.m_numUserChannels = f.u16(0x26);
    if (c.m_numJoints != skeleton.m_numJoints || c.m_numUserChannels != skeleton.m_numUserChannels)
        fail("the animation has %u joints and %u user channels, its skeleton %u and %u", c.m_numJoints, c.m_numUserChannels,
             skeleton.m_numJoints, skeleton.m_numUserChannels);
    const uint32_t flags = f.u32(0x2c);
    for (int k = 0; k < 4; ++k)
        p.type(k) = flags >> k & 1 ? COMPRESSION_TYPE_BITPACKED : k == ROTATION && !(flags & EDGE_ANIM_FLAG_RAW_R) ? COMPRESSION_TYPE_SMALLEST_3 : COMPRESSION_TYPE_NONE;

    uint32_t at = HEADER;
    for (int table = 0; table < 8; ++table) {
        const int k = table & 3;
        const uint32_t count = f.u16(0x16 + 2 * (uint32_t)table);
        (table < 4 ? p.stills(k) : p.movings(k)) = count;
        for (uint32_t i = 0; i < count; ++i) (table < 4 ? p.still(k) : p.moving(k)).push_back((uint16_t)f.u16(at + 2 * i));
        at += 2 * align(count, table ? 4 : 8);
    }
    if (uint32_t spec = f.target(0x50))
        for (int k = 0; k < 4; ++k)
            for (uint32_t i = 0; i <= p.movings(k); ++i, spec += 4)
                if (packed(c, k)) p.specs(k).push_back(KeyframePackingSpec(f.u32(spec)));
    for (int k = 0; k < 4; ++k)
        if (packed(c, k) && p.specs(k).size() != 1 + (size_t)p.movings(k)) fail("an animation is bit-packed but has no packing descriptions");

    // Returns where the values end.
    const auto read = [&](uint32_t from, const Values &to, int k, uint64_t count, uint64_t bits) {
        if (packed(c, k)) {
            to.packed->assign(bytes + from, bytes + from + (bits + 7) / 8);
            return from + (uint32_t)((bits + 7) / 8);
        }
        for (uint64_t i = 0; i < count; ++i) {
            if (p.type(k) == COMPRESSION_TYPE_SMALLEST_3) {
                uint64_t q = 0;
                for (int b = 0; b < 6; ++b) q = q << 8 | bytes[from++];
                to.smallest3->push_back(q);
            } else {
                Float4 v = make(0, 0, 0, 0);
                for (unsigned n = 0; n < width((Kind)k); ++n, from += 4) v[n] = f.f32(from);
                if (k == USER) to.single->push_back(v[0]);
                else to.raw->push_back(v);
            }
        }
        return from;
    };
    for (int k = 0; k < 4; ++k)
        if (p.stills(k)) read(f.target(0x40 + 4 * (uint32_t)k), constant_values(c, k), k, p.stills(k), packed(c, k) ? (uint64_t)p.stills(k) * p.specs(k)[0].GetNumBits() : 0);
    if (f.u32(0x28)) {
        const uint32_t from = f.u32(0x34), channels = from + align(c.m_numJoints, 4);
        c.m_enableWeights = true;
        c.m_jointWeights.assign(bytes + from, bytes + from + c.m_numJoints);
        c.m_userChannelWeights.assign(bytes + channels, bytes + channels + c.m_numUserChannels);
    }
    const uint32_t infos = f.target(0x3c), places = f.target(0x38);
    uint32_t tracks = 0;
    for (int k = 0; k < 4; ++k) tracks += p.movings(k);
    c.m_frameSets.resize(c.m_numFrameSets);
    for (uint32_t n = 0; n < c.m_numFrameSets; ++n) {
        CompressedFrameSet &s = c.m_frameSets[n];
        const uint32_t set = f.u32(places + 8 * n + 4);
        s.m_baseFrame = f.u16(infos + 4 * n);
        s.m_numIntraFrames = f.u16(infos + 4 * n + 2);
        // The first section starts after the sizes; each other one where they say.
        uint32_t from = set + SET_HEADER;
        for (int k = 0; k < 4; ++k) {
            read(from, initial_values(s, k), k, p.movings(k), initial_bits(c, k));
            from += f.u16(set + 2 * (uint32_t)k);
        }
        if (n + 1 == c.m_numFrameSets) break;
        const uint32_t mask = from, size = (uint32_t)(((uint64_t)tracks * s.m_numIntraFrames + 7) / 8);
        for (uint32_t i = 0; i < size; ++i) s.m_intraBits.Write(bytes[mask + i], 8);
        from += size;
        uint64_t bit = 0;
        for (int k = 0; k < 4; ++k) {
            uint64_t keys = 0, bits = 0;
            for (uint32_t t = 0; t < p.movings(k); ++t)
                for (uint32_t i = 0; i < s.m_numIntraFrames; ++i, ++bit) {
                    const unsigned key = bytes[mask + bit / 8] >> (7 - bit % 8) & 1;
                    keys += key;
                    if (key && packed(c, k)) bits += p.specs(k)[1 + t].GetNumBits();
                }
            read(from, intra_values(s, k), k, keys, bits);
            from += f.u16(set + 8 + 2 * (uint32_t)k);
        }
    }
    if (const uint32_t loco = f.target(0x5c)) {
        c.m_enableLocoDelta = true;
        for (unsigned i = 0; i < 4; ++i) {
            c.m_locoDeltaQuat[i] = f.f32(loco + 4 * i);
            c.m_locoDeltaTrans[i] = i < 3 ? f.f32(loco + 16 + 4 * i) : 0;
        }
    }
    if (const uint32_t custom = f.target(0x54))
        for (uint32_t i = 0; i < f.u32(0x58); ++i) c.m_customData.Write(bytes[custom + i], 8);
}

} // namespace Tools
} // namespace Edge
