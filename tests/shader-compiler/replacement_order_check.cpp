// The order in which the simplification applies its replacements is written
// out in replacement_order.h, so that every build of the compiler gives the
// same programs.  This compares it with fixed values and, where the compiler
// is built with libstdc++, with the std::unordered_map it was taken from.
#include "replacement_order.h"

#include <cstdio>
#include <random>
#include <unordered_map>

// The hash of every front below: the same on every host.
static const uint32_t EXPECTED_HASH = 0x4e096d85u;

int main()
{
    uint32_t state = 1;
    const auto next = [&state]() { return state = state * 1664525u + 1013904223u, state >> 8; };
    uint32_t hash = 2166136261u;
    long compared = 0, wrong = 0;
    for (int round = 0; round < 2000; ++round)
    {
        std::unordered_map<uint32_t, uint32_t> map;
        ReplacementOrder order;
        const uint32_t count = round % 50 == 0 ? 1 + next() % 3000 : 1 + next() % 80;
        const uint32_t step = 1 + next() % 40;
        uint32_t id = next() % 500;
        for (uint32_t i = 0; i < count; ++i)
        {
            id += 1 + next() % step;
            // Every second round the values do not come in rising order.
            const uint32_t value = round % 2 ? id * 2654435761u : id;
            if (!map.emplace(value, i).second) continue;
            order.insert(value);
            hash = (hash ^ order.front()) * 16777619u;
            ++compared;
#ifdef __GLIBCXX__
            if (map.begin()->first != order.front()) ++wrong;
#endif
        }
    }
    std::printf("replacement-order: %ld values, %ld differ from the library, hash %08x\n", compared, wrong, hash);
    return wrong != 0 || hash != EXPECTED_HASH;
}
