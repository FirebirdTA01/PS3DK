#pragma once
// Implicit output binding from the outputs a program still WRITES.
//
// Measured on the established compiler, both profiles: an `out` with no semantic
// takes the lowest index of its family (TEXCOORD in a vertex program, COLOR in a
// fragment program) that no explicit output claims, in declaration order, but ONLY
// when a write to it survives.  One written under `if (false)`, in a loop of no
// rounds or after a `return` is unwritten: it has no index and no resource, and
// the outputs behind it move up.
//
// The IR builder cannot know that yet.  It gives every output the source assigns
// anywhere a provisional index in declaration order; this runs after dead-code
// elimination and closes the gaps the dead ones left.  Only then is it known
// whether the indices suffice: the name of the first output without one is
// returned, or an empty string.

#include "ir.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>

namespace rsx_cg {

inline std::string bindImplicitOutputs(IRFunction& entry)
{
    const std::string& family = entry.implicitOutputFamily;
    if (family.empty()) return {};
    const auto provisional = [&](const IRInstruction& inst) {
        return inst.op == IROp::StoreOutput && inst.inferredSemantic && inst.semanticName == family;
    };

    std::map<int, int> liveSlots;
    for (auto& block : entry.blocks) {
        if (!block) continue;
        // Statements behind a `return` are built into the block that returned.
        auto& list = block->instructions;
        const auto end = std::find_if(list.begin(), list.end(),
            [](const auto& inst) { return inst && inst->op == IROp::Return; });
        if (end != list.end())
            list.erase(std::remove_if(end, list.end(),
                [&](const auto& inst) { return inst && provisional(*inst); }), list.end());
        for (const auto& inst : list) {
            if (!inst || !provisional(*inst)) continue;
            const int slots = (inst->resultType.isMatrix() && !inst->resultType.isArray())
                ? std::max(1, inst->resultType.matrixRows) : 1;
            auto& cur = liveSlots[inst->semanticIndex];
            if (slots > cur) cur = slots;
        }
    }

    // Provisional indices ascend in declaration order; each live output claims
    // the lowest contiguous free block of `slots` indices (1 for scalar/vector,
    // matrixRows for a vertex matrix).
    std::map<int, int> index;
    std::map<int, int> endIndex;
    std::set<int> used = entry.explicitOutputs;
    for (const auto& [old, slots] : liveSlots) {
        int next = 0;
        while ([&] {
            for (int k = 0; k < slots; ++k)
                if (used.count(next + k)) return true;
            return false;
        }()) ++next;
        index[old] = next;
        endIndex[old] = next + slots;
        for (int k = 0; k < slots; ++k) used.insert(next + k);
    }
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst || !provisional(*inst) || endIndex.at(inst->semanticIndex) <= entry.implicitOutputLimit) continue;
            if (!inst->structParamName.empty()) return inst->structParamName + "." + inst->fieldName;
            for (const auto& p : entry.parameters)
                if (p.storage == StorageQualifier::Out && p.inferredSemantic && p.semanticName == family &&
                    p.semanticIndex == inst->semanticIndex)
                    return p.name;
            return inst->fieldName;
        }
    }
    for (auto& block : entry.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst || !provisional(*inst)) continue;
            inst->semanticIndex = index.at(inst->semanticIndex);
            inst->rawSemanticName = family + std::to_string(inst->semanticIndex);
        }
    }
    for (auto& p : entry.parameters) {
        if (p.storage != StorageQualifier::Out || !p.inferredSemantic || p.semanticName != family) continue;
        const auto it = index.find(p.semanticIndex);
        if (it != index.end()) {
            p.semanticIndex = it->second;
            p.rawSemanticName = family + std::to_string(it->second);
        } else {
            p.semanticName.clear();     // the container records no resource
            p.rawSemanticName.clear();
        }
    }
    return {};
}

} // namespace rsx_cg
