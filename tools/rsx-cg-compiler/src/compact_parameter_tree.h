#pragma once
// The parameter list of a compact CGB container (LevelB) as a tree.
//
// Measured on the established compiler (-mcgb): an entry is (name, parent
// entry or 0xFFFF, resource).  `a[1].y` is three entries: `a`, its child `1`
// and that one's child `y`; only the last has a resource, the others 0xFFFF.
// Only referenced parameters are listed.
//
// A vertex program stores an array as ONE entry with its first resource when
// every element is listed and the resources ascend without a gap: attributes
// and texture units in order, matrices, uniforms on fixed registers or read by
// a run-time index.  The rows of an array of arrays are never joined, and a
// fragment program joins nothing.
//
// One deliberate difference: the established compiler writes an EMPTY name for
// the second index of an array of arrays in a vertex program, so `a[0][0]` and
// `a[0][1]` cannot be told apart.  Here it has its index.

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace rsx_cg {

constexpr uint16_t kCompactNone = 0xFFFFu;   // no parent / no resource

struct CompactEntry {
    std::string name;
    uint16_t parent = kCompactNone;
    uint16_t resource = kCompactNone;
};

// A parameter of main and a file-scope uniform can have one name, and are two
// entries then.  Their number in the parameter table tells them apart.
struct CompactLeaf {
    uint32_t declaration = 0;
    std::string path;        // `a[1].y`
    uint16_t resource = 0;
    int registers = 1;       // how many this value takes: the rows of a matrix
};

// `a[1].y` -> a, 1, y
inline std::vector<std::string> splitParameterPath(const std::string& path)
{
    std::vector<std::string> parts(1);
    for (const char c : path) {
        if (c == '.' || c == '[') parts.emplace_back();
        else if (c != ']') parts.back().push_back(c);
    }
    return parts;
}

// The number of elements of each array by its declaration and path (`a`,
// `a[1]`, `s.x`), listed or not.
using CompactArraySizes = std::map<std::pair<uint32_t, std::string>, int>;

//  Returns an empty list when the tree does
// not fit in 16 bits.
inline std::vector<CompactEntry> buildCompactTree(const std::vector<CompactLeaf>& leaves,
                                                  const CompactArraySizes& arraySizes,
                                                  bool joinArrays)
{
    struct Node {
        uint32_t declaration = 0;
        std::string name, path;
        bool isIndex = false;
        const CompactLeaf* leaf = nullptr;
        std::vector<size_t> children;
    };
    std::vector<Node> nodes(1);   // the root
    for (const CompactLeaf& leaf : leaves) {
        size_t at = 0;
        const auto parts = splitParameterPath(leaf.path);
        size_t end = 0;           // of this part in the path
        for (size_t i = 0; i < parts.size(); ++i) {
            const bool isIndex = i != 0 && leaf.path[end] == '[';
            end += parts[i].size() + (i == 0 ? 0 : isIndex ? 2 : 1);
            size_t next = 0;
            // A value always has an entry of its own; only parents are shared.
            if (i + 1 < parts.size()) for (const size_t child : nodes[at].children)
                if (!nodes[child].leaf && nodes[child].declaration == leaf.declaration && nodes[child].name == parts[i] &&
                    nodes[child].isIndex == isIndex) next = child;
            if (next == 0) {
                next = nodes.size();
                Node node;
                node.declaration = leaf.declaration;
                node.name = parts[i];
                node.path = leaf.path.substr(0, end);
                node.isIndex = isIndex;
                nodes.push_back(node);
                nodes[at].children.push_back(next);
            }
            at = next;
        }
        nodes[at].leaf = &leaf;
    }

    // Whether all elements of an array are there, one behind the other.
    const auto joined = [&](const Node& array) {
        const auto size = arraySizes.find({array.declaration, array.path});
        if (!joinArrays || array.isIndex || size == arraySizes.end() ||
            static_cast<int>(array.children.size()) != size->second) return false;
        for (size_t k = 0; k < array.children.size(); ++k) {
            const Node& element = nodes[array.children[k]];
            const Node& first = nodes[array.children[0]];
            if (!element.leaf || element.name != std::to_string(k) ||
                element.leaf->resource != first.leaf->resource + static_cast<int>(k) * first.leaf->registers)
                return false;
        }
        return true;
    };

    std::vector<CompactEntry> entries;
    std::vector<std::pair<size_t, uint16_t>> open;   // node, parent entry; last is next
    const auto push = [&](const Node& node, uint16_t entry) {
        for (auto it = node.children.rbegin(); it != node.children.rend(); ++it) open.push_back({*it, entry});
    };
    push(nodes[0], kCompactNone);
    while (!open.empty()) {
        const auto [index, parent] = open.back();
        open.pop_back();
        const Node& node = nodes[index];
        if (entries.size() >= kCompactNone) return {};
        const uint16_t entry = static_cast<uint16_t>(entries.size());
        entries.push_back({node.name, parent, node.leaf ? node.leaf->resource : kCompactNone});
        if (node.children.empty()) continue;
        if (joined(node)) entries.back().resource = nodes[node.children[0]].leaf->resource;
        else push(node, entry);
    }
    return entries;
}

// The number of row records that follow the record at `index`: 0 when it is no
// matrix.  A matrix has a record of its own and one for each row; a vertex
// program lists the matrix, a fragment program its rows.
template<class Param>
inline int matrixRowRecords(const std::vector<Param>& params, size_t index)
{
    constexpr uint32_t kFloat1x1 = 1049u, kFloat4x4 = 1064u;
    const Param& matrix = params[index];
    if (matrix.type < kFloat1x1 || matrix.type > kFloat4x4) return 0;
    const int limit = static_cast<int>(matrix.type - kFloat1x1) / 4 + 1;
    int rows = 0;
    while (rows < limit && index + 1 + rows < params.size() &&
           params[index + 1 + rows].paramno == matrix.paramno &&
           params[index + 1 + rows].name == matrix.name + "[" + std::to_string(rows) + "]") ++rows;
    return rows;
}

// Counts `path` as an element of every array it goes through.
inline void countArrayElement(CompactArraySizes& sizes, uint32_t declaration, const std::string& path)
{
    for (size_t at = path.find('['); at != std::string::npos; at = path.find('[', at + 1)) {
        const int element = std::stoi(path.substr(at + 1)) + 1;
        int& size = sizes[{declaration, path.substr(0, at)}];
        if (size < element) size = element;
    }
}

} // namespace rsx_cg
