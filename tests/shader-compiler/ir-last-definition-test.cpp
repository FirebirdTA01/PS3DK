#include "ir_last_definition.h"

#include <cstdio>
#include <memory>

namespace {
const IRInstruction* emit(IRBasicBlock& block, IRValueID id)
{
    block.instructions.push_back(std::make_unique<IRInstruction>(IROp::LoadUniform, id, IRTypeInfo::Float()));
    return block.instructions.back().get();
}
}

int main()
{
    IRFunction fn("lookup");
    int checks = 0, failed = 0;
    const auto expect = [&](IRValueID id, const IRInstruction* want, const char* name) {
        ++checks;
        if (irLastDefinition(fn, id) != want)
        {
            std::fprintf(stderr, "FAIL: %s\n", name);
            ++failed;
        }
    };
    expect(1, nullptr, "empty function");
    fn.blocks.push_back(std::make_unique<IRBasicBlock>("first"));
    fn.blocks.push_back(std::make_unique<IRBasicBlock>("second"));
    auto& first = *fn.blocks.front();
    auto& second = *fn.blocks.back();
    const auto* only = emit(first, 1);
    expect(1, only, "empty last block");
    emit(first, 2);
    const auto* later = emit(first, 2);
    expect(2, later, "last instruction within a block");
    const auto* last = emit(second, 2);
    expect(2, last, "last block wins");
    emit(first, 2);
    expect(2, last, "later insertion into an earlier block");
    emit(second, InvalidIRValue);
    expect(InvalidIRValue, nullptr, "invalid result is never a definition");
    expect(99, nullptr, "missing value");
    expect(1, only, "first instruction of first block");
    second.instructions.clear();
    expect(2, first.instructions.back().get(), "removed definition");
    std::printf("ir-last-definition: %d checks, %d failures\n", checks, failed);
    return failed != 0;
}
