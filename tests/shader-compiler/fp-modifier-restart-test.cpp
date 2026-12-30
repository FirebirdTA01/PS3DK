// Exercise the pass before allocation, including shapes earlier optimizations
// rarely leave behind. The check build visits the skipped prefix at every step.
#include <iostream>
#include <random>

static size_t previous;
static unsigned backwards;
static void recordFold(size_t i)
{
    if (i < previous) ++backwards;
    previous = i;
}
#define RSX_FP_RECORD_FOLD(i) recordFold(i)
#include "nv40_general_lowering.cpp"

using namespace nv40::detail;
template<class Tag, typename Tag::Type Member> struct Access {
    friend typename Tag::Type member(Tag) { return Member; }
};
struct ProgramTag {
    using Type = VirtualProgram GeneralBuilder::*;
    friend Type member(ProgramTag);
};
struct FoldTag {
    using Type = void (GeneralBuilder::*)();
    friend Type member(FoldTag);
};
template struct Access<ProgramTag, &GeneralBuilder::program_>;
template struct Access<FoldTag, &GeneralBuilder::foldFragmentModifierCopies>;

// Interleave two or three chains. Each reads more lanes in the middle
// than at the end. Randomize their order independently at each layer.
static void chains(std::vector<VInstr>& code, std::mt19937& rng)
{
    const unsigned count = 2 + rng() % 2;
    unsigned order[] = {0, 1, 2};
    code.clear();
    for (unsigned layer = 0; layer < 4; ++layer) {
        for (unsigned j = count; j > 1; --j) std::swap(order[j - 1], order[rng() % j]);
        for (unsigned j = 0; j < count; ++j) {
            const unsigned id = order[j];
            VInstr vi;
            vi.dst.index = layer * count + id;
            vi.dst.output = layer == 3;
            vi.dst.fp16 = (id & 1) != 0;
            vi.dst.writemask = layer == 2 ? (rng() % 2 ? 3 : 15) : 1;
            if (layer == 0) {
                vi.op = VOp::Mul;
                vi.srcs[0] = vi.srcs[1] = inputSrc(id);
            } else {
                vi.srcs[0] = tempSrc(vi.dst.index - count);
                vi.srcs[0].fp16 = vi.dst.fp16;
                vi.srcs[0].neg = rng() % 2;
                vi.srcs[0].abs = rng() % 2;
            }
            code.push_back(vi);
        }
    }
}

int main()
{
    IRFunction entry("main");
    IRModule module;
    GeneralBuilder builder(GeneralProfile::Fragment, entry, module);
    auto& code = (builder.*member(ProgramTag{})).instrs;
    const auto fold = [&] { (builder.*member(FoldTag{}))(); };

    // The xy read blocks the first MOV. After folding the second MOV,
    // only x is read and the first MOV must be reconsidered.
    code.resize(3);
    code[0].dst.index = 1;
    code[0].dst.writemask = 1;
    code[0].srcs[0] = inputSrc(0);
    code[0].srcs[0].abs = true;
    code[1].dst.index = 2;
    code[1].dst.writemask = 3;
    code[1].srcs[0] = tempSrc(1);
    code[2].dst.output = true;
    code[2].dst.writemask = 1;
    code[2].srcs[0] = tempSrc(2);
    fold();
    if (code.size() != 1 || !code[0].dst.output ||
        code[0].srcs[0].kind != VSrcKind::Input || !code[0].srcs[0].abs) {
        std::cerr << "earlier MOV was not folded after its xy reader disappeared\n";
        return 1;
    }

    std::mt19937 rng(0x50f01d);
    constexpr unsigned programs = 25000;
    unsigned removed = 0;
    backwards = 0;
    for (unsigned p = 0; p < programs; ++p) {
        const unsigned regs = 3 + rng() % 6;
        const unsigned length = 4 + rng() % 13;
        code.assign(length, VInstr{});
        for (unsigned j = 0; j < length; ++j) {
            auto& vi = code[j];
            vi.dst.index = rng() % regs;
            vi.dst.output = j + 1 == length;
            vi.dst.fp16 = rng() % 2;
            if (rng() % 3 == 0) vi.dst.writemask = 1 + rng() % 15;
            auto& s = vi.srcs[0];
            s = tempSrc(j && rng() % 2 ? code[j - 1].dst.index : rng() % regs);
            s.fp16 = rng() % 2;
            s.neg = rng() % 2;
            s.abs = rng() % 2;
            if (rng() % 4 == 0)
                for (auto& lane : s.swizzle) lane = rng() % 4;
            switch (rng() % 10) {
            case 0: case 1: s.kind = VSrcKind::Input; break;
            case 2: s.kind = VSrcKind::Literal; break;
            case 3: vi.op = VOp::Mul; vi.srcs[1] = tempSrc(rng() % regs); break;
            case 4: vi.op = VOp::Tex; break;
            }
            switch (rng() % 32) {
            case 0: vi.op = VOp::Kil; break;
            case 1: s.relative = true; break;
            case 2: vi.dst.outputPin = true; break;
            case 3: vi.ccUpdate = true; break;
            case 4: vi.predicate = 1; break;
            }
        }
        if (p % 5 == 0) chains(code, rng);
        const auto before = code.size();
        previous = 0;
        fold();
        removed += before - code.size();
    }
    std::cout << programs << " programs, " << removed << " folds, "
              << backwards << " backward steps\n";
    return backwards < 100;
}
