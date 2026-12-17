// libedgeanimtool: numbers with few bits.
#include "animtool.h"
#include <algorithm>
#include <cmath>

using namespace ps3dk_animtool;

namespace {

constexpr unsigned MOST_BITS = 32;          // of one component: a float without loss

struct Component { const float *value; float sign, tolerance; };

bool good(const ComponentPackingSpec &spec, const std::vector<Component> &all)
{
    for (const Component &c : all) {
        const float want = *c.value * c.sign;
        if (!(std::fabs(spec.Decode(spec.Encode(want)) - want) <= c.tolerance)) return false;
    }
    return true;
}

// The fewest bits for one component, each number within its tolerance.
ComponentPackingSpec smallest(std::vector<Component> &all)
{
    // The hardest ones first, then a description that does not fit is found out soon.
    std::sort(all.begin(), all.end(), [](const Component &a, const Component &b) {
        return std::fabs(*a.value) * b.tolerance > std::fabs(*b.value) * a.tolerance;
    });
    bool negative = false;
    for (const Component &c : all) negative |= *c.value * c.sign < 0;
    for (unsigned bits = 0; bits <= MOST_BITS; ++bits)
        for (unsigned s = 0; s <= (negative && bits > 1 ? 1u : 0u); ++s) {
            for (unsigned e = 0; e <= 8 && s + e <= bits; ++e) {
                const ComponentPackingSpec spec(s, e, bits - s - e);
                if (spec.m_numMantissaBits > (e ? 23u : 30u) || (bits && !e && !spec.m_numMantissaBits)) continue;
                if (good(spec, all)) return spec;
            }
        }
    return ComponentPackingSpec(1, 8, 23);
}

void unpack_rotation(float *q, const KeyframePackingSpec &spec, const unsigned *bits)
{
    float left = 1;
    for (unsigned i = 0, k = 0; i < 4; ++i) {
        if (i == spec.m_recomputeComponentIdx) continue;
        q[i] = spec.m_componentSpecs[k].Decode(bits[k]);
        left -= q[i] * q[i];
        ++k;
    }
    q[spec.m_recomputeComponentIdx] = std::sqrt(std::max(left, 0.0f));
}

void pack_rotation(unsigned *bits, const float *q, const KeyframePackingSpec &spec)
{
    const unsigned drop = spec.m_recomputeComponentIdx;
    for (unsigned i = 0, k = 0; i < 4; ++i)
        if (i != drop) bits[k] = spec.m_componentSpecs[k].Encode(q[drop] < 0 ? -q[i] : q[i]), ++k;
}

// True if all rotations are right, with the component that is not stored.
bool good(const KeyframePackingSpec &spec, const std::vector<Sample> &samples)
{
    for (const Sample &s : samples) {
        unsigned bits[3];
        float q[4];
        pack_rotation(bits, s.value, spec);
        unpack_rotation(q, spec, bits);
        if (!(QuatAbsError(q, s.value) <= s.tolerance)) return false;
    }
    return true;
}

// False if the left-out component of a rotation cannot be as exact as that.
bool find(KeyframePackingSpec &best, Kind kind, const std::vector<Sample> &samples, float loosen)
{
    unsigned least = 3 * MOST_BITS + 1;
    std::vector<Component> all(samples.size());
    for (unsigned drop = 0; drop < (kind == ROTATION ? 4u : 1u); ++drop) {
        // The left-out component has larger errors than the others, most of all near 0.
        float share = 1;
        for (int attempt = 0; attempt < (kind == ROTATION ? 48 : 1); ++attempt, share *= 0.8f) {
            KeyframePackingSpec spec;
            if (kind == ROTATION) spec.m_recomputeComponentIdx = drop;
            for (unsigned i = 0, k = 0; i < width(kind); ++i) {
                if (kind == ROTATION && i == drop) continue;
                for (size_t n = 0; n < samples.size(); ++n) {
                    const float *const v = samples[n].value;
                    all[n] = { v + i, kind == ROTATION && v[drop] < 0 ? -1.0f : 1.0f, samples[n].tolerance * loosen * share };
                }
                spec.m_componentSpecs[k++] = smallest(all);
            }
            if (spec.GetNumBits() >= least) break;
            if (kind == ROTATION) {
                std::vector<Sample> loose = samples;
                for (Sample &s : loose) s.tolerance *= loosen;
                if (!good(spec, loose)) continue;
            }
            least = spec.GetNumBits();
            best = spec;
            break;
        }
    }
    return least <= 3 * MOST_BITS;
}

const std::vector<AnimationKeyframe> &keys_of(const Animation &a, Kind kind, size_t i)
{
    if (kind == USER) return a.m_userChannelAnimations[i].m_animation;
    const JointAnimation &j = a.m_jointAnimations[i];
    return kind == ROTATION ? j.m_rotationAnimation : kind == TRANSLATION ? j.m_translationAnimation : j.m_scaleAnimation;
}
size_t tracks_of(const Animation &a, Kind kind) { return kind == USER ? a.m_userChannelAnimations.size() : a.m_jointAnimations.size(); }

void constant_spec(KeyframePackingSpec &spec, const Animation &a, float tolerance, Kind kind)
{
    std::vector<Sample> samples;
    for (size_t i = 0; i < tracks_of(a, kind); ++i)
        if (keys_of(a, kind, i).size() == 1) samples.push_back({ keys_of(a, kind, i)[0].m_keyData.m_data, tolerance });
    spec = best_packing(kind, samples);
}
void moving_specs(std::vector<KeyframePackingSpec> &specs, const Animation &a, const std::vector<float> &tolerances, Kind kind)
{
    if (!tolerances.empty() && tolerances.size() < tracks_of(a, kind)) fail("there are fewer tolerances than tracks");
    specs.clear();
    for (size_t i = 0; i < tracks_of(a, kind); ++i) {
        std::vector<Sample> samples;
        for (const AnimationKeyframe &k : keys_of(a, kind, i))
            samples.push_back({ k.m_keyData.m_data, tolerances.empty() ? kDefaultTolerance : tolerances[i] });
        if (samples.size() > 1) specs.push_back(best_packing(kind, samples));
    }
}

} // namespace

KeyframePackingSpec ps3dk_animtool::best_packing(Kind kind, const std::vector<Sample> &samples)
{
    std::vector<Sample> all = samples;
    for (Sample &s : all) {
        for (unsigned i = 0; i < width(kind); ++i)
            if (!std::isfinite(s.value[i])) fail("a key is not a finite number");
        if (!(s.tolerance > 1e-7f)) s.tolerance = 1e-7f;
    }
    KeyframePackingSpec spec;
    if (samples.empty()) return spec;
    float loosen = 1;
    for (float step = 1.1f; !find(spec, kind, all, loosen); step *= 1.1f) loosen *= step;
    if (loosen > 1) {
        static const char *const names[] = { "rotations", "translations", "scales", "user channels" };
        LogWarning("libedgeanimtool: three components of %s cannot give the fourth one so exactly; the tolerance is %.1f times as large\n", names[kind], loosen);
    }
    return spec;
}

void ps3dk_animtool::put_packed(BitStream &to, Kind kind, const float *value, const KeyframePackingSpec &spec)
{
    if (kind == ROTATION) BitCompressQuat(to, value, spec);
    else if (kind == USER) BitCompressFloat(to, *value, spec);
    else BitCompressVec3(to, value, spec);
}

namespace Edge {
namespace Tools {

unsigned ComponentPackingSpec::Encode(float v) const
{
    const int e = (int)m_numExponentBits, m = (int)m_numMantissaBits;
    if (!e) {
        if (!m) return 0;
        const double top = (double)((1u << m) - 1), code = std::clamp(std::round((double)v * top), m_numSignBits ? -top - 1 : 0.0, top);
        const unsigned bits = (unsigned)(int64_t)code;
        return m + m_numSignBits == 32 ? bits : bits & ((1u << (m + (int)m_numSignBits)) - 1);
    }
    const unsigned sign = m_numSignBits && v < 0;
    const double size = m_numSignBits ? std::fabs((double)v) : std::max((double)v, 0.0);
    const int64_t bias = ((int64_t)1 << (e - 1)) - 1, last = ((int64_t)1 << (e + m)) - 1;
    int64_t code = 0;
    int exponent;
    const double part = std::frexp(size, &exponent);            // 0.5 to 1
    if (size > 0 && exponent - 1 + bias >= 0)
        code = std::min<int64_t>(((exponent - 1 + bias) << m) + std::llround((2 * part - 1) * (double)((int64_t)1 << m)), last);
    return (unsigned)((uint64_t)sign << (e + m) | (uint64_t)code);
}

float ComponentPackingSpec::Decode(unsigned bits) const
{
    const int e = (int)m_numExponentBits, m = (int)m_numMantissaBits;
    const int64_t all = (int64_t)bits & (((int64_t)1 << GetNumBits()) - 1), size = all & (((int64_t)1 << (e + m)) - 1);
    const bool sign = m_numSignBits && all >> (e + m) & 1;
    if (!e) return m ? (float)((double)(size - (sign ? (int64_t)1 << m : 0)) / (double)((1u << m) - 1)) : 0;
    const int bias = (1 << (e - 1)) - 1;
    const double number = std::ldexp(1 + (double)(size & (((int64_t)1 << m) - 1)) / (double)((int64_t)1 << m), (int)(size >> m) - bias);
    return (float)(sign ? -number : number);
}

KeyframePackingSpec::KeyframePackingSpec(unsigned packed) : m_recomputeComponentIdx(packed & 3)
{
    for (int i = 0; i < 3; ++i) {
        const unsigned field = packed >> (22 - 10 * i);
        m_componentSpecs[i] = ComponentPackingSpec(field >> 9 & 1, field >> 5 & 15, field & 31);
    }
}
unsigned KeyframePackingSpec::GetPackedSpec() const
{
    unsigned packed = m_recomputeComponentIdx & 3;
    for (int i = 0; i < 3; ++i) {
        const ComponentPackingSpec &c = m_componentSpecs[i];
        if (c.m_numSignBits > 1 || c.m_numExponentBits > 15 || c.m_numMantissaBits > 31 || c.GetNumBits() > MOST_BITS)
            fail("a component with %u, %u and %u bits for sign, exponent and mantissa is not possible", c.m_numSignBits, c.m_numExponentBits, c.m_numMantissaBits);
        packed |= (c.m_numSignBits << 9 | c.m_numExponentBits << 5 | c.m_numMantissaBits) << (22 - 10 * i);
    }
    return packed;
}

void BitCompressFloat(BitStream &to, float v, const KeyframePackingSpec &spec)
{
    to.Write(spec.m_componentSpecs[0].Encode(v), spec.m_componentSpecs[0].GetNumBits());
}
void BitCompressVec3(BitStream &to, const float *v, const KeyframePackingSpec &spec)
{
    for (int i = 0; i < 3; ++i) to.Write(spec.m_componentSpecs[i].Encode(v[i]), spec.m_componentSpecs[i].GetNumBits());
}
void BitCompressQuat(BitStream &to, const float *q, const KeyframePackingSpec &spec)
{
    unsigned bits[3];
    pack_rotation(bits, q, spec);
    for (int i = 0; i < 3; ++i) to.Write(bits[i], spec.m_componentSpecs[i].GetNumBits());
}

#define FIND(name, kind) \
    void FindBestPackingSpecConst##name(KeyframePackingSpec &spec, Animation &a, float tolerance) { constant_spec(spec, a, tolerance, kind); } \
    void FindBestPackingSpec##name(std::vector<KeyframePackingSpec> &specs, Animation &a, std::vector<float> &tolerances) \
    { \
        moving_specs(specs, a, tolerances, kind); \
    }
FIND(Rotations, ROTATION)
FIND(Translations, TRANSLATION)
FIND(Scales, SCALE)
FIND(UserChannels, USER)

} // namespace Tools
} // namespace Edge
