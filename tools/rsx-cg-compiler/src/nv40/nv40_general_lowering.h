#ifndef RSX_CG_COMPILER_NV40_GENERAL_LOWERING_H
#define RSX_CG_COMPILER_NV40_GENERAL_LOWERING_H

#include "compile_options.h"
#include "nv40_emit.h"

class IRFunction;
class IRModule;

namespace nv40::detail
{

// The same program with real IF blocks where CompileOptions::ifBlocks asks for
// them; not ok when no block is formed.  `formed` gets their number.
UcodeOutput lowerFragmentProgramWithBlocks(const IRModule& module, const IRFunction& entry,
                                           const rsx_cg::CompileOptions& opts, FpAttributes* attrsOut, int* formed);

UcodeOutput lowerFragmentProgramGeneral(const IRModule& module,
                                        const IRFunction& entry,
                                        const rsx_cg::CompileOptions& opts,
                                        FpAttributes* attrsOut);

// The joined form of `out`, a program lowerFragmentProgramGeneral built from
// the same module, entry and options with the attributes `attrs`
// (UcodeOutput::joinPending to UcodeOutput::joined).
void joinFragmentProgramLanes(const IRModule& module, const IRFunction& entry,
                              const rsx_cg::CompileOptions& opts, UcodeOutput& out,
                              const FpAttributes& attrs);

UcodeOutput lowerVertexProgramGeneral(const IRModule& module,
                                      const IRFunction& entry,
                                      const rsx_cg::CompileOptions& opts,
                                      VpAttributes* attrsOut);

}  // namespace nv40::detail

#endif  /* RSX_CG_COMPILER_NV40_GENERAL_LOWERING_H */
