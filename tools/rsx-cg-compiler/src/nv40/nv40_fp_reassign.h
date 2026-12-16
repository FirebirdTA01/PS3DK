#ifndef RSX_CG_COMPILER_NV40_FP_REASSIGN_H
#define RSX_CG_COMPILER_NV40_FP_REASSIGN_H

#include "nv40_emit.h"

#include <cstdint>
#include <optional>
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

}  // namespace nv40::detail

#endif
