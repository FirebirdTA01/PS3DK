// The join round of removeFragmentCopies on programs made by hand: a later
// write to the lane of an earlier one takes a free lane of the same register
// and joins it.  Which register and lane a value gets is the allocator's
// choice, so no source program can ask for the cases below.
//
//     MOV R2.x, b.x;  MUL R2.y, a.x, R2.x;  MOV R2.x, b.y;  MUL R2.z, a.y, R2.x
//
// is the pair as the compiler writes it for a.x*b.x and a.y*b.y.
#include "nv40_fp_reassign.h"
#include "nvfx_shader.h"

#include <array>
#include <iostream>
#include <string>
#include <vector>

using namespace nv40;
using namespace nv40::detail;

namespace
{
enum { MOV = 0x01, MUL = 0x02, ADD = 0x03, MIN = 0x08 };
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
uint32_t h(int reg, const char* s) { return r(reg, s) | NVFX_FP_REG_SRC_HALF; }
uint32_t in(const char* s) { return NVFX_FP_REG_TYPE_INPUT | lanes(s); }
uint32_t k(const char* s) { return NVFX_FP_REG_TYPE_CONST | lanes(s); }      // lanes of the block behind the instruction

struct Program
{
    std::vector<uint32_t> words;     // as the hardware reads them
    // One instruction; `input` is the input its sources of type input read.
    void add(int op, bool half, int reg, int mask, int input, uint32_t s0, uint32_t s1 = r(0, "xyzw"))
    {
        words.push_back((static_cast<uint32_t>(op) << NVFX_FP_OP_OPCODE_SHIFT) | (static_cast<uint32_t>(reg) << NVFX_FP_OP_OUT_REG_SHIFT) |
                        (half ? static_cast<uint32_t>(NVFX_FP_OP_OUT_REG_HALF) : 0u) |
                        (static_cast<uint32_t>(mask) << NVFX_FP_OP_OUTMASK_SHIFT) |
                        (static_cast<uint32_t>(input) << NVFX_FP_OP_INPUT_SRC_SHIFT));
        words.push_back(s0 | (static_cast<uint32_t>(NVFX_FP_OP_COND_TR) << NVFX_FP_OP_COND_SHIFT) | (0xE4u << NVFX_FP_OP_COND_SWZ_X_SHIFT));
        words.push_back(s1);
        words.push_back(r(0, "xyzw"));
    }
    // The four fixed values of the instruction before.
    void block(uint32_t x, uint32_t y, uint32_t z, uint32_t w)
    {
        for (uint32_t v : {x, y, z, w}) words.push_back(v);
    }
    // LOOP over the instructions up to the one that will be number `end`.
    void loop(int end)
    {
        words.push_back((0x03u << NVFX_FP_OP_OPCODE_SHIFT) | static_cast<uint32_t>(NV40_FP_OP_OUT_NONE));
        words.push_back((static_cast<uint32_t>(NVFX_FP_OP_COND_TR) << NVFX_FP_OP_COND_SHIFT) | (0xE4u << NVFX_FP_OP_COND_SWZ_X_SHIFT));
        words.push_back((1u << 31) | (2u << NV40_FP_OP_LOOP_COUNT_SHIFT));
        words.push_back(static_cast<uint32_t>(end) * 4);
    }
    void leave()    // BRK
    {
        words.push_back(static_cast<uint32_t>(NV40_FP_OP_OUT_NONE));
        words.push_back((static_cast<uint32_t>(NVFX_FP_OP_COND_TR) << NVFX_FP_OP_COND_SHIFT) | (0xE4u << NVFX_FP_OP_COND_SWZ_X_SHIFT));
        words.push_back(1u << 31);
        words.push_back(0);
    }
};
uint32_t swapHalves(uint32_t w) { return (w >> 16) | (w << 16); }

int failures = 0, questions = 0, moving = 0;
struct Result { bool changed = false; int removed = 0; std::vector<uint32_t> words; };
Result run(Program p, int move)
{
    p.words[p.words.size() - 4] |= NVFX_FP_OP_PROGRAM_END;
    std::vector<uint32_t> disk;
    for (uint32_t w : p.words) disk.push_back(swapHalves(w));
    FpAttributes attrs;
    attrs.registerCount = 4;
    attrs.outputRegisters.push_back({0, false, 0xF});
    Result out;
    bool made = false;
    if (const auto r = removeFragmentCopies(disk, attrs, false, 2, move != 0, &made)) {    // 2: the join round alone
        out.changed = true;
        out.removed = r->removed;
        for (uint32_t w : r->words) out.words.push_back(swapHalves(w));
    }
    // The question 'would a write move?' of the step without the moves: yes
    // exactly when the step with them moves one, and asking changes nothing.
    if (move != 0) {
        bool would = false;
        const auto asked = removeFragmentCopies(disk, attrs, false, 2, false, nullptr, &would);
        const auto plain = removeFragmentCopies(disk, attrs, false, 2, false);
        const bool same = asked.has_value() == plain.has_value() &&
                          (!asked || (asked->words == plain->words && asked->removed == plain->removed &&
                                      asked->registerCount == plain->registerCount && asked->constantAt == plain->constantAt));
        ++questions;
        moving += made;
        if (would != made || !same) {
            std::cout << "FAIL the question: a write " << (made ? "moves" : "does not move") << ", the answer is "
                      << (would ? "yes" : "no") << (same ? "" : ", and asking changed the program") << '\n';
            ++failures;
        }
    }
    return out;
}
void stays(const char* name, const Program& p)
{
    const Result with = run(p, 1);
    const bool ok = !with.changed;
    std::cout << (ok ? "ok   " : "FAIL ") << name << ": stays" << (ok ? "" : " (it was changed)") << '\n';
    failures += !ok;
}
int maskOf(uint32_t w) { return (w >> NVFX_FP_OP_OUTMASK_SHIFT) & 0xF; }
int laneOf(uint32_t src, int l) { return (src >> (NVFX_FP_REG_SWZ_X_SHIFT + 2 * l)) & 3; }

// The pair in register `reg`; the last instruction makes the colour of both results.
Program pair(int reg)
{
    Program p;
    p.add(MOV, false, reg, X, B, in("x"));
    p.add(MUL, false, reg, Y, A, in("x"), r(reg, "x"));
    p.add(MOV, false, reg, X, B, in("y"));
    p.add(MUL, false, reg, Z, A, in("y"), r(reg, "x"));
    p.add(MOV, false, 0, X | Y | Z | W, 0, r(reg, "yzzy"));
    return p;
}
}  // namespace

int main()
{
    // 1: lane z of R2 is free from the first copy to the reader of the second.
    {
        const Result off = run(pair(2), 0), on = run(pair(2), 1);
        bool ok = !off.changed && on.changed && on.removed == 2 && on.words.size() == 12;
        if (ok) {
            const uint32_t* mov = &on.words[0];
            const uint32_t* mul = &on.words[4];
            const uint32_t* last = &on.words[8];
            ok = maskOf(mov[0]) == (X | Z) && laneOf(mov[1], 0) == 0 && laneOf(mov[1], 2) == 1 &&      // MOV R2.xz, b.x?y?
                 maskOf(mul[0]) == (Y | Z) && laneOf(mul[1], 1) == 0 && laneOf(mul[1], 2) == 1 &&      // MUL R2.yz, a.?xy?,
                 laneOf(mul[2], 1) == 0 && laneOf(mul[2], 2) == 2 &&                                   //            R2.?xz?
                 last[1] == pair(2).words[17];                                                         // the reader of both, unchanged
        }
        std::cout << (ok ? "ok   " : "FAIL ") << "1 a lane is free over the whole life of the second copy: joins, and not without the move\n";
        failures += !ok;
    }
    // 2: every other lane is written inside that life, by writes nobody reads.
    {
        Program p;
        p.add(MOV, false, 2, X, B, in("x"));
        p.add(MUL, false, 3, Y, A, in("x"), r(2, "x"));
        p.add(MOV, false, 2, X, B, in("y"));
        p.add(MUL, false, 2, Y, A, in("w"), in("w"));
        p.add(ADD, false, 2, Z, A, in("w"), in("w"));
        p.add(MIN, false, 2, W, A, in("w"), in("w"));
        p.add(MUL, false, 3, X, A, in("y"), r(2, "x"));
        p.add(ADD, false, 0, X | Y | Z | W, 0, r(3, "y"), r(3, "x"));
        stays("2 every other lane is written inside that life", p);
    }
    // 2b: every other lane holds a value that is read later.
    {
        Program p;
        p.add(MOV, false, 2, Z | W, A, in("xyzw"));
        p.add(MOV, false, 2, X, B, in("x"));
        p.add(MUL, false, 2, Y, A, in("x"), r(2, "x"));
        p.add(MOV, false, 2, X, B, in("y"));
        p.add(MUL, false, 3, X, A, in("y"), r(2, "x"));
        p.add(ADD, false, 0, X | Y | Z | W, 0, r(2, "yzwy"), r(3, "x"));
        stays("2b every other lane holds another value", p);
    }
    // 3: the second copy is read again at the top of the next pass of a loop.
    {
        Program p;
        p.add(MOV, false, 2, X, B, in("z"));
        p.loop(7);
        p.add(ADD, false, 3, Y, A, in("z"), r(2, "x"));
        p.add(MOV, false, 2, X, B, in("x"));
        p.add(MUL, false, 2, Y, A, in("x"), r(2, "x"));
        p.add(MOV, false, 2, X, B, in("y"));
        p.add(MUL, false, 3, X, A, in("y"), r(2, "x"));
        p.add(ADD, false, 0, X | Y | Z | W, 0, r(2, "y"), r(3, "xyxy"));
        stays("3 the second copy is read again through a loop, beside another write", p);
    }
    // 3b: its reader stands behind a loop that a BRK can leave.
    {
        Program p;
        p.loop(5);
        p.add(MOV, false, 2, X, B, in("x"));
        p.add(MUL, false, 2, Y, A, in("x"), r(2, "x"));
        p.add(MOV, false, 2, X, B, in("y"));
        p.leave();
        p.add(MUL, false, 3, X, A, in("y"), r(2, "x"));
        p.add(ADD, false, 0, X | Y | Z | W, 0, r(2, "y"), r(3, "x"));
        stays("3b the reader stands behind the end of a loop with a BRK", p);
    }
    // 4: the free lanes z and w of R2 are the storage of H5, which holds a value.
    // A write there would spoil it; the analysis of the next round sees that
    // and gives the program back unchanged.  So a second pair, in R1, shows
    // which of the two happened: it joins, and the pair in R2 is as it was.
    {
        Program p;
        p.add(MOV, true, 5, X | Z, A, in("xyzw"));
        p.add(MOV, false, 2, X, B, in("x"));
        p.add(MUL, false, 2, Y, A, in("x"), r(2, "x"));
        p.add(MOV, false, 2, X, B, in("y"));
        p.add(MUL, false, 3, X, A, in("y"), r(2, "x"));
        p.add(ADD, false, 3, Y, 0, r(2, "y"), h(5, "x"));
        p.add(MOV, false, 1, X, B, in("z"));
        p.add(MUL, false, 1, Y, A, in("z"), r(1, "x"));
        p.add(MOV, false, 1, X, B, in("w"));
        p.add(MUL, false, 1, Z, A, in("w"), r(1, "x"));
        p.add(ADD, false, 3, Z, 0, r(1, "y"), r(1, "z"));
        p.add(ADD, false, 0, X | Y | Z | W, 0, r(3, "xyzz"), h(5, "z"));
        const Result off = run(p, 0), on = run(p, 1);
        bool ok = !off.changed && on.changed && on.removed == 2 && on.words.size() == p.words.size() - 8;
        for (size_t w = 0; ok && w < 24; ++w) ok = on.words[w] == p.words[w];
        std::cout << (ok ? "ok   " : "FAIL ") << "4 the other lanes are the storage of a half register that holds a value: stays, the pair in R1 joins\n";
        failures += !ok;
    }
    // 5: the same pair in the register of the colour.
    stays("5 the register holds an output", pair(0));
    // 6: a pair in R1 that joins without any move, and the pair of 1 in R2.
    // Without the moves the first joins and the second is only asked about:
    // the answer is yes, and the program is the one of the step that was not
    // asked (run compares them).
    {
        Program p;
        p.add(MUL, false, 1, X, A, in("x"), in("z"));
        p.add(MUL, false, 1, Y, A, in("y"), in("w"));
        p.add(MOV, false, 2, X, B, in("x"));
        p.add(MUL, false, 2, Y, A, in("x"), r(2, "x"));
        p.add(MOV, false, 2, X, B, in("y"));
        p.add(MUL, false, 2, Z, A, in("y"), r(2, "x"));
        p.add(ADD, false, 0, X | Y | Z | W, 0, r(2, "yzzy"), r(1, "xyxy"));
        const int before = moving;
        const Result off = run(p, 0), on = run(p, 1);
        const bool ok = off.changed && off.removed == 1 && on.changed && on.removed == 3 && moving == before + 1;
        std::cout << (ok ? "ok   " : "FAIL ") << "6 a pair that joins without a move beside one that needs it: 1 joins without the moves, 3 with them\n";
        failures += !ok;
    }
    // 7: lane z is free, and the write could move, but one block cannot hold
    // the fixed values of both: the earlier one has four, the later one two
    // others.  It stays, and the answer to the question is no; the question
    // must not be asked before this last test.  With two of the earlier
    // one's values in the later one the same program joins.
    {
        const auto fixed = [](uint32_t first, uint32_t second) {
            Program p;
            p.add(MUL, false, 2, X | Y, 0, k("xy"), k("zw"));
            p.block(0x3F800000u, 0x40000000u, 0x40400000u, 0x40800000u);      // 1 2 3 4
            p.add(ADD, false, 3, X | Y, A, in("xy"), r(2, "xy"));
            p.add(MUL, false, 2, X, 0, k("x"), k("y"));
            p.block(first, second, 0, 0);
            p.add(ADD, false, 3, Z, A, in("z"), r(2, "x"));
            p.add(MOV, false, 0, X | Y | Z | W, 0, r(3, "xyzz"));
            return p;
        };
        stays("7 one block cannot hold the fixed values of both", fixed(0x40A00000u, 0x40C00000u));     // 5 6
        const int before = moving;
        const Result off = run(fixed(0x40000000u, 0x40800000u), 0), on = run(fixed(0x40000000u, 0x40800000u), 1);    // 2 4
        const bool ok = !off.changed && on.changed && on.removed == 2 && moving == before + 1;
        std::cout << (ok ? "ok   " : "FAIL ") << "7b the same with values the block of the earlier one has: joins by the move, and the two readers after it"
                  << (ok ? "" : " (without the moves changed " + std::to_string(off.changed) + ", with them removed " +
                                    std::to_string(on.removed) + ", moves " + std::to_string(moving - before) + ")") << '\n';
        failures += !ok;
    }
    std::cout << "fp-join-move-unit: 10 programs, the question asked " << questions << " times, " << moving
              << " with a move, " << failures << " failures\n";
    return failures ? 1 : 0;
}
