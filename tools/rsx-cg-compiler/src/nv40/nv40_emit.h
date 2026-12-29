#ifndef RSX_CG_COMPILER_NV40_EMIT_H
#define RSX_CG_COMPILER_NV40_EMIT_H

/*
 * Public entry points for the NV40 back-end.
 *
 * Each emit routine takes the hardware-agnostic IRModule produced by
 * the Cg front end and returns raw ucode words plus diagnostics.
 * The container format (.fpo/.vpo — CellCgbVertexProgramConfiguration
 * / CellCgbFragmentProgramConfiguration) is produced by a separate
 * cg_container_* layer once emit is stable.
 */

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "compile_options.h"
#include "vp_uniform_struct_layout.h"

class IRModule;

namespace nv40
{

struct UcodeOutput
{
    std::vector<uint32_t>    words;
    std::vector<std::string> diagnostics;
    bool                     ok = false;
    // A fragment program whose equal single-lane operations were joined
    // (lowerFragmentProgramGeneral) comes in both forms: this one without the
    // joins, and `joined`.  Whoever chooses between whole builds chooses by
    // the forms without joins, so the step cannot turn such a choice, and
    // takes the joined form of the build that won.
    std::shared_ptr<const struct FpJoinedProgram> joined;
    // The joined form is not built with the program: of several whole builds
    // of one source only the one that wins is ever taken in it.  A build in
    // which a pair exists carries what the trial needs instead, and
    // joinFragmentProgramLanes builds `joined` from it for the winner.
    std::shared_ptr<const struct FpJoinPending> joinPending;
    // A fragment program in which the copy step moved a write to a free lane
    // (joinRound in nv40_fp_reassign.cpp) comes in both forms: this one
    // without the moves, and `moved`, which is shorter and needs no more
    // registers.  Whoever chooses between whole builds chooses by the forms
    // without moves, so the moves cannot turn such a choice, and takes the
    // moved form of the build that won.
    std::shared_ptr<const struct FpMovedProgram> moved;
    // The moved form is not built with the program either: a build in which a
    // write would move carries what the end of the build with the moves needs,
    // and moveFragmentProgramLanes builds `moved` from it for the winner.
    std::shared_ptr<const struct FpMovePending> movePending;

    bool hasOutput() const { return ok && !words.empty(); }
};

// Records every FP-uniform inline-const slot so the container emitter
// can fill in CgBinaryEmbeddedConstant records + each param's
// `embeddedConst` offset field.  Each entry is one FP uniform (keyed
// by IR parameter index at the entry-point level), with the list of
// byte offsets WITHIN THE UCODE BLOB where the uniform's value is
// inlined as a 16-byte zero-initialised block.  The runtime patches
// those offsets when the uniform is assigned.
struct FpEmbeddedUniform
{
    unsigned              entryParamIndex = 0;  // index into entry->parameters
    std::vector<uint32_t> ucodeByteOffsets;     // offsets relative to start of ucode blob
};

// The time of a fragment program against its declared registers, by the part of
// the count above 17 alone, measured on the PS3 for 2 to 48 of them: 384
// registers hold floor(384 / count) groups of pixels, and the program takes its
// own cycles or 21.64 times those divided by the groups, whichever is more.
// What up to 17 registers cost is not settled.  In thousandths of the
// program's own cycles.
inline int fpRegisterTime(int registers)
{
    const int groups = 384 / (registers < 2 ? 2 : registers);
    const int time = 21640 / (groups < 1 ? 1 : groups);
    return time < 1000 ? 1000 : time;
}

// A register the program leaves a colour or the depth in.
struct FpOutputRegister
{
    int  reg = 0;                            // R index, or H index when half
    bool half = false;
    int  lanes = 0xF;
};

// Fields needed to populate the CgBinaryFragmentProgram subtype of a
// .fpo container.  Filled by the general FP lowering alongside ucode
// emission and surfaced via emitFragmentProgramEx.
struct FpAttributes
{
    uint32_t attributeInputMask  = 0;        // bits per FP varying read
    uint32_t partialTexType      = 0;        // 2 bits per texunit; 0 = full load
    uint16_t texCoordsInputMask  = 0;        // bit n = TEXCOORDn used
    uint16_t texCoords2D         = 0xFFFFu;  // bit n = TEXCOORDn is 2D (the established compiler default: all 1)
    uint16_t texCoordsCentroid   = 0;
    uint8_t  registerCount       = 2;        // the established compiler minimum
    uint8_t  outputFromH0        = 0;        // 1 iff R0 is fp16 (H0)
    uint8_t  depthReplace        = 0;        // 1 iff DEPTH output written
    uint8_t  pixelKillCount      = 0;        // number of KIL opcodes emitted
    // Instructions in the emitted program, inline constant blocks not
    // counted.  Not part of the container; -O4 compares two builds by it.
    uint32_t instructionCount    = 0;
    std::vector<FpOutputRegister> outputRegisters;   // not part of the container

    std::vector<FpEmbeddedUniform> embeddedUniforms;

    // Indices into the entry function's parameter list that are
    // actually consumed by the IR.  The container emitter writes
    // isReferenced=1 for these and 0 for parameters that exist in the
    // signature but have no IR uses (mirrors the established compiler).
    // `out` / `inout` parameters are always added to this set since
    // they correspond to a StoreOutput in any well-formed shader.
    std::set<unsigned> referencedParamIndices;
};

struct FpJoinedProgram
{
    UcodeOutput  ucode;
    FpAttributes attrs;
};

struct FpJoinPending
{
    bool   splitProducts = false;   // the build without joins took the split products,
    bool   shareInputs = false;     // with one copy of an input for all of them
    int    order = 0;               // its packing and order (bit 0 packed, bit 1 lowered order)
    double seconds = 0;             // what the lowering without joins took, for the report
};

struct FpMovedProgram
{
    UcodeOutput  ucode;
    FpAttributes attrs;
};

// The end of a build once more, with the moves.  It holds the programs the
// end started from and the settings the build read, and reads none itself.
// Null when the moved form is no shorter or needs more registers.
struct FpMovePending
{
    std::function<std::shared_ptr<const FpMovedProgram>()> build;
};

struct FpEmitResult
{
    UcodeOutput  ucode;
    FpAttributes attrs;
    int ifBlocks = 0;      // emitFragmentProgramWithBlocks: how many were formed
};

// One internal-constant pool slot.  the established compiler packs unique float
// literals (e.g. 0.0f and 1.0f from a `float4(scalar, scalar, 0, 1)`
// constructor) into a single c[N] register and references them via
// per-instruction swizzles — keeping ucode short and avoiding per-
// constant temp materialisation.  Surfaced so cg_container_vp can
// emit the matching `internal-constant-N` parameter table entries.
struct VpLiteralPoolSlot
{
    uint32_t constReg = 0;     // absolute c[] register index (256..467)
    uint32_t usedLanes = 0;    // count of meaningful lanes (1..4) — drives the param's CGtype
    float    values[4] = {0, 0, 0, 0};
};

// Fields needed to populate the CgBinaryVertexProgram subtype of a
// .vpo container.  Filled by the general VP lowering alongside ucode
// emission and surfaced via emitVertexProgramEx.
struct VpAttributes
{
    rsx_cg::VpUniformStructLayouts uniformStructLayouts;
    // General lowering implements both explicit C binding spellings, including
    // entry parameters/arrays. Legacy uses its older allocation contract. The
    // shared container must describe the contract used by the emitted ucode.
    bool resolvedExplicitBindings = false;
    uint32_t instructionSlot     = 0;        // load address; non-zero enables indexed reads
    uint32_t registerCount       = 1;        // R registers used; the established compiler minimum is 1
    uint32_t attributeInputMask  = 0;        // bit n iff v[n] is read
    uint32_t attributeOutputMask = 0;        // SET_VERTEX_ATTRIB_OUTPUT_MASK bits, front-face only
    uint32_t userClipMask        = 0;        // user clip plane enables

    // Per-shader pool of unique float literals consumed during emit.
    // One entry per c[] register hand-allocated for literals.
    std::vector<VpLiteralPoolSlot> literalPool;
};

struct VpEmitResult
{
    UcodeOutput  ucode;
    VpAttributes attrs;
};

// All emit entry points take a `CompileOptions` that gates
// optimization behaviour.  Callers that don't care pass a
// default-constructed value (which matches the established compiler's defaults).
UcodeOutput  emitVertexProgram    (const IRModule& module,
                                   const std::string& entry,
                                   const rsx_cg::CompileOptions& opts = {});
UcodeOutput  emitFragmentProgram  (const IRModule& module,
                                   const std::string& entry,
                                   const rsx_cg::CompileOptions& opts = {});
// Whether a shorter build of one program is worth taking (the measured rule is
// at its definition).
bool fragmentWorthIt(const UcodeOutput& before, const FpAttributes& beforeAttrs,
                     const UcodeOutput& after, const FpAttributes& afterAttrs);
FpEmitResult emitFragmentProgramWithBlocks(const IRModule& module, const std::string& entry,
                                           const rsx_cg::CompileOptions& opts);
FpEmitResult emitFragmentProgramEx(const IRModule& module,
                                   const std::string& entry,
                                   const rsx_cg::CompileOptions& opts = {});

// Builds the joined form of a fragment program that came from
// emitFragmentProgramEx (UcodeOutput::joined), when a pair exists and the
// joined program is shorter and needs no more registers.  For the one build
// that was chosen: `module` and `attrs` are the ones `ucode` was built from.
// Builds UcodeOutput::moved of a fragment program that carries a pending one
// (UcodeOutput::movePending), once, for the build that won.
void moveFragmentProgramLanes(UcodeOutput& ucode);
void joinFragmentProgramLanes(const IRModule& module, const std::string& entry,
                              const rsx_cg::CompileOptions& opts, UcodeOutput& ucode,
                              const FpAttributes& attrs);
VpEmitResult emitVertexProgramEx  (const IRModule& module,
                                   const std::string& entry,
                                   const rsx_cg::CompileOptions& opts = {});

}  // namespace nv40

#endif  /* RSX_CG_COMPILER_NV40_EMIT_H */
