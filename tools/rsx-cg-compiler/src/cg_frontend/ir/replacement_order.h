#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// Which of the replacements found in one round is applied.  One is applied per
// round and the number of rounds is limited, so the choice decides the program.
// It used to be the first entry of a std::unordered_map, which every C++
// library orders in its own way: a compiler built with another library gave
// other programs.  The release builds all use libstdc++; this is its order,
// written out, so their programs stay as they are and every build gives them.
//
// Values are kept in groups by id modulo a prime.  A value of a new group goes
// to the front of all groups, a value of a known group to the front of its
// group.  When there are more values than the prime, the next prime is taken
// and the values are inserted again from the front.
class ReplacementOrder
{
public:
    void insert(uint32_t id)
    {
        if (++m_size > m_prime)
        {
            static const size_t primes[] = {13, 29, 59, 127, 257, 541, 1109, 2357, 5087, 10273, 20753, 42043};
            for (size_t prime : primes)
                if ((m_prime = prime) >= m_size) break;
            std::vector<std::vector<uint32_t>> old;
            old.swap(m_groups);
            for (auto group = old.rbegin(); group != old.rend(); ++group)
                for (auto value = group->rbegin(); value != group->rend(); ++value) place(*value);
        }
        place(id);
    }

    uint32_t front() const { return m_groups.back().back(); }

private:
    void place(uint32_t id)
    {
        for (auto& group : m_groups)
            if (group.front() % m_prime == id % m_prime)
            {
                group.push_back(id);
                return;
            }
        m_groups.push_back({id});
    }

    size_t m_size = 0;
    size_t m_prime = 0;
    std::vector<std::vector<uint32_t>> m_groups;  // the front is at the back, in both levels
};
