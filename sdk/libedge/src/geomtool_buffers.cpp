// libedgegeomtool: formats and buffers.  For tools on any computer and for the PPU:
// numbers are written byte by byte, as the PS3 reads them.
#include "geomtool.h"

#include <math.h>
#include <string.h>
#ifdef __PPU__
# include <malloc.h>
#endif

using namespace ps3dk_geomtool;

namespace ps3dk_geomtool {

void put(uint8_t *to, uint32_t value, uint32_t bytes)
{
    while (bytes--) {
        to[bytes] = (uint8_t)value;
        value >>= 8;
    }
}

uint8_t *new_buffer(uint64_t bytes)
{
    CHECK(bytes <= 0xfffffff0u, "a buffer is larger than 4 GB");
    const uint32_t size = round_up(bytes ? (uint32_t)bytes : 1, 16);
    uint8_t *const p = (uint8_t *)edgeGeomAlloc(size);
    CHECK(p, "no memory");
    memset(p, 0, size);
    return p;
}

void dma_sizes(uint64_t bytes, uint16_t *sizes, uint32_t count)
{
    CHECK(bytes <= count * 16384, "a buffer is too large for its transfers");
    bytes = round_up((uint32_t)bytes, 16);
    for (uint32_t i = 0; i < count; ++i) {
        sizes[i] = (uint16_t)std::min(bytes, (uint64_t)16384);
        bytes -= sizes[i];
    }
}

Ranges matrix_ranges(const std::vector<uint32_t> &used)
{
    Ranges r = {};
    if (used.empty()) return r;
    // Cut at the widest gap.
    size_t cut = used.size();
    uint32_t widest = 1;
    for (size_t i = 1; i < used.size(); ++i)
        if (used[i] - used[i - 1] > widest) widest = used[i] - used[i - 1], cut = i;
    r.first[0] = used[0];
    r.count[0] = used[cut - 1] - used[0] + 1;
    if (cut < used.size()) {
        r.first[1] = used[cut];
        r.count[1] = used.back() - used[cut] + 1;
    }
    return r;
}

} // namespace ps3dk_geomtool

// ---- Memory ----------------------------------------------------------------------

namespace {

void *usual_alloc(size_t size, const char *, const uint32_t)
{
#ifdef __PPU__
    return memalign(128, size);
#else
    return malloc(size);
#endif
}
void usual_free(void *p, const char *, const uint32_t) { free(p); }

EdgeGeomAllocFunc alloc_function = usual_alloc;
EdgeGeomFreeFunc free_function = usual_free;

} // namespace

void EdgeGeomSetAllocFunc(EdgeGeomAllocFunc func) { alloc_function = func ? func : usual_alloc; }
void EdgeGeomSetFreeFunc(EdgeGeomFreeFunc func) { free_function = func ? func : usual_free; }
void *edgeGeomAllocEx(size_t size, const char *file, const uint32_t line) { return alloc_function(size, file, line); }
void edgeGeomFreeEx(void *p, const char *file, const uint32_t line) { if (p) free_function(p, file, line); }

// ---- Formats ---------------------------------------------------------------------

namespace {

uint8_t slots[256];
bool slots_set;

const uint8_t *slot_table()
{
    if (!slots_set) {
        memset(slots, 255, sizeof slots);
        slots[EDGE_GEOM_ATTRIBUTE_ID_POSITION] = 0;
        slots[EDGE_GEOM_ATTRIBUTE_ID_NORMAL] = 2;
        slots[EDGE_GEOM_ATTRIBUTE_ID_COLOR] = 3;
        slots[EDGE_GEOM_ATTRIBUTE_ID_INSTANCED_COLOR] = 4;
        for (uint32_t i = 0; i < 4; ++i) slots[EDGE_GEOM_ATTRIBUTE_ID_UV0 + i] = (uint8_t)(8 + i);
        slots[EDGE_GEOM_ATTRIBUTE_ID_TANGENT] = 14;
        slots[EDGE_GEOM_ATTRIBUTE_ID_BINORMAL] = 15;
        slots_set = true;
    }
    return slots;
}

uint32_t size_of(uint32_t type, uint32_t count)
{
    switch (type) {
    case EDGE_GEOM_ATTRIBUTE_FORMAT_F32: return 4 * count;
    case EDGE_GEOM_ATTRIBUTE_FORMAT_I16N:
    case EDGE_GEOM_ATTRIBUTE_FORMAT_I16:
    case EDGE_GEOM_ATTRIBUTE_FORMAT_F16: return 2 * count;
    case EDGE_GEOM_ATTRIBUTE_FORMAT_U8N:
    case EDGE_GEOM_ATTRIBUTE_FORMAT_U8: return count;
    case EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N: return 4;
    case EDGE_GEOM_ATTRIBUTE_FORMAT_UNIT_VECTOR: return 3;
    default: return 0;
    }
}

uint32_t size_of(const EdgeGeomRsxVertexAttributeDefinition &a) { return size_of(a.m_type, a.m_count); }
uint32_t size_of(const EdgeGeomSpuVertexAttributeDefinition &a)
{
    if (a.m_type != kSpuAttr_FixedPoint) return size_of(a.m_type, a.m_count);
    uint32_t bits = 0;
    for (uint32_t c = 0; c < a.m_count && c < 4; ++c) bits += a.m_fixedPointBitDepthInteger[c] + a.m_fixedPointBitDepthFractional[c];
    return (bits + 7) / 8;
}

bool right_bits(const EdgeGeomRsxVertexAttributeDefinition &) { return true; }
bool right_bits(const EdgeGeomSpuVertexAttributeDefinition &a)
{
    if (a.m_type != kSpuAttr_FixedPoint) return true;
    uint32_t sum = 0;
    for (uint32_t c = 0; c < a.m_count; ++c) {
        const uint32_t i = a.m_fixedPointBitDepthInteger[c], f = a.m_fixedPointBitDepthFractional[c];
        if (i > 32 || f > 32 || i + f == 0 || i + f > 32) return false;
        sum += i + f;
    }
    return sum % 8 == 0;
}

template <class Format>
bool valid(const Format &f, uint32_t last_type)
{
    if (f.m_numAttributes > 16 || f.m_vertexStride > 255) return false;
    bool used[255] = {}, seen[256] = {};
    for (uint32_t i = 0; i < f.m_numAttributes; ++i) {
        const auto &a = f.m_attributeDefinition[i];
        const uint32_t type = a.m_type, id = a.m_attributeId;
        if (type < EDGE_GEOM_ATTRIBUTE_FORMAT_I16N || type > last_type || a.m_count < 1 || a.m_count > 4) return false;
        if (type == EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N && a.m_count != 1) return false;
        if (type == EDGE_GEOM_ATTRIBUTE_FORMAT_UNIT_VECTOR && a.m_count < 3) return false;
        if (!right_bits(a) || id == EDGE_GEOM_ATTRIBUTE_ID_UNKNOWN || id > 255 || seen[id]) return false;
        seen[id] = true;
        const uint32_t size = size_of(a);
        if (a.m_byteOffset > f.m_vertexStride || size > f.m_vertexStride - a.m_byteOffset) return false;
        for (uint32_t b = 0; b < size; ++b) {
            if (used[a.m_byteOffset + b]) return false;
            used[a.m_byteOffset + b] = true;
        }
    }
    return true;
}

// The formats with a number: position, normal, tangent, binormal.
struct Part { uint8_t type, count; };
constexpr Part F32_3 = { EDGE_GEOM_ATTRIBUTE_FORMAT_F32, 3 }, X11 = { EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N, 1 };
constexpr Part I16N_4 = { EDGE_GEOM_ATTRIBUTE_FORMAT_I16N, 4 }, FIXED = { EDGE_GEOM_ATTRIBUTE_FORMAT_FIXED_POINT, 3 };
constexpr Part UNIT = { EDGE_GEOM_ATTRIBUTE_FORMAT_UNIT_VECTOR, 4 };
const struct { uint32_t count; Part parts[4]; } built_in[] = {
    { 1, { F32_3 } }, { 3, { F32_3, X11, X11 } }, { 3, { F32_3, X11, I16N_4 } }, { 4, { F32_3, X11, X11, X11 } },
    { 3, { FIXED, UNIT, UNIT } }, { 4, { FIXED, UNIT, UNIT, UNIT } }, { 0, {} },
};

void set_bits(EdgeGeomRsxVertexAttributeDefinition &) {}
void set_bits(EdgeGeomSpuVertexAttributeDefinition &a)
{
    if (a.m_type != kSpuAttr_FixedPoint) return;
    for (uint32_t c = 0; c < a.m_count; ++c) a.m_fixedPointBitDepthInteger[c] = 4, a.m_fixedPointBitDepthFractional[c] = 12;
}

template <class Format>
Format *make_format(uint32_t row, Format *out)
{
    if (!out) out = (Format *)new_buffer(sizeof(Format));
    memset(out, 0, sizeof *out);
    out->m_numAttributes = built_in[row].count;
    for (uint32_t i = 0; i < out->m_numAttributes; ++i) {
        auto &a = out->m_attributeDefinition[i];
        a.m_type = (decltype(a.m_type))built_in[row].parts[i].type;
        a.m_count = built_in[row].parts[i].count;
        a.m_attributeId = (EdgeGeomAttributeId)(EDGE_GEOM_ATTRIBUTE_ID_POSITION + i);
        a.m_byteOffset = out->m_vertexStride;
        set_bits(a);
        out->m_vertexStride += size_of(a);
    }
    return out;
}

bool same_bits(const EdgeGeomRsxVertexAttributeDefinition &, const EdgeGeomRsxVertexAttributeDefinition &) { return true; }
bool same_bits(const EdgeGeomSpuVertexAttributeDefinition &a, const EdgeGeomSpuVertexAttributeDefinition &b)
{
    if (a.m_type != kSpuAttr_FixedPoint) return true;       // else they mean nothing
    for (uint32_t c = 0; c < a.m_count; ++c)
        if (a.m_fixedPointBitDepthInteger[c] != b.m_fixedPointBitDepthInteger[c] ||
            a.m_fixedPointBitDepthFractional[c] != b.m_fixedPointBitDepthFractional[c]) return false;
    return true;
}

template <class Format>
bool same(const Format &a, const Format &b)
{
    if (a.m_numAttributes != b.m_numAttributes || a.m_vertexStride != b.m_vertexStride) return false;
    for (uint32_t i = 0; i < a.m_numAttributes; ++i) {
        const auto &p = a.m_attributeDefinition[i], &q = b.m_attributeDefinition[i];
        if (p.m_type != q.m_type || p.m_count != q.m_count || p.m_attributeId != q.m_attributeId || p.m_byteOffset != q.m_byteOffset ||
            !same_bits(p, q)) return false;
    }
    return true;
}

// Rows of BUILT_IN for the RSX: 0 to 3 and the empty one.
uint32_t rsx_row(uint32_t id) { return id == EDGE_GEOM_RSX_VERTEX_FORMAT_EMPTY ? EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY : id; }

} // namespace

bool edgeGeomSpuVertexFormatIsValid(const EdgeGeomSpuVertexFormat &f) { return valid(f, EDGE_GEOM_ATTRIBUTE_FORMAT_UNIT_VECTOR); }
bool edgeGeomRsxVertexFormatIsValid(const EdgeGeomRsxVertexFormat &f) { return valid(f, EDGE_GEOM_ATTRIBUTE_FORMAT_U8); }

EdgeGeomSpuVertexFormat *edgeGeomGetSpuVertexFormat(uint32_t id, EdgeGeomSpuVertexFormat *out)
{
    return id <= EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY ? make_format(id, out) : nullptr;
}
EdgeGeomRsxVertexFormat *edgeGeomGetRsxVertexFormat(uint32_t id, EdgeGeomRsxVertexFormat *out)
{
    return id <= EDGE_GEOM_RSX_VERTEX_FORMAT_EMPTY ? make_format(rsx_row(id), out) : nullptr;
}

uint8_t edgeGeomGetSpuVertexFormatId(const EdgeGeomSpuVertexFormat &format)
{
    for (uint32_t id = 0; id <= EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY; ++id) {
        EdgeGeomSpuVertexFormat f;
        if (same(*make_format(id, &f), format)) return (uint8_t)id;
    }
    return 255;
}
uint8_t edgeGeomGetRsxVertexFormatId(const EdgeGeomRsxVertexFormat &format)
{
    for (uint32_t id = 0; id <= EDGE_GEOM_RSX_VERTEX_FORMAT_EMPTY; ++id) {
        EdgeGeomRsxVertexFormat f;
        if (same(*make_format(rsx_row(id), &f), format)) return (uint8_t)id;
    }
    return 255;
}

uint32_t edgeGeomGetSpuVertexAttributeSize(const EdgeGeomSpuVertexAttributeDefinition &a) { return size_of(a); }
uint32_t edgeGeomGetRsxVertexAttributeSize(const EdgeGeomRsxVertexAttributeDefinition &a) { return size_of(a); }

uint8_t edgeGeomGetAttributeSlotIndex(EdgeGeomAttributeId id) { return (uint32_t)id < 256 ? slot_table()[id] : 255; }
void edgeGeomSetAttributeSlotIndex(EdgeGeomAttributeId id, uint8_t slot)
{
    CHECK((uint32_t)id < 256 && slot < 16, "a vertex program has the inputs 0 to 15");
    slot_table();
    slots[id] = slot;
}

namespace {

// A head of 8 bytes, the attributes, then the bits of fixed point numbers.
template <class Format>
uint8_t *describe(const Format &f, uint16_t *out_size, bool rsx)
{
    uint32_t fixed = 0;
    for (uint32_t i = 0; i < f.m_numAttributes; ++i) fixed += f.m_attributeDefinition[i].m_type == EDGE_GEOM_ATTRIBUTE_FORMAT_FIXED_POINT;
    const uint32_t blocks = f.m_numAttributes + fixed, size = 8 * (1 + blocks);
    uint8_t *const out = new_buffer(size);
    out[0] = (uint8_t)f.m_numAttributes;
    out[1] = (uint8_t)f.m_vertexStride;
    out[2] = (uint8_t)blocks;
    fixed = 8 * f.m_numAttributes;
    for (uint32_t i = 0; i < f.m_numAttributes; ++i) {
        const auto &a = f.m_attributeDefinition[i];
        const uint8_t slot = edgeGeomGetAttributeSlotIndex(a.m_attributeId);
        CHECK(!rsx || slot < 16, "an attribute has no input of the vertex program: call edgeGeomSetAttributeSlotIndex");
        uint8_t *const b = out + 8 + 8 * i;
        b[0] = (uint8_t)a.m_byteOffset;
        b[1] = (uint8_t)a.m_type;
        b[2] = (uint8_t)a.m_count;
        b[3] = (uint8_t)a.m_attributeId;
        b[4] = (uint8_t)size_of(a);
        b[5] = slot < 16 ? slot : 0;
        if constexpr (std::is_same_v<Format, EdgeGeomSpuVertexFormat>) {
            if (a.m_type != kSpuAttr_FixedPoint) continue;
            b[6] = (uint8_t)fixed;
            for (uint32_t c = 0; c < a.m_count; ++c) {
                out[8 + fixed + 2 * c] = (uint8_t)a.m_fixedPointBitDepthInteger[c];
                out[8 + fixed + 2 * c + 1] = (uint8_t)a.m_fixedPointBitDepthFractional[c];
            }
            fixed += 8;
        }
    }
    *out_size = (uint16_t)round_up(size, 16);
    return out;
}

} // namespace

void edgeGeomMakeSpuStreamDescription(const EdgeGeomSpuVertexFormat &format, uint8_t **out, uint16_t *out_size)
{
    CHECK(edgeGeomSpuVertexFormatIsValid(format), "the vertex format is not valid");
    *out = describe(format, out_size, false);
}
void edgeGeomMakeRsxStreamDescription(const EdgeGeomRsxVertexFormat &format, uint8_t **out, uint16_t *out_size)
{
    CHECK(edgeGeomRsxVertexFormatIsValid(format), "the vertex format is not valid");
    *out = describe(format, out_size, true);
}

// ---- Vertexes --------------------------------------------------------------------

namespace {

int32_t nearest(float v, float low, float high)
{
    return (int32_t)floorf(std::min(std::max(v, low), high) + 0.5f);      // NaN becomes LOW
}

uint32_t half(float v)
{
    uint32_t all;
    memcpy(&all, &v, 4);
    const uint32_t sign = all >> 16 & 0x8000, size = all & 0x7fffffff;
    if (size > 0x477fe000) return sign | 0x7bff;        // 65504 at most
    if (size < 113u << 23) return sign | (uint32_t)(fabsf(v) * 16777216.0f + 0.5f);
    return sign | (size + 0x1000 - (112u << 23)) >> 13;
}

// Two components in 10 bits each, which one is missing, the signs of w and of that one.
uint32_t unit_vector(const float *v, uint32_t count)
{
    const float length = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    float n[3] = { 1, 0, 0 };
    if (length > 0) for (uint32_t i = 0; i < 3; ++i) n[i] = v[i] / length;
    uint32_t largest = 0;
    for (uint32_t i = 1; i < 3; ++i) if (fabsf(n[i]) > fabsf(n[largest])) largest = i;
    const float step = 0.70710678118654752f / 512, low = -0.70710678118654752f * (1 - 0.5f / 512);
    uint32_t q[2], k = 0;
    for (uint32_t i = 0; i < 3; ++i) if (i != largest) q[k++] = (uint32_t)nearest((n[i] - low) / step, 0, 1023);
    const bool plus_w = count < 4 || !(v[3] < 0);
    return q[0] << 14 | q[1] << 4 | largest << 2 | (uint32_t)plus_w << 1 | (uint32_t)(n[largest] >= 0);
}

void write_attribute(uint8_t *to, uint32_t type, uint32_t count, const float *v)
{
    switch (type) {
    case EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N:
        put(to, (nearest(v[0] * 1023, -1023, 1023) & 2047) | (nearest(v[1] * 1023, -1023, 1023) & 2047) << 11 |
                (uint32_t)(nearest(v[2] * 511, -511, 511) & 1023) << 22, 4);
        return;
    case EDGE_GEOM_ATTRIBUTE_FORMAT_UNIT_VECTOR:
        put(to, unit_vector(v, count), 3);
        return;
    }
    for (uint32_t c = 0; c < count; ++c) {
        uint32_t bits;
        switch (type) {
        case EDGE_GEOM_ATTRIBUTE_FORMAT_F32: memcpy(&bits, v + c, 4); put(to + 4 * c, bits, 4); break;
        case EDGE_GEOM_ATTRIBUTE_FORMAT_F16: put(to + 2 * c, half(v[c]), 2); break;
        case EDGE_GEOM_ATTRIBUTE_FORMAT_I16N: put(to + 2 * c, (uint32_t)nearest(v[c] * 32767, -32767, 32767), 2); break;
        case EDGE_GEOM_ATTRIBUTE_FORMAT_I16: put(to + 2 * c, (uint32_t)nearest(v[c], -32768, 32767), 2); break;
        case EDGE_GEOM_ATTRIBUTE_FORMAT_U8N: to[c] = (uint8_t)nearest(v[c] * 255, 0, 255); break;
        case EDGE_GEOM_ATTRIBUTE_FORMAT_U8: to[c] = (uint8_t)nearest(v[c], 0, 255); break;
        }
    }
}

const float *find(const Source &s, EdgeGeomAttributeId id)
{
    for (uint32_t i = 0; i < s.attributes; ++i) if (s.ids[i] == id) return s.data + s.starts[i];
    CHECK(false, "an attribute of the format is not in the source data");
    return nullptr;
}

int64_t fixed_value(float v, uint32_t fraction)
{
    const double n = floor(ldexp((double)v, (int)fraction) + 0.5);
    CHECK(fabs(n) <= 4294967296.0, "a fixed point number is too large");
    return (int64_t)n;
}

// All components one after the other, the first one in the highest bits.
void write_fixed(uint8_t *to, const EdgeGeomSpuVertexAttributeDefinition &a, const float *v, const int32_t *offsets)
{
    uint32_t at = 0;
    for (uint32_t c = 0; c < a.m_count; ++c) {
        const uint32_t size = a.m_fixedPointBitDepthInteger[c] + a.m_fixedPointBitDepthFractional[c];
        const uint64_t n = (uint64_t)(fixed_value(v[c], a.m_fixedPointBitDepthFractional[c]) - offsets[c]);
        CHECK(n >> size == 0, "a part is too large for the integer bits of a fixed point attribute");
        for (uint32_t b = size; b-- > 0; ++at) to[at / 8] |= (uint8_t)((n >> b & 1) << (7 - at % 8));
    }
}

} // namespace

namespace ps3dk_geomtool {

uint8_t *spu_vertexes(const Source &s, const uint32_t *vertexes, uint32_t count, const EdgeGeomSpuVertexFormat &f, uint32_t **out_offsets,
                      uint32_t *out_offsets_size)
{
    CHECK(edgeGeomSpuVertexFormatIsValid(f), "the vertex format is not valid");
    uint32_t fixed = 0;
    for (uint32_t i = 0; i < f.m_numAttributes; ++i) fixed += f.m_attributeDefinition[i].m_type == kSpuAttr_FixedPoint;
    *out_offsets = fixed ? (uint32_t *)new_buffer(16 * fixed) : nullptr;
    *out_offsets_size = 16 * fixed;
    uint8_t *const out = new_buffer((uint64_t)count * f.m_vertexStride), *offsets_at = (uint8_t *)*out_offsets;
    for (uint32_t i = 0; i < f.m_numAttributes; ++i) {
        const EdgeGeomSpuVertexAttributeDefinition &a = f.m_attributeDefinition[i];
        const float *const from = find(s, a.m_attributeId);
        int32_t offsets[4] = {};
        if (a.m_type == kSpuAttr_FixedPoint) {
            for (uint32_t c = 0; c < a.m_count; ++c, offsets_at += 4) {
                int64_t least = count ? INT64_MAX : 0;
                for (uint32_t k = 0; k < count; ++k)
                    least = std::min(least, fixed_value(from[(size_t)vertexes[k] * s.stride + c], a.m_fixedPointBitDepthFractional[c]));
                CHECK(least >= INT32_MIN && least <= INT32_MAX, "a fixed point number is too large");
                offsets[c] = (int32_t)least;
                put(offsets_at, (uint32_t)offsets[c], 4);
            }
            offsets_at += 4 * (4 - a.m_count);
        }
        for (uint32_t k = 0; k < count; ++k) {
            const float *const v = from + (size_t)vertexes[k] * s.stride;
            uint8_t *const to = out + k * f.m_vertexStride + a.m_byteOffset;
            if (a.m_type == kSpuAttr_FixedPoint) write_fixed(to, a, v, offsets);
            else write_attribute(to, a.m_type, a.m_count, v);
        }
    }
    return out;
}

bool moves(const Source &s, uint32_t vertex, const EdgeGeomSpuVertexFormat &f)
{
    for (uint32_t i = 0; i < f.m_numAttributes; ++i) {
        const EdgeGeomSpuVertexAttributeDefinition &a = f.m_attributeDefinition[i];
        const float *const v = find(s, a.m_attributeId) + (size_t)vertex * s.stride;
        const uint32_t count = a.m_type == kSpuAttr_X11Y11Z10N ? 3 : a.m_count;
        for (uint32_t c = 0; c < count; ++c) if (v[c] != 0) return true;
    }
    return false;
}

} // namespace ps3dk_geomtool

void edgeGeomMakeSpuVertexBuffer(const float *source, uint32_t stride, const uint16_t *starts, const EdgeGeomAttributeId *ids,
                                 uint8_t attributes, const uint32_t *originals, uint32_t count, const EdgeGeomSpuVertexFormat &format,
                                 uint8_t **out, uint16_t out_sizes[3], uint32_t **out_offsets, uint32_t *out_offsets_size)
{
    dma_sizes((uint64_t)count * format.m_vertexStride, out_sizes, 3);
    *out = spu_vertexes({ source, stride, starts, ids, attributes }, originals, count, format, out_offsets, out_offsets_size);
}

void edgeGeomMakeRsxVertexBuffer(const float *source, uint32_t stride, const uint16_t *starts, const EdgeGeomAttributeId *ids,
                                 uint8_t attributes, const uint32_t *originals, uint32_t count, const EdgeGeomRsxVertexFormat &format,
                                 bool big_endian, uint8_t **out, uint32_t *out_size)
{
    CHECK(edgeGeomRsxVertexFormatIsValid(format), "the vertex format is not valid");
    const Source s = { source, stride, starts, ids, attributes };
    const uint64_t bytes = (uint64_t)count * format.m_vertexStride;
    *out = new_buffer(bytes);
    *out_size = round_up((uint32_t)bytes, 16);
    for (uint32_t i = 0; i < format.m_numAttributes; ++i) {
        const EdgeGeomRsxVertexAttributeDefinition &a = format.m_attributeDefinition[i];
        const float *const from = find(s, a.m_attributeId);
        const uint32_t size = size_of(a), word = a.m_type == kRsxAttr_F32 || a.m_type == kRsxAttr_X11Y11Z10N ? 4
                                                 : a.m_type == kRsxAttr_U8 || a.m_type == kRsxAttr_U8N ? 1 : 2;
        for (uint32_t k = 0; k < count; ++k) {
            uint8_t *const to = *out + k * format.m_vertexStride + a.m_byteOffset;
            write_attribute(to, a.m_type, a.m_count, from + (size_t)originals[k] * stride);
            if (!big_endian) for (uint32_t b = 0; b < size; b += word) std::reverse(to + b, to + b + word);
        }
    }
}

// ---- Skinning --------------------------------------------------------------------

void edgeGeomMakeSkinningBuffer(const int32_t *matrixes, const float *weights, EdgeGeomSkinningFlavor flavor, EdgeGeomMatrixFormat format,
                                const uint32_t *originals, uint32_t count, uint8_t **out, uint16_t out_sizes[2],
                                uint16_t out_offsets[2], uint16_t out_matrix_sizes[2])
{
    const bool single = is_single(flavor);
    dma_sizes((uint64_t)count * (single ? 1 : 8), out_sizes, 2);
    std::vector<uint32_t> used;
    for (uint32_t k = 0; k < count; ++k) add_matrixes(matrixes, originals[k], used);
    const Ranges r = matrix_ranges(used);
    CHECK(r.count[0] + r.count[1] <= 256, "a part uses matrices that are too far apart");
    const uint32_t bytes = matrix_size(format);
    for (uint32_t i = 0; i < 2; ++i) {
        CHECK(r.first[i] + r.count[i] <= 65535 / bytes, "a matrix has a too large number");
        out_offsets[i] = (uint16_t)(r.first[i] * bytes);
        out_matrix_sizes[i] = (uint16_t)(r.count[i] * bytes);
    }
    *out = new_buffer(count * (single ? 1 : 8));
    for (uint32_t k = 0; k < count; ++k) {
        struct { float weight; uint32_t matrix, part; float rest; } bones[4];
        uint32_t n = 0;
        float sum = 0;
        for (uint32_t i = 0; i < 4; ++i) {
            const size_t at = 4 * (size_t)originals[k] + i;
            if (matrixes[at] < 0) continue;
            const float w = single && !weights ? 1 : weights[at];
            if (!(w > 0)) continue;
            const uint32_t m = (uint32_t)matrixes[at];
            bones[n].weight = w;
            bones[n++].matrix = m < r.first[0] + r.count[0] ? m - r.first[0] : m - r.first[1] + r.count[0];
            sum += w;
        }
        CHECK(n && sum > 0 && sum < 1e30f, "a vertex of a skinned part has no weights");
        std::stable_sort(bones, bones + n, [](const auto &a, const auto &b) { return a.weight > b.weight; });
        if (single) {
            (*out)[k] = (uint8_t)bones[0].matrix;
            continue;
        }
        // Parts of 255.  What rounding down left goes to those that lost the most.
        uint32_t left = 255;
        for (uint32_t i = 0; i < n; ++i) {
            const float part = bones[i].weight / sum * 255;
            bones[i].part = std::min((uint32_t)part, left);
            bones[i].rest = part - (float)bones[i].part;
            left -= bones[i].part;
        }
        while (left) {
            uint32_t most = 0;
            for (uint32_t i = 1; i < n; ++i) if (bones[i].rest > bones[most].rest) most = i;
            ++bones[most].part;
            bones[most].rest -= 1;
            --left;
        }
        for (uint32_t i = 0; i < n; ++i) {
            (*out)[8 * k + 2 * i] = (uint8_t)bones[i].part;
            (*out)[8 * k + 2 * i + 1] = (uint8_t)bones[i].matrix;
        }
    }
}

// ---- Blend shapes ----------------------------------------------------------------

void edgeGeomMakeBlendShapeBuffer(const float *deltas, uint32_t stride, const EdgeGeomSpuVertexFormat &format, const uint16_t *starts,
                                  const EdgeGeomAttributeId *ids, uint8_t attributes, const uint32_t *originals, uint32_t count,
                                  uint8_t **out, uint16_t *out_size)
{
    CHECK(edgeGeomSpuVertexFormatIsValid(format), "the vertex format is not valid");
    CHECK(count <= EDGE_GEOM_TOOL_MAX_VERTEXES, "a part with blend shapes has at most 2048 vertexes");
    const Source s = { deltas, stride, starts, ids, attributes };
    std::vector<uint32_t> moved;
    std::vector<uint16_t> runs;                 // first vertex << 5 | length - 1
    for (uint32_t k = 0, last = ~0u; k < count; ++k) {
        if (!moves(s, originals[k], format)) continue;
        if (last + 1 == k && k && (runs.back() & 31) != 31) ++runs.back();
        else runs.push_back((uint16_t)(k << 5));
        moved.push_back(originals[k]);
        last = k;
    }
    uint32_t *offsets, offsets_size;
    uint16_t description_size;
    uint8_t *description;
    edgeGeomMakeSpuStreamDescription(format, &description, &description_size);
    uint8_t *const vertexes = spu_vertexes(s, moved.data(), (uint32_t)moved.size(), format, &offsets, &offsets_size);
    const uint32_t vertexes_size = round_up((uint32_t)moved.size() * format.m_vertexStride, 16), runs_size = round_up(2 * (uint32_t)runs.size(), 16);
    const uint32_t size = 32 + description_size + offsets_size + vertexes_size + runs_size;
    CHECK(size <= 65535, "a blend shape of a part is too large");
    uint8_t *const p = *out = new_buffer(size);
    const uint32_t head[] = { description_size, offsets_size, vertexes_size, runs_size, (uint32_t)moved.size() };
    for (uint32_t i = 0; i < 5; ++i) put(p + 4 * i, head[i], 4);
    uint8_t *at = p + 32;
    memcpy(at, description, description_size);
    at += description_size;
    if (offsets) memcpy(at, offsets, offsets_size);
    at += offsets_size;
    memcpy(at, vertexes, vertexes_size);
    at += vertexes_size;
    for (size_t i = 0; i < runs.size(); ++i) put(at + 2 * i, runs[i], 2);
    edgeGeomFree(description);
    edgeGeomFree(offsets);
    edgeGeomFree(vertexes);
    *out_size = (uint16_t)size;
}

bool edgeGeomBlendShapeAffectsSegment(const float *deltas, uint32_t stride, const EdgeGeomSpuVertexFormat &format, const uint16_t *starts,
                                      const EdgeGeomAttributeId *ids, uint8_t attributes, const uint32_t *originals, uint32_t count)
{
    for (uint32_t k = 0; k < count; ++k) if (moves({ deltas, stride, starts, ids, attributes }, originals[k], format)) return true;
    return false;
}

void edgeGeomGetBlendedVertexes(const float *deltas, uint32_t vertexes, uint32_t stride, const EdgeGeomSpuVertexFormat &format,
                                const uint16_t *starts, const EdgeGeomAttributeId *ids, uint8_t attributes, uint32_t shapes,
                                const uint32_t *triangles, uint32_t triangle_count, uint32_t **out, uint32_t *out_count)
{
    check_triangles(triangle_count);
    std::vector<uint32_t> blended(triangles, triangles + 3 * (size_t)triangle_count);
    std::sort(blended.begin(), blended.end());
    blended.erase(std::unique(blended.begin(), blended.end()), blended.end());
    size_t n = 0;
    for (const uint32_t v : blended) {
        CHECK(v < vertexes, "a triangle uses a vertex that is not there");
        bool any = false;
        for (uint32_t i = 0; i < shapes && !any; ++i)
            any = moves({ deltas + (size_t)i * vertexes * stride, stride, starts, ids, attributes }, v, format);
        if (any) blended[n++] = v;
    }
    *out = (uint32_t *)new_buffer(4 * (uint64_t)n);
    if (n) memcpy(*out, blended.data(), 4 * n);
    *out_count = (uint32_t)n;
}

// ---- Indexes ---------------------------------------------------------------------

namespace {

struct Bits {
    std::vector<uint8_t> bytes;
    uint32_t used = 0;
    void add(uint32_t value, uint32_t bits)
    {
        while (bits--) {
            if (used++ % 8 == 0) bytes.push_back(0);
            bytes.back() |= (uint8_t)((value >> bits & 1) << (7 - (used - 1) % 8));
        }
    }
};

// For each triangle two bits: which edge of the last one it starts with, or 3.  One bit
// for each other index: 0 if it is the next number.  The others as differences to the
// one eight before.
std::vector<uint8_t> compress(const uint32_t *t, uint32_t triangles)
{
    Bits codes, flags, table;
    std::vector<uint32_t> numbers;
    uint32_t next = 0;
    const auto fresh = [&](uint32_t v) {
        flags.add(v != next, 1);
        if (v == next) ++next;
        else numbers.push_back(v);
    };
    uint32_t last[3] = {}, now[3];
    for (uint32_t i = 0; i < triangles; ++i, t += 3) {
        std::copy(t, t + 3, now);
        const uint32_t code = i ? turn(last, now) : 3;
        codes.add(code, 2);
        for (uint32_t c = code == 3 ? 0 : 2; c < 3; ++c) fresh(now[c]);
        std::copy(now, now + 3, last);
    }
    int32_t least = 0, most = 0;
    std::vector<int32_t> steps(numbers.size());
    for (size_t i = 0; i < numbers.size(); ++i) {
        steps[i] = (int16_t)(uint16_t)(numbers[i] - (i >= 8 ? numbers[i - 8] : 0));
        least = std::min(least, steps[i]);
        most = std::max(most, steps[i]);
    }
    uint32_t width = 0;
    while ((uint32_t)(most - least) >> width) ++width;
    for (const int32_t s : steps) table.add((uint32_t)(s - least), width);
    std::vector<uint8_t> out(8);
    put(&out[0], (uint32_t)numbers.size(), 2);
    put(&out[2], (uint32_t)-least, 2);
    put(&out[4], (uint32_t)flags.bytes.size(), 2);
    out[6] = (uint8_t)width;
    for (const Bits *b : { &flags, &codes, &table }) out.insert(out.end(), b->bytes.begin(), b->bytes.end());
    return out;
}

} // namespace

void edgeGeomMakeIndexBuffer(const uint32_t *triangles, uint32_t count, EdgeGeomIndexesFlavor flavor, uint8_t **out, uint16_t out_sizes[2])
{
    CHECK(count <= 65535 / 3, "too many triangles for a part");
    for (uint32_t i = 0; i < 3 * count; ++i) CHECK(triangles[i] < 65536, "an index has more than 16 bits");
    uint32_t size = 6 * count;
    if (is_compressed(flavor) && count) {
        const std::vector<uint8_t> data = compress(triangles, count);
        size = (uint32_t)data.size();
        *out = new_buffer(size);
        memcpy(*out, data.data(), size);
    } else {
        *out = new_buffer(size);
        for (size_t i = 0; i < 3 * (size_t)count; ++i) put(*out + 2 * i, triangles[i], 2);
    }
    dma_sizes(size, out_sizes, 2);
}

// ---- The job ---------------------------------------------------------------------

uint32_t edgeGeomGetScratchBufferSizeInQwords(uint32_t attributes, uint32_t vertexes)
{
    CHECK(attributes <= 15 && vertexes <= 65535, "too many attributes or vertexes for a part");
    return (attributes + 1) * round_up(vertexes, 8);
}

void edgeGeomMakeSpuConfigInfo(uint32_t vertexes, uint32_t triangles, uint32_t attributes, uint8_t flags, EdgeGeomIndexesFlavor indexes,
                               EdgeGeomSkinningFlavor skin, EdgeGeomMatrixFormat matrix, uint8_t input, uint8_t second, uint8_t output,
                               uint8_t delta, uint32_t hole, uint8_t **out)
{
    CHECK(vertexes <= 65535 && triangles <= 65535 / 3, "too many vertexes or triangles for a part");
    CHECK(attributes <= 15, "a job has at most 15 attributes");
    CHECK(hole % 16 == 0 && hole / 16 <= 255, "the commands need more than 4080 bytes");
    CHECK(flags == 0, "segmentFlags must be 0");
    uint8_t *const p = *out = new_buffer(sizeof(EdgeGeomSpuConfigInfo));
    p[0] = (uint8_t)(EDGE_GEOM_FLAG_INCLUDES_EXTRA_UNIFORM_TABLE | attributes);     // tables - 1
    p[1] = (uint8_t)(hole / 16);
    p[2] = input;
    p[3] = second;
    p[4] = output;
    p[5] = delta;
    p[6] = (uint8_t)((uint32_t)indexes << 4 | (uint32_t)skin);
    p[7] = (uint8_t)matrix;
    put(p + 8, vertexes, 2);
    put(p + 10, 3 * triangles, 2);
    put(p + 12, 0xffffffffu, 4);                // the indexes come from the SPU
}
