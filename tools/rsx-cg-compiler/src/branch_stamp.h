#pragma once

// Records where the source has its texture reads and derivatives, before any
// pass changes the control flow (docs/design/shader-compiler-branches.md).
// Nothing but the forming of IF blocks reads the record.

#include <unordered_set>
#include <vector>

#include "ir.h"

namespace rsx_cg
{

inline bool readOrDerivative(IROp op)
{
    return op == IROp::Ddx || op == IROp::Ddy || op == IROp::TexSample || op == IROp::TexSampleLod ||
           op == IROp::TexSampleGrad || op == IROp::TexSampleProj || op == IROp::TexSampleBias;
}

inline void stampBranches(IRFunction& fn)
{
    std::vector<IRBasicBlock*> blocks;
    bool any = false;
    for (auto& b : fn.blocks)
    {
        if (!b) continue;
        blocks.push_back(b.get());
        for (auto& inst : b->instructions) any = any || (inst && readOrDerivative(inst->op));
    }
    if (!any || blocks.size() < 2) return;

    // The blocks that can be reached without the edge from -> its nth successor.
    const auto reachedWithout = [&](const IRBasicBlock* from, size_t nth) {
        std::unordered_set<const IRBasicBlock*> seen{blocks.front()};
        std::vector<const IRBasicBlock*> open{blocks.front()};
        while (!open.empty())
        {
            const IRBasicBlock* b = open.back();
            open.pop_back();
            for (size_t i = 0; i < b->successors.size(); ++i)
                if (!(b == from && i == nth) && seen.insert(b->successors[i]).second)
                    open.push_back(b->successors[i]);
        }
        return seen;
    };

    // Blocks are in the order of the source, so an outer branch comes first.
    int number = 0;
    for (IRBasicBlock* b : blocks)
    {
        if (b->instructions.empty() || b->successors.size() != 2 || b->successors[0] == b->successors[1]) continue;
        IRInstruction* brc = b->instructions.back().get();
        if (!brc || brc->op != IROp::CondBranch || brc->operands.empty()) continue;
        brc->branch = ++number;
        for (size_t side = 0; side < 2; ++side)
        {
            const auto others = reachedWithout(b, side);
            for (IRBasicBlock* arm : blocks)
                if (!others.count(arm))
                    for (auto& inst : arm->instructions)
                        if (inst && readOrDerivative(inst->op)) inst->arms.push_back({number, side == 0});
        }
        // One value can guard several branches: a select joins the last before it.
        bool behind = false;
        for (IRBasicBlock* join : blocks)
        {
            if (behind)
                for (auto& inst : join->instructions)
                    if (inst && inst->op == IROp::Select && !inst->operands.empty() &&
                        inst->operands[0] == brc->operands[0])
                        inst->branch = number;
            behind = behind || join == b;
        }
    }
}

} // namespace rsx_cg
