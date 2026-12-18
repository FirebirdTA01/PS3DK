#ifndef RSX_CG_COMPILER_NV40_FP_REASSIGN_H
#define RSX_CG_COMPILER_NV40_FP_REASSIGN_H

#include "nv40_emit.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace nv40::detail
{

struct FpReassigned
{
    std::vector<uint32_t> words;   // on-disk halfword order, as the input
    int registerCount = 0;
};

// The last step of the fragment back end: gives the values of a finished
// program new registers, and single-lane values also another lane, so that a
// scalar can use the free lane of a register that holds a vector.  It changes
// no opcode, no constant, no order and no instruction count.  Empty when the
// program holds something this step does not know, or when the register count
// would not be lower than `attrs.registerCount`.
std::optional<FpReassigned> reassignFragmentRegisters(const std::vector<uint32_t>& diskWords,
                                                      const FpAttributes& attrs);

struct FpWithoutCopies
{
    std::vector<uint32_t> words;   // on-disk halfword order, as the input
    int registerCount = 0;         // never above the count of the input
    int removed = 0;               // instructions taken out
    // Byte offset of every inline constant that stays: before, now.
    std::vector<std::pair<uint32_t, uint32_t>> constantAt;
};

// What the step below does: 1 copies, 2 equal operations, 4 fixed values,
// 8 results, 16 one minus, 32 (with 8) division.
constexpr int kFpCopySteps = 7, kFpAllSteps = 63;

// Takes copies between registers out of a finished program.  Empty when there
// is none to take out, or when the program holds something this step does not
// know.  It adds no instruction and needs no further register.  With
// `keepUnreadFetches` a texture read stays although nothing reads its result.
std::optional<FpWithoutCopies> removeFragmentCopies(const std::vector<uint32_t>& diskWords,
                                                    const FpAttributes& attrs, bool keepUnreadFetches,
                                                    int steps = kFpAllSteps);

// Takes out the loads of 0 into register parts that nothing else in the
// program writes: such a part reads as 0 on the hardware.  Only for programs
// without a branch or a loop; the register count stays.  Empty when there is
// no such load.
std::optional<FpWithoutCopies> removeFragmentZeroLoads(const std::vector<uint32_t>& diskWords,
                                                       const FpAttributes& attrs);

// The texture reads in a finished program, each counted where it stands.
int fragmentTextureReads(const std::vector<uint32_t>& diskWords);

// How many instructions read more than one full register.
int fragmentReadsOfSeveralRegisters(const std::vector<uint32_t>& diskWords);

// Nothing reads what the program leaves in a lane of an output register:
// every lane of an output that is written ends with a value of the shader, not
// with a temporary that used the lane.  A temporary is read after it is
// written, so a last write that something reads later is one (or an output the
// shader reads back; the answer is no for both).  Also no for a program with a
// branch.  A read or write through the other view of an output register
// (H(2n), H(2n+1) for R(n)) counts for the lanes whose bits it shares.
bool fragmentOutputsSettled(const std::vector<uint32_t>& diskWords, const FpAttributes& attrs);

}  // namespace nv40::detail

#endif
