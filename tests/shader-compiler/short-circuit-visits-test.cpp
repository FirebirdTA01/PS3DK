// Compare the lowering decision and every admitted root with a fresh set
// search. All boolean trees here have scalar comparison leaves. A raw
// short-circuit square root can also have an ordinary use, forcing refusal.
#include <iostream>
#include <random>
#include "nv40_general_lowering.cpp"

using namespace nv40::detail;
using Definitions = std::unordered_map<IRValueID, const IRInstruction*>;
using Roots = std::unordered_set<IRValueID>;
using Blocks = std::vector<const IRBasicBlock*>;

template<class Tag, typename Tag::Type Member> struct Access {
    friend typename Tag::Type member(Tag) { return Member; }
};
struct DefsTag {
    using Type = Definitions GeneralBuilder::*;
    friend Type member(DefsTag);
};
struct RootsTag {
    using Type = Roots GeneralBuilder::*;
    friend Type member(RootsTag);
};
struct ClassifyTag {
    using Type = bool (GeneralBuilder::*)(const Blocks&);
    friend Type member(ClassifyTag);
};
template struct Access<DefsTag, &GeneralBuilder::defMap_>;
template struct Access<RootsTag, &GeneralBuilder::comparisonLogicalValues_>;
template struct Access<ClassifyTag, &GeneralBuilder::classifyShortCircuitRoots>;

static bool check(std::mt19937& rng, int round, unsigned& accepted, unsigned& refused)
{
    IRModule module;
    IRFunction entry("main");
    auto* block = entry.createBlock("entry");
    Definitions defs;
    auto add = [&](IROp op, IRValueID x, IRValueID y = 0, bool rhs = true) {
        IRValueID id = entry.allocateValueId();
        if (round % 7 == 0 && id % 3 == 1) id += IRModule::kGlobalIdBase;
        auto inst = std::make_unique<IRInstruction>(op, id, IRTypeInfo{});
        inst->shortCircuitRhs = rhs;
        inst->addOperand(x);
        if (y) inst->addOperand(y);
        defs[id] = block->addInstruction(std::move(inst));
        return id;
    };
    const auto input = entry.allocateValueId();
    const auto root = add(IROp::Sqrt, input);
    const auto safe = add(IROp::CmpLt, input, input);
    auto cmp = add(IROp::CmpLt, root, input);
    if (round % 5 == 1) add(IROp::Add, root, input, false);
    if (round == 0)
        for (int i = 0; i < 512; ++i) cmp = add(IROp::LogicalNot, cmp);
    // Two consecutive queries with the same RHS must see it independently.
    std::vector<IRValueID> values{safe, cmp, add(IROp::LogicalAnd, safe, cmp),
                                 add(IROp::LogicalOr, safe, cmp)};
    if (round == 2) {
        // With an eight-bit visit number, query 259 reuses the number
        // that the pending walk left on cmp at visit 4.
        const auto other = add(IROp::CmpLt, root, input);
        for (int i = 0; i < 127; ++i) add(IROp::LogicalOr, safe, other);
        add(IROp::LogicalAnd, safe, cmp);
    }
    for (int n = 0; n < 25; ++n) {
        const auto a = values[rng() % values.size()];
        const auto b = rng() % 3 ? values[rng() % values.size()] : a;
        values.push_back(add(rng() % 2 ? IROp::LogicalAnd : IROp::LogicalOr, a, b));
    }

    Roots expected;
    bool reject = false;
    for (const auto& inst : block->instructions) {
        if (inst->op != IROp::LogicalAnd && inst->op != IROp::LogicalOr) continue;
        Roots seen;
        std::vector<IRValueID> pending{inst->operands[1]};
        while (!pending.empty()) {
            const auto id = pending.back();
            pending.pop_back();
            if (!seen.insert(id).second || !defs.count(id)) continue;
            const auto& operands = defs.at(id)->operands;
            pending.insert(pending.end(), operands.begin(), operands.end());
        }
        if (!seen.count(root)) continue;
        if (round % 5 == 1) { reject = true; break; }
        expected.insert(inst->result);
    }
    GeneralBuilder builder(GeneralProfile::Fragment, entry, module);
    builder.*member(DefsTag{}) = defs;
    const bool actual = (builder.*member(ClassifyTag{}))({block});
    if (actual != reject || builder.*member(RootsTag{}) != expected) {
        std::cerr << "different short-circuit roots or refusal in graph " << round << '\n';
        return false;
    }
    accepted += expected.size();
    refused += reject;
    return true;
}

int main()
{
    std::mt19937 rng(741);
    unsigned accepted = 0, refused = 0;
    for (int i = 0; i < 1000; ++i)
        if (!check(rng, i, accepted, refused)) return 1;
    std::cout << "1000 graphs, " << accepted << " roots, " << refused << " refusals\n";
    return accepted < 1600 || refused != 200;
}
