// libedgegeomtool on the build host: what it writes is read again with the kernels of
// libedgegeom, which run on the SPU.  Prints one line for each part; 1 if any is wrong.
#include <edge/libedgegeomtool/libedgegeomtool_wrap.h>

#include "geom_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <vector>

namespace {

using List = std::vector<uint32_t>;
using Triangle = std::array<uint32_t, 3>;

int wrong;
#define EXPECT(c) do { if (!(c)) { if (++wrong < 40) printf("  line %d: %s\n", __LINE__, #c); } } while (0)

std::mt19937 rng(7);
float real(float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); }
uint32_t below(uint32_t n) { return rng() % n; }

uint32_t get(const uint8_t *p, uint32_t bytes)
{
    uint32_t v = 0;
    while (bytes--) v = v << 8 | *p++;
    return v;
}

// The kernels write whole vectors, and read some bytes after the last vertex.
struct Aligned {
    uint8_t *p;
    explicit Aligned(size_t size) : p((uint8_t *)aligned_alloc(16, (size + 127) / 16 * 16)) { memset(p, 0xcd, (size + 127) / 16 * 16); }
    Aligned(const void *data, size_t size) : Aligned(size) { if (size) memcpy(p, data, size); }
    ~Aligned() { free(p); }
    Aligned(const Aligned &) = delete;
};

// The first corner can be another one: of the three, the least.
Triangle turned(Triangle t)
{
    return std::min({ t, Triangle{ t[1], t[2], t[0] }, Triangle{ t[2], t[0], t[1] } });
}
std::vector<Triangle> triangles_of(const uint32_t *t, size_t count)
{
    std::vector<Triangle> out;
    for (size_t i = 0; i < count; ++i) out.push_back(turned({ t[3 * i], t[3 * i + 1], t[3 * i + 2] }));
    return out;
}
std::vector<Triangle> sorted(std::vector<Triangle> t)
{
    std::sort(t.begin(), t.end());
    return t;
}

List grid(uint32_t w, uint32_t h)
{
    List t;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t a = y * (w + 1) + x, b = a + 1, c = a + w + 1, d = c + 1;
            t.insert(t.end(), { a, b, c, b, d, c });
        }
    return t;
}
List shuffled(const List &in)
{
    List order(in.size() / 3), out;
    for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
    std::shuffle(order.begin(), order.end(), rng);
    for (const uint32_t i : order) out.insert(out.end(), in.begin() + 3 * i, in.begin() + 3 * i + 3);
    return out;
}

// How many vertexes must be calculated with a cache of N that forgets the oldest one.
uint32_t misses(const List &t, size_t n)
{
    List cache;
    uint32_t count = 0;
    for (const uint32_t v : t) {
        if (std::find(cache.begin(), cache.end(), v) != cache.end()) continue;
        ++count;
        cache.push_back(v);
        if (cache.size() > n) cache.erase(cache.begin());
    }
    return count;
}

// True if ACTION stops the program.
bool stops(const std::function<void()> &action)
{
    fflush(stdout);
    FILE *const said = tmpfile();
    const pid_t child = fork();
    if (child == 0) {
        prctl(PR_SET_DUMPABLE, 0);          // no core files of stops that are wanted
        const rlimit seconds = { 5, 5 };    // a library that goes on must not fill the memory
        setrlimit(RLIMIT_CPU, &seconds);
        if (!said || dup2(fileno(said), 2) < 0) _exit(2);
        try { action(); } catch (...) { _exit(3); }
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    char text[512] = {};
    if (said) {
        rewind(said);
        if (!fread(text, 1, sizeof(text) - 1, said)) text[0] = 0;
        fclose(said);
    }
    // With its own message, and not because the memory was full.
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT && strstr(text, "libedgegeomtool: ") && !strstr(text, "no memory");
}

// How far GOT is from WANT, also relative to WANT.  A number that is not finite is wrong.
float distance(float got, float want, bool relative)
{
    if (!std::isfinite(got) || !std::isfinite(want)) return INFINITY;
    return fabsf(got - want) / (relative ? std::max(fabsf(want), 1e-3f) : 1);
}

void result(const char *name)
{
    static int before;
    printf("%s: %s\n", name, wrong == before ? "PASS" : "FAIL");
    before = wrong;
}

EdgeGeomSpuVertexFormat spu_format(uint32_t stride, std::vector<EdgeGeomSpuVertexAttributeDefinition> a)
{
    EdgeGeomSpuVertexFormat f = {};
    f.m_numAttributes = (uint32_t)a.size();
    f.m_vertexStride = stride;
    std::copy(a.begin(), a.end(), f.m_attributeDefinition);
    return f;
}

// ---- Formats -------------------------------------------------------------------------

void formats()
{
    for (uint32_t id = 0; id <= EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY; ++id) {
        EdgeGeomSpuVertexFormat f, *const g = edgeGeomGetSpuVertexFormat(id);
        EXPECT(edgeGeomGetSpuVertexFormat(id, &f) == &f && f == *g && edgeGeomSpuVertexFormatIsValid(f) && edgeGeomGetSpuVertexFormatId(f) == id);
        edgeGeomFree(g);
        uint8_t *d;
        uint16_t size;
        edgeGeomMakeSpuStreamDescription(f, &d, &size);
        const EdgeGeomVertexStreamDescription *const want = ps3dk_geom::spu_format(id);
        EXPECT(want && size == (8 * (1 + want->numBlocks) + 15) / 16 * 16 && !memcmp(d, want, 8 * (1 + want->numBlocks)));
        edgeGeomFree(d);
    }
    for (uint32_t id = 0; id <= EDGE_GEOM_RSX_VERTEX_FORMAT_EMPTY; ++id) {
        EdgeGeomRsxVertexFormat f;
        edgeGeomGetRsxVertexFormat(id, &f);
        EXPECT(edgeGeomRsxVertexFormatIsValid(f) && edgeGeomGetRsxVertexFormatId(f) == id);
        uint8_t *d;
        uint16_t size;
        edgeGeomMakeRsxStreamDescription(f, &d, &size);
        const EdgeGeomVertexStreamDescription *const want = ps3dk_geom::rsx_format(id);
        EXPECT(want && !memcmp(d, want, 8 * (1 + want->numBlocks)));
        edgeGeomFree(d);
    }
    EXPECT(!edgeGeomGetSpuVertexFormat(7) && !edgeGeomGetRsxVertexFormat(5));

    const EdgeGeomAttributeId P = EDGE_GEOM_ATTRIBUTE_ID_POSITION, N = EDGE_GEOM_ATTRIBUTE_ID_NORMAL;
    EXPECT(edgeGeomGetSpuVertexFormatId(spu_format(16, { { kSpuAttr_F32, 4, P, 0, {}, {} } })) == 255);
    EXPECT(edgeGeomSpuVertexFormatIsValid(spu_format(16, { { kSpuAttr_F32, 4, P, 0, {}, {} } })));
    const EdgeGeomSpuVertexFormat bad[] = {
        spu_format(16, { { kSpuAttr_F32, 3, P, 0, {}, {} }, { kSpuAttr_X11Y11Z10N, 1, N, 10, {}, {} } }),    // overlap
        spu_format(15, { { kSpuAttr_F32, 4, P, 0, {}, {} } }),                                              // leaves the vertex
        spu_format(32, { { kSpuAttr_F32, 3, P, 0, {}, {} }, { kSpuAttr_F32, 3, P, 12, {}, {} } }),            // the same id
        spu_format(16, { { kSpuAttr_F32, 5, P, 0, {}, {} } }),
        spu_format(16, { { kSpuAttr_F32, 0, P, 0, {}, {} } }),
        spu_format(16, { { kSpuAttr_X11Y11Z10N, 3, N, 0, {}, {} } }),
        spu_format(16, { { kSpuAttr_FixedPoint, 1, P, 0, { 3 }, { 4 } } }),                                  // 7 bits
        spu_format(16, { { kSpuAttr_FixedPoint, 1, P, 0, { 20 }, { 20 } } }),
        spu_format(256, { { kSpuAttr_F32, 3, P, 0, {}, {} } }),
    };
    for (const EdgeGeomSpuVertexFormat &f : bad) {
        EXPECT(!edgeGeomSpuVertexFormatIsValid(f));
        uint8_t *d;
        uint16_t size;
        EXPECT(stops([&] { edgeGeomMakeSpuStreamDescription(f, &d, &size); }));
    }
    // An input of the vertex program is needed for the RSX, also for ids of the program.
    const EdgeGeomAttributeId OWN = (EdgeGeomAttributeId)20;
    EdgeGeomRsxVertexFormat other = {};
    other.m_numAttributes = 1;
    other.m_vertexStride = 4;
    other.m_attributeDefinition[0] = { kRsxAttr_U8N, 4, OWN, 0 };
    uint8_t *d;
    uint16_t size;
    EXPECT(edgeGeomGetAttributeSlotIndex(OWN) == 255);
    EXPECT(stops([&] { edgeGeomMakeRsxStreamDescription(other, &d, &size); }));
    edgeGeomSetAttributeSlotIndex(OWN, 5);
    edgeGeomMakeRsxStreamDescription(other, &d, &size);
    EXPECT(d[8 + 5] == 5);
    edgeGeomFree(d);
    EXPECT(edgeGeomGetAttributeSlotIndex(P) == 0 && edgeGeomGetAttributeSlotIndex(EDGE_GEOM_ATTRIBUTE_ID_UV1) == 9);
    result("formats");
}

// ---- Vertexes ------------------------------------------------------------------------

struct Kind {
    EdgeGeomSpuVertexAttributeType type;
    uint32_t count, numbers;        // numbers in the source
    float low, high, error;         // relative to the number if negative
};

void vertexes()
{
    for (const float bad : { NAN, INFINITY, -INFINITY })
        for (const bool relative : { false, true }) EXPECT(std::max(0.0f, distance(bad, 1, relative)) == INFINITY);
    EXPECT(distance(3, 1, false) == 2 && distance(3, 2, true) == 0.5f && distance(1, 1, true) == 0);

    const Kind kinds[] = {
        { kSpuAttr_F32, 1, 1, -1e6f, 1e6f, 0 }, { kSpuAttr_F32, 4, 4, -1e6f, 1e6f, 0 }, { kSpuAttr_F16, 3, 3, -60000, 60000, -1.0f / 2048 },
        { kSpuAttr_F16, 4, 4, -6e-5f, 6e-5f, 1.0f / 33554432 }, { kSpuAttr_I16N, 4, 4, -1, 1, 0.51f / 32767 },
        { kSpuAttr_I16, 2, 2, -32768, 32767, 0.501f }, { kSpuAttr_U8N, 4, 4, 0, 1, 0.501f / 255 }, { kSpuAttr_U8, 4, 4, 0, 255, 0.501f },
        { kSpuAttr_X11Y11Z10N, 1, 3, -1, 1, 0.501f / 511 }, { kSpuAttr_UnitVector, 3, 3, -1, 1, 0.0021f }, { kSpuAttr_UnitVector, 4, 4, -1, 1, 0.0021f },
        { kSpuAttr_FixedPoint, 3, 3, -100, 100, 0.501f / 4096 }, { kSpuAttr_FixedPoint, 4, 4, -2, 2, 0.501f / 128 },
    };
    const uint32_t count = 101, source_count = 300, stride = 7;
    for (const Kind &k : kinds) {
        std::vector<float> source(source_count * stride);
        for (uint32_t i = 0; i < source_count; ++i) {
            float *const v = &source[i * stride + 2];
            for (uint32_t c = 0; c < 4; ++c) v[c] = real(k.low, k.high);
            if (i < 4) for (uint32_t c = 0; c < 4; ++c) v[c] = i & 1 ? k.high : k.low;       // the ends
            if (k.type == kSpuAttr_UnitVector) {
                const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                for (uint32_t c = 0; c < 3; ++c) v[c] /= l;
                v[3] = v[3] < 0 ? -1.0f : 1.0f;
            }
        }
        EdgeGeomSpuVertexAttributeDefinition a = { k.type, k.count, EDGE_GEOM_ATTRIBUTE_ID_POSITION, 3, {}, {} };
        for (uint32_t c = 0; c < k.count && k.type == kSpuAttr_FixedPoint; ++c) {
            a.m_fixedPointBitDepthInteger[c] = k.count == 3 ? 12 : 4 + c % 2;
            a.m_fixedPointBitDepthFractional[c] = k.count == 3 ? 12 : 8 - c % 2;
        }
        const EdgeGeomSpuVertexFormat f = spu_format(23, { a });
        const uint16_t starts[] = { 2 };
        const EdgeGeomAttributeId ids[] = { EDGE_GEOM_ATTRIBUTE_ID_POSITION };
        List originals(count);
        for (uint32_t i = 0; i < count; ++i) originals[i] = i < 4 ? i : below(source_count);
        uint8_t *out, *description;
        uint16_t sizes[3], description_size;
        uint32_t *offsets, offsets_size;
        edgeGeomMakeSpuVertexBuffer(source.data(), stride, starts, ids, 1, originals.data(), count, f, &out, sizes, &offsets, &offsets_size);
        edgeGeomMakeSpuStreamDescription(f, &description, &description_size);
        EXPECT(sizes[0] == (count * 23 + 15) / 16 * 16 && !sizes[1] && !sizes[2]);
        EXPECT(offsets_size == (k.type == kSpuAttr_FixedPoint ? 16u : 0u) && !offsets == !offsets_size);

        int32_t own[4] = {};
        if (offsets) for (uint32_t c = 0; c < 4; ++c) own[c] = (int32_t)get((const uint8_t *)offsets + 4 * c, 4);
        const Aligned in(out, sizes[0]), table(16 * (count + 4));
        const uint8_t *const fixed = description + 8 + description[8 + 6];
        ps3dk_geom::unpack((vf *)table.p, in.p + description[8], description[1], count, description[8 + 1], description[8 + 2],
                           (const EdgeGeomAttributeFixedBlock *)fixed, own);
        float worst = 0;
        for (uint32_t i = 0; i < count; ++i)
            for (uint32_t c = 0; c < k.numbers; ++c) {
                const float want = source[originals[i] * stride + 2 + c], got = ((const float *)table.p)[4 * i + c];
                worst = std::max(worst, distance(got, want, k.error < 0));
            }
        if (!(worst <= fabsf(k.error) * 1.0001f)) printf("  type %d count %u: error %g, allowed %g\n", k.type, k.count, worst, fabsf(k.error)), ++wrong;
        edgeGeomFree(out);
        edgeGeomFree(offsets);
        edgeGeomFree(description);
    }

    // A part larger than the integer bits.
    const float wide[] = { 0, 17 };
    const uint16_t starts[] = { 0 };
    const EdgeGeomAttributeId ids[] = { EDGE_GEOM_ATTRIBUTE_ID_POSITION };
    const uint32_t two[] = { 0, 1 };
    uint8_t *out;
    uint16_t sizes[3];
    uint32_t *offsets, offsets_size;
    EXPECT(stops([&] {
        edgeGeomMakeSpuVertexBuffer(wide, 1, starts, ids, 1, two, 2, spu_format(2, { { kSpuAttr_FixedPoint, 1, ids[0], 0, { 4 }, { 12 } } }), &out,
                                    sizes, &offsets, &offsets_size);
    }));
    // For the RSX, and for a tool that reads it on this computer.
    const float v[] = { 1.5f, -0.5f, 0.25f, 0, 1, 2, 3 };
    EdgeGeomRsxVertexFormat r = {};
    r.m_numAttributes = 2;
    r.m_vertexStride = 10;
    r.m_attributeDefinition[0] = { kRsxAttr_F32, 1, EDGE_GEOM_ATTRIBUTE_ID_POSITION, 0 };
    r.m_attributeDefinition[1] = { kRsxAttr_I16, 3, EDGE_GEOM_ATTRIBUTE_ID_UV0, 4 };
    const uint16_t both[] = { 0, 4 };
    const EdgeGeomAttributeId both_ids[] = { EDGE_GEOM_ATTRIBUTE_ID_POSITION, EDGE_GEOM_ATTRIBUTE_ID_UV0 };
    uint32_t size;
    edgeGeomMakeRsxVertexBuffer(v, 7, both, both_ids, 2, two, 1, r, true, &out, &size);
    const uint8_t big[] = { 0x3f, 0xc0, 0, 0, 0, 1, 0, 2, 0, 3, 0, 0, 0, 0, 0, 0 }, little[] = { 0, 0, 0xc0, 0x3f, 1, 0, 2, 0, 3, 0 };
    EXPECT(size == 16 && !memcmp(out, big, 16));
    edgeGeomFree(out);
    edgeGeomMakeRsxVertexBuffer(v, 7, both, both_ids, 2, two, 1, r, false, &out, &size);
    EXPECT(!memcmp(out, little, 10));
    edgeGeomFree(out);
    result("vertexes");
}

// ---- Indexes -------------------------------------------------------------------------

void check_indexes(const List &t, uint32_t *bytes = nullptr)
{
    const uint32_t count = (uint32_t)t.size() / 3;
    uint8_t *out;
    uint16_t sizes[2];
    edgeGeomMakeIndexBuffer(t.data(), count, kIndexesCompressedTriangleListCW, &out, sizes);
    const uint32_t size = sizes[0] + sizes[1], room = std::max(size, 6 * count) + size + 128;
    EXPECT(size % 16 == 0);
    if (bytes) *bytes = size;
    const Aligned table(room);
    memcpy(table.p, out, size);
    ps3dk_geom::decode_indexes(table.p, 3 * count, table.p + room);
    List got;
    for (uint32_t i = 0; i < 3 * count; ++i) got.push_back(get(table.p + 2 * i, 2));
    EXPECT(triangles_of(got.data(), count) == triangles_of(t.data(), count));
    edgeGeomFree(out);
}

void indexes()
{
    check_indexes({ 0, 1, 2 });
    check_indexes({ 65535, 0, 65534 });
    for (uint32_t i = 0; i < 300; ++i) {
        List t;
        const uint32_t range = 3 + below(i % 3 ? 60000 : 100);
        for (uint32_t k = 3 * (1 + below(200)); k--;) t.push_back(below(range));
        check_indexes(t);
    }
    // How small they get, with and without a good order.
    for (const List &in : { grid(40, 40), shuffled(grid(40, 40)) }) {
        const uint32_t count = (uint32_t)in.size() / 3;
        List better(in.size()), names(in.size(), ~0u);
        edgeGeomKCacheOptimizer(in.data(), count, nullptr, better.data());
        uint32_t next = 0, before, after;
        for (uint32_t &v : better) {            // numbers in the order of their use, as in a part
            if (names[v] == ~0u) names[v] = next++;
            v = names[v];
        }
        check_indexes(in, &before);
        check_indexes(better, &after);
        printf("  bytes for each triangle: 6 plain, %.2f compressed, %.2f in a good order\n", (double)before / count, (double)after / count);
        EXPECT(after < count * 2);
    }
    const List plain = grid(3, 2);
    uint8_t *out;
    uint16_t sizes[2];
    edgeGeomMakeIndexBuffer(plain.data(), 12, kIndexesU16TriangleListCCW, &out, sizes);
    EXPECT(sizes[0] == 80 && sizes[1] == 0);
    for (uint32_t i = 0; i < 36; ++i) EXPECT(get(out + 2 * i, 2) == plain[i]);
    edgeGeomFree(out);
    const uint32_t large[] = { 0, 1, 65536 };
    EXPECT(stops([&] { edgeGeomMakeIndexBuffer(large, 1, kIndexesU16TriangleListCW, &out, sizes); }));
    result("indexes");
}

// ---- Skinning ------------------------------------------------------------------------

void skinning()
{
    const uint32_t count = 500;
    std::vector<int32_t> matrices(4 * count, -1);
    std::vector<float> weights(4 * count);
    List originals(count);
    for (uint32_t i = 0; i < count; ++i) {
        originals[i] = count - 1 - i;
        for (uint32_t k = 0, n = 1 + below(4); k < n; ++k) {
            matrices[4 * i + k] = (int32_t)(below(2) ? 10 + below(20) : 300 + below(30));
            weights[4 * i + k] = real(0.01f, 3);
        }
    }
    for (const EdgeGeomMatrixFormat format : { kMatrix3x4RowMajor, kMatrix4x4ColumnMajor })
        for (const EdgeGeomSkinningFlavor flavor : { kSkinUniformScaling, kSkinSingleBoneNoScaling }) {
            const uint32_t bytes = format == kMatrix3x4RowMajor ? 48 : 64;
            uint8_t *out;
            uint16_t sizes[2], offsets[2], matrix_sizes[2];
            edgeGeomMakeSkinningBuffer(matrices.data(), weights.data(), flavor, format, originals.data(), count, &out, sizes, offsets, matrix_sizes);
            EXPECT(offsets[0] >= 10 * bytes && offsets[0] + matrix_sizes[0] <= 30 * bytes);
            EXPECT(offsets[1] >= 300 * bytes && offsets[1] + matrix_sizes[1] <= 330 * bytes);
            const auto name = [&](uint32_t m) {       // of the matrix that the job has at M
                return m < matrix_sizes[0] / bytes ? offsets[0] / bytes + m : offsets[1] / bytes + m - matrix_sizes[0] / bytes;
            };
            for (uint32_t i = 0; i < count; ++i) {
                const int32_t *const m = &matrices[4 * originals[i]];
                const float *const w = &weights[4 * originals[i]];
                std::map<uint32_t, float> want, got;
                float sum = 0;
                for (uint32_t k = 0; k < 4; ++k) if (m[k] >= 0) want[(uint32_t)m[k]] += w[k], sum += w[k];
                if (flavor == kSkinSingleBoneNoScaling) {
                    const uint32_t most = (uint32_t)(std::max_element(w, w + 4) - w);
                    EXPECT(name(out[i]) == (uint32_t)m[most]);
                    continue;
                }
                uint32_t all = 0;
                for (uint32_t k = 0; k < 4; ++k) {
                    all += out[8 * i + 2 * k];
                    if (out[8 * i + 2 * k]) got[name(out[8 * i + 2 * k + 1])] += out[8 * i + 2 * k];
                }
                EXPECT(all == 255);
                for (const auto &p : want) EXPECT(fabsf(got[p.first] - p.second / sum * 255) < 3.01f);
            }
            edgeGeomFree(out);
        }
    const uint32_t one[] = { 0 };
    const int32_t no_bones[] = { -1, -1, -1, -1 };
    uint8_t *out;
    uint16_t sizes[2], offsets[2], matrix_sizes[2];
    EXPECT(stops([&] {
        edgeGeomMakeSkinningBuffer(no_bones, weights.data(), kSkinNoScaling, kMatrix3x4RowMajor, one, 1, &out, sizes, offsets, matrix_sizes);
    }));
    // The offset of a matrix has 16 bits.
    for (const EdgeGeomMatrixFormat format : { kMatrix3x4RowMajor, kMatrix4x4RowMajor }) {
        const int32_t bytes = format == kMatrix3x4RowMajor ? 48 : 64, last = 65535 / bytes - 1;
        for (const int32_t m : { last, last + 1, 0x10000000, 0x7fffffff }) {
            const int32_t bone[] = { m, -1, -1, -1 };
            const auto make = [&] {
                edgeGeomMakeSkinningBuffer(bone, weights.data(), kSkinSingleBoneNoScaling, format, one, 1, &out, sizes, offsets, matrix_sizes);
            };
            EXPECT(stops(make) == (m > last));
            if (m > last) continue;
            make();
            EXPECT(offsets[0] == m * bytes && matrix_sizes[0] == bytes);
            edgeGeomFree(out);
        }
    }
    result("skinning");
}

// ---- The order of triangles ----------------------------------------------------------

void orders()
{
    const List rows = grid(60, 60), mixed = shuffled(rows);
    for (const List &in : { rows, mixed, List{ 5, 5, 5, 9, 2, 5, 9, 2, 5 }, List{ 4000000000u, 1, 2 } }) {
        const uint32_t count = (uint32_t)in.size() / 3;
        List out(in.size()), climbed(in.size());
        edgeGeomKCacheOptimizer(in.data(), count, nullptr, out.data());
        EdgeGeomKCacheOptimizerHillclimberUserData d = { 10, kIndexesCompressedTriangleListCW, 4, 4 };
        edgeGeomKCacheOptimizerHillclimber(in.data(), count, &d, climbed.data());
        EXPECT(sorted(triangles_of(in.data(), count)) == sorted(triangles_of(out.data(), count)));
        EXPECT(sorted(triangles_of(in.data(), count)) == sorted(triangles_of(climbed.data(), count)));
        if (count < 100) continue;
        const double a = (double)misses(in, 24) / count, b = (double)misses(out, 24) / count, c = (double)misses(climbed, 24) / count;
        printf("  vertexes calculated for each triangle: %.3f, optimized %.3f, with 10 tries %.3f\n", a, b, c);
        EXPECT(b < 0.75 && c < 0.75);
    }
    edgeGeomKCacheOptimizer(nullptr, 0, nullptr, nullptr);
    result("order of triangles");
}

// ---- Parts ---------------------------------------------------------------------------

struct Parts : EdgeGeomPartitionerOutput {
    explicit Parts(const EdgeGeomPartitionerInput &in) { edgeGeomPartitioner(in, this); }
    ~Parts()
    {
        for (uint32_t *const p : { m_numTrianglesPerPartition, m_triangleListOut, m_originalVertexIndexesPerPartition,
                                   m_numUniqueVertexesPerPartition, m_ioBufferSizePerPartition }) edgeGeomFree(p);
    }
    Parts(const Parts &) = delete;
};

uint32_t custom_bytes(const EdgeGeomPartitionElementCounts &n) { return 1000 + 8 * n.m_numVertexes; }

void parts()
{
    const uint32_t side = 120, vertexes = (side + 1) * (side + 1);
    std::vector<float> positions(3 * vertexes);
    std::vector<int32_t> matrices(4 * vertexes, -1);
    for (uint32_t i = 0; i < vertexes; ++i) {
        positions[3 * i] = (float)(i % (side + 1));
        positions[3 * i + 1] = (float)(i / (side + 1));
        matrices[4 * i] = (int32_t)(i % (side + 1) / 4);
        matrices[4 * i + 1] = (int32_t)(400 + i / (side + 1));
    }
    List blended;
    for (uint32_t i = 0; i < vertexes; ++i) if (i % (side + 1) < 30 && i / (side + 1) < 50) blended.push_back(i);
    const List triangles = shuffled(grid(side, side));
    float *centres;
    edgeGeomComputeTriangleCentroids(positions.data(), 3, 0, triangles.data(), (uint32_t)triangles.size() / 3, &centres);
    for (uint32_t i = 0; i < 16; ++i) {
        EdgeGeomPartitionerInput in = {};
        in.m_numTriangles = (uint32_t)triangles.size() / 3;
        in.m_triangleList = const_cast<uint32_t *>(triangles.data());
        in.m_numInputAttributes = 3;
        in.m_numOutputAttributes = 4;
        in.m_inputVertexStride[0] = 20;
        in.m_inputVertexStride[1] = 8;
        in.m_outputVertexStride = 24;
        in.m_indexListFlavor = i & 1 ? kIndexesCompressedTriangleListCW : kIndexesU16TriangleListCW;
        in.m_triangleCentroids = i & 2 ? centres : nullptr;
        in.m_skinningFlavor = i & 4 ? kSkinNoScaling : kSkinNone;
        in.m_skinningMatrixIndexesPerVertex = matrices.data();
        in.m_cacheOptimizerCallback = i & 1 ? edgeGeomKCacheOptimizer : nullptr;
        if (i & 8) {
            in.m_blendedVertexIndexes = blended.data();
            in.m_numBlendedVertexes = (uint32_t)blended.size();
            in.m_deltaStreamVertexStride = 12;
            in.m_customDataSizeCallback = custom_bytes;
        }
        const Parts out(in);
        const std::set<uint32_t> moved(blended.begin(), blended.end());
        List all;
        const uint32_t *t = out.m_triangleListOut, *names = out.m_originalVertexIndexesPerPartition;
        for (uint32_t p = 0; p < out.m_numPartitions; ++p) {
            const uint32_t n = out.m_numTrianglesPerPartition[p], v = out.m_numUniqueVertexesPerPartition[p];
            uint32_t with = 0, next = 0;
            EXPECT(n && v <= 2048 && std::set<uint32_t>(names, names + v).size() == v);
            for (uint32_t k = 0; k < n; ++k) {
                bool any = false;
                for (uint32_t c = 0; c < 3; ++c) {
                    const uint32_t x = t[3 * k + c];
                    EXPECT(x < v && x <= next);         // numbers in the order of their use
                    next += x == next;
                    all.push_back(names[x]);
                    any |= moved.count(names[x]) != 0;
                }
                with += any;
            }
            EXPECT(next == v && (!(i & 8) || with == 0 || with == n));
            EXPECT(out.m_ioBufferSizePerPartition[p] + 16 * edgeGeomGetScratchBufferSizeInQwords(3, v) <= EDGE_GEOM_TOOL_LOCAL_STORE);
            t += 3 * n;
            names += v;
        }
        EXPECT(sorted(triangles_of(all.data(), all.size() / 3)) == sorted(triangles_of(triangles.data(), triangles.size() / 3)));
        uint32_t vertex_sum = 0;
        for (uint32_t p = 0; p < out.m_numPartitions; ++p) vertex_sum += out.m_numUniqueVertexesPerPartition[p];
        if (i % 4 == 3) printf("  %u triangles, %u vertexes: %u parts with %u\n", in.m_numTriangles, vertexes, out.m_numPartitions, vertex_sum);
        EXPECT(vertex_sum < vertexes * 5 / 4);          // parts are compact
    }
    edgeGeomFree(centres);

    // Many triangles that are not connected, one with equal corners, and none at all.
    List loose;
    for (uint32_t i = 0; i < 30000; ++i) loose.push_back(i);
    loose.insert(loose.end(), { 7, 7, 8 });
    EdgeGeomPartitionerInput in = {};
    in.m_numTriangles = 10001;
    in.m_triangleList = loose.data();
    in.m_numInputAttributes = in.m_numOutputAttributes = 1;
    in.m_inputVertexStride[0] = in.m_outputVertexStride = 12;
    const Parts out(in);
    uint32_t sum = 0;
    for (uint32_t p = 0; p < out.m_numPartitions; ++p) sum += out.m_numTrianglesPerPartition[p];
    EXPECT(sum == 10001 && out.m_numPartitions <= 16);
    in.m_numTriangles = 0;
    const Parts empty(in);
    EXPECT(empty.m_numPartitions == 0);
    in.m_numTriangles = 1;
    in.m_customDataSizeCallback = [](const EdgeGeomPartitionElementCounts &) { return 200000u; };
    EXPECT(stops([&] { Parts too_large(in); }));
    EXPECT(edgeGeomGetCommandBufferHoleSize(2, 3000) % 16 == 0 && edgeGeomGetScratchBufferSizeInQwords(2, 9) == 48);
    result("parts");
}

// ---- Sizes that do not fit ----------------------------------------------------------

// All must stop before they read or write much: the arrays have a few numbers only.
void sizes()
{
    const uint32_t few[8] = {};
    const float data[8] = {};
    const uint16_t starts[] = { 0 };
    const EdgeGeomAttributeId ids[] = { EDGE_GEOM_ATTRIBUTE_ID_POSITION };
    EdgeGeomRsxVertexFormat rsx = {};
    rsx.m_numAttributes = 1;
    rsx.m_vertexStride = 4;
    rsx.m_attributeDefinition[0] = { kRsxAttr_F32, 1, ids[0], 0 };
    const EdgeGeomSpuVertexFormat spu = spu_format(4, { { kSpuAttr_F32, 1, ids[0], 0, {}, {} } });
    uint8_t *out;
    uint16_t dma[3], offsets[2], more[2];
    uint32_t size, *list, number;
    float *centres;
    for (const uint32_t count : { 0x40000000u, 0x40000001u, 0x55555556u, 0x7fffffffu, 0xffffffffu }) {
        EXPECT(stops([&] { edgeGeomMakeRsxVertexBuffer(data, 1, starts, ids, 1, few, count, rsx, true, &out, &size); }));
        EXPECT(stops([&] { edgeGeomMakeSpuVertexBuffer(data, 1, starts, ids, 1, few, count, spu, &out, dma, &list, &number); }));
        EXPECT(stops([&] { edgeGeomComputeTriangleCentroids(data, 1, 0, few, count, &centres); }));
        EXPECT(stops([&] { edgeGeomMakeIndexBuffer(few, count, kIndexesU16TriangleListCW, &out, dma); }));
        EXPECT(stops([&] { edgeGeomMakeIndexBuffer(few, count, kIndexesCompressedTriangleListCW, &out, dma); }));
        EXPECT(stops([&] {
            edgeGeomMakeSkinningBuffer((const int32_t *)few, data, kSkinNoScaling, kMatrix3x4RowMajor, few, count, &out, dma, offsets, more);
        }));
        EXPECT(stops([&] { edgeGeomMakeBlendShapeBuffer(data, 1, spu, starts, ids, 1, few, count, &out, dma); }));
        EXPECT(stops([&] { edgeGeomGetBlendedVertexes(data, 1, 1, spu, starts, ids, 1, 1, few, count, &list, &number); }));
        EXPECT(stops([&] { edgeGeomKCacheOptimizer(few, count, nullptr, list); }));
        EXPECT(stops([&] { edgeGeomGetCommandBufferHoleSize(count, 3); }));
        EXPECT(stops([&] { edgeGeomGetCommandBufferHoleSize(3, count); }));
        EXPECT(stops([&] { edgeGeomGetScratchBufferSizeInQwords(count, 8); }));
        EXPECT(stops([&] { edgeGeomGetScratchBufferSizeInQwords(1, count); }));
        EdgeGeomPartitionerInput in = {};
        in.m_numTriangles = count;
        in.m_triangleList = const_cast<uint32_t *>(few);
        in.m_numInputAttributes = in.m_numOutputAttributes = 1;
        in.m_inputVertexStride[0] = in.m_outputVertexStride = 4;
        EXPECT(stops([&] { Parts parts(in); }));
        in.m_numTriangles = 1;
        in.m_inputVertexStride[1] = count;
        EXPECT(stops([&] { Parts parts(in); }));
    }
    // The largest ones that a job can fetch.
    const List same(4096);
    edgeGeomMakeSpuVertexBuffer(data, 1, starts, ids, 1, same.data(), 4096, spu, &out, dma, &list, &number);
    EXPECT(dma[0] == 16384 && dma[1] == 0);
    edgeGeomFree(out);
    result("sizes that do not fit");
}

// The list of blend shapes is in the I/O buffer before any of them.
void many_shapes()
{
    const uint32_t shapes = 512;
    float data[] = { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
    uint32_t triangle[] = { 0, 1, 2 }, count;
    int32_t material[] = { 0 };
    uint16_t starts[] = { 0 };
    EdgeGeomAttributeId ids[] = { EDGE_GEOM_ATTRIBUTE_ID_POSITION };
    EdgeGeomSpuVertexFormat format = spu_format(12, { { kSpuAttr_F32, 3, ids[0], 0, {}, {} } });
    EdgeGeomRsxVertexFormat output = {};
    output.m_numAttributes = 1;
    output.m_vertexStride = 12;
    output.m_attributeDefinition[0] = { kRsxAttr_F32, 3, ids[0], 0 };
    EdgeGeomSegmentFormat f = {};
    f.m_spuInputVertexFormats[0] = f.m_spuInputVertexDeltaFormat = &format;
    f.m_spuOutputVertexFormat = &output;
    f.m_indexesType = kIndexesCompressedTriangleListCW;
    for (const float delta : { 1.0f, 0.0f }) {          // all of them move this part, or none
        std::vector<float> deltas(9 * 20000, delta);
        EdgeGeomScene s = {};
        s.m_numTriangles = 1;
        s.m_triangles = triangle;
        s.m_materialIdPerTriangle = material;
        s.m_numVertexes = 3;
        s.m_numFloatsPerVertex = s.m_numFloatsPerDelta = 3;
        s.m_vertexes = data;
        s.m_numVertexAttributes = s.m_numBlendedAttributes = 1;
        s.m_vertexAttributeIndexes = s.m_blendedAttributeIndexes = starts;
        s.m_vertexAttributeIds = s.m_blendedAttributeIds = ids;
        s.m_vertexDeltas = deltas.data();
        s.m_numBlendShapes = shapes;
        EdgeGeomSegment *g;
        edgeGeomPartitionSceneIntoSegments(s, f, &g, &count);
        // What lies there: indexes, the list, and one shape.
        EXPECT(count == 1 && g->m_ioBufferSize >= g->m_indexesSizes[0] + 16 * shapes + g->m_blendShapeSizes[0]);
        EXPECT(!g->m_blendShapes[shapes - 1] == (delta == 0));
        edgeGeomFreeSegmentData(*g);
        edgeGeomFree(g);
        s.m_numBlendShapes = 20000;                     // the list alone is larger than local store
        EXPECT(stops([&] { edgeGeomPartitionSceneIntoSegments(s, f, &g, &count); }));
    }
    result("many blend shapes");
}

// ---- A whole model -------------------------------------------------------------------

std::map<void *, size_t> memory;
void *counting_alloc(size_t size, const char *, const uint32_t)
{
    void *const p = malloc(size);
    memset(p, 0xee, size);
    memory[p] = size;
    return p;
}
void counting_free(void *p, const char *, const uint32_t)
{
    EXPECT(memory.erase(p) == 1);
    free(p);
}

// Adds a blend shape, as a job does.
void blend(std::vector<std::array<float, 3>> &positions, const uint8_t *shape, uint32_t size)
{
    const uint32_t format = get(shape, 4), offsets = get(shape + 4, 4), vertex_bytes = get(shape + 8, 4), run_bytes = get(shape + 12, 4);
    const uint32_t count = get(shape + 16, 4);
    EXPECT(32 + format + offsets + vertex_bytes + run_bytes == size);
    const uint8_t *const d = shape + 32, *const runs = d + format + offsets + vertex_bytes;
    const Aligned in(d + format + offsets, vertex_bytes), table(16 * (count + 4));
    ps3dk_geom::unpack((vf *)table.p, in.p + d[8], d[1], count, d[8 + 1], d[8 + 2], nullptr, nullptr);
    uint32_t from = 0;
    for (uint32_t r = 0; r < run_bytes / 2; ++r) {
        const uint32_t run = get(runs + 2 * r, 2), start = run >> 5, length = (run & 31) + 1;
        if (from + length > count) break;
        for (uint32_t i = 0; i < length; ++i, ++from) {
            EXPECT(start + i < positions.size());
            for (uint32_t c = 0; c < 3; ++c) positions[start + i][c] += ((const float *)table.p)[4 * from + c];
        }
    }
    EXPECT(from == count);
}

void model()
{
    EdgeGeomSetAllocFunc(counting_alloc);
    EdgeGeomSetFreeFunc(counting_free);
    // A field of squares, each with vertexes of its own; two materials.
    const uint32_t side = 50;
    std::vector<int32_t> polygons, materials;
    std::vector<float> data, deltas[2];
    std::vector<int32_t> bones;
    std::vector<float> weights;
    for (uint32_t y = 0; y < side; ++y)
        for (uint32_t x = 0; x < side; ++x) {
            for (const auto &corner : { std::array<uint32_t, 2>{ 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } }) {
                const float px = (float)(x + corner[0]), py = (float)(y + corner[1]);
                polygons.push_back((int32_t)(data.size() / 8));
                data.insert(data.end(), { px, py, px * py / 100, 0, 0, 1, px / side, py / side });
                for (uint32_t s = 0; s < 2; ++s) {
                    const bool here = s ? px > 40 : px < 10 && py < 10;
                    deltas[s].insert(deltas[s].end(), { here ? 1 + px : 0, here ? py : 0, here ? -2.5f : 0 });
                }
                const bool skinned = x < side / 2;
                bones.insert(bones.end(), { skinned ? (int32_t)x / 8 : -1, skinned ? 90 : -1, -1, -1 });
                weights.insert(weights.end(), { skinned ? 0.5f : 0, skinned ? 0.5f : 0, 0, 0 });
            }
            polygons.push_back(-1);
            materials.push_back(y < side / 3 ? 9 : 4);
        }
    polygons.push_back(-1);
    const uint32_t vertexes = (uint32_t)data.size() / 8;
    std::vector<float> all_deltas(deltas[0]);
    all_deltas.insert(all_deltas.end(), deltas[1].begin(), deltas[1].end());

    uint16_t starts[] = { 0, 3, 6 }, delta_starts[] = { 0 };
    EdgeGeomAttributeId ids[] = { EDGE_GEOM_ATTRIBUTE_ID_POSITION, EDGE_GEOM_ATTRIBUTE_ID_NORMAL, EDGE_GEOM_ATTRIBUTE_ID_UV0 };
    EdgeGeomScene scene = {};
    edgeGeomTriangulatePolygons(polygons.data(), materials.data(), &scene.m_triangles, &scene.m_materialIdPerTriangle, &scene.m_numTriangles);
    EXPECT(scene.m_numTriangles == 2 * side * side);
    scene.m_numVertexes = vertexes;
    scene.m_numFloatsPerVertex = 8;
    scene.m_vertexes = data.data();
    scene.m_numVertexAttributes = 3;
    scene.m_vertexAttributeIndexes = starts;
    scene.m_vertexAttributeIds = ids;
    scene.m_numBlendShapes = 2;
    scene.m_numFloatsPerDelta = 3;
    scene.m_vertexDeltas = all_deltas.data();
    scene.m_numBlendedAttributes = 1;
    scene.m_blendedAttributeIndexes = delta_starts;
    scene.m_blendedAttributeIds = ids;
    scene.m_matrixIndexesPerVertex = bones.data();
    scene.m_skinningWeightsPerVertex = weights.data();
    const uint32_t removed = edgeGeomMergeIdenticalVertexes(scene);
    // One of each place is left, and more where the matrices change.
    std::set<std::vector<float>> different;
    for (uint32_t i = 0; i < vertexes; ++i)
        different.insert({ data[8 * i], data[8 * i + 1], (float)bones[4 * i], (float)bones[4 * i + 1] });
    EXPECT(vertexes - removed == different.size());
    EXPECT(edgeGeomMergeIdenticalVertexes(scene) == 0);

    EdgeGeomSpuVertexFormat position = spu_format(12, { { kSpuAttr_F32, 3, ids[0], 0, {}, {} } });
    EdgeGeomSpuVertexFormat normal = spu_format(4, { { kSpuAttr_X11Y11Z10N, 1, ids[1], 0, {}, {} } });
    EdgeGeomSpuVertexFormat delta = spu_format(6, { { kSpuAttr_F16, 3, ids[0], 0, {}, {} } });
    EdgeGeomRsxVertexFormat output = {}, direct = {};
    output.m_numAttributes = 2;
    output.m_vertexStride = 16;
    output.m_attributeDefinition[0] = { kRsxAttr_F32, 3, ids[0], 0 };
    output.m_attributeDefinition[1] = { kRsxAttr_X11Y11Z10N, 1, ids[1], 12 };
    direct.m_numAttributes = 1;
    direct.m_vertexStride = 8;
    direct.m_attributeDefinition[0] = { kRsxAttr_F32, 2, ids[2], 0 };
    EdgeGeomSegmentFormat format = {};
    format.m_spuInputVertexFormats[0] = &position;
    format.m_spuInputVertexFormats[1] = &normal;
    format.m_spuInputVertexDeltaFormat = &delta;
    format.m_spuOutputVertexFormat = &output;
    format.m_rsxOnlyVertexFormat = &direct;
    format.m_skinType = kSkinNoScaling;
    format.m_indexesType = kIndexesCompressedTriangleListCCW;
    format.m_skinMatrixFormat = kMatrix3x4RowMajor;
    EdgeGeomSegment *segments;
    uint32_t count;
    edgeGeomPartitionSceneIntoSegments(scene, format, &segments, &count);
    EXPECT(count >= 4);

    // Back to corners with all that they have.
    using Corner = std::array<float, 9>;        // position moved by both shapes, texture, matrix, material, normal z
    std::multiset<std::array<Corner, 3>> want, got;
    const auto add = [](std::multiset<std::array<Corner, 3>> &to, std::array<Corner, 3> t) {
        std::rotate(t.begin(), std::min_element(t.begin(), t.end()), t.end());
        to.insert(t);
    };
    for (uint32_t i = 0; i < scene.m_numTriangles; ++i) {
        std::array<Corner, 3> t;
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t v = scene.m_triangles[3 * i + k];
            for (uint32_t c = 0; c < 3; ++c) t[k][c] = data[8 * v + c] + deltas[0][3 * v + c] + deltas[1][3 * v + c];
            t[k][3] = data[8 * v + 6];
            t[k][4] = data[8 * v + 7];
            t[k][5] = (float)bones[4 * v];
            t[k][6] = (float)bones[4 * v + 1];
            t[k][7] = (float)scene.m_materialIdPerTriangle[i];
            t[k][8] = 1;
        }
        add(want, t);
    }
    for (uint32_t i = 0; i < count; ++i) {
        const EdgeGeomSegment &g = segments[i];
        const uint8_t *const c = g.m_spuConfigInfo;
        const uint32_t n = get(c + 8, 2), indexes = get(c + 10, 2);
        EXPECT(c[0] == (EDGE_GEOM_FLAG_INCLUDES_EXTRA_UNIFORM_TABLE | 2) && c[2] == EDGE_GEOM_SPU_VERTEX_FORMAT_F32c3 && c[3] == 255 && c[4] == 255);
        EXPECT(c[1] * 16u == edgeGeomGetCommandBufferHoleSize(3, indexes) && get(c + 12, 4) == 0xffffffffu);
        const bool skinned = (c[6] & 15) != 0;
        EXPECT(c[6] >> 4 == EDGE_GEOM_INDEXES_COMPRESSED_TRIANGLE_LIST_CCW && skinned == (g.m_skinIndexesAndWeights != nullptr));

        std::vector<std::array<float, 3>> p(n);
        for (uint32_t v = 0; v < n; ++v)
            for (uint32_t k = 0; k < 3; ++k) {
                const uint32_t bits = get(g.m_spuVertexes[0] + 12 * v + 4 * k, 4);
                memcpy(&p[v][k], &bits, 4);
            }
        const Aligned normals_in(g.m_spuVertexes[1], g.m_spuVertexesSizes[3]), normals(16 * (n + 4));
        ps3dk_geom::unpack((vf *)normals.p, normals_in.p, 4, n, kSpuAttr_X11Y11Z10N, 1, nullptr, nullptr);
        EXPECT(g.m_numBlendShapes == 2);
        for (uint32_t s = 0; s < g.m_numBlendShapes; ++s) {
            EXPECT(!g.m_blendShapes[s] == !g.m_blendShapeSizes[s]);
            if (g.m_blendShapes[s]) blend(p, g.m_blendShapes[s], g.m_blendShapeSizes[s]);
        }
        const uint32_t size = g.m_indexesSizes[0] + g.m_indexesSizes[1], room = 2 * indexes + 2 * size + 128;
        const Aligned list(room);
        memcpy(list.p, g.m_indexes, size);
        ps3dk_geom::decode_indexes(list.p, indexes, list.p + room);
        for (uint32_t t = 0; t < indexes / 3; ++t) {
            std::array<Corner, 3> corners;
            for (uint32_t k = 0; k < 3; ++k) {
                const uint32_t v = get(list.p + 2 * (3 * t + k), 2);
                EXPECT(v < n);
                if (v >= n) return;
                Corner &out = corners[k];
                std::copy(p[v].begin(), p[v].end(), out.begin());
                for (uint32_t x = 0; x < 2; ++x) {
                    const uint32_t bits = get(g.m_rsxOnlyVertexes + 8 * v + 4 * x, 4);
                    memcpy(&out[3 + x], &bits, 4);
                }
                out[5] = out[6] = -1;
                if (skinned) {
                    const uint8_t *const w = g.m_skinIndexesAndWeights + 8 * v;
                    const uint32_t first = g.m_skinMatricesSizes[0] / 48;
                    EXPECT(w[0] + w[2] == 255 && w[0] - w[2] <= 1 && w[2] - w[0] <= 1);
                    for (uint32_t x = 0; x < 2; ++x) {
                        const uint32_t m = w[2 * x + 1];
                        out[5 + x] = (float)(m < first ? g.m_skinMatricesByteOffsets[0] / 48 + m : g.m_skinMatricesByteOffsets[1] / 48 + m - first);
                    }
                    if (out[5] > out[6]) std::swap(out[5], out[6]);
                }
                out[7] = (float)g.m_materialId;
                out[8] = ((const float *)normals.p)[4 * v + 2];
            }
            add(got, corners);
        }
        EXPECT(g.m_ioBufferSize + 16 * g.m_scratchSize <= EDGE_GEOM_TOOL_LOCAL_STORE);
    }
    EXPECT(want == got);

    // What must be refused.
    EdgeGeomSegmentFormat twice = format;
    twice.m_spuInputVertexFormats[1] = &position;
    EXPECT(stops([&] { edgeGeomPartitionSceneIntoSegments(scene, twice, &segments, &count); }));
    EdgeGeomSegmentFormat less = format;
    less.m_spuInputVertexFormats[1] = nullptr;      // the normal goes out and does not come in
    EXPECT(stops([&] { edgeGeomPartitionSceneIntoSegments(scene, less, &segments, &count); }));
    const int32_t line[] = { 0, 1, -1, -1 };
    uint32_t *t, triangles;
    int32_t *m;
    EXPECT(stops([&] { edgeGeomTriangulatePolygons(line, materials.data(), &t, &m, &triangles); }));

    for (uint32_t i = 0; i < count; ++i) edgeGeomFreeSegmentData(segments[i]);
    edgeGeomFree(segments);
    edgeGeomFree(scene.m_triangles);
    edgeGeomFree(scene.m_materialIdPerTriangle);
    EXPECT(memory.empty());
    EdgeGeomSetAllocFunc(nullptr);
    EdgeGeomSetFreeFunc(nullptr);
    result("a whole model");
}

} // namespace

int main()
{
    formats();
    vertexes();
    indexes();
    skinning();
    orders();
    parts();
    sizes();
    many_shapes();
    model();
    return wrong != 0;
}
