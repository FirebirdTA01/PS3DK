// joinLaneOperations on lists of instructions made by hand.  The programs of
// fp_join_lanes_check.py cannot put a write between two partners, or make the
// later one read the earlier: the order pass has run before the step, and a
// pair like that has other registers in its operands anyway.  Each list here
// meets one condition of the step and nothing else, so the case fails when
// that condition is taken out.
#include "../src/nv40/nv40_general_lowering.cpp"

#include <iostream>

using namespace nv40::detail;

namespace
{
const int T = 1, P = 10, Q = 11, R = 12;   // T holds both operands; P and Q are the two results

VSrc in(int lane)
{
    VSrc s;
    s.kind = VSrcKind::Input;
    s.index = 4;
    s.swizzle = {uint8_t(lane), uint8_t(lane), uint8_t(lane), uint8_t(lane)};
    return s;
}
VSrc temp(int reg, int lane = 0)
{
    VSrc s = tempSrc(reg);
    s.swizzle = {uint8_t(lane), uint8_t(lane), uint8_t(lane), uint8_t(lane)};
    return s;
}
VInstr ins(VOp op, int dst, int mask, VSrc a, VSrc b = VSrc{})
{
    VInstr vi;
    vi.op = op;
    vi.dst.index = dst;
    vi.dst.writemask = mask;
    vi.srcs[0] = a;
    vi.srcs[1] = b;
    return vi;
}
VInstr first() { return ins(VOp::Mul, P, 1, in(0), temp(T, 0)); }    // MUL P.x, in.x, T.x
VInstr second() { return ins(VOp::Mul, Q, 1, in(1), temp(T, 1)); }   // MUL Q.x, in.y, T.y
VInstr reader() { return ins(VOp::Add, R, 1, temp(P), temp(Q)); }    // ADD R.x, P.x, Q.x

int failures = 0;
// Runs the step on `code`; joins says whether the two MULs must become one.
void run(const char* name, std::vector<VInstr> code, bool joins)
{
    const std::vector<VInstr> before = code;
    std::unordered_map<int, bool> half;
    int next = 100;
    const int joined = GeneralBuilder::joinLaneOperations(code, half, next, true, 48, nullptr);
    bool ok;
    if (joins) {
        size_t at = 0;
        while (at < code.size() && code[at].op != VOp::Mul) ++at;
        ok = joined == 1 && code.size() + 1 == before.size() && at < code.size() &&
             code[at].dst.index == 100 && code[at].dst.writemask == 0x3 &&
             code[at].srcs[0].swizzle[0] == 0 && code[at].srcs[0].swizzle[1] == 1 &&
             code[at].srcs[1].swizzle[0] == 0 && code[at].srcs[1].swizzle[1] == 1;
        const VInstr& last = code.back();    // the reader: P.x is lane x, Q.x is lane y of the new register
        ok = ok && last.srcs[0].index == 100 && last.srcs[0].swizzle[0] == 0 &&
             last.srcs[1].index == 100 && last.srcs[1].swizzle[0] == 1;
    } else {
        ok = joined == 0 && code.size() == before.size() && next == 100;
        for (size_t i = 0; ok && i < code.size(); ++i) {
            ok = code[i].op == before[i].op && code[i].dst.index == before[i].dst.index &&
                 code[i].dst.writemask == before[i].dst.writemask;
            for (size_t n = 0; ok && n < 3; ++n)
                ok = code[i].srcs[n].index == before[i].srcs[n].index &&
                     code[i].srcs[n].swizzle == before[i].srcs[n].swizzle;
        }
    }
    std::cout << (ok ? "ok   " : "FAIL ") << name << (joins ? ": joins" : ": stays apart") << '\n';
    failures += !ok;
}
}  // namespace

int main()
{
    VInstr border;
    border.op = VOp::IfBegin;
    border.dst.none = true;
    VInstr predicated = second();
    predicated.predicate = 1;
    VInstr setsCc = second();
    setsCc.ccUpdate = true;
    // In a program the saturate and the cast to half are still copies of their
    // own behind a plain MUL when the step runs, so no program reaches these two.
    VInstr saturated = second();
    saturated.sat = true;
    VInstr halfTarget = second();
    halfTarget.dst.fp16 = true;
    VInstr ccBetween = ins(VOp::Mov, R + 1, 1, in(2));
    ccBetween.ccUpdate = true;
    // The earlier one reads its own target, as MAX H0.z, H0.z, H1.z does; the
    // later one reads that target in the same operand.
    VInstr selfFirst = ins(VOp::Mul, P, 1, in(0), temp(P, 0));
    VInstr readsFirst = ins(VOp::Mul, Q, 1, in(1), temp(P, 0));

    run("1 nothing between", {first(), second(), reader()}, true);
    run("1b an instruction between that touches neither", {first(), ins(VOp::Mov, R + 1, 1, in(2)), second(), reader()}, true);
    run("2 a write between to a source of the later one", {first(), ins(VOp::Mov, T, 2, in(2)), second(), reader()}, false);
    run("3 the later one reads the result of the earlier", {selfFirst, readsFirst, reader()}, false);
    run("4 an instruction between reads the target of the later one",
        {first(), ins(VOp::Add, R + 1, 1, temp(Q), in(2)), second(), reader()}, false);
    run("5 a write between to the target of the later one", {first(), ins(VOp::Mov, Q, 1, in(2)), second(), reader()}, false);
    run("5b a write between to the target of the earlier one", {first(), ins(VOp::Mov, P, 1, in(2)), second(), reader()}, false);
    run("6 a region border between", {first(), border, second(), reader()}, false);
    run("6b the later one is predicated", {first(), predicated, reader()}, false);
    run("6c the later one sets the condition code", {first(), setsCc, reader()}, false);
    // Neither partner reads or writes the condition code, so one that is set
    // between them does not hold the later one back.
    run("6d another instruction sets the condition code between", {first(), ccBetween, second(), reader()}, true);
    run("7 the later one is saturated", {first(), saturated, reader()}, false);
    run("8 the later one has a half target", {first(), halfTarget, reader()}, false);
    std::cout << "fp-join-lanes-unit: 13 lists, " << failures << " failures\n";
    return failures ? 1 : 0;
}
