// Exercise the IR pass directly, including input the shader front end never emits.
#include "ir_passes.h"

#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>

namespace {
void check(bool ok, const char* what)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}

IRBasicBlock& block(IRFunction& fn, const char* name)
{
    fn.blocks.push_back(std::make_unique<IRBasicBlock>(name));
    return *fn.blocks.back();
}

void emit(IRBasicBlock& b, IROp op, IRValueID id, std::initializer_list<IRValueID> operands = {})
{
    auto inst = std::make_unique<IRInstruction>(op, id, id ? IRTypeInfo::Float() : IRTypeInfo::Void());
    inst->operands = operands;
    b.instructions.push_back(std::move(inst));
}

void expect(const IRBasicBlock& b, std::initializer_list<IRValueID> ids)
{
    check(b.instructions.size() == ids.size(), b.name.c_str());
    size_t i = 0;
    for (IRValueID id : ids) {
        const auto& inst = b.instructions[i++];
        check(inst && inst->result == id, "survivor order");
    }
}
}

int main()
{
    IRFunction fn("duplicate");
    auto& first = block(fn, "first block");
    auto& empty = block(fn, "empty block");
    auto& last = block(fn, "last block");
    auto& dead = block(fn, "entirely dead block");

    // The first definition of 4 uses 1. Both definitions survive by ID, but
    // following the second one would keep 2 instead. Lookup crosses blocks.
    emit(first, IROp::LoadUniform, 9);
    emit(first, IROp::LoadUniform, 1);
    emit(first, IROp::LoadUniform, 2);
    emit(first, IROp::Neg, 3, {1});
    emit(first, IROp::Neg, 4, {1});
    emit(first, IROp::Neg, 5, {4});
    emit(last, IROp::Neg, 4, {2});
    emit(last, IROp::Neg, 6, {4});
    emit(last, IROp::StoreOutput, InvalidIRValue, {6});
    emit(last, IROp::Neg, 7, {6});
    emit(dead, IROp::LoadUniform, 8);

    DeadCodeElimination pass;
    check(pass.runOnFunction(fn), "removal reported no change");
    check(pass.getStats().instructionsRemoved == 6, "removed count");
    expect(first, {1, 4});
    expect(empty, {});
    expect(last, {4, 6, InvalidIRValue});
    expect(dead, {});
    check(!pass.runOnFunction(fn), "unchanged pass reported a change");
    check(pass.getStats().instructionsRemoved == 0, "count was not reset");

    // A resultless instruction roots its operands even for a pure opcode.
    // Value 91 has no defining instruction in the function (e.g. a parameter).
    IRFunction external("parameter");
    auto& param = block(external, "external operand");
    emit(param, IROp::Neg, 20, {91});
    emit(param, IROp::Neg, InvalidIRValue, {20});
    check(!pass.runOnFunction(external), "resultless instruction lost");
    expect(param, {20, InvalidIRValue});

    // The bypass of a repeated insert must take effect before marking.
    IRFunction chain("inserts");
    auto& b = block(chain, "insert chain");
    emit(b, IROp::LoadUniform, 10);
    emit(b, IROp::LoadUniform, 11);
    emit(b, IROp::LoadUniform, 12);
    emit(b, IROp::VecInsert, 13, {10, 11});
    emit(b, IROp::VecInsert, 14, {13, 12});
    emit(b, IROp::StoreOutput, InvalidIRValue, {14});
    check(pass.runOnFunction(chain), "insert chain unchanged");
    check(pass.getStats().instructionsRemoved == 2, "insert count");
    expect(b, {10, 12, 14, InvalidIRValue});
    check(b.instructions[2]->operands[0] == 10, "insert base");

    IRFunction texture("texture");
    auto& tex = block(texture, "texture read");
    emit(tex, IROp::LoadUniform, 1);
    emit(tex, IROp::TexSample, 2, {1});
    emit(tex, IROp::Return, InvalidIRValue);
    check(!pass.runOnFunction(texture), "protected texture read removed");
    expect(tex, {1, 2, InvalidIRValue});
    DeadCodeElimination discardUnusedReads(false);
    check(discardUnusedReads.runOnFunction(texture), "unused texture read kept");
    check(discardUnusedReads.getStats().instructionsRemoved == 2, "texture count");
    expect(tex, {InvalidIRValue});
    std::puts("IR dead code elimination: PASS");
}
