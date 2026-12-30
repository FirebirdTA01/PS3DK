// The step that takes copies out of a finished fragment program may move other
// values to free registers.  Register indices, also of half registers, stay
// below 48.  Here R1 to R<last> are in use for the whole program, H0 is in the
// way of a copy into R0, and what is left for it are the half registers of
// R<last + 1>: H46 for R23, but H48 for R24.
#include "nv40/nv40_fp_reassign.h"
#include "nv40/nvfx_shader.h"

#include <algorithm>
#include <cstdio>

using namespace nv40::detail;

namespace
{
constexpr uint32_t kLanes = 0xE4u << NVFX_FP_REG_SWZ_X_SHIFT;

uint32_t input() { return (NVFX_FP_REG_TYPE_INPUT << NVFX_FP_REG_TYPE_SHIFT) | kLanes; }
uint32_t temp(int reg, bool half = false)
{
    return (NVFX_FP_REG_TYPE_TEMP << NVFX_FP_REG_TYPE_SHIFT) | (static_cast<uint32_t>(reg) << NVFX_FP_REG_SRC_SHIFT) |
           (half ? static_cast<uint32_t>(NVFX_FP_REG_SRC_HALF) : 0u) | kLanes;
}
uint32_t swapped(uint32_t w) { return (w << 16) | (w >> 16); }

struct Program
{
    std::vector<uint32_t> words;
    void add(uint32_t op, int reg, uint32_t a, uint32_t b, bool half = false)
    {
        const uint32_t always = (7u << NVFX_FP_OP_COND_SHIFT) | (0xE4u << NVFX_FP_OP_COND_SWZ_X_SHIFT);
        words.push_back((op << NVFX_FP_OP_OPCODE_SHIFT) | (static_cast<uint32_t>(reg) << NVFX_FP_OP_OUT_REG_SHIFT) |
                        (half ? static_cast<uint32_t>(NVFX_FP_OP_OUT_REG_HALF) | (1u << NVFX_FP_OP_PRECISION_SHIFT) : 0u) |
                        (0xFu << NVFX_FP_OP_OUTMASK_SHIFT) |
                        (static_cast<uint32_t>(NVFX_FP_OP_INPUT_SRC_TC0) << NVFX_FP_OP_INPUT_SRC_SHIFT));
        words.push_back(a | always);
        words.push_back(b);
        words.push_back(input());
    }
};

bool check(int last, bool goes)
{
    const int value = last + 1;
    Program p;
    for (int r = 1; r <= last; ++r) p.add(NVFX_FP_OP_OPCODE_MOV, r, input(), input());
    p.add(NVFX_FP_OP_OPCODE_MOV, 0, input(), input(), true);
    p.add(NVFX_FP_OP_OPCODE_MUL, value, input(), input());
    p.add(NVFX_FP_OP_OPCODE_ADD, 1, temp(1), temp(0, true));
    p.add(NVFX_FP_OP_OPCODE_ADD, 1, temp(1), temp(value));
    p.add(NVFX_FP_OP_OPCODE_MOV, 0, temp(value), input());
    p.add(NVFX_FP_OP_OPCODE_ADD, 2, temp(2), temp(1));
    for (int r = 3; r <= last; ++r) p.add(NVFX_FP_OP_OPCODE_ADD, 2, temp(2), temp(r));
    p.words[p.words.size() - 4] |= NVFX_FP_OP_PROGRAM_END;
    for (uint32_t& w : p.words) w = swapped(w);

    nv40::FpAttributes attrs;
    attrs.registerCount = static_cast<uint8_t>(value + 1);
    attrs.instructionCount = static_cast<uint32_t>(p.words.size() / 4);
    attrs.outputRegisters = {{0, false, 0xF}, {2, false, 0xF}};
    const auto r = removeFragmentCopies(p.words, attrs, false, kFpPlainCopies);
    bool ok = r.has_value() == goes;
    int highest = 0;
    const std::vector<uint32_t>& words = r ? r->words : p.words;
    for (size_t k = 0; k < words.size(); k += 4) {
        const uint32_t w = swapped(words[k]);
        if (w & NVFX_FP_OP_OUT_REG_HALF)
            highest = std::max(highest, static_cast<int>((w >> NVFX_FP_OP_OUT_REG_SHIFT) & 0x3F));
    }
    ok = ok && highest < 48 && (!goes || highest > 0);
    std::printf("%s: R1 to R%d in use: %d copies taken out, highest half register H%d\n", ok ? "PASS" : "FAIL", last,
                r ? r->removed : 0, highest);
    return ok;
}
}   // namespace

int main()
{
    bool ok = true;
    ok &= check(21, true);
    ok &= check(22, true);
    ok &= check(23, false);
    ok &= check(24, false);
    ok &= check(30, false);
    return ok ? 0 : 1;
}
