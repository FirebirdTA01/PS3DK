// The fragment copy step (removeFragmentCopies) on loops made by hand: the
// join round, the sink and the forward of a copy, the division and the blend.  Inside a loop the same writes can reach two places
// that still see different values: a write under a condition between them
// reaches the earlier place through the next pass.  And the instruction
// behind a loop runs once, its partner inside the loop in every pass.
// Every case that stays has a neighbour without the write between, which is
// changed: so the case is one the step would take.
#include "nv40_fp_reassign.h"
#include "nvfx_shader.h"

#include <iostream>
#include <string>
#include <vector>

using namespace nv40;
using namespace nv40::detail;

namespace
{
enum { MOV = 0x01, MUL = 0x02, ADD = 0x03, RCP = 0x1A };
const int X = 1, Y = 2, Z = 4, W = 8, A = 4, B = 5;   // lanes; the inputs a (TEX0) and b (TEX1)

// "x" is xxxx, "xyzw" each lane, a shorter name repeats its last lane.
uint32_t lanes(const std::string& s)
{
    uint32_t v = 0;
    for (size_t l = 0; l < 4; ++l) {
        const char c = l < s.size() ? s[l] : s.back();
        v |= static_cast<uint32_t>(c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : 3) << (2 * l);
    }
    return v << NVFX_FP_REG_SWZ_X_SHIFT;
}
uint32_t r(int reg, const char* s) { return NVFX_FP_REG_TYPE_TEMP | (static_cast<uint32_t>(reg) << NVFX_FP_REG_SRC_SHIFT) | lanes(s); }
uint32_t in(const char* s) { return NVFX_FP_REG_TYPE_INPUT | lanes(s); }
uint32_t one() { return NVFX_FP_REG_TYPE_CONST | lanes("x"); }   // the constant 1; its four words follow the instruction

struct Program
{
    std::vector<uint32_t> words;     // as the hardware reads them
    size_t last = 0;                 // where the last instruction starts
    // One instruction; `input` is the input its sources of type input read;
    // `test` is the condition it is written under.
    void add(int op, int reg, int mask, int input, uint32_t s0, uint32_t s1 = r(0, "xyzw"), int test = NVFX_FP_OP_COND_TR)
    {
        last = words.size();
        words.push_back((static_cast<uint32_t>(op) << NVFX_FP_OP_OPCODE_SHIFT) | (static_cast<uint32_t>(reg) << NVFX_FP_OP_OUT_REG_SHIFT) |
                        (static_cast<uint32_t>(mask) << NVFX_FP_OP_OUTMASK_SHIFT) |
                        (static_cast<uint32_t>(input) << NVFX_FP_OP_INPUT_SRC_SHIFT));
        words.push_back(s0 | (static_cast<uint32_t>(test) << NVFX_FP_OP_COND_SHIFT) | (0xE4u << NVFX_FP_OP_COND_SWZ_X_SHIFT));
        words.push_back(s1);
        words.push_back(r(0, "xyzw"));
        if (s0 == one() || s1 == one() || s1 == (one() | NVFX_FP_REG_NEGATE))
            for (int l = 0; l < 4; ++l) words.push_back(0x3F800000u);
    }
    // LOOP over the instructions that follow, up to word number `end * 4`.
    void loop(int end)
    {
        last = words.size();
        words.push_back((0x03u << NVFX_FP_OP_OPCODE_SHIFT) | static_cast<uint32_t>(NV40_FP_OP_OUT_NONE));
        words.push_back((static_cast<uint32_t>(NVFX_FP_OP_COND_TR) << NVFX_FP_OP_COND_SHIFT) | (0xE4u << NVFX_FP_OP_COND_SWZ_X_SHIFT));
        words.push_back((1u << 31) | (2u << NV40_FP_OP_LOOP_COUNT_SHIFT));
        words.push_back(static_cast<uint32_t>(end) * 4);
    }
};
uint32_t swapHalves(uint32_t w) { return (w >> 16) | (w << 16); }

int failures = 0, programs = 0;
// The join round alone; true when it gives a program back, that is when it
// changed something.
bool changes(Program p, int steps, bool move)
{
    p.words[p.last] |= NVFX_FP_OP_PROGRAM_END;
    std::vector<uint32_t> disk;
    for (uint32_t w : p.words) disk.push_back(swapHalves(w));
    FpAttributes attrs;
    attrs.registerCount = 4;
    attrs.outputRegisters.push_back({0, false, 0xF});
    return removeFragmentCopies(disk, attrs, false, steps, move).has_value();
}
// `steps`: 1 the copies, 2 the joins, 8 with 32 the division, 16 the blend.
void expect(const char* name, const Program& p, bool taken, int steps = 2, bool move = false)
{
    const bool ok = changes(p, steps, move) == taken;
    std::cout << (ok ? "ok   " : "FAIL ") << name << (taken ? ": changed" : ": stays") << (ok ? "" : taken ? " (it stayed)" : " (it was changed)") << '\n';
    failures += !ok;
    ++programs;
}
// The two products of the cases; `between` goes between them.  `exchanged`:
// the first has its factors the other way round, so the pair joins only
// after an exchange of operands.
Program inLoop(bool between, int test, bool exchanged = false)
{
    Program p;
    p.add(MOV, 3, X, B, in("w"));                       // 0  R3.x = b.w
    p.add(MOV, 0, X | Y | Z | W, B, in("w"));           // 1  R0 = b.w
    p.loop(between ? 7 : 6);                            // 2
    if (exchanged) p.add(MUL, 2, X, A, r(3, "x"), in("x"));          // 3  R2.x = R3.x * a.x
    else p.add(MUL, 2, X, A, in("x"), r(3, "x"));       // 3  R2.x = a.x * R3.x
    if (between) p.add(MOV, 3, X, B, in("x"), r(0, "xyzw"), test);   // 4  R3.x = b.x, under the test or always
    p.add(MUL, 2, Y, A, in("y"), r(3, "x"));            //    R2.y = a.y * R3.x
    p.add(ADD, 0, X | Y | Z | W, 0, r(0, "xyzw"), r(2, "xyxy"));     //    R0 += R2.xyxy, the last of the loop
    p.add(ADD, 0, X | Y | Z | W, 0, r(0, "xyzw"), r(0, "xyzw"));     //    behind the loop
    return p;
}
// Two products into the same lane R2.x, each with a reader of its own: the
// pair joins only when the later one moves to a free lane.
Program sameLane(bool between)
{
    Program p;
    p.add(MOV, 3, X, B, in("w"));                       // 0  R3.x = b.w
    p.add(MOV, 0, X | Y | Z | W, B, in("w"));           // 1  R0 = b.w
    p.loop(between ? 8 : 7);                            // 2
    p.add(MUL, 2, X, A, in("x"), r(3, "x"));            // 3  R2.x = a.x * R3.x
    p.add(ADD, 0, X, 0, r(0, "x"), r(2, "x"));          // 4  R0.x += R2.x
    if (between) p.add(MOV, 3, X, B, in("x"), r(0, "xyzw"), NVFX_FP_OP_COND_NE);   // 5  R3.x = b.x under a test
    p.add(MUL, 2, X, A, in("y"), r(3, "x"));            //    R2.x = a.y * R3.x
    p.add(ADD, 0, Y, 0, r(0, "y"), r(2, "x"));          //    R0.y += R2.x, the last of the loop
    p.add(ADD, 0, X | Y | Z | W, 0, r(0, "xyzw"), r(0, "xyzw"));   //    behind the loop
    return p;
}
// One instruction `first`, R3.x written under a test behind it when `between`,
// and one instruction `second`, all in a loop; R0 is the colour.
// which: 'f' a copy of the colour's lane and its reader (the forward),
//        's' a product and its copy under a test (the sink),
//        'd' a reciprocal and the product with it (the division),
//        'b' one minus a value and the product with it (the blend).
Program around(char which, bool between)
{
    Program p;
    if (which != 'f') p.add(MOV, 3, X, B, in("w"));                 // 0  R3.x = b.w (the forward reads R0 instead)
    p.add(MOV, 1, X, B, in("w"));                                   // 1  R1.x = b.w
    p.add(MOV, 0, X | Y | Z | W, B, in("w"));                       // 2  R0 = b.w
    p.loop((between ? 7 : 6) + (which == 'b' ? 1 : 0) - (which == 'f' ? 1 : 0));   // 3
    const int written = which == 'f' ? 0 : 3;                       // the forward reads the colour's own lane
    if (which == 'f') p.add(MOV, 2, X, 0, r(0, "x"));               // 4  R2.x = R0.x
    if (which == 's') p.add(MUL, 2, X, A, in("x"), r(3, "x"));      // 4  R2.x = a.x * R3.x
    if (which == 'd') p.add(RCP, 2, X, 0, r(3, "x"));               // 4  R2.x = 1 / R3.x
    if (which == 'b') p.add(ADD, 2, X, 0, one(), r(3, "x") | NVFX_FP_REG_NEGATE);   // 4  R2.x = 1 - R3.x
    if (between) p.add(MOV, written, X, B, in("x"), r(0, "xyzw"), NVFX_FP_OP_COND_NE);   // 5  under a test
    if (which == 'f') p.add(ADD, 1, X, 0, r(1, "x"), r(2, "x"));    //    R1.x += R2.x
    if (which == 's') p.add(MOV, 1, X, 0, r(2, "x"), r(0, "xyzw"), NVFX_FP_OP_COND_NE);   //    R1.x = R2.x under a test
    if (which == 'd' || which == 'b') p.add(MUL, 1, X, A, in("x"), r(2, "x"));            //    R1.x = a.x * R2.x
    p.add(ADD, 0, X | Y | Z | W, 0, r(0, "xyzw"), r(1, "x"));       //    behind the loop
    return p;
}
}  // namespace

int main()
{
    // 1: nothing between the two products of one pass: they join.
    expect("1 two products in one pass of a loop, nothing between them", inLoop(false, 0), true);
    // 2: R3.x is written under a test between them.  The same two writes reach
    // both products (the first one through the next pass), but in one pass
    // the first reads the old value and the second may read the new one.
    expect("2 a write under a test to their source between them", inLoop(true, NVFX_FP_OP_COND_NE), false);
    // 2b: the same write without a test: other writes reach the second.
    expect("2b a write to their source between them", inLoop(true, NVFX_FP_OP_COND_TR), false);
    // 3: the first is the last instruction of a loop, the second stands behind
    // it and runs once.  Joined into the loop, R2.y would be written in every
    // pass, and the ADD at the top reads R2.y in the second pass.
    {
        Program p;
        p.add(MOV, 0, X, B, in("x"));                    // 0
        p.add(MOV, 3, X, B, in("y"));                    // 1
        p.add(MOV, 2, Y, B, in("z"));                    // 2
        p.loop(6);                                       // 3
        p.add(ADD, 0, X, 0, r(0, "x"), r(2, "y"));       // 4
        p.add(MUL, 2, X, A, in("x"), r(3, "x"));         // 5  the last of the loop
        p.add(MUL, 2, Y, A, in("y"), r(3, "x"));         // 6  behind the loop
        p.add(ADD, 0, X | Y | Z | W, 0, r(0, "x"), r(2, "xyxy"));   // 7
        expect("3 the second stands behind the end of the loop", p, false);
    }
    // 8 and 9: the same two faults behind an exchange of operands and behind
    // a move to a free lane.
    expect("8 exchange: two products with the factors the other way round", inLoop(false, 0, true), true);
    expect("8b exchange: a write under a test to their source between them", inLoop(true, NVFX_FP_OP_COND_NE, true), false);
    {
        Program p;
        p.add(MOV, 0, X, B, in("x"));
        p.add(MOV, 3, X, B, in("y"));
        p.add(MOV, 2, Y, B, in("z"));
        p.loop(6);
        p.add(ADD, 0, X, 0, r(0, "x"), r(2, "y"));
        p.add(MUL, 2, X, A, r(3, "x"), in("x"));         // the last of the loop, factors the other way round
        p.add(MUL, 2, Y, A, in("y"), r(3, "x"));         // behind the loop
        p.add(ADD, 0, X | Y | Z | W, 0, r(0, "x"), r(2, "xyxy"));
        expect("8c exchange: the second stands behind the end of the loop", p, false);
    }
    expect("9 move: two products into one lane, each with its reader", sameLane(false), true, 2, true);
    expect("9b move: a write under a test to their source between them", sameLane(true), false, 2, true);
    // 4 to 7: the other places that ask whether a cell holds the same value at
    // two instructions.  The reader would read the cell behind the write.
    expect("4 forward: a copy and its reader", around('f', false), true, 1);
    expect("4b forward: the copied lane is written under a test between them", around('f', true), false, 1);
    expect("5 sink: a product and its copy under a test", around('s', false), true, 1);
    expect("5b sink: the factor is written under a test between them", around('s', true), false, 1);
    expect("6 division: a reciprocal and the product with it", around('d', false), true, 8 | 32);
    expect("6b division: the divisor is written under a test between them", around('d', true), false, 8 | 32);
    expect("7 blend: one minus a value and the product with it", around('b', false), true, 16);
    expect("7b blend: the value is written under a test between them", around('b', true), false, 16);
    std::cout << "fp-loop-join-unit: " << programs << " programs, " << failures << " failures\n";
    return failures ? 1 : 0;
}
