#pragma once

#include "ir.h"

// A single lookup with the same last definition in block order as the
// table used by IRBuilder::definitionOf for searches that follow operands.
inline const IRInstruction* irLastDefinition(const IRFunction& function, IRValueID id)
{
    if (id == InvalidIRValue) return nullptr;
    for (auto block = function.blocks.rbegin(); block != function.blocks.rend(); ++block)
    {
        const auto& instructions = (*block)->instructions;
        for (auto it = instructions.rbegin(); it != instructions.rend(); ++it)
            if ((*it)->result == id) return it->get();
    }
    return nullptr;
}
