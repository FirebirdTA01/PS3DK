// libedgegeomtool: the order of triangles, and the parts that fit into an SPU.
#include "geomtool.h"

#include <math.h>
#include <string.h>

#include <queue>

using namespace ps3dk_geomtool;

namespace {

using List = std::vector<uint32_t>;

constexpr uint32_t none = ~0u;

// The triangles at each vertex.  VERTEXES is one more than the greatest.
struct Neighbours {
    List first, triangles;
    Neighbours(const uint32_t *t, uint32_t count, uint32_t vertexes) : first(vertexes + 1), triangles(3 * (size_t)count)
    {
        for (size_t i = 0; i < 3 * (size_t)count; ++i) ++first[t[i] + 1];
        for (uint32_t v = 0; v < vertexes; ++v) first[v + 1] += first[v];
        List at(first.begin(), first.end() - 1);
        for (size_t i = 0; i < 3 * (size_t)count; ++i) triangles[at[t[i]]++] = (uint32_t)(i / 3);
    }
    const uint32_t *begin(uint32_t v) const { return triangles.data() + first[v]; }
    const uint32_t *end(uint32_t v) const { return triangles.data() + first[v + 1]; }
};

// ---- The order of triangles --------------------------------------------------------

// Finished vertexes leave the cache in the order in which they came.  The few that were
// used last cost the least.
constexpr uint32_t FINISHED = 24, RECENT = 4;

struct Cache {
    List came;                      // clock when the vertex was finished, 0: never
    uint32_t clock = FINISHED;
    uint32_t recent[RECENT] = { none, none, none, none };

    explicit Cache(uint32_t vertexes) : came(vertexes) {}
    bool finished(uint32_t v) const { return came[v] && clock - came[v] < FINISHED; }
    bool is_recent(uint32_t v) const { return std::find(recent, recent + RECENT, v) != recent + RECENT; }
    // Bit 0: the vertex must be calculated.  Bit 1: it was not used lately.
    uint32_t use(uint32_t v)
    {
        uint32_t missed = 0, *at = std::find(recent, recent + RECENT, v);
        if (at == recent + RECENT) --at, missed = 2;
        std::copy_backward(recent, at, at + 1);
        recent[0] = v;
        if (!finished(v)) came[v] = ++clock, missed |= 1;
        return missed;
    }
};

struct Costs { float finished, recent; };

float cost_of(const uint32_t *t, uint32_t count, uint32_t vertexes, Costs c, bool compressed)
{
    Cache cache(vertexes);
    float sum = 0;
    for (size_t i = 0; i < 3 * (size_t)count; ++i) {
        const uint32_t missed = cache.use(t[i]);
        sum += (missed & 1 ? c.finished : 0) + (missed & 2 ? c.recent : 0);
        // Only to choose between orders that are as good for the RSX.
        if (compressed && i >= 3 && i % 3 == 0 && shared_edge(t + i - 3, t + i) == 3) sum += 0.01f;
    }
    return sum;
}

struct Weights { float k1, k2, k3; };

// After G. Lin and T. P.-Y. Yu, "An improved vertex caching scheme for 3D mesh
// rendering": again and again all triangles at one vertex of the cache, the one that
// costs the least for what it finishes and that would leave the cache soon.
List reorder(const uint32_t *t, uint32_t count, uint32_t vertexes, const Neighbours &at, Costs c, Weights w)
{
    List out, left(vertexes), seen(vertexes);
    out.reserve(3 * (size_t)count);
    std::vector<uint8_t> done(count);
    for (size_t i = 0; i < 3 * (size_t)count; ++i) ++left[t[i]];
    Cache cache(vertexes);
    const float scale = c.finished + c.recent > 0 ? 1 / (c.finished + c.recent) : 0;
    uint32_t next = 0, mark = 0;
    List cached;                    // newest last; some have left

    while (out.size() < 3 * (size_t)count) {
        uint32_t focus = none;
        float least = INFINITY;
        size_t keep = 0;
        for (const uint32_t v : cached) {
            if (!left[v] || !cache.finished(v)) continue;
            cached[keep++] = v;
            uint32_t missed = 0, old = 0;
            ++mark;
            for (const uint32_t *p = at.begin(v); p != at.end(v); ++p) {
                if (done[*p]) continue;
                for (uint32_t k = 0; k < 3; ++k) {
                    const uint32_t u = t[3 * (size_t)*p + k];
                    if (seen[u] == mark) continue;
                    seen[u] = mark;
                    missed += !cache.finished(u);
                    old += !cache.is_recent(u);
                }
            }
            const uint32_t age = cache.clock - cache.came[v] + missed;
            const float cost = w.k1 * ((float)missed * c.finished + (float)old * c.recent) * scale - w.k2 * (float)left[v] +
                               w.k3 * (age < FINISHED ? 1 - (float)age / FINISHED : 1);
            if (cost < least) least = cost, focus = v;
        }
        cached.resize(keep);
        if (focus == none) {
            while (done[next]) ++next;
            focus = t[3 * (size_t)next];
            for (uint32_t k = 1; k < 3; ++k) if (left[t[3 * (size_t)next + k]] < left[focus]) focus = t[3 * (size_t)next + k];
        }
        while (left[focus]) {
            uint32_t last[3], best = none, best_turned[3] = {};
            if (!out.empty()) std::copy(out.end() - 3, out.end(), last);
            least = INFINITY;
            for (const uint32_t *p = at.begin(focus); p != at.end(focus); ++p) {
                if (done[*p]) continue;
                uint32_t turned[3];
                std::copy(t + 3 * (size_t)*p, t + 3 * (size_t)*p + 3, turned);
                float cost = !out.empty() && turn(last, turned) < 3 ? 0 : 0.01f;
                for (const uint32_t u : turned) cost += (cache.finished(u) ? 0 : c.finished) + (cache.is_recent(u) ? 0 : c.recent);
                if (cost < least) least = cost, best = *p, std::copy(turned, turned + 3, best_turned);
            }
            done[best] = 1;
            for (const uint32_t u : best_turned) {
                if (cache.use(u) & 1) cached.push_back(u);
                --left[u];
                out.push_back(u);
            }
        }
    }
    return out;
}

// Numbers from 0 without gaps, so that the tables are small.
struct Compact {
    List triangles, names;
    Compact(const uint32_t *t, uint32_t count) : triangles(t, t + 3 * (size_t)count), names(triangles)
    {
        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        for (uint32_t &v : triangles) v = (uint32_t)(std::lower_bound(names.begin(), names.end(), v) - names.begin());
    }
};

void optimize(const uint32_t *in, uint32_t count, Costs c, Weights w, uint32_t tries, bool compressed, uint32_t *out)
{
    check_triangles(count);
    if (!count) return;
    const Compact mesh(in, count);
    const uint32_t vertexes = (uint32_t)mesh.names.size(), *const t = mesh.triangles.data();
    const Neighbours at(t, count, vertexes);
    List best = mesh.triangles;
    float least = cost_of(t, count, vertexes, c, compressed);
    float step = 1;
    uint32_t random = 1;
    const auto shift = [&](float x) {
        random = random * 1664525 + 1013904223;
        const float r = (float)(random >> 16) / 32768 - 1;
        return std::max(0.0f, x + x * step * r);
    };
    for (uint32_t i = 0; i <= tries; ++i) {
        const Weights now = i ? Weights{ shift(w.k1), shift(w.k2), shift(w.k3) } : w;
        List order = reorder(t, count, vertexes, at, c, now);
        const float cost = cost_of(order.data(), count, vertexes, c, compressed);
        if (cost < least) {
            least = cost;
            best.swap(order);
            w = now;
        }
        step = std::max(0.05f, step * 0.97f);
    }
    for (size_t i = 0; i < best.size(); ++i) out[i] = mesh.names[best[i]];
}

} // namespace

void edgeGeomKCacheOptimizer(const uint32_t *in, uint32_t count, void *user, uint32_t *out)
{
    EdgeGeomKCacheOptimizerUserData d = { 4, 1, 1, 0.25f, 0.8f };
    if (user) d = *(const EdgeGeomKCacheOptimizerUserData *)user;
    optimize(in, count, { d.m_fifoMissCost, d.m_lruMissCost }, { d.m_k1, d.m_k2, d.m_k3 }, 0, false, out);
}

void edgeGeomKCacheOptimizerHillclimber(const uint32_t *in, const uint32_t count, void *user, uint32_t *out)
{
    EdgeGeomKCacheOptimizerHillclimberUserData d = { 50, kIndexesU16TriangleListCW, 1, 1 };
    if (user) d = *(const EdgeGeomKCacheOptimizerHillclimberUserData *)user;
    optimize(in, count, { 4 * (float)d.m_numRsxOutputAttributes, (float)d.m_numRsxInputAttributes }, { 1, 0.25f, 0.8f },
             d.m_numIterations, is_compressed(d.m_indexesType), out);
}

// ---- Sizes -------------------------------------------------------------------------

namespace {

// The layout of a command context, without the headers of the RSX.
struct Commands {
    uint32_t *begin, *end, *current;
    void *callback;
};

uint32_t words_of(EdgeGeomCustomCommandBufferHoleSizeFunc write)
{
    if (!write) return 0;
    List words(4096);
    Commands c = { words.data(), words.data() + words.size(), words.data(), nullptr };
    write((cell::Gcm::CellGcmContext *)&c);
    CHECK(c.current >= c.begin && c.current <= c.end, "the commands of the program are too long");
    return (uint32_t)(c.current - c.begin);
}

uint32_t hole_size(uint32_t attributes, uint32_t indexes, uint32_t custom_words)
{
    // 4 words for each attribute, 1 for each 256 indexes, 1 for each 2047 of those; and
    // the vertex cache, the first words of the drawing command, two labels.
    CHECK(attributes <= 32 && indexes <= 65535, "too many attributes or indexes for a part");
    const uint32_t batches = (indexes + 255) / 256;
    return round_up(4 * (32 + 4 * attributes + batches + (batches + 2046) / 2047 + custom_words), 16);
}

struct Job {
    const EdgeGeomPartitionerInput &in;
    uint32_t custom_words, shapes;

    // What lies in the I/O buffer at the same time at each step of a job.
    uint32_t io_size(const EdgeGeomPartitionElementCounts &n, uint32_t matrices) const
    {
        const uint32_t t = n.m_numTriangles, v = n.m_numVertexes, description = round_up(8 + 2 * 16 * 8, 16);
        // Configuration, viewport, matrix, four descriptions and the fixed point offsets.
        const uint32_t offsets = 16 * in.m_numInputAttributes, constants = 16 + 128 + 48 + 4 * description + offsets;
        const uint32_t list = round_up(6 * t, 16), bits = (3 * t + 7) / 8 + (2 * t + 7) / 8;
        const bool packed = is_compressed(in.m_indexListFlavor);
        const uint32_t indexes = packed ? round_up(8 + bits + 6 * t, 16) : list;
        const uint32_t weights = round_up(v * (is_single(in.m_skinningFlavor) ? 1 : 8), 16);
        const uint32_t bones = in.m_skinningFlavor == kSkinNone ? 0 : matrices * matrix_size(in.m_skinningMatrixFormat) + weights;
        const uint32_t vertexes = round_up(v * in.m_inputVertexStride[0], 16) + round_up(v * in.m_inputVertexStride[1], 16);
        const uint32_t shape = 32 + description + offsets + round_up(v * in.m_deltaStreamVertexStride, 16) + round_up(2 * v, 16);
        // The list of all shapes, also if none of them moves this part, and one of them.
        const uint32_t blending = 16 * shapes + (n.m_numBlendedVertexes ? shape : 0);
        const uint32_t unpacked = packed ? std::max(indexes, list + 48) + round_up(bits + 32, 16) : list;
        const uint32_t hole = hole_size(in.m_numOutputAttributes, 3 * t, custom_words);
        const uint32_t output = list + 16 + round_up(v * in.m_outputVertexStride, 128) + 128 + 2 * round_up(127 + hole, 128);
        return constants + std::max({ indexes + bones + std::max(vertexes, blending), unpacked, output });
    }

    bool fits(const EdgeGeomPartitionElementCounts &n, uint32_t matrices) const
    {
        if (n.m_numVertexes > EDGE_GEOM_TOOL_MAX_VERTEXES || matrices > 256) return false;
        const uint32_t t = n.m_numTriangles, v = n.m_numVertexes;
        // Indexes have two transfers, vertexes three.
        const uint32_t indexes = 6 * t + (is_compressed(in.m_indexListFlavor) ? 8 + (3 * t + 7) / 8 + (2 * t + 7) / 8 : 0);
        if (indexes > 2 * 16384 || v * std::max(in.m_inputVertexStride[0], in.m_inputVertexStride[1]) > 3 * 16384) return false;
        if (hole_size(in.m_numOutputAttributes, 3 * t, custom_words) > 4080) return false;
        const uint32_t custom = in.m_customDataSizeCallback ? in.m_customDataSizeCallback(n) : 0;
        const uint32_t scratch = 16 * edgeGeomGetScratchBufferSizeInQwords(in.m_numInputAttributes, v);
        return custom <= EDGE_GEOM_TOOL_LOCAL_STORE && io_size(n, matrices) + custom + scratch <= EDGE_GEOM_TOOL_LOCAL_STORE;
    }
};

} // namespace

uint32_t edgeGeomGetCommandBufferHoleSize(uint32_t attributes, uint32_t indexes, EdgeGeomCustomCommandBufferHoleSizeFunc custom)
{
    return hole_size(attributes, indexes, words_of(custom));
}

// ---- Parts -------------------------------------------------------------------------

void edgeGeomComputeTriangleCentroids(const float *vertexes, uint32_t stride, uint16_t position, const uint32_t *t, uint32_t count,
                                      float **out)
{
    check_triangles(count);
    *out = (float *)new_buffer(12 * (uint64_t)count);
    for (size_t i = 0; i < count; ++i)
        for (uint32_t c = 0; c < 3; ++c) {
            float sum = 0;
            for (uint32_t k = 0; k < 3; ++k) sum += vertexes[(size_t)t[3 * i + k] * stride + position + c];
            (*out)[3 * i + c] = sum / 3;
        }
}

namespace {

// Triangles that are close to each other are close in this order: the bits of the three
// coordinates in turn.
List along_curve(const float *centres, uint32_t count)
{
    float low[3] = { INFINITY, INFINITY, INFINITY }, widest = 0;
    for (uint32_t c = 0; c < 3; ++c) {
        float high = -INFINITY;
        for (size_t i = 0; i < count; ++i) low[c] = std::min(low[c], centres[3 * i + c]), high = std::max(high, centres[3 * i + c]);
        widest = std::max(widest, high - low[c]);
    }
    std::vector<std::pair<uint32_t, uint32_t>> keys(count);
    for (size_t i = 0; i < count; ++i) {
        uint32_t key = 0;
        for (uint32_t c = 0; c < 3; ++c) {
            const float x = widest > 0 ? (centres[3 * i + c] - low[c]) / widest * 1023 : 0;
            const uint32_t n = x > 0 ? (uint32_t)std::min(x, 1023.0f) : 0;
            for (uint32_t b = 0; b < 10; ++b) key |= (n >> b & 1) << (3 * b + c);
        }
        keys[i] = { key, (uint32_t)i };
    }
    std::sort(keys.begin(), keys.end());
    List order(count);
    for (uint32_t i = 0; i < count; ++i) order[i] = keys[i].second;
    return order;
}

struct Candidate {
    float key;
    uint32_t triangle;
    bool operator<(const Candidate &b) const { return key != b.key ? key > b.key : triangle > b.triangle; }    // smallest first
};

uint32_t *copy_out(const List &l)
{
    uint32_t *const p = (uint32_t *)new_buffer(4 * (uint64_t)l.size());
    if (!l.empty()) memcpy(p, l.data(), 4 * l.size());
    return p;
}

} // namespace

void edgeGeomPartitioner(const EdgeGeomPartitionerInput &in, EdgeGeomPartitionerOutput *out)
{
    partition(in, in.m_deltaStreamVertexStride ? EDGE_GEOM_TOOL_SHAPES : 0, out);
}

void ps3dk_geomtool::partition(const EdgeGeomPartitionerInput &in, uint32_t shapes, EdgeGeomPartitionerOutput *out)
{
    const uint32_t count = in.m_numTriangles, *const t = in.m_triangleList;
    check_triangles(count);
    for (const uint32_t stride : { in.m_inputVertexStride[0], in.m_inputVertexStride[1], in.m_outputVertexStride, in.m_deltaStreamVertexStride })
        CHECK(stride <= 255, "a vertex has more than 255 bytes");
    CHECK(shapes <= EDGE_GEOM_TOOL_LOCAL_STORE / 16, "too many blend shapes for one job");
    CHECK(in.m_numInputAttributes <= 15, "a job has at most 15 attributes");
    const bool skinned = in.m_skinningFlavor != kSkinNone;
    CHECK(!skinned || in.m_skinningMatrixIndexesPerVertex, "skinning without m_skinningMatrixIndexesPerVertex");
    const Job job = { in, words_of(in.m_customCommandBufferHoleSizeCallback), shapes };

    uint32_t vertexes = 0;
    for (size_t i = 0; i < 3 * (size_t)count; ++i) {
        CHECK(t[i] != none, "an index is -1");
        vertexes = std::max(vertexes, t[i] + 1);
    }
    const Neighbours at(t, count, vertexes);
    List order(count), place(count);
    for (uint32_t i = 0; i < count; ++i) order[i] = i;
    if (in.m_triangleCentroids) order = along_curve(in.m_triangleCentroids, count);
    for (uint32_t i = 0; i < count; ++i) place[order[i]] = i;

    // Triangles with and without blended vertexes get different parts.
    std::vector<uint8_t> blended(vertexes), kind(count), missing(count), done(count);
    if (in.m_blendedVertexIndexes)
        for (uint32_t i = 0; i < in.m_numBlendedVertexes; ++i)
            if (in.m_blendedVertexIndexes[i] < vertexes) blended[in.m_blendedVertexIndexes[i]] = 1;
    const auto corners = [&](uint32_t i) {
        const uint32_t *const v = t + 3 * (size_t)i;
        return (uint8_t)(1 + (v[1] != v[0]) + (v[2] != v[0] && v[2] != v[1]));
    };
    for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t k = 0; k < 3; ++k) kind[i] |= blended[t[3 * (size_t)i + k]];
        missing[i] = corners(i);
    }

    List sizes, list, originals, uniques, io_sizes;
    List part_of(vertexes, none), number(vertexes);
    for (uint32_t pass = 0; pass < 2; ++pass) {
        uint32_t next = 0;
        for (;;) {
            while (next < count && (done[order[next]] || kind[order[next]] != pass)) ++next;
            if (next == count) break;

            const uint32_t part = (uint32_t)sizes.size(), seed = order[next];
            uint32_t scan = next;                       // when no triangle is connected any more
            EdgeGeomPartitionElementCounts n = {};
            List matrices, mine, touched, added;
            std::priority_queue<Candidate> candidates[3];       // by the number of vertexes that they add
            const auto key = [&](uint32_t i) {
                if (!in.m_triangleCentroids) return (float)place[i];
                float sum = 0;
                for (uint32_t c = 0; c < 3; ++c) {
                    const float d = in.m_triangleCentroids[3 * (size_t)i + c] - in.m_triangleCentroids[3 * (size_t)seed + c];
                    sum += d * d;
                }
                return sum;
            };
            for (;;) {
                uint32_t now = none;
                for (uint32_t k = 0; k < 3 && now == none; ++k)
                    while (!candidates[k].empty() && now == none) {
                        const uint32_t i = candidates[k].top().triangle;
                        if (done[i] || missing[i] != k) candidates[k].pop();    // an old entry
                        else now = i;
                    }
                if (now == none) {
                    while (scan < count && (done[order[scan]] || kind[order[scan]] != pass)) ++scan;
                    if (scan == count) break;
                    now = order[scan];
                }
                const uint32_t *const v = t + 3 * (size_t)now;
                EdgeGeomPartitionElementCounts more = n;
                ++more.m_numTriangles;
                List with = matrices;
                for (uint32_t k = 0; k < 3; ++k) {
                    if (part_of[v[k]] == part || std::find(v, v + k, v[k]) != v + k) continue;
                    ++more.m_numVertexes;
                    more.m_numBlendedVertexes += blended[v[k]];
                    if (skinned) add_matrixes(in.m_skinningMatrixIndexesPerVertex, v[k], with);
                }
                const Ranges ranges = matrix_ranges(with);
                more.m_numMatrices = ranges.count[0] + ranges.count[1];
                if (!job.fits(more, more.m_numMatrices)) {
                    CHECK(!mine.empty(), "one triangle does not fit into a part");
                    break;
                }
                n = more;
                matrices.swap(with);
                done[now] = 1;
                mine.push_back(now);
                for (uint32_t k = 0; k < 3; ++k) {
                    if (part_of[v[k]] == part) continue;
                    part_of[v[k]] = part;
                    number[v[k]] = (uint32_t)added.size();
                    added.push_back(v[k]);
                    for (const uint32_t *p = at.begin(v[k]); p != at.end(v[k]); ++p) {
                        if (p != at.begin(v[k]) && p[-1] == *p) continue;       // two equal corners
                        if (done[*p] || kind[*p] != pass) continue;
                        --missing[*p];
                        touched.push_back(*p);
                        candidates[missing[*p]].push({ key(*p), *p });
                    }
                }
            }
            for (const uint32_t i : touched) missing[i] = corners(i);

            List local;
            for (const uint32_t i : mine) for (uint32_t k = 0; k < 3; ++k) local.push_back(number[t[3 * (size_t)i + k]]);
            if (in.m_cacheOptimizerCallback) {
                List better(local.size());
                in.m_cacheOptimizerCallback(local.data(), n.m_numTriangles, in.m_cacheOptimizerUserData, better.data());
                for (const uint32_t v : better) CHECK(v < added.size(), "the optimizer gave a vertex that is not there");
                local.swap(better);
            }
            // Vertexes get their numbers in the order of their use.
            List names(added.size(), none);
            uint32_t used = 0;
            for (uint32_t &v : local) {
                if (names[v] == none) {
                    names[v] = used++;
                    originals.push_back(added[v]);
                }
                v = names[v];
            }
            CHECK(used == added.size(), "the optimizer left a vertex out");
            list.insert(list.end(), local.begin(), local.end());
            sizes.push_back(n.m_numTriangles);
            uniques.push_back(used);
            io_sizes.push_back(job.io_size(n, n.m_numMatrices));
        }
    }
    out->m_numPartitions = (uint32_t)sizes.size();
    out->m_numTrianglesPerPartition = copy_out(sizes);
    out->m_triangleListOut = copy_out(list);
    out->m_originalVertexIndexesPerPartition = copy_out(originals);
    out->m_numUniqueVertexesPerPartition = copy_out(uniques);
    out->m_ioBufferSizePerPartition = copy_out(io_sizes);
}
