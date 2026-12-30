// Cell order matters to the callers even when a particular union is commutative.
#include "nv40_fp_live.h"
#include <cstdio>
#include <numeric>
#include <vector>

using nv40::detail::FpLiveCells;

static bool check(const char* name, const FpLiveCells& row, const std::vector<int>& expected)
{
    std::vector<int> cells;
    row.forEach([&](int c) { cells.push_back(c); });
    if (cells != expected) {
        std::fprintf(stderr, "%s: wrong cells or visit order\n", name);
        return false;
    }
    if (row.empty() != expected.empty()) {
        std::fprintf(stderr, "%s: empty check disagrees\n", name);
        return false;
    }
    size_t at = 0;
    for (int c = 0; c < 512; ++c) {
        const bool present = at < expected.size() && expected[at] == c;
        if (row[c] != present) {
            std::fprintf(stderr, "%s: wrong membership at %d\n", name, c);
            return false;
        }
        if (present) ++at;
    }
    return true;
}

int main()
{
    FpLiveCells row;
    if (!check("empty", row, {})) return 1;
    for (int c : {511, 0, 64, 63, 0}) row.set(c);
    if (!check("edges", row, {0, 63, 64, 511})) return 1;
    const FpLiveCells saved = row;
    row.reset(63);
    row.reset(64);
    row.reset(64);
    if (!check("kill", row, {0, 511}) || !(row != saved)) return 1;
    row.reset(0);
    if (!check("high word alone", row, {511})) return 1;
    row.set(256);
    row.merge(saved);
    if (!check("union", row, {0, 63, 64, 256, 511}) || !check("source", saved, {0, 63, 64, 511})) return 1;
    std::vector<int> all(512);
    std::iota(all.begin(), all.end(), 0);
    for (int c : all) row.set(c);
    if (!check("full", row, all)) return 1;
    for (int c : all) row.reset(c);
    if (!check("cleared", row, {}) || row != FpLiveCells{}) return 1;
    std::puts("fp-live-cells: PASS");
}
