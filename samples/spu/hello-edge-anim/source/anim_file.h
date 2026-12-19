#pragma once
// Writes skeletons and animations of libedgeanim.  docs/edge-animation.md has the
// format.  Plain C++17 for any processor; the output is for the PS3.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace anim_file {

enum Kind { ROTATION, TRANSLATION, SCALE, USER };

// The values of one part of one joint, or of one user channel.
struct Track {
    Kind kind;
    uint16_t index;
    std::vector<float> values;      // 4, 3, 3 or 1 for each frame; for one frame only: constant
    std::vector<uint8_t> keys;      // for each frame: is it stored?  empty: all are
    uint32_t spec = 0;              // bits of the packed form
};

struct Clip {
    uint16_t joints, channels, frames;
    float rate;                     // frames per second
    uint16_t set_frames;            // a new frame set begins after so many
    uint32_t flags = 0;             // EDGE_ANIM_FLAG_BIT_PACKED_..., EDGE_ANIM_FLAG_RAW_R
    uint32_t constant_spec[4] = {}; // one for all constant tracks of a kind
    std::vector<uint8_t> weights;   // of the joints, then of the channels; empty: all 1
    std::vector<Track> tracks;
};

inline int width(Kind kind) { return kind == ROTATION ? 4 : kind == USER ? 1 : 3; }

class Bytes {
public:
    std::vector<uint8_t> data;
    uint32_t at() const { return uint32_t(data.size()); }
    void pad(uint32_t to, uint8_t with = 0) { while (data.size() % to) data.push_back(with); }
    void u8(uint32_t x) { data.push_back(uint8_t(x)); }
    void u16(uint32_t x) { u8(x >> 8); u8(x); }
    void u32(uint32_t x) { u16(x >> 16); u16(x); }
    void f32(float x) { uint32_t bits; memcpy(&bits, &x, 4); u32(bits); }
    void set16(uint32_t place, uint32_t x) { data[place] = uint8_t(x >> 8); data[place + 1] = uint8_t(x); }
    void set32(uint32_t place, uint32_t x) { set16(place, x >> 16); set16(place + 2, x); }
    void here(uint32_t place) { set32(place, at() - place); }       // an offset from its own address
    void add(const Bytes &b) { data.insert(data.end(), b.data.begin(), b.data.end()); }
};

// The most significant bit first.
class Bits {
public:
    Bytes bytes;
    void put(uint32_t x, uint32_t n)
    {
        while (n-- > 0) {
            if (!used) bytes.u8(0);
            bytes.data.back() = uint8_t(bytes.data.back() | (x >> n & 1) << (7 - used));
            used = (used + 1) & 7;
        }
    }
private:
    uint32_t used = 0;
};

// FIELD: 1 bit for a sign, 4 for the exponent's size, 5 for the mantissa's.
inline void put_number(Bits &to, float v, uint32_t field)
{
    const int sign = field >> 9 & 1, e = field >> 5 & 15, m = field & 31;
    if (e) {
        const int bias = (1 << (e - 1)) - 1;
        int exponent;
        const float part = std::frexp(std::fabs(v), &exponent);     // 0.5 to 1
        uint32_t code = 0;
        if (v != 0 && exponent - 1 + bias >= 0)
            code = (uint32_t(exponent - 1 + bias) << m) + uint32_t(std::lround((2 * part - 1) * float(1 << m)));
        to.put(v < 0, sign);
        to.put(std::min(code, (1u << (e + m)) - 1), e + m);
    } else if (m) {
        const long top = (1l << m) - 1, code = std::lround(double(v) * double(top));
        to.put(uint32_t(std::clamp(code, sign ? -top - 1 : 0l, top)), sign + m);
    }
}

inline void put_value(Bits &to, Kind kind, const float *v, uint32_t flags, uint32_t spec)
{
    float q[4];
    if (flags >> kind & 1) {
        if (kind == ROTATION) {     // without the component that the spec names; it is positive
            const uint32_t drop = spec & 3;
            for (uint32_t i = 0, k = 0; i < 4; ++i)
                if (i != drop) q[k++] = v[drop] < 0 ? -v[i] : v[i];
            v = q;
        }
        for (int i = 0; i < (kind == USER ? 1 : 3); ++i) put_number(to, v[i], spec >> (22 - 10 * i) & 1023);
    } else if (kind == ROTATION && !(flags & 16)) {
        const int drop = int(std::max_element(v, v + 4, [](float a, float b) { return std::fabs(a) < std::fabs(b); }) - v);
        to.put(v[drop] < 0, 1);
        for (int i = 0; i < 4; ++i)
            if (i != drop) to.put(uint32_t(std::clamp(std::lround(double(v[i]) * (32767 / std::sqrt(2.0))) + 16383, 0l, 32767l)), 15);
        to.put(uint32_t(drop), 2);
    } else {
        for (int i = 0; i < width(kind); ++i) {
            uint32_t bits;
            memcpy(&bits, v + i, 4);
            to.put(bits, 32);
        }
    }
}

// Leaves out the frames that the evaluation gets right within LIMIT without them.
inline void drop_frames(Track &t, uint32_t set_frames, float limit)
{
    const uint32_t n = uint32_t(width(t.kind)), frames = uint32_t(t.values.size()) / n;
    const auto good = [&](uint32_t a, uint32_t b) {
        const float *const x = &t.values[a * n], *const y = &t.values[b * n];
        float dot = 0;
        for (uint32_t i = 0; i < n; ++i) dot += x[i] * y[i];
        const float side = t.kind == ROTATION && dot < 0 ? -1.0f : 1.0f;
        const float angle = t.kind == ROTATION ? std::acos(std::min(1.0f, dot * side)) : 0;
        for (uint32_t f = a + 1; f < b; ++f) {
            const float at = float(f - a) / float(b - a);
            const float wy = side * (angle > 1e-3f ? std::sin(at * angle) / std::sin(angle) : at);
            const float wx = angle > 1e-3f ? std::sin((1 - at) * angle) / std::sin(angle) : 1 - at;
            for (uint32_t i = 0; i < n; ++i)
                if (std::fabs(wx * x[i] + wy * y[i] - t.values[f * n + i]) > limit) return false;
        }
        return true;
    };
    t.keys.assign(frames, 0);
    for (uint32_t from = 0; from + 1 < frames;) {
        const uint32_t border = std::min(from / set_frames * set_frames + set_frames, frames - 1);
        uint32_t to = from + 1;
        while (to < border && good(from, to + 1)) ++to;
        t.keys[from] = t.keys[to] = 1;
        from = to;
    }
}

// The smallest packed form for all values of TRACKS with errors up to LIMIT, or
// more if it needs more than 32 bits.
inline uint32_t packing(Kind kind, const std::vector<const Track *> &tracks, float limit)
{
    const uint32_t n = uint32_t(width(kind));
    uint32_t drop = 4;              // of a rotation: the component that is never small
    float best = -1;
    for (uint32_t c = 0; kind == ROTATION && c < 4; ++c) {
        float least = 2;
        for (const Track *t : tracks)
            for (size_t i = 0; i < t->values.size(); i += 4) least = std::min(least, std::fabs(t->values[i + c]));
        if (least > best) best = least, drop = c;
    }
    for (;; limit *= 1.25f) {
        uint32_t spec = kind == ROTATION ? drop : 0, bits = 0, shift = 22;
        for (uint32_t c = 0; c < n; ++c) {
            if (c == drop) continue;
            float low = 0, high = 0, least = INFINITY;
            for (const Track *t : tracks)
                for (size_t i = 0; i < t->values.size(); i += n) {
                    const float x = t->values[i + c] * (kind == ROTATION && t->values[i + drop] < 0 ? -1.0f : 1.0f);
                    low = std::min(low, x);
                    high = std::max(high, std::fabs(x));
                    least = std::min(least, std::fabs(x));
                }
            uint32_t e = 0, m = 0;
            if (high > 0 && high <= 1) {
                m = uint32_t(std::clamp(std::ceil(std::log2(0.5f / limit + 1)), 1.0f, 20.0f));
            } else if (high > 0) {  // the smallest number is 2 to the power of -bias
                const int top = std::ilogb(high) + 1;       // rounding can make it a power of 2
                const float small = -std::log2(std::max(least, limit));
                for (e = 1; float((1 << (e - 1)) - 1) < small || 1 << (e - 1) < top; ) ++e;
                m = uint32_t(std::clamp(float(top) - 1 - std::floor(std::log2(limit)), 0.0f, 20.0f));
            }
            const uint32_t sign = low < 0;
            spec |= (sign << 9 | e << 5 | m) << shift;
            bits += sign + e + m;
            shift -= 10;
        }
        if (bits <= 32) return spec;
    }
}

// Packs the kinds of MASK (EDGE_ANIM_FLAG_BIT_PACKED_...).
inline void pack(Clip &clip, uint32_t mask, float limit)
{
    clip.flags |= mask;
    for (uint32_t k = 0; k < 4; ++k) {
        if (!(mask >> k & 1)) continue;
        std::vector<const Track *> constant;
        for (Track &t : clip.tracks) {
            if (t.kind != Kind(k)) continue;
            if (t.values.size() == size_t(width(t.kind))) constant.push_back(&t);
            else t.spec = packing(t.kind, { &t }, limit);
        }
        clip.constant_spec[k] = packing(Kind(k), constant, limit);
    }
}

inline std::vector<uint8_t> animation(const Clip &clip)
{
    std::vector<const Track *> still[4], moving[4];
    for (const Track &t : clip.tracks) (t.values.size() == size_t(width(t.kind)) ? still : moving)[t.kind].push_back(&t);
    const uint32_t last = clip.frames - 1u, sets = (last + clip.set_frames - 1) / clip.set_frames + (last ? 0 : 1);
    uint32_t channels = 0;
    for (const auto &m : moving) channels += uint32_t(m.size());

    // The frame sets.
    std::vector<Bytes> set(sets + 1);
    std::vector<uint32_t> base(sets + 1), first_end(sets + 1);
    for (uint32_t s = 0; s <= sets; ++s) {
        base[s] = std::min(s * clip.set_frames, last);
        Bytes &b = set[s];
        for (int i = 0; i < 8; ++i) b.u16(0);
        const auto section = [&](int number, int kind, const auto &fill) {
            const uint32_t from = b.at();
            Bits bits;
            for (const Track *t : moving[kind]) fill(bits, *t);
            b.add(bits.bytes);
            if (kind == SCALE) b.pad(4);
            if (number == 7 || (number == 3 && s == sets)) b.pad(16);
            b.set16(uint32_t(2 * number), b.at() - from);
        };
        const auto put = [&](Bits &to, const Track &t, uint32_t frame) {
            put_value(to, t.kind, &t.values[frame * uint32_t(width(t.kind))], clip.flags, t.spec);
        };
        const auto stored = [](const Track &t, uint32_t frame) { return t.keys.empty() || t.keys[frame]; };
        for (int k = 0; k < 4; ++k) section(k, k, [&](Bits &to, const Track &t) { put(to, t, base[s]); });
        first_end[s] = (b.at() + 15) & ~15u;
        if (s == sets) break;
        const uint32_t next = std::min(base[s] + clip.set_frames, last);
        Bits bits;
        for (const auto &m : moving)
            for (const Track *t : m)
                for (uint32_t f = base[s] + 1; f < next; ++f) bits.put(stored(*t, f), 1);
        b.add(bits.bytes);
        for (int k = 0; k < 4; ++k)
            section(4 + k, k, [&](Bits &to, const Track &t) {
                for (uint32_t f = base[s] + 1; f < next; ++f)
                    if (stored(t, f)) put(to, t, f);
            });
    }

    // The header: sizes, tables, constant values, packing, frame sets.
    Bytes h;
    h.u32(0x45413036);
    h.f32(float(last) / clip.rate);
    h.f32(clip.rate);
    for (uint32_t x : { 0u, uint32_t(clip.joints), uint32_t(clip.frames), sets + 1, 0u }) h.u16(x);
    for (const auto &s : still) h.u16(uint32_t(s.size()));
    for (const auto &m : moving) h.u16(uint32_t(m.size()));
    h.u16(clip.channels);
    const uint32_t weights = uint32_t((clip.joints + 3) / 4 * 4 + (clip.channels + 3) / 4 * 4 + 15) & ~15u;
    h.u32(clip.weights.empty() ? 0 : weights);
    h.u32(clip.flags);
    while (h.at() < 0x60) h.u32(0);
    for (const auto *group : { still, moving })
        for (int k = 0; k < 4; ++k) {
            for (const Track *t : group[k]) h.u16(t->index);
            const uint32_t filler = k == USER ? clip.channels : clip.joints;
            while (h.at() % (group == still && k == ROTATION ? 16 : 8)) h.u16(filler);
        }
    for (int k = 0; k < 4; ++k) {
        if (still[k].empty()) continue;
        h.pad(4);
        h.here(0x40 + 4 * uint32_t(k));
        Bits bits;
        for (const Track *t : still[k]) put_value(bits, t->kind, t->values.data(), clip.flags, clip.constant_spec[k]);
        h.add(bits.bytes);
    }
    h.pad(4);
    if (clip.flags & 15) {
        h.here(0x50);
        for (int k = 0; k < 4; ++k) {
            h.u32(clip.constant_spec[k]);
            for (const Track *t : moving[k]) h.u32(t->spec);
        }
    }
    h.here(0x3c);
    for (uint32_t s = 0; s <= sets; ++s) {
        h.u16(base[s]);
        h.u16(s < sets ? std::min(base[s] + clip.set_frames, last) - base[s] - (last ? 1 : 0) : 0);
    }
    h.here(0x38);
    const uint32_t entries = h.at();
    for (uint32_t s = 0; s <= sets; ++s) h.u32(0), h.u32(0);
    h.pad(16);
    const uint32_t header = h.at();
    h.set16(0x0c, header);
    if (!clip.weights.empty()) {
        h.set32(0x34, header);
        for (uint8_t w : clip.weights) h.u8(w);
        h.pad(16);
    }
    uint32_t largest = 0;
    for (uint32_t s = 0; s <= sets; ++s) {
        // The last keys of a set are the first ones of the next.
        const uint32_t size = s < sets ? set[s].at() + first_end[s + 1] : 0;
        largest = std::max(largest, size);
        h.set32(entries + 8 * s, size);
        h.set32(entries + 8 * s + 4, h.at());
        h.add(set[s]);
    }
    h.set16(0x14, header + (clip.weights.empty() ? 0 : weights) + largest);
    return h.data;
}

struct Joint {
    std::string name;
    int parent;                     // -1: none
    float base[12];                 // rotation, translation and 1, scale and 1
    bool compensate = false;        // without the scale of the parent
};

inline std::vector<uint8_t> skeleton(const std::vector<Joint> &joints, const std::vector<uint8_t> &channel_flags = {})
{
    Bytes b;
    const uint32_t n = uint32_t(joints.size());
    b.u32(0x45533036);
    for (int i = 0; i < 3; ++i) b.u32(0);
    b.u16(n);
    b.u16(uint32_t(channel_flags.size()));
    b.u16(2);                       // groups of 1 << 2 linkages
    b.u16(0xffff);
    while (b.at() < 0x40) b.u32(0);

    // Four joints at a time, after the group of their parents.  The last one again
    // fills a group.
    std::vector<uint32_t> place(n, ~0u);
    uint32_t pairs = 0;
    for (uint32_t done = 0; done < n;) {
        std::vector<uint32_t> group;
        for (uint32_t j = 0; j < n && group.size() < 4; ++j)
            if (place[j] == ~0u && (joints[j].parent < 0 || place[uint32_t(joints[j].parent)] != ~0u)) group.push_back(j);
        if (group.empty()) return {};       // a circle
        for (uint32_t i = 0; i < 4; ++i) {
            const uint32_t j = group[std::min<size_t>(i, group.size() - 1)];
            if (i < group.size()) place[j] = pairs + i;
            b.u16(j);
            b.u16((joints[j].parent < 0 ? 0x7fffu : uint32_t(joints[j].parent)) | (joints[j].compensate ? 0x8000u : 0));
        }
        done += uint32_t(group.size());
        pairs += 4;
    }
    b.set32(0x3c, pairs);
    b.here(0x18);
    for (const Joint &j : joints)
        for (float x : j.base) b.f32(x);
    b.here(0x1c);
    for (uint32_t p : place) b.u16(p);
    b.pad(4);
    b.here(0x20);
    for (const Joint &j : joints) {
        uint32_t crc = ~0u;
        for (char c : j.name) {
            crc ^= uint8_t(c);
            for (int bit = 0; bit < 8; ++bit) crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
        }
        b.u32(crc);
    }
    if (!channel_flags.empty()) {
        b.here(0x2c);
        for (uint8_t f : channel_flags) b.u8(f);
    }
    b.pad(16);
    b.set32(4, b.at());
    return b.data;
}

} // namespace anim_file
