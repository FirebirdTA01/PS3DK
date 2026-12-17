// The PPU side of libedgeanim: main memory for poses, and single joints.
#include <edge/anim/edgeanim_ppu.h>

#include <math.h>
#include <string.h>

size_t edgeAnimComputeExternalStorageSize(unsigned int numSpus, int spuExternalStorageMask, size_t sizeExternalStoragePerSpu)
{
    EDGE_ASSERT(numSpus <= EDGE_ANIM_MAX_SPUS);
    return __builtin_popcount(spuExternalStorageMask & ((1u << numSpus) - 1)) * EDGE_ALIGN(sizeExternalStoragePerSpu, 16);
}

void edgeAnimPpuInitialize(EdgeAnimPpuContext *ppuContext, unsigned int numSpus, int spuExternalStorageMask,
    size_t sizeExternalStoragePerSpu, void *externalStorageBlock)
{
    const uint32_t size = EDGE_ALIGN(sizeExternalStoragePerSpu, 16);
    uint32_t ea = (uint32_t)(uintptr_t)externalStorageBlock;

    EDGE_ASSERT(EDGE_IS_ALIGNED(ppuContext, 16) && numSpus <= EDGE_ANIM_MAX_SPUS);
    EDGE_ASSERT(EDGE_IS_ALIGNED(ea, 16) && (ea || !spuExternalStorageMask || !size));
    memset(ppuContext, 0, sizeof *ppuContext);
    if (!ea) return;
    for (unsigned int i = 0; i < numSpus; ++i) {
        if (!(spuExternalStorageMask >> i & 1)) continue;
        ppuContext->poseCacheArray[i].sizePoseCache = size;
        ppuContext->poseCacheArray[i].eaPoseCache = ea;
        ea += size;
    }
}

void edgeAnimPpuFinalize(EdgeAnimPpuContext *ppuContext)
{
    memset(ppuContext, 0, sizeof *ppuContext);
}

namespace {

enum Kind { ROTATION, TRANSLATION, SCALE, USER };

// N bits from bit AT on, the most significant one first.
uint32_t take(const uint8_t *p, uint32_t &at, uint32_t n)
{
    uint32_t x = 0;
    for (; n > 0; --n, ++at) x = x << 1 | (p[at >> 3] >> (7 - (at & 7)) & 1);
    return x;
}

// The fourth component, the one at PLACE, from the three others.
void complete(float *v, uint32_t place, bool negative)
{
    const float rest = 1 - (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), largest = rest > 0 ? sqrtf(rest) : 0;
    for (uint32_t i = 3; i > place; --i) v[i] = v[i - 1];
    v[place] = negative ? -largest : largest;
}

// How the values of one kind are stored; docs/edge-animation.md has the format.
struct Form {
    Kind kind;
    bool packed, raw;
    const uint32_t *specs;

    uint32_t bits(uint32_t spec) const      // of a value
    {
        if (!packed) return kind == ROTATION ? (raw ? 128 : 48) : kind == USER ? 32 : 96;
        uint32_t n = 0;
        for (int shift = 22; shift > 0; shift -= 10) n += (spec >> (shift + 9) & 1) + (spec >> (shift + 5) & 15) + (spec >> shift & 31);
        return n;
    }
    // AT: in bits.
    void read(float *v, const uint8_t *p, uint32_t at, uint32_t spec) const
    {
        const int count = kind == USER ? 1 : kind == ROTATION && raw && !packed ? 4 : 3;
        if (!packed && kind == ROTATION && !raw) {
            const bool negative = take(p, at, 1);
            for (int i = 0; i < 3; ++i) v[i] = ((int)take(p, at, 15) - 16383) * (2 * 0.707106781f / 32767);
            complete(v, take(p, at, 2), negative);
        } else if (!packed) {
            memcpy(v, p + (at >> 3), 4 * count);
        } else {
            for (int i = 0; i < count; ++i) {
                const uint32_t field = spec >> (22 - 10 * i) & 1023, e = field >> 5 & 15, m = field & 31;
                const bool negative = take(p, at, field >> 9);
                const int exponent = take(p, at, e);
                const float fraction = take(p, at, m);
                if (e) v[i] = ldexpf(1 + ldexpf(fraction, -(int)m), exponent - ((1 << (e - 1)) - 1)) * (negative ? -1 : 1);
                else v[i] = m ? (fraction - (negative ? ldexpf(1, m) : 0)) / (ldexpf(1, m) - 1) : 0;
            }
            if (kind == ROTATION) complete(v, spec & 3, false);
        }
    }
};

void between(float *out, const float *a, const float *b, float f, Kind kind)
{
    const int count = kind == USER ? 1 : kind == ROTATION ? 4 : 3;
    float wa = 1 - f, wb = f;
    if (kind == ROTATION) {
        const float sign = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3] < 0 ? -1 : 1;
        float chord = 0;            // squared; also exact for a small angle
        for (int i = 0; i < 4; ++i) chord += (a[i] - sign * b[i]) * (a[i] - sign * b[i]);
        if (chord > 1e-7f) {
            const float half = sqrtf(chord) / 2, angle = 2 * asinf(half < 1 ? half : 1), k = 1 / sinf(angle);
            wa = sinf(wa * angle) * k;
            wb = sinf(wb * angle) * k;
        }
        wb *= sign;
    }
    for (int i = 0; i < count; ++i) out[i] = a[i] * wa + b[i] * wb;
}

int find(const uint16_t *table, uint32_t count, uint32_t index)
{
    for (uint32_t i = 0; i < count; ++i)
        if (table[i] == index) return i;
    return -1;
}

// The value of channel INDEX of one kind; OUT stays as it is if the animation has
// no such channel.
void value_of(float *out, const EdgeAnimAnimation *anim, Kind kind, uint32_t index, float seconds)
{
    const uint8_t *const file = (const uint8_t *)anim;
    const uint16_t still[4] = { anim->numConstRChannels, anim->numConstTChannels, anim->numConstSChannels, anim->numConstUserChannels };
    const uint16_t moving[4] = { anim->numAnimRChannels, anim->numAnimTChannels, anim->numAnimSChannels, anim->numAnimUserChannels };
    Form form = { kind, (anim->flags >> kind & 1) != 0, (anim->flags & EDGE_ANIM_FLAG_RAW_R) != 0,
                  EDGE_OFFSET_GET_POINTER(const uint32_t, anim->offsetPackingSpecs) };
    if (form.packed)
        for (int k = 0; k < kind; ++k) form.specs += 1 + moving[k];

    // The tables: constant R T S U, then animated.
    const uint16_t *still_table[5] = { anim->channelTables }, *moving_table[4];
    for (int k = 0; k < 4; ++k) still_table[k + 1] = still_table[k] + EDGE_ALIGN(still[k], k ? 4 : 8);
    moving_table[0] = still_table[4];
    for (int k = 0; k < 3; ++k) moving_table[k + 1] = moving_table[k] + EDGE_ALIGN(moving[k], 4);
    int c = find(still_table[kind], still[kind], index);
    if (c >= 0) {
        const uint8_t *const data[4] = {
            EDGE_OFFSET_GET_POINTER(const uint8_t, anim->offsetConstRData), EDGE_OFFSET_GET_POINTER(const uint8_t, anim->offsetConstTData),
            EDGE_OFFSET_GET_POINTER(const uint8_t, anim->offsetConstSData), EDGE_OFFSET_GET_POINTER(const uint8_t, anim->offsetConstUserData) };
        const uint32_t spec = form.packed ? form.specs[0] : 0;
        form.read(out, data[kind], c * form.bits(spec), spec);
        return;
    }
    c = find(moving_table[kind], moving[kind], index);
    if (c < 0) return;

    const float last_frame = anim->numFrames - 1;
    float time = seconds > 0 ? seconds : 0;
    time = (time < anim->duration ? time : anim->duration) * anim->sampleFrequency;
    if (!(time < last_frame)) time = last_frame;
    const EdgeAnimFrameSetInfo *info = EDGE_OFFSET_GET_POINTER(const EdgeAnimFrameSetInfo, anim->offsetFrameSetInfoArray);
    const uint32_t *entry = EDGE_OFFSET_GET_POINTER(const uint32_t, anim->offsetFrameSetDmaArray);     // size, offset
    for (int left = anim->numFrameSets - 2; left > 0 && time >= info[1].baseFrame; --left) ++info, entry += 2;
    time -= info->baseFrame;
    const uint32_t intra = info->numIntraFrames, frame = (uint32_t)time;

    // Sizes, first keys, bits, keys; the last keys are the first ones of the next set.
    const uint8_t *const set = file + entry[1], *const next = file + entry[3];
    const uint16_t *const sizes = (const uint16_t *)set;
    uint32_t first = 16, bits = 16, channels = 0, before = 0;
    for (int k = 0; k < 4; ++k) {
        if (k < kind) {
            first += sizes[k];
            before += moving[k];
        }
        bits += sizes[k];
        channels += moving[k];
    }
    uint32_t keys = bits + ((channels * intra + 7) >> 3);
    for (int k = 0; k < kind; ++k) keys += sizes[4 + k];

    uint32_t at = 0, number = 0, bit = before * intra;
    for (int i = 0; i < c; ++i) {
        const uint32_t size = form.bits(form.packed ? form.specs[1 + i] : 0);
        at += size;
        for (uint32_t k = 0; k < intra; ++k) number += size * take(set + bits, bit, 1);
    }
    const uint32_t spec = form.packed ? form.specs[1 + c] : 0, size = form.bits(spec);
    float a[4], b[4];
    uint32_t from = 0, to = intra + 1;
    form.read(a, set + first, at, spec);
    for (uint32_t k = 1; k <= intra; ++k) {
        if (!take(set + bits, bit, 1)) continue;
        if (k > frame) {
            to = k;
            break;
        }
        from = k;
        form.read(a, set + keys, number, spec);
        number += size;
    }
    if (to <= intra) form.read(b, set + keys, number, spec);
    else form.read(b, next + first, at, spec);
    const float f = (time - from) / (to - from);
    between(out, a, b, f < 1 ? f : 1, kind);
}

void check(const EdgeAnimAnimation *anim, const EdgeAnimSkeleton *skel)
{
    EDGE_ASSERT(anim->tag == edgeAnimGetAnimTag() && skel->tag == edgeAnimGetSkelTag());
    EDGE_ASSERT(anim->numJoints == skel->numJoints && anim->numFrameSets >= 2);
    (void)anim;
    (void)skel;
}

} // namespace

void edgeAnimEvaluateJoint(EdgeAnimJointTransform *outputJoint, const EdgeAnimAnimation *anim, const EdgeAnimSkeleton *skel,
    uint32_t jointIndex, float evalTime)
{
    float v[12] __attribute__((aligned(16)));
    check(anim, skel);
    EDGE_ASSERT(jointIndex < skel->numJoints);
    memcpy(v, EDGE_OFFSET_GET_POINTER(const uint8_t, skel->offsetBasePose) + jointIndex * sizeof v, sizeof v);
    for (int k = ROTATION; k <= SCALE; ++k) value_of(v + 4 * k, anim, (Kind)k, jointIndex, evalTime);
    memcpy((void *)outputJoint, v, sizeof v);
}

float edgeAnimEvaluateUserChannel(const EdgeAnimAnimation *anim, const EdgeAnimSkeleton *skel, uint32_t channelIndex, float evalTime)
{
    float v[4] = { 0, 0, 0, 0 };
    check(anim, skel);
    EDGE_ASSERT(channelIndex < skel->numUserChannels);
    value_of(v, anim, USER, channelIndex, evalTime);
    return v[0];
}
