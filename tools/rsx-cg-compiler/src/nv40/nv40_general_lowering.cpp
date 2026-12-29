/*
 * The general NV40 lowering pipeline - the only back end.  The shape
 * matcher it replaced (--legacy-lowering / RSXCG_GENERAL=0) has been
 * removed; asking for it is refused by name in main.cpp.
 *
 * Confirmed pieces implemented here:
 *   - profile-neutral virtual NV40 instruction records;
 *   - IR op dispatch for simple arithmetic, dot, min/max, mov, tex, saturate;
 *   - SSA value-id -> virtual register mapping;
 *   - first-definition physical temp allocation with LIFO reuse at last-use;
 *   - program-order emission into the existing FP/VP assemblers.
 *
 * Stubs left explicit until the HAL drill lands:
 *   - VP VEC/SCA co-issue pairing;
 *   - FP FENC placement;
 *   - VP DAG linearization/interleave beyond IR program order.
 */

#include "nv40_general_lowering.h"

// Before the nv40 headers: nvfx_shader.h defines a function-like
// `abs` macro that poisons <cmath> if the standard header is included
// after it (std::isfinite is used by the CF-1a finite-arm check).
#include <chrono>
#include <cmath>

#include "nv40_fp_assembler.h"
#include "nv40_vp_assembler.h"
#include "nv30_vertprog.h"
#include "nv40_vertprog.h"
#include "nvfx_shader.h"

#include "ir.h"
#include "array_uniforms.h"
#include "uniform_bindings.h"
#include "fp_sampler_bindings.h"
#include "fp_register_remap.h"
#include "nv40_fp_reassign.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace nv40::detail
{
namespace
{

static float floatFromBits(uint32_t bits)
{
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

const char* unsupportedProfileOperator(IROp op)
{
    switch (op)
    {
    case IROp::And: return "&";
    case IROp::Or:  return "|";
    case IROp::Xor: return "^";
    case IROp::Not: return "~";
    case IROp::Shl: return "<<";
    case IROp::Shr: return ">>";
    default:        return nullptr;
    }
}

std::string profileUnsupportedDiagnostic(const IRInstruction& inst)
{
    const char* op = unsupportedProfileOperator(inst.op);
    if (!op) return {};
    std::string msg;
    if (!inst.loc.filename.empty())
        msg = inst.loc.toString() + ": ";
    msg += std::string("error C5508: the operator \"") + op +
           "\" is not supported by this profile";
    return msg;
}

enum class GeneralProfile { Fragment, Vertex };

enum class VOp
{
    Mov,
    Add,
    Mul,
    Mad,
    Dp2,
    Dp3,
    Dp4,
    // VP only: the homogeneous dot product, a.xyz . b.xyz + b.w.  Made by
    // foldVertexHomogeneousDots after ordering; nothing lowers to it.
    Dph,
    Min,
    Max,
    Rcp,
    Rsq,
    Sin,
    Cos,
    Lg2,
    Ex2,
    Ddx,
    Ddy,
    Pk2h,   // pack/unpack family (pack-unpack-intrinsics), fragment-only
    Up2h,
    Pk4ub,
    Up4ub,
    Pk4b,
    Up4b,
    Pk2us,
    Up2us,
    DivR,
    DivSqrt,
    Nrm,
    Frc,
    Flr,
    Ssg,    // VP only: -1, 0 or 1, the sign of each lane
    Sge,
    Slt,
    Sgt,
    Sle,
    Seq,
    Sne,
    Tex,
    Txp,    // projective fetch (tex2Dproj), fragment-only
    // fragment tex2Dbias and tex2Dlod: TXB and TXL read the coordinate from
    // srcs[0] and the bias or LOD from lane x of srcs[1] after swizzle
    // (measured: TXLR R0, f[TEX0], f[TEX0].w, ... - the coordinate's w).
    TexBias,
    TexLod,
    // fragment tex2D with derivatives: TXD reads the coordinate from srcs[0]
    // and d/dx and d/dy from lanes xy of srcs[1] and srcs[2].
    TexGrad,
    // VP only: the vertex texture fetch.  TXL reads its coordinate and an
    // explicit LOD from ONE source register (srcs[0]); texUnit names the
    // unit.  Every vertex fetch is TXL on the established compiler - tex2D with LOD 0,
    // tex2Dbias and tex2Dlod with the coordinate's fourth lane as the LOD.
    Txl,
    // VP only: SFL ("set false") writes 0.0 to its masked lanes.  The
    // established compiler zeroes a plain fetch's LOD lane with it instead of spending
    // a literal register; its operands are read by nothing.
    Sfl,
    Lit,
    // VP only (dynamic-uniform-array-index): load a lane of an ADDRESS register from the
    // index value of a run-time array read.  dst.address names A0/A1 and
    // the lane is the writemask; srcs[0] is the index with its swizzle.
    // The relative reads it serves carry VSrc::relative and depend on it
    // through the scheduler's address key.  The hardware floors, which
    // is what the established compiler emits for `u[int(idx)]`.
    Arl,
    // integer-float-conversion: float-to-int is one condition-register sequence, not
    // independent VInstrs.  It predates the scheduler's condition-register
    // dependency key and stays atomic so the sign-restore shape cannot be
    // torn apart.
    Ftoi,
    // CF-1b pseudo-op: predicated select, one VInstr carrying
    // (cond, thenVal, elseVal) that the FP emitter expands to three
    // hardware instructions (MOV default; CC-set from cond; CC-gated
    // commit).  A single node on purpose: the ordering pass tracks
    // only temp-read dependencies when this was written — no CC hazards,
    // no same-register write-after-write — so a three-VInstr sequence could
    // be torn apart or reordered against another CC writer.  One node keeps
    // the sequence atomic by construction, the same shape as the default
    // path's PredCarry (one IR op, several hw instructions).
    SelPred,
    // CF-2 pseudo-op: a fragment kill.  ONE VInstr carrying the
    // instruction that computes the guard, expanded by the FP emitter
    // into two hardware instructions - the guard's producer retargeted
    // to the condition register with cc_update, then KIL testing that
    // register.  Atomic for exactly SelPred's reason: the ordering pass
    // tracked temp reads and knew nothing about the condition register when
    // this was written, so a separate CC writer and KIL could be torn apart,
    // or another CC writer scheduled between them.
    Kil,
    // FP-LOOP slice 1 (ir.h LoopBegin..LoopEnd).  LoopBegin emits LOOP
    // {loopCount, 0, 1} whose target is patched at LoopEnd (which emits
    // nothing); Brk is Kil's shape - the guard's producer retargeted to the
    // condition register, then BRK testing it.  All three are scheduling
    // barriers: nothing moves into, out of or across a region boundary.
    LoopBegin,
    Brk,
    LoopEnd,
    // A real IF (shader-compiler-branches.md), made by formFragmentIfBlocks
    // and by nothing else.  IfBegin is Brk's shape: it loads the condition
    // register from srcs[0] and tests it.  Without an IfElse the test skips to
    // the IfEnd.
    IfBegin,
    IfElse,
    IfEnd
};

enum class VSrcKind
{
    None,
    Temp,
    Input,
    Uniform,
    Literal,
};

static const char* vOpName(VOp op);

// The borders of a hardware region.  No pass moves, joins or forwards an
// instruction across one; ask here, so that a new kind reaches every pass.
static bool isRegionBoundary(VOp op)
{
    return op == VOp::LoopBegin || op == VOp::Brk || op == VOp::LoopEnd ||
           op == VOp::IfBegin || op == VOp::IfElse || op == VOp::IfEnd;
}

struct VSrc
{
    VSrcKind kind = VSrcKind::None;
    int      index = 0;      // virtual temp id, input source, uniform param, or const index
    int      phys = -1;      // filled for Temp after allocation
    bool     fp16 = false;   // FP-only: temp source is an H register
    bool     embeddedUniform = false; // FP uniforms use inline blocks; VP uniforms are const regs
    std::array<float, 4> literal = {0.0f, 0.0f, 0.0f, 0.0f};
    // Meaningful lanes of `literal`.  A VECTOR literal has to keep all of
    // them: the vertex literal pool used to read literal[0] and nothing
    // else, so float4(a,b,c,d) shipped as a broadcast of `a` and every
    // store of it painted one value four times (vp-literal-vector-pool).
    uint8_t  literalLanes = 1;
    std::array<uint8_t, 4> swizzle = {0, 1, 2, 3};
    bool     neg = false;
    bool     abs = false;
    // VP uniform read through the address register: `index` is the
    // array's block BASE and the hardware adds A<addrReg>.<addrLane>
    // (INDEX_CONST + ADDR_SWZ + ADDR_REG_SELECT_1 in the encoding).
    bool     relative = false;
    uint8_t  addrReg = 0;
    uint8_t  addrLane = 0;
};

struct VDst
{
    bool none = false;
    bool output = false;
    // VP only: the destination is address register `index` (0 = A0,
    // 1 = A1), not a temp - never allocated, never counted live.
    bool address = false;
    int  index = 0;          // virtual temp id or output register index
    int  phys = -1;          // filled for temp destinations after allocation
    int  preferredPhys = -1; // FP-only: optional R/H index pin for precision shaping
    bool outputPin = false;  // FP-only: preferredPhys IS the output slot, not a preference
    bool fp16 = false;       // FP-only: destination is an H register
    int  writemask = 0xf;
    bool userClipOutput = false;
    int  userClipIndex = 0;
};

struct VInstr
{
    VOp op = VOp::Mov;
    VDst dst;
    std::array<VSrc, 3> srcs;
    int  sourceIndex = -1; // tie-break metadata for the VP list scheduler
    bool sat = false;
    bool ccUpdate = false;
    int  predicate = 0;
    std::array<uint8_t, 4> predicateSwizzle = {0, 0, 0, 0};
    int  texUnit = 0;
    bool disablePc = false;
    int  fpScale = 0;
    int  fpPrecisionOverride = -1;
    bool preservePartialOutputMask = false;
    // Logical lanes demanded of the scalar operand before an explicit
    // scalar-result broadcast or scalar preload. Zero means the current
    // destination mask. This preserves legal identity-swizzle encodings
    // whose unused source components do not describe independent work.
    uint8_t scalarSourceDemandMask = 0;
    bool stubCoIssuePartner = false;
    bool stubFenceBefore = false;   // FENCTR
    bool stubFenceBrBefore = false; // FENCBR
    // VOp::Kil only: the operation that computes the guard (fused into
    // the kill and emitted with cc_update to the condition register),
    // and whether the kill fires where that guard is FALSE.  The
    // established compiler folds a negated guard into the KIL's condition-code test
    // rather than inverting the comparison.
    VOp  killFused = VOp::Mov;
    bool killTestEq = false;
    // VOp::LoopBegin only: the LOOP's trip count.
    int  loopCount = 0;
    // VOp::SelPred only: the condition is as wide as the result and
    // selects per lane (CC written and tested lane by lane) instead of
    // one scalar condition broadcast through CC.x.
    bool selPerLane = false;
    // VOp::SelPred only: the condition register already holds the condition
    // - the instruction that computes it wrote it there
    // (fuseFragmentSelectConditions), or an earlier select loaded it
    // (shareFragmentSelectConditions) - so the select has no condition
    // operand and emits no condition-code MOV.
    bool selCcPreset = false;
    // For formFragmentIfBlocks only.  joinCond: a SelPred that came from a
    // select of the IR, the value of its condition; branch: the branch of the
    // source that it joins, if any.  arms: a texture read or a derivative, its
    // place in branchArms_.  Only an index: several passes move an instruction
    // onto itself, which empties a vector.
    IRValueID joinCond = InvalidIRValue;
    int branch = 0;
    int arms = -1;
};

// Lane-packing slice 1 (infrastructure): a value's physical home in one R slot.
// slot is the R-slot number; laneMask is the 4-bit set of physical lanes this
// vreg owns, bit0 = x, bit1 = y, bit2 = z, bit3 = w.  Until the slot-sharing
// slice every value owns the whole slot (laneMask 0xF), so this is descriptive
// only and does not change allocation or output.
struct LaneAllocation
{
    int     slot = 0;
    uint8_t laneMask = 0xF;
};

struct VirtualProgram
{
    std::vector<VInstr> instrs;
    std::unordered_map<IRValueID, int> valueToVReg;
    std::unordered_map<IRValueID, VSrc> valueToSource;
    // Const-slot indices for FILE-SCOPE fragment uniforms, in the order
    // cg_container_fp.cpp walks module.globals.  Emission needs them to
    // create the embedded-offset entries, and it does not see the module.
    std::vector<unsigned> fpGlobalUniformSlots;
    // Slot -> (compiled default, component count) for a file-scope uniform
    // declared with an initialiser.  Emission writes the default into every
    // const block the parameter lists (general-lowering-default); it does not see the
    // module, so the lowering pass carries it here.
    std::unordered_map<unsigned, std::pair<std::vector<float>, unsigned>>
        fpUniformDefaults;
    // TEXCOORDn -> the component count it was DECLARED with.  texCoords2D
    // is a declaration property; emission sees consumed lanes, so it
    // cannot derive it without this.
    std::unordered_map<int, int> texcoordDeclaredWidth;
    std::unordered_map<int, int> vregToPhys;
    std::unordered_map<int, bool> vregToFp16;
    // Lane-packing slice 1: parallel to vregToPhys; the 4-bit lane mask each
    // vreg owns in its slot (0xF = whole slot, the only value until the
    // slot-sharing slice).  Set at every vregToPhys assignment.
    std::unordered_map<int, uint8_t> vregLaneMask;
    int nextVpLiteralConst = 467;
    // Lowest const register the literal pool may take.  Uniforms grow DOWN
    // from 467 and matrices grow UP from 256, and the literal pool
    // continues downward after the uniforms - so the matrix watermark is
    // the floor.  Carried here because emission allocates the pool and
    // does not see the uniform walk (vp-literal-vector-pool made vector literals take
    // a register each, which is what made this reachable).
    int vpConstFloor = 256;
    rsx_cg::VpUniformStructLayouts uniformStructLayouts;
    std::vector<std::string> diagnostics;
    // Set when ANY lowering could not complete: an unresolved operand, or an
    // IR op this path does not implement.  Emission must not succeed after
    // it.  Both used to continue quietly - an unresolved operand became an
    // empty source (vertex attribute ZERO), and an unimplemented op pushed a
    // diagnostic and emitted the rest of the program anyway, exiting 0 with a
    // shader silently missing whatever that op was supposed to do.
    bool loweringFailed = false;
};

// Unary scalar operations read src0.x after swizzling. DIVR and DIVSQR
// have a vector numerator and read only the first component of src1.
static int fpScalarSourceIndex(VOp op)
{
    switch (op) {
    case VOp::Rcp: case VOp::Rsq: case VOp::Sin:
    case VOp::Cos: case VOp::Lg2: case VOp::Ex2:
        return 0;
    case VOp::DivR: case VOp::DivSqrt: case VOp::TexBias: case VOp::TexLod:
        return 1;
    default:
        return -1;
    }
}

static bool scalarSourceLaneConflict(const VInstr& vi)
{
    const int slot = fpScalarSourceIndex(vi.op);
    const int mask = vi.scalarSourceDemandMask
        ? vi.scalarSourceDemandMask : vi.dst.writemask;
    if (slot < 0) return false;
    // Hardware always selects swizzle[0], even when destination x is not
    // written. Explicit scalar demand allows placing that result elsewhere;
    // unmarked instructions must agree for every demanded lane, including one.
    const auto& swizzle = vi.srcs[slot].swizzle;
    for (int lane = 0; lane < 4; ++lane)
        if ((mask & (1 << lane)) && swizzle[lane] != swizzle[0])
            return true;
    return false;
}

static std::string scalarSourceDiagnostic(const VInstr& vi)
{
    return std::string("nv40-general-fp: ") + vOpName(vi.op) +
        " scalar src" + std::to_string(fpScalarSourceIndex(vi.op)) +
        " requests distinct components across result lanes; refusing";
}

static std::string toUpper(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::toupper(c); });
    return s;
}

static int componentMask(const IRTypeInfo& type)
{
    const int n = std::max(1, std::min(4, type.componentCount()));
    return (1 << n) - 1;
}

static int vpMaskFromComponentMask(int mask)
{
    int out = 0;
    if (mask & 1) out |= NVFX_VP_MASK_X;
    if (mask & 2) out |= NVFX_VP_MASK_Y;
    if (mask & 4) out |= NVFX_VP_MASK_Z;
    if (mask & 8) out |= NVFX_VP_MASK_W;
    return out;
}

static int vertexInputIndex(const std::string& semanticUpper, int semanticIndex)
{
    // Struct-flattened loads from unbound fields carry an EMPTY semantic
    // and a positional index - the frontend's inferred-ATTR convention,
    // which the container writer already maps as empty-at-N = ATTRN.
    // The lowering must agree or those inputs are unresolvable (this was
    // one of the two general-vs-default regressions).
    if (semanticUpper.empty() && semanticIndex >= 0 && semanticIndex < 16)
        return semanticIndex;
    if (semanticUpper == "ATTR" && semanticIndex >= 0 && semanticIndex < 16)
        return semanticIndex;
    if (semanticUpper == "POSITION") return NVFX_VP_INST_IN_POS;
    if (semanticUpper == "NORMAL")   return NVFX_VP_INST_IN_NORMAL;
    if (semanticUpper == "COLOR" || semanticUpper == "COL")
        return semanticIndex == 0 ? NVFX_VP_INST_IN_COL0
             : semanticIndex == 1 ? NVFX_VP_INST_IN_COL1 : -1;
    // DIFFUSE/SPECULAR are index-less aliases of COLOR0/COLOR1; an
    // indexed DIFFUSE1 is not a thing and must stay unsupported (-1)
    // rather than silently landing on COL0.
    if (semanticUpper == "DIFFUSE"  && semanticIndex == 0) return NVFX_VP_INST_IN_COL0;
    if (semanticUpper == "SPECULAR" && semanticIndex == 0) return NVFX_VP_INST_IN_COL1;
    if (semanticUpper == "TEXCOORD" || semanticUpper == "TEX")
        return semanticIndex >= 0 && semanticIndex < 8 ? NVFX_VP_INST_IN_TC(semanticIndex) : -1;
    if (semanticUpper == "FOG" || semanticUpper == "FOGC")
        return NVFX_VP_INST_IN_FOGC;
    if (semanticUpper == "BLENDWEIGHT" && semanticIndex == 0)
        return 1;
    if (semanticUpper == "BLENDINDICES" && semanticIndex == 0)
        return 7;
    if (semanticUpper == "TANGENT" && semanticIndex == 0)
        return 14;
    if (semanticUpper == "BINORMAL" && semanticIndex == 0)
        return 15;
    return -1;
}

static int vertexOutputIndex(const std::string& semanticUpper, int semanticIndex)
{
    if (semanticUpper == "POSITION" || semanticUpper == "HPOS")
        return NV40_VP_INST_DEST_POS;
    if (semanticUpper == "COLOR" || semanticUpper == "COL")
        return semanticIndex == 1 ? NV40_VP_INST_DEST_COL1
                                  : NV40_VP_INST_DEST_COL0;
    // The back-face colours (PSGL's fixed pipeline writes BCOL0 for two-sided
    // lighting; the established compiler records it $vout.BCOL0 on the BFC0 register).
    if (semanticUpper == "BCOL" && (semanticIndex == 0 || semanticIndex == 1))
        return semanticIndex == 1 ? NV40_VP_INST_DEST_BFC1 : NV40_VP_INST_DEST_BFC0;
    if (semanticUpper == "DIFFUSE"  && semanticIndex == 0) return NV40_VP_INST_DEST_COL0;
    if (semanticUpper == "SPECULAR" && semanticIndex == 0) return NV40_VP_INST_DEST_COL1;
    if ((semanticUpper == "TEXCOORD" || semanticUpper == "TEX") &&
        semanticIndex >= 0 && semanticIndex < 10)
        return NV40_VP_INST_DEST_TC(semanticIndex);
    // Six scalar clip distances share y/z/w of the FOGC and PSZ slots.
    if (semanticUpper == "CLP" && semanticIndex >= 0 && semanticIndex < 6)
        return semanticIndex < 3 ? NV40_VP_INST_DEST_FOGC : NV40_VP_INST_DEST_PSZ;
    if (semanticUpper == "PSIZE" && semanticIndex == 0)
        return NV40_VP_INST_DEST_PSZ;
    if (semanticUpper == "FOG" || semanticUpper == "FOGC")
        return NV40_VP_INST_DEST_FOGC;
    return -1;
}

static bool isVertexClipOutput(const std::string& semanticUpper,
                               int semanticIndex)
{
    return semanticUpper == "CLP" && semanticIndex >= 0 && semanticIndex < 6;
}

static int vertexOutputPriority(int outIndex)
{
    if (outIndex == NV40_VP_INST_DEST_COL0)
        return 3;
    if (outIndex == NV40_VP_INST_DEST_TC(1))
        return 2;
    if (outIndex == NV40_VP_INST_DEST_TC(0))
        return 1;
    if (outIndex == NV40_VP_INST_DEST_POS)
        return 0;
    return outIndex;
}

static int fragmentInputSrc(const std::string& semanticUpper, int semanticIndex)
{
    if (semanticUpper == "POSITION" || semanticUpper == "WPOS")
        return NVFX_FP_OP_INPUT_SRC_POSITION;
    if (semanticUpper == "COLOR" || semanticUpper == "COL")
        return semanticIndex == 0 ? NVFX_FP_OP_INPUT_SRC_COL0
             : semanticIndex == 1 ? NVFX_FP_OP_INPUT_SRC_COL1 : -1;
    if (semanticUpper == "DIFFUSE"  && semanticIndex == 0) return NVFX_FP_OP_INPUT_SRC_COL0;
    if (semanticUpper == "SPECULAR" && semanticIndex == 0) return NVFX_FP_OP_INPUT_SRC_COL1;
    if (semanticUpper == "TEXCOORD" || semanticUpper == "TEX")   // selector 14 is the facing
        return semanticIndex >= 0 && semanticIndex < 10 ? NVFX_FP_OP_INPUT_SRC_TC(semanticIndex) : -1;
    if (semanticUpper == "FOG" || semanticUpper == "FOGC")
        return NVFX_FP_OP_INPUT_SRC_FOGC;
    // FOGFRAC is the fog input register's Y lane (measured on the
    // established compiler: `float fogparam : FOGFRAC` reads f[FOGC].y; the SDK's
    // fw_fog).  The lane is selected where the source is built
    // (fogFracSource).
    if (semanticUpper == "FOGFRAC" && semanticIndex == 0)
        return NVFX_FP_OP_INPUT_SRC_FOGC;
    if (semanticUpper == "FACE" && semanticIndex == 0)
        return NV40_FP_OP_INPUT_SRC_FACING;
    return -1;
}

static VSrc inputSrc(int index);

// The input source for a fragment input: FOGFRAC reads lane Y of FOGC.
static VSrc fragmentInputSource(int idx, const std::string& semanticUpper)
{
    VSrc src = inputSrc(idx);
    if (semanticUpper == "FOGFRAC")
        src.swizzle = {1, 1, 1, 1};
    return src;
}

static uint32_t fpAttrMaskBitForInputSrc(int inputSrc)
{
    if (inputSrc == NVFX_FP_OP_INPUT_SRC_COL0)
        return (1u << 0) | (1u << 2);
    if (inputSrc == NVFX_FP_OP_INPUT_SRC_COL1)
        return (1u << 1) | (1u << 3);
    if (inputSrc == NVFX_FP_OP_INPUT_SRC_FOGC)
        return 1u << 4;
    if (inputSrc >= NVFX_FP_OP_INPUT_SRC_TC(0) &&
        inputSrc <= NVFX_FP_OP_INPUT_SRC_TC(7))
        return 1u << (14 + (inputSrc - NVFX_FP_OP_INPUT_SRC_TC(0)));
    // TEXCOORD8 and TEXCOORD9 are real fragment inputs, but the established compiler
    // container does NOT continue the TC0..7 attribute bits at 22/23.
    // Measured on vpcov_tc8/vpcov_tc9: TC8 -> bit 12 and TC9 -> bit 13.
    if (inputSrc == NVFX_FP_OP_INPUT_SRC_TC(8) ||
        inputSrc == NVFX_FP_OP_INPUT_SRC_TC(9))
        return 1u << (4 + (inputSrc - NVFX_FP_OP_INPUT_SRC_TC(0)));
    return 0;
}

static int fragmentOutputIndex(const std::string& semanticUpper, int semanticIndex)
{
    // Fragment outputs share the temporary file. R1.z is depth, so the
    // four colour targets occupy R0, R2, R3, R4 (output-register-count).
    if ((semanticUpper == "COLOR" || semanticUpper == "COL") &&
        semanticIndex >= 0 && semanticIndex < 4)
        return semanticIndex == 0 ? 0 : semanticIndex + 1;
    if ((semanticUpper == "DEPTH" || semanticUpper == "DEPTH0") &&
        semanticIndex == 0) return 1;
    return -1;
}

static int fragmentColourOutputTargetIndex(const std::string& semanticUpper,
                                           int semanticIndex)
{
    if (semanticUpper == "COLOR" || semanticUpper == "COL")
        return semanticIndex;
    return -1;
}

static VSrc noneSrc()
{
    return VSrc{};
}

static VSrc tempSrc(int vreg)
{
    VSrc s;
    s.kind = VSrcKind::Temp;
    s.index = vreg;
    return s;
}

static VSrc inputSrc(int index)
{
    VSrc s;
    s.kind = VSrcKind::Input;
    s.index = index;
    return s;
}

static VSrc uniformSrc(int index, bool embedded)
{
    VSrc s;
    s.kind = VSrcKind::Uniform;
    s.index = index;
    s.embeddedUniform = embedded;
    return s;
}

static VSrc literalSrc(const IRConstant& constant)
{
    VSrc s;
    s.kind = VSrcKind::Literal;
    // MATERIALISES THE CONSTANT BLOCK ONLY.  It deliberately does NOT set
    // the scalar broadcast swizzle: a scalar literal lands here as
    // {c,0,0,0}, and under the identity swizzle every lane past x would
    // read ZERO (`MUL R.xy, R, {6,0,0,0}` multiplies y by zero, compiles
    // clean and renders wrong - scalar-operand-broadcast).  The broadcast is applied by
    // resolve(), which is the only place that knows the VALUE's width and
    // therefore the only place that can apply the same rule to a scalar
    // uniform and a scalar temp as well.  Do not reintroduce it here: a
    // per-source-kind fix is what left the uniform and computed cases
    // broken after the first attempt.
    if (std::holds_alternative<float>(constant.value)) {
        s.literal[0] = std::get<float>(constant.value);
        // A vector or matrix type with one value has that value in every
        // component: the simplification of v / v makes such a constant.  This
        // is the width of the constant itself, not the broadcast of a scalar
        // described above.  A matrix row has at most four components.
        if (!constant.type.isScalar() && constant.type.arraySize == 0)
            for (int i = 1; i < std::min(4, constant.type.componentCount()); ++i)
                s.literal[i] = s.literal[0];
    } else if (std::holds_alternative<int32_t>(constant.value)) {
        s.literal[0] = static_cast<float>(std::get<int32_t>(constant.value));
    } else if (std::holds_alternative<uint32_t>(constant.value)) {
        s.literal[0] = static_cast<float>(std::get<uint32_t>(constant.value));
    } else if (std::holds_alternative<bool>(constant.value)) {
        s.literal[0] = std::get<bool>(constant.value) ? 1.0f : 0.0f;
    } else if (std::holds_alternative<std::vector<float>>(constant.value)) {
        const auto& values = std::get<std::vector<float>>(constant.value);
        const size_t n = std::min<size_t>(4, values.size());
        for (size_t i = 0; i < n; ++i)
            s.literal[i] = values[i];
        s.literalLanes = static_cast<uint8_t>(std::max<size_t>(1, n));
    }
    return s;
}

static void assignSwizzle(VSrc& src, int encoded, int count)
{
    // The operand may already alias a shuffled source. Select its lanes,
    // not the underlying register's lanes (source-alias-swizzle-composition). Snapshot the map:
    // assigning in place would corrupt permutations with repeated lanes.
    const auto original = src.swizzle;
    for (int i = 0; i < 4; ++i) {
        const int shift = (i < count ? i : count - 1) * 2;
        src.swizzle[i] = original[(encoded >> shift) & 3];
    }
}

// Is fragment colour output `outIndex` DECLARED half?
//
// Classify the DECLARED TYPE, independently of intermediate arithmetic or
// --fastprecision. The bank decision below considers all colour outputs:
// only an all-half declaration set uses H0/H4/H6/H8 and outputFromH0.
//
// The parameter spelling WINS, because it decides
// even when the entry also returns something: `half main(out float4
// colour : COLOR) : DEPTH` returns half for the DEPTH export while its
// colour stays fp32 in R0, which is what the established compiler emits.
//
//   - an out/inout PARAMETER bound to this colour index: its type decides.
//   - otherwise declared return fields decide, even if never written, then
//     the typed StoreOutput record handles a non-aggregate return.
//     A half return carrying some other semantic cannot claim this colour
//     register (fragment-output-precision).
//
// An unsemanticked fragment `out` binds COLOR0.
//
// Takes the index rather than assuming 0 so the MRT lane can ask the same
// question of COLOR1..3, whose half bank the established compiler measures as
// H0/H4/H6/H8 against the float targets R0/R2/R3/R4 (review, 2026-09-07).
static bool fragmentColourOutputIsHalf(const IRFunction& entry, int outIndex)
{
    const auto isColour = [outIndex](const std::string& rawSem, int index) {
        const std::string sem = toUpper(rawSem);
        const bool named = sem == "COLOR" || sem == "COL" || (sem.empty() && outIndex == 0);
        return named && index == outIndex;
    };
    for (const IRParameter& p : entry.parameters) {
        if (p.storage != StorageQualifier::Out &&
            p.storage != StorageQualifier::InOut)
            continue;
        if (isColour(p.semanticName, p.semanticIndex))
            return p.type.elementType == IRType::Float16;
    }
    for (const auto& output : entry.returnOutputs) {
        if (isColour(output.semanticName, output.semanticIndex))
            return output.type.elementType == IRType::Float16;
    }
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& instPtr : block->instructions) {
            if (!instPtr || instPtr->op != IROp::StoreOutput) continue;
            if (isColour(instPtr->semanticName, instPtr->semanticIndex))
                return instPtr->resultType.elementType == IRType::Float16;
        }
    }
    return false;
}

// One bank serves all colour targets. An unwritten float output still
// selects the full bank; depth does not participate. StoreOutput carries
// the declared field type for struct returns whose entry type is Struct.
static bool fragmentColourOutputsUseHalfBank(const IRFunction& entry)
{
    std::set<int> targets;
    for (const auto& output : entry.returnOutputs) {
        const std::string sem = toUpper(output.semanticName);
        if (sem == "COLOR" || sem == "COL")
            targets.insert(output.semanticIndex);
    }
    for (const auto& p : entry.parameters) {
        if (p.storage != StorageQualifier::Out &&
            p.storage != StorageQualifier::InOut) continue;
        const std::string sem = toUpper(p.semanticName);
        if (sem.empty() || sem == "COLOR" || sem == "COL")
            targets.insert(p.semanticIndex);
    }
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst || inst->op != IROp::StoreOutput) continue;
            const std::string sem = toUpper(inst->semanticName);
            if (sem.empty() || sem == "COLOR" || sem == "COL")
                targets.insert(inst->semanticIndex);
        }
    }
    return !targets.empty() && std::all_of(targets.begin(), targets.end(),
        [&](int index) { return fragmentColourOutputIsHalf(entry, index); });
}

class GeneralBuilder
{
public:
    GeneralBuilder(GeneralProfile profile, const IRFunction& entry,
                   const IRModule& module)
        : profile_(profile), entry_(entry), module_(module)
    {
        // Decided BEFORE lowering, because lowerStoreOutput has to stamp
        // the precision on the colour's writers as it folds them; a pass
        // that patched dst.output afterwards could not see the two folds
        // that emit no dst.output instruction at all.
        halfColourBank_ = profile_ == GeneralProfile::Fragment &&
                          fragmentColourOutputsUseHalfBank(entry);
        countUses();
        seedParameters();
    }

    // -O4: pack scalar temporaries four to a register in every fragment
    // program, not only in one that is over the register budget.
    void setSplitProducts(bool on, bool shareInputs) { splitProducts_ = on; shareInputCopies_ = shareInputs; }
    bool productSplit() const { return productSplit_; }
    void setPackScalarsAlways(bool always) { packScalarsAlways_ = always; }
    // joinFragmentLaneOperations: whether it changes the program (otherwise it
    // only looks for a first pair), how far apart a pair may be, and how many
    // pairs it found.
    void setJoinLanes(bool join, size_t distance) { joinLanes_ = join; joinLaneDistance_ = distance; }
    int joinedLanePairs() const { return joinedLanePairs_; }
    void setJoinLaneReasons(std::map<std::string, int>* reasons) { joinReasons_ = reasons; }
    void setKeepLoweredOrder(bool keep) { keepLoweredOrder_ = keep; }
    // Real IF blocks: CompileOptions::ifBlocks, and whether a texture read
    // can end the pixel although nothing reads its result.
    void setIfBlocks(int mode, bool readsHaveEffect)
    {
        ifBlocks_ = mode;
        readsHaveEffect_ = readsHaveEffect;
    }
    int ifBlocksFormed() const { return ifBlocksFormed_; }
    // Order the fragment program so that few values are live at once
    // (orderForFewLive) instead of by latency.
    void setOrderForFewLive(bool few, bool keepReads)
    {
        orderForFewLive_ = few;
        keepReads_ = keepReads;
    }
    // Set by run() when the fragment schedule kept more values live than
    // the lowered order would have: a build with setKeepLoweredOrder(true)
    // may then emit fewer registers.
    bool loweredOrderFewerLive() const { return loweredOrderFewerLive_; }

    VirtualProgram run()
    {
        std::vector<const IRBasicBlock*> order;
        if (!validateFragmentOutputs())
            return program_;
        if (!flattenBlockOrder(order))
            return program_;
        for (const IRBasicBlock* block : order) {
            for (const auto& instPtr : block->instructions) {
                if (!instPtr) continue;
                if (killedReturnUndefs_.count(instPtr.get())) continue;
                if (mergedReturnSelect_ &&
                    (instPtr.get() == mergedReturnSelect_->trueStore ||
                     instPtr.get() == mergedReturnSelect_->falseStore))
                    continue;
                // Flattened programs execute both arms unconditionally
                // (joins arrive from the frontend as selects), so the
                // branch terminators are dropped rather than lowered.
                // Single-block programs keep the exact old behaviour: a
                // stray branch still hits the unsupported-op refusal.
                if (flattened_ &&
                    (instPtr->op == IROp::Branch ||
                     instPtr->op == IROp::CondBranch))
                    continue;
                const size_t beforeLower = program_.instrs.size();
                lowerInstruction(*instPtr);
                lowered_.insert(instPtr.get());
                markHalfComputation(*instPtr, beforeLower);
                if (ifBlocks_ != 0) noteBranches(*instPtr, beforeLower);
            }
        }
        if (mergedReturnSelect_)
            lowerMergedReturnSelect(*mergedReturnSelect_);
        unifyRegisterBanks();
        fencePackedReads();
        propagateVertexCopies();
        foldFragmentModifierCopies();
        foldFragmentOutputScale();
        dropDeadTempWrites();
        writeFragmentOutputsDirectly();
        writeFragmentLaneCopiesDirectly();
        dropDeadTempWrites();
        fuseVertexMulAdd();
        if (shareInputCopies_ && productSplit_) shareMadInputs();
        packVertexLaneCopies();
        legalizeInputOperands();
        formFragmentIfBlocks();
        renumberSourceIndices();
        applyOrderingPass();
        foldVertexHomogeneousDots();
        writeVertexOutputsDirectly();
        shareFragmentSelectConditions();
        fuseFragmentSelectConditions();
        joinedLanePairs_ = joinFragmentLaneOperations(joinLanes_, joinLaneDistance_);
        packFragmentScalarsWhenOverBudget();
        preferPinnedSlotForCopiedTemps();
        allocatePhysicalTemps();
        dropSelfMoves();
        mergeFragmentLaneMoves();
        return program_;
    }

private:
    GeneralProfile profile_;
    // COLOR0 is declared half, so every writer of it belongs in H0 rather
    // than R0.  Set in the constructor; read by lowerStoreOutput.
    bool halfColourBank_ = false;
    int ifBlocks_ = 0;
    bool readsHaveEffect_ = false;
    int ifBlocksFormed_ = 0;
    std::vector<std::vector<std::pair<int, bool>>> branchArms_;   // VInstr::arms: the stamps of the IR
    const IRFunction& entry_;
    const IRModule& module_;
    VirtualProgram program_;
    int nextVReg_ = 0;
    // Whether an add may take a product that other adds read too, whether MADs
    // then share the copy of an input, and whether there is such a product
    // (fuseVertexMulAdd).
    bool splitProducts_ = false, shareInputCopies_ = false, productSplit_ = false;
    std::unordered_map<IRValueID, unsigned> useCount_;
    std::unordered_map<IRValueID, unsigned> nonTermUseCount_;
    // Every instruction that names a value as an operand (once per operand),
    // and the instructions lowered so far: baseDiesAtInsert asks whether a
    // vector's other readers have all been emitted.
    std::unordered_map<IRValueID, std::vector<const IRInstruction*>> users_;
    std::unordered_set<const IRInstruction*> lowered_;
    // Accumulators created inside FP VecMatMul have no IR value ID, but
    // have the same single-use provenance as an explicit row-sum chain.
    std::unordered_set<int> singleUseProductTemps_;
    // Every value some instruction PRODUCES.  A value that is neither
    // produced nor a parameter is an uninitialised declaration - `half4 c;`
    // - and an insert into it has nothing to copy.
    std::unordered_set<IRValueID> definedValues_;
    std::unordered_map<IRValueID, int> matrixUniformBase_;
    // Rows the matrix at that base actually OWNS.  A row index is
    // bounded against this, not against 4: `m[3]` on a float3x3 would
    // otherwise resolve to c[base + 3], a register belonging to
    // whatever was allocated next (review finding).  The
    // established compiler rejects that source - "array index out of bounds".
    std::unordered_map<IRValueID, int> matrixUniformRows_;
    struct MatrixValue
    {
        int rows = 0;
        int cols = 0;
        std::vector<VSrc> rowSrcs;
    };
    std::unordered_map<IRValueID, MatrixValue> matrixValues_;
    // Which texture unit each sampler value names.  lowerTex used to hard-
    // code unit 0, so every sampler in a program sampled the FIRST texture
    // while the container correctly described the bindings - a two-texture
    // shader silently read one texture twice.
    std::unordered_map<IRValueID, int> samplerUnit_;
    std::unordered_map<IRValueID, IRType> samplerType_;
    // Array uniforms, by name: the source of each element the lowering
    // laid out (FP: one inline-const slot per element; VP: one constant
    // register per REFERENCED element).  Filled in the constructor from
    // the pre-pass classification, read by lowerLoadUniform (constant-uniform-array-index).
    std::map<IRValueID, std::map<int, VSrc>> arrayElementSrcs_;
    // Run-time array indexing (dynamic-uniform-array-index, VP only).  dynamicIndexUses_:
    // how many run-time array reads each value indexes, counted with the
    // other uses so a float-to-int consumed ONLY as an index can become
    // the ARL instead of a lowering this profile does not have.
    // indexValueOf_: that peel - the cast's result to the float it cast.
    // addressLanes_: the address lanes handed out, in order of first use,
    // each remembering the index source it holds and the ARL that loads
    // it, so a second read of the same value reuses the lane and a
    // second lane of the same input register joins the same ARL.
    std::unordered_map<IRValueID, unsigned> dynamicIndexUses_;
    // Values whose every use is a dynamic index, possibly through
    // single-source lane selections. Keep direct-use counts separate:
    // constant folding below must not drop a cast still read by a shuffle.
    std::unordered_set<IRValueID> indexOnlyValues_;
    std::unordered_map<IRValueID, IRValueID> indexValueOf_;
    // `u[k + 2]`: an index-only sum of an index and a constant.  ARL floors,
    // and floor(k + 2) is floor(k) + 2, so the constant joins the register
    // number and no ADD and no second ARL is spent.
    std::unordered_map<IRValueID, std::pair<IRValueID, int>> indexOffsetOf_;
    std::unordered_set<IRValueID> offsetIndexRoots_;   // values such a sum (or a lane of one) reads
    struct AddressLane
    {
        VSrcKind kind = VSrcKind::None;
        int      index = 0;
        uint8_t  component = 0;
        bool     neg = false;
        bool     abs = false;
        // For a TEMP source: how many writes to that lane of the vreg
        // preceded the read.  A lane rewritten in place between two
        // reads (`v.x = v.y`) is a different index value with the same
        // vreg and component (review rewrite twin).
        unsigned version = 0;
        int stride = 1;       // the same index into vectors and matrices differs
        size_t   arlAt = 0;     // position in program_.instrs
        // The loop-region generation the ARL was emitted in (VP-CF VP2): a
        // carry's vreg has the same static write count before and inside a
        // loop, but a different value every iteration, so an ARL is never
        // reused or joined across a LoopBegin / LoopEnd.
        unsigned region = 0;
    };
    unsigned addressRegion_ = 0;
    std::vector<AddressLane> addressLanes_;
    std::unordered_map<IRValueID, int> valueWidth_;
    // CF-1a flatten state (general-path-discard).  Set only when the entry
    // function has more than one basic block; single-block programs
    // never engage the flatten and lower exactly as before.
    bool flattened_ = false;
    std::unordered_map<IRValueID, const IRInstruction*> defMap_;
    std::unordered_set<IRValueID> comparisonLogicalValues_;
    mutable std::unordered_map<IRValueID, bool> comparisonTreeMemo_;  // isComparisonTree, per classification
    // Per-lane reciprocals of a vector divisor (lowerDiv): the register, the
    // lane holding each source component's reciprocal, and where each RCP was
    // emitted.  Reused only while reciprocalsIntact says so.
    struct Reciprocals {
        int vreg = -1;
        int laneOfComp[4] = {-1, -1, -1, -1};
        std::vector<size_t> at;
    };
    std::unordered_map<IRValueID, Reciprocals> reciprocals_;

    // Every recorded RCP is still in place, unpredicated, nothing else has
    // written the register since the first of them, and no loop instruction
    // lies in between (a value from inside a loop region is not live after it).
    bool reciprocalsIntact(const Reciprocals& rec) const
    {
        const auto& code = program_.instrs;
        if (rec.at.empty()) return false;
        for (size_t idx : rec.at) {
            if (idx >= code.size()) return false;
            const VInstr& v = code[idx];
            if (v.op != VOp::Rcp || v.dst.none || v.dst.output || v.dst.address ||
                v.dst.index != rec.vreg || v.predicate != 0 || v.fpScale != 0)
                return false;
        }
        for (size_t j = rec.at.front(); j < code.size(); ++j) {
            const VInstr& w = code[j];
            if (isRegionBoundary(w.op))
                return false;
            if (!w.dst.none && !w.dst.output && !w.dst.address && w.dst.index == rec.vreg &&
                std::find(rec.at.begin(), rec.at.end(), j) == rec.at.end())
                return false;
        }
        return true;
    }
    // VP only: float4 constructions whose one consumer is a tex2Dbias /
    // tex2Dlod coordinate.  lowerVecConstruct leaves them unlowered and
    // lowerVpFetch packs the lanes TXL reads (x, y and the LOD) itself.
    std::unordered_set<IRValueID> vpLodCoordConstructs_;

    struct MergedReturnSelect
    {
        IRValueID cond = InvalidIRValue;
        const IRInstruction* trueStore = nullptr;
        const IRInstruction* falseStore = nullptr;
    };
    std::optional<MergedReturnSelect> mergedReturnSelect_;
    std::unordered_set<const IRInstruction*> killedReturnUndefs_;

    bool validateFragmentOutputs()
    {
        if (profile_ != GeneralProfile::Fragment)
            return true;
        for (const auto& block : entry_.blocks) {
            if (!block) continue;
            for (const auto& instPtr : block->instructions) {
                if (!instPtr || instPtr->op != IROp::StoreOutput)
                    continue;
                const std::string sem = toUpper(instPtr->semanticName);
                const int colourTarget =
                    fragmentColourOutputTargetIndex(sem, instPtr->semanticIndex);
                if (colourTarget < 0)
                    continue;
                if (colourTarget > 3) {
                    program_.diagnostics.push_back(
                        "nv40-general: fragment colour output index is "
                        "outside COLOR0..COLOR3; refusing");
                    program_.loweringFailed = true;
                    return false;
                }
            }
        }
        return true;
    }

    bool isZeroConstant(IRValueID id) const
    {
        const IRValue* value = entry_.getValue(id);
        const auto* constant = value ? dynamic_cast<const IRConstant*>(value) : nullptr;
        if (!constant)
            return false;
        if (std::holds_alternative<float>(constant->value))
            return std::get<float>(constant->value) == 0.0f;
        if (std::holds_alternative<int32_t>(constant->value))
            return std::get<int32_t>(constant->value) == 0;
        if (std::holds_alternative<uint32_t>(constant->value))
            return std::get<uint32_t>(constant->value) == 0u;
        return false;
    }

    bool isClampedNonNegative(IRValueID id) const
    {
        auto it = defMap_.find(id);
        if (it == defMap_.end() || !it->second)
            return false;
        const IRInstruction& inst = *it->second;
        return inst.op == IROp::Max &&
               inst.operands.size() >= 2 &&
               (isZeroConstant(inst.operands[0]) ||
                isZeroConstant(inst.operands[1]));
    }

    bool valueDependsOnUnsafeSqrt(IRValueID id,
                                  std::unordered_set<IRValueID>& seen) const
    {
        if (id == InvalidIRValue || !seen.insert(id).second)
            return false;
        auto it = defMap_.find(id);
        if (it == defMap_.end() || !it->second)
            return false;
        const IRInstruction& inst = *it->second;
        if (inst.op == IROp::Sqrt || inst.op == IROp::RSqrt) {
            if (!inst.shortCircuitRhs)
                return false;
            if (!inst.operands.empty() &&
                isClampedNonNegative(inst.operands[0]))
                return false;
            return true;
        }
        for (IRValueID operand : inst.operands) {
            if (valueDependsOnUnsafeSqrt(operand, seen))
                return true;
        }
        return false;
    }

    bool isComparisonValue(IRValueID value) const
    {
        const auto it = defMap_.find(value);
        if (it == defMap_.end() || !it->second) return false;
        switch (it->second->op) {
        case IROp::CmpLt: case IROp::CmpLe: case IROp::CmpGt:
        case IROp::CmpGe: case IROp::CmpEq: case IROp::CmpNe:
            return it->second->resultType.componentCount() == 1;
        default: return false;
        }
    }

    // A scalar boolean built only from comparisons: a comparison, or NOT,
    // AND, OR of such trees.  Every value in it is 0 or 1, never a raw root
    // value, so eager evaluation is the short-circuit's value.  Measured: the
    // established compiler evaluates `c && !near(a, b)` and `c && (near(a, b) || d)`
    // eagerly (SLTR into a half, SEQX for the NOT, MULXC for the AND).
    // Each value is decided ONCE (memo, cleared per classification): a shared
    // boolean DAG (b1 = b0 && b0; b2 = b1 && b1; ...) is linear work here.
    // A plain recursion revisited both edges of every shared node, which is
    // exponential - a 40-deep chain did not finish (review).
    // Post-order with an explicit stack, so a deep chain cannot overflow the
    // native stack either.
    bool isComparisonTree(IRValueID root) const
    {
        auto& memo = comparisonTreeMemo_;
        std::vector<std::pair<IRValueID, bool>> stack{{root, false}};
        while (!stack.empty()) {
            const auto [value, expanded] = stack.back();
            if (memo.count(value)) { stack.pop_back(); continue; }
            if (isComparisonValue(value)) { memo[value] = true; stack.pop_back(); continue; }
            const auto it = defMap_.find(value);
            const IRInstruction* def = it == defMap_.end() ? nullptr : it->second;
            const bool combiner = def && def->resultType.componentCount() == 1 &&
                ((def->op == IROp::LogicalNot && def->operands.size() == 1) ||
                 ((def->op == IROp::LogicalAnd || def->op == IROp::LogicalOr) &&
                  def->operands.size() == 2));
            if (!combiner) { memo[value] = false; stack.pop_back(); continue; }
            if (!expanded) {
                stack.back().second = true;
                for (IRValueID operand : def->operands)
                    if (!memo.count(operand)) stack.push_back({operand, false});
                continue;
            }
            bool all = true;
            for (IRValueID operand : def->operands) all = all && memo[operand];
            memo[value] = all;
            stack.pop_back();
        }
        return memo[root];
    }

    bool usedOnlyInShortCircuitRhs(IRValueID value,
                                   const std::vector<const IRBasicBlock*>& blocks) const
    {
        for (const IRBasicBlock* b : blocks)
            for (const auto& use : b->instructions) {
                if (!use) continue;
                for (IRValueID operand : use->operands)
                    if (operand == value && !use->shortCircuitRhs) return false;
            }
        return true;
    }

    // Admits comparison-only roots for lowering; this is not a speculative
    // predicate. Returns true when a remaining unsafe root requires refusal.
    bool classifyShortCircuitRoots(
        const std::vector<const IRBasicBlock*>& blocks)
    {
        comparisonTreeMemo_.clear();
        for (const IRBasicBlock* b : blocks) {
            for (const auto& instPtr : b->instructions) {
                if (!instPtr ||
                    (instPtr->op != IROp::LogicalAnd &&
                     instPtr->op != IROp::LogicalOr) ||
                    instPtr->operands.size() < 2)
                    continue;
                std::unordered_set<IRValueID> seen;
                if (!valueDependsOnUnsafeSqrt(instPtr->operands[1], seen))
                    continue;
                // The measured eager shape combines COMPARISONS, never a
                // potentially non-finite root value multiplied by zero.
                if (profile_ != GeneralProfile::Fragment ||
                    !isComparisonTree(instPtr->operands[0]) ||
                    !isComparisonTree(instPtr->operands[1]))
                    return true;
                std::vector<IRValueID> pending{instPtr->operands[1]};
                seen.clear();
                while (!pending.empty()) {
                    const IRValueID value = pending.back();
                    pending.pop_back();
                    if (!seen.insert(value).second) continue;
                    const auto it = defMap_.find(value);
                    if (it == defMap_.end() || !it->second) continue;
                    const IRInstruction& def = *it->second;
                    std::unordered_set<IRValueID> dependent;
                    // The top comparison may be shared: every consumer gets
                    // its already-normalized boolean, never the raw root.
                    // A value shared only among short-circuit RHS users is
                    // not an ordinary use: each of those RHS trees passes
                    // this same classification (2xbrz/3xbrz: one IsPixEqual
                    // sqrt in three && RHSs once their literals share ids).
                    // Nor is a shared COMPARISON anywhere in the tree: like
                    // the top one, every consumer reads its 0/1 result.
                    if (value != instPtr->operands[1] &&
                        valueDependsOnUnsafeSqrt(value, dependent) &&
                        useCount_[value] != 1 &&
                        !isComparisonValue(value) &&
                        !usedOnlyInShortCircuitRhs(value, blocks))
                        return true; // Do not change an ordinary shared use.
                    if (def.op == IROp::Sqrt && def.shortCircuitRhs) {
                        if (def.resultType.componentCount() != 1) return true;
                    }
                    pending.insert(pending.end(), def.operands.begin(), def.operands.end());
                }
                comparisonLogicalValues_.insert(instPtr->result);
            }
        }
        return false;
    }

    // CF-1a (design note docs/design/shader-compiler-control-flow.md):
    // a forward-only structured CFG runs UNCONDITIONALLY — both arms
    // always execute, joins are already select instructions inserted
    // by the frontend at the merge blocks — so flattening is a
    // topological order over the blocks with the branch terminators
    // dropped.  Everything predication cannot yet express refuses
    // loudly here rather than lowering wrong:
    //   - back-edges (loops) — no honest unconditional schedule exists;
    //   - output stores off the exit block — an off-path store would
    //     commit a value the branch was supposed to suppress;
    //   - multiple (or zero) return blocks, unterminated blocks,
    //     branches to unknown blocks, unreachable non-empty blocks —
    //     shapes the frontend does not emit, refused rather than
    //     assumed away.
    // Successor edges are derived from the branch instructions
    // themselves, not from IRBasicBlock's successor vectors: the
    // instruction stream is what gets emitted, so it is what gets
    // trusted.  Returns false with the refusal recorded.
    bool flattenBlockOrder(std::vector<const IRBasicBlock*>& order)
    {
        std::vector<const IRBasicBlock*> blocks;
        for (const auto& b : entry_.blocks)
            if (b) blocks.push_back(b.get());

        auto refuse = [&](const std::string& what) {
            program_.diagnostics.push_back("nv40-general: " + what);
            program_.loweringFailed = true;
            return false;
        };

        for (const IRBasicBlock* b : blocks)
            for (const auto& instPtr : b->instructions)
                if (instPtr && instPtr->result != InvalidIRValue)
                    defMap_[instPtr->result] = instPtr.get();

        if (classifyShortCircuitRoots(blocks)) {
            return refuse(
                "short-circuit logical RHS with sqrt/rsqrt is not "
                "lowered; refusing rather than eagerly evaluating it");
        }

        if (blocks.size() <= 1) {
            order = blocks;
            return true;
        }
        flattened_ = true;

        std::unordered_map<std::string, const IRBasicBlock*> byName;
        for (const IRBasicBlock* b : blocks)
            byName[b->name] = b;

        std::unordered_map<const IRBasicBlock*,
                           std::vector<const IRBasicBlock*>> succs;
        const IRBasicBlock* exitBlock = nullptr;
        std::vector<const IRBasicBlock*> returnBlocks;
        for (const IRBasicBlock* b : blocks) {
            bool terminated = false;
            for (const auto& instPtr : b->instructions) {
                if (!instPtr) continue;
                const IRInstruction& inst = *instPtr;
                if (terminated)
                    return refuse("block '" + b->name +
                                  "' has instructions past its terminator; refusing");
                switch (inst.op) {
                case IROp::Branch:
                case IROp::CondBranch: {
                    terminated = true;
                    // targetName is "then,else" for brc, "target" for br.
                    const std::string& t = inst.targetName;
                    size_t start = 0;
                    while (true) {
                        const size_t comma = t.find(',', start);
                        const std::string name =
                            comma == std::string::npos
                                ? t.substr(start)
                                : t.substr(start, comma - start);
                        auto it = byName.find(name);
                        if (it == byName.end())
                            return refuse("branch to unknown block '" +
                                          name + "'; refusing");
                        succs[b].push_back(it->second);
                        if (comma == std::string::npos) break;
                        start = comma + 1;
                    }
                    break;
                }
                case IROp::Return:
                    terminated = true;
                    if (!exitBlock)
                        exitBlock = b;
                    returnBlocks.push_back(b);
                    break;
                default:
                    break;
                }
            }
            if (!terminated)
                return refuse("block '" + b->name +
                              "' has no terminator; refusing");
        }
        if (profile_ == GeneralProfile::Fragment) {
            // Both arms returning can leave a synthetic missing-return
            // merge: Undef, Return undef. It is not a third live return.
            // Validate all terminators above first, and drop only this exact
            // unreachable placeholder, never meaningful unreachable work.
            std::unordered_set<const IRBasicBlock*> reachable;
            std::vector<const IRBasicBlock*> work{blocks.front()};
            while (!work.empty()) {
                const IRBasicBlock* b = work.back();
                work.pop_back();
                if (!reachable.insert(b).second) continue;
                for (const IRBasicBlock* nb : succs[b]) work.push_back(nb);
            }
            std::unordered_set<const IRBasicBlock*> stubs;
            for (const IRBasicBlock* b : blocks) {
                if (reachable.count(b) || b->instructions.size() != 2) continue;
                const IRInstruction* undef = b->instructions[0].get();
                const IRInstruction* ret = b->instructions[1].get();
                if (undef && ret && undef->op == IROp::Undef &&
                    undef->operands.empty() && undef->result != InvalidIRValue &&
                    ret->op == IROp::Return && ret->operands.size() == 1 &&
                    ret->operands[0] == undef->result &&
                    useCount_[undef->result] == 1)
                    stubs.insert(b);
            }
            const auto isStub = [&](const IRBasicBlock* b) { return stubs.count(b) != 0; };
            blocks.erase(std::remove_if(blocks.begin(), blocks.end(), isStub), blocks.end());
            returnBlocks.erase(std::remove_if(returnBlocks.begin(), returnBlocks.end(), isStub), returnBlocks.end());
            exitBlock = returnBlocks.empty() ? nullptr : returnBlocks.front();
        }
        if (!exitBlock)
            return refuse("control flow has no return block; refusing");

        const bool multipleReturns = returnBlocks.size() > 1;
        if (multipleReturns &&
            tryPrepareMergedReturnSelect(blocks, succs, returnBlocks, order))
            return true;

        // Off-exit stores.  In a flattened program every block executes,
        // so a store that the original control flow could SKIP commits a
        // value the branch was meant to suppress.  Refusing all of them
        // was the first slice's bound; a store the flow cannot skip is
        // safe, and that is a reachability question with an answer:
        //
        //   b is on EVERY path from entry to exit
        //     <=>  removing b disconnects the exit from the entry.
        //
        // Every such block executes on every path in the original
        // program too, so the flattened order commits the same value.
        // And when several store blocks each dominate the exit they are
        // totally ordered by dominance - dominators of a node form a
        // chain - and reverse post-order respects dominance, so the LAST
        // store the flattened program runs is the last one the original
        // would have run, on every path.  `o = c; if (..) discard;
        // o = o*d; if (..) discard; o = o+d;` is that shape.
        //
        // Stated as reachability rather than as a dominator computation
        // on purpose: one graph search per store block, on functions of a
        // handful of blocks, and nothing subtle to get wrong.
        // Blocks that KILL the fragment.  A discard's guard is the
        // reachability condition of its own block (the guard pass proves
        // that), so a fragment that took a path through one of these is
        // killed - which is what makes the second rule below sound.
        std::unordered_set<const IRBasicBlock*> discardBlocks;
        for (const IRBasicBlock* b : blocks)
            for (const auto& instPtr : b->instructions)
                if (instPtr && instPtr->op == IROp::Discard)
                    discardBlocks.insert(b);

        const std::unordered_set<const IRBasicBlock*> exits(
            returnBlocks.begin(), returnBlocks.end());
        if (multipleReturns) {
            // A return on a killed path need not write an output. Retain
            // precisely one surviving exit; this does not select values
            // between several live returns. Guard materialisation precedes
            // if-conversion, which keeps guarded Discard in its own block.
            if (profile_ != GeneralProfile::Fragment || discardBlocks.empty())
                return refuse("more than one return block; refusing");
            std::unordered_set<const IRBasicBlock*> seen;
            std::vector<const IRBasicBlock*> work{blocks.front()};
            size_t survivingReturns = 0;
            const IRBasicBlock* survivingExit = nullptr;
            while (!work.empty()) {
                const IRBasicBlock* cur = work.back();
                work.pop_back();
                if (!seen.insert(cur).second || discardBlocks.count(cur))
                    continue;
                if (exits.count(cur)) {
                    ++survivingReturns;
                    survivingExit = cur;
                }
                for (const IRBasicBlock* nb : succs[cur]) work.push_back(nb);
            }
            if (survivingReturns != 1)
                return refuse("multiple returns require exactly one surviving "
                              "fragment exit; refusing");
            // A missing return after discard is represented as Undef/Return.
            // Ignore only this unobservable placeholder, never an undefined
            // value feeding an output or any other computation.
            for (const IRBasicBlock* b : returnBlocks) {
                if (b == survivingExit || b->instructions.empty()) continue;
                const IRInstruction* ret = b->instructions.back().get();
                if (!ret || ret->op != IROp::Return || ret->operands.size() != 1)
                    continue;
                for (const auto& inst : b->instructions) {
                    if (inst && inst->op == IROp::Undef &&
                        inst->result != InvalidIRValue &&
                        inst->result == ret->operands[0] &&
                        useCount_[inst->result] == 1)
                        killedReturnUndefs_.insert(inst.get());
                }
            }
        }

        const auto reachesExitWithout =
            [&](const IRBasicBlock* removed, bool alsoSkipKills) {
                std::unordered_set<const IRBasicBlock*> seen;
                std::vector<const IRBasicBlock*> work;
                const auto blocked = [&](const IRBasicBlock* b) {
                    return b == removed ||
                           (alsoSkipKills && discardBlocks.count(b) != 0);
                };
                if (!blocked(blocks.front())) {
                    work.push_back(blocks.front());
                    seen.insert(blocks.front());
                }
                while (!work.empty()) {
                    const IRBasicBlock* cur = work.back();
                    work.pop_back();
                    if (exits.count(cur)) return true;
                    for (const IRBasicBlock* nb : succs[cur]) {
                        if (blocked(nb)) continue;
                        if (seen.insert(nb).second) work.push_back(nb);
                    }
                }
                return false;
            };

        for (const IRBasicBlock* b : blocks) {
            if (!multipleReturns && b == exitBlock) continue;
            bool stores = false;
            for (const auto& instPtr : b->instructions) {
                if (!instPtr) continue;
                if (instPtr->op == IROp::StoreOutput ||
                    instPtr->op == IROp::StoreVarying)
                    stores = true;
            }
            if (!stores) continue;
            if (!reachesExitWithout(b, false))
                continue;   // unskippable: on every path to the exit
            // Skippable, and still safe when every path that MISSES it is
            // killed: such a fragment never reaches the framebuffer, so
            // the value the flattened program commits to it is not
            // observed, and every SURVIVING fragment took the store.
            // `if (a) { o = ..; } else { discard; }` is that shape.
            //
            // It generalises to several stores without extra argument:
            // when every store block for the program is either
            // unskippable or kill-covered, every survivor visited all of
            // them, and reverse post-order restricted to those blocks is
            // the order the survivor visited them in - so the last store
            // the flattened program runs is the last one the original
            // would have run for that fragment.
            if (!reachesExitWithout(b, true))
                continue;
            return refuse(
                "output store in block '" + b->name +
                "' the control flow can skip on a path that is not "
                "killed; refusing");
        }

        // Iterative DFS from the entry block (blocks[0] by contract).
        // Reverse post-order of a DAG is a topological order, and a
        // grey-node revisit is a back-edge, i.e. a loop.  Definitions
        // dominate uses in this IR, and a dominator precedes its
        // dominatee in every topological order, so emission in this
        // order never reads an unresolved value.
        std::unordered_map<const IRBasicBlock*, int> color;  // 0 white, 1 grey, 2 black
        std::vector<const IRBasicBlock*> post;
        struct Frame { const IRBasicBlock* b; size_t next; };
        std::vector<Frame> stack;
        stack.push_back({blocks.front(), 0});
        color[blocks.front()] = 1;
        while (!stack.empty()) {
            const Frame f = stack.back();
            const auto& ss = succs[f.b];
            if (f.next < ss.size()) {
                stack.back().next = f.next + 1;
                const IRBasicBlock* nb = ss[f.next];
                int& c = color[nb];
                if (c == 1)
                    return refuse(
                        "control flow has a back-edge (loop); refusing");
                if (c == 0) {
                    c = 1;
                    stack.push_back({nb, 0});
                }
            } else {
                color[f.b] = 2;
                post.push_back(f.b);
                stack.pop_back();
            }
        }
        for (const IRBasicBlock* b : blocks) {
            if (color[b] == 2) continue;
            for (const auto& instPtr : b->instructions)
                if (instPtr)
                    return refuse("unreachable block '" + b->name +
                                  "' has instructions; refusing");
        }
        order.assign(post.rbegin(), post.rend());
        // Return emits nothing. With kill-covered terminal arms the final
        // scheduled block may be a killed exit; all survivors still visited
        // every output store, as proved above. Keep the old single-exit check.
        if (!multipleReturns && order.back() != exitBlock)
            return refuse(
                "return block is not the control-flow sink; refusing");
        return true;
    }

    bool tryPrepareMergedReturnSelect(
        const std::vector<const IRBasicBlock*>& blocks,
        const std::unordered_map<const IRBasicBlock*,
                                 std::vector<const IRBasicBlock*>>& succs,
        const std::vector<const IRBasicBlock*>& returnBlocks,
        std::vector<const IRBasicBlock*>& order)
    {
        if (profile_ != GeneralProfile::Fragment || returnBlocks.size() != 2)
            return false;

        const IRBasicBlock* entry = blocks.front();
        if (entry->instructions.empty())
            return false;
        const IRInstruction* term = entry->instructions.back().get();
        if (!term || term->op != IROp::CondBranch ||
            term->operands.empty())
            return false;

        auto succIt = succs.find(entry);
        if (succIt == succs.end() || succIt->second.size() != 2)
            return false;
        const IRBasicBlock* trueBlock = succIt->second[0];
        const IRBasicBlock* falseBlock = succIt->second[1];

        const IRBasicBlock* tailEntry = nullptr;
        const IRBasicBlock* earlyReturnBlock = nullptr;
        bool earlyOnTrue = false;
        const IRInstruction* earlyStore = singleReturnStore(trueBlock);
        if (earlyStore && blockSuccs(succs, trueBlock).empty()) {
            earlyReturnBlock = trueBlock;
            tailEntry = falseBlock;
            earlyOnTrue = true;
        } else {
            earlyStore = singleReturnStore(falseBlock);
            if (!earlyStore || !blockSuccs(succs, falseBlock).empty())
                return false;
            earlyReturnBlock = falseBlock;
            tailEntry = trueBlock;
        }

        const IRBasicBlock* tailReturnBlock =
            returnBlocks[0] == earlyReturnBlock ? returnBlocks[1]
                                                : returnBlocks[0];
        if (!tailReachableOnly(succs, tailEntry, tailReturnBlock,
                               earlyReturnBlock))
            return false;

        const IRInstruction* tailStore = singleReturnStore(tailReturnBlock);
        if (!tailStore || !sameOutputSemantic(earlyStore, tailStore))
            return false;
        if (hasOtherOutputStores(blocks, earlyStore, tailStore))
            return false;
        if (!buildFlatDagOrder(blocks, succs, order))
            return false;

        mergedReturnSelect_ = MergedReturnSelect{
            term->operands[0],
            earlyOnTrue ? earlyStore : tailStore,
            earlyOnTrue ? tailStore : earlyStore};
        return true;
    }

    static const std::vector<const IRBasicBlock*>& blockSuccs(
        const std::unordered_map<const IRBasicBlock*,
                                 std::vector<const IRBasicBlock*>>& succs,
        const IRBasicBlock* b)
    {
        static const std::vector<const IRBasicBlock*> empty;
        auto it = succs.find(b);
        return it != succs.end() ? it->second : empty;
    }

    static bool tailReachableOnly(
        const std::unordered_map<const IRBasicBlock*,
                                 std::vector<const IRBasicBlock*>>& succs,
        const IRBasicBlock* start,
        const IRBasicBlock* target,
        const IRBasicBlock* forbidden)
    {
        std::unordered_set<const IRBasicBlock*> seen;
        std::vector<const IRBasicBlock*> work;
        if (!start || !target || start == forbidden)
            return false;
        work.push_back(start);
        seen.insert(start);
        bool reachedTarget = false;
        while (!work.empty()) {
            const IRBasicBlock* cur = work.back();
            work.pop_back();
            if (cur == forbidden)
                return false;
            if (cur == target)
                reachedTarget = true;
            for (const IRBasicBlock* nb : blockSuccs(succs, cur)) {
                if (seen.insert(nb).second)
                    work.push_back(nb);
            }
        }
        return reachedTarget;
    }

    static bool hasOtherOutputStores(
        const std::vector<const IRBasicBlock*>& blocks,
        const IRInstruction* first,
        const IRInstruction* second)
    {
        for (const IRBasicBlock* b : blocks) {
            for (const auto& instPtr : b->instructions) {
                const IRInstruction* inst = instPtr.get();
                if (!inst || inst == first || inst == second)
                    continue;
                if (inst->op == IROp::StoreOutput ||
                    inst->op == IROp::StoreVarying)
                    return true;
            }
        }
        return false;
    }

    static bool buildFlatDagOrder(
        const std::vector<const IRBasicBlock*>& blocks,
        const std::unordered_map<const IRBasicBlock*,
                                 std::vector<const IRBasicBlock*>>& succs,
        std::vector<const IRBasicBlock*>& order)
    {
        std::unordered_map<const IRBasicBlock*, int> color;
        std::vector<const IRBasicBlock*> post;
        struct Frame { const IRBasicBlock* b; size_t next; };
        std::vector<Frame> stack;
        stack.push_back({blocks.front(), 0});
        color[blocks.front()] = 1;
        while (!stack.empty()) {
            const Frame f = stack.back();
            const auto& ss = blockSuccs(succs, f.b);
            if (f.next < ss.size()) {
                stack.back().next = f.next + 1;
                const IRBasicBlock* nb = ss[f.next];
                int& c = color[nb];
                if (c == 1)
                    return false;
                if (c == 0) {
                    c = 1;
                    stack.push_back({nb, 0});
                }
            } else {
                color[f.b] = 2;
                post.push_back(f.b);
                stack.pop_back();
            }
        }
        for (const IRBasicBlock* b : blocks) {
            if (color[b] == 2) continue;
            for (const auto& instPtr : b->instructions)
                if (instPtr)
                    return false;
        }
        // The frontend can CSE identical expressions across sibling arms,
        // leaving the single definition in the arm it emitted first.  For
        // merged returns every reachable block is executed anyway, so keep
        // that IR emission order after proving the graph is reachable and
        // acyclic instead of choosing a sibling order from DFS.
        order = blocks;
        return true;
    }

    const IRInstruction* singleReturnStore(const IRBasicBlock* block) const
    {
        if (!block || block->instructions.size() < 2)
            return nullptr;
        const IRInstruction* term = block->instructions.back().get();
        if (!term || term->op != IROp::Return)
            return nullptr;
        const IRInstruction* store = nullptr;
        for (size_t i = 0; i + 1 < block->instructions.size(); ++i) {
            const IRInstruction* inst = block->instructions[i].get();
            if (!inst)
                return nullptr;
            if (inst->op == IROp::Branch || inst->op == IROp::CondBranch ||
                inst->op == IROp::Return || inst->op == IROp::StoreVarying ||
                inst->op == IROp::Discard)
                return nullptr;
            if (inst->op != IROp::StoreOutput)
                continue;
            if (store || inst->operands.size() != 1)
                return nullptr;
            if (i + 2 != block->instructions.size())
                return nullptr;
            store = inst;
        }
        return store;
    }

    static bool sameOutputSemantic(const IRInstruction* a,
                                   const IRInstruction* b)
    {
        if (!a || !b) return false;
        if (a->semanticIndex != b->semanticIndex) return false;
        if (a->semanticName.size() != b->semanticName.size()) return false;
        for (size_t i = 0; i < a->semanticName.size(); ++i) {
            char ca = a->semanticName[i];
            char cb = b->semanticName[i];
            if (ca >= 'a' && ca <= 'z') ca = char(ca - 'a' + 'A');
            if (cb >= 'a' && cb <= 'z') cb = char(cb - 'a' + 'A');
            if (ca != cb) return false;
        }
        return true;
    }

    static int componentRankFromMask(int mask)
    {
        switch (mask) {
        case 0x1: return 0;
        case 0x2: return 1;
        case 0x4: return 2;
        case 0x8: return 3;
        default: return 0;
        }
    }

    void renumberSourceIndices()
    {
        if (profile_ != GeneralProfile::Vertex || program_.instrs.empty())
            return;

        struct RankedInstr
        {
            size_t index = 0;
            int category = 0;
            int primary = 0;
            int secondary = 0;
        };

        std::vector<RankedInstr> ranked;
        ranked.reserve(program_.instrs.size());

        size_t i = 0;
        int matvecGroup = 0;
        while (i < program_.instrs.size()) {
            const VInstr& vi = program_.instrs[i];
            const bool isMatVecGroup =
                i + 3 < program_.instrs.size() &&
                vi.op == VOp::Dp4 &&
                vi.dst.writemask == 0x8 &&
                program_.instrs[i + 1].op == VOp::Dp4 &&
                program_.instrs[i + 1].dst.index == vi.dst.index &&
                program_.instrs[i + 1].dst.writemask == 0x4 &&
                program_.instrs[i + 2].op == VOp::Dp4 &&
                program_.instrs[i + 2].dst.index == vi.dst.index &&
                program_.instrs[i + 2].dst.writemask == 0x2 &&
                program_.instrs[i + 3].op == VOp::Dp4 &&
                program_.instrs[i + 3].dst.index == vi.dst.index &&
                program_.instrs[i + 3].dst.writemask == 0x1;
            if (isMatVecGroup) {
                for (int row = 0; row < 4; ++row) {
                    RankedInstr item;
                    item.index = i + static_cast<size_t>(row);
                    item.category = 0;
                    item.primary = -matvecGroup;
                    item.secondary = componentRankFromMask(
                        program_.instrs[item.index].dst.writemask);
                    ranked.push_back(item);
                }
                ++matvecGroup;
                i += 4;
                continue;
            }

            RankedInstr item;
            item.index = i;
            item.category = (vi.op == VOp::Mov && vi.dst.output) ? 1 : 2;
            item.primary = (item.category == 1)
                ? vertexOutputPriority(vi.dst.index)
                : static_cast<int>(i);
            ranked.push_back(item);
            ++i;
        }

        std::stable_sort(ranked.begin(), ranked.end(),
                         [](const RankedInstr& a, const RankedInstr& b) {
                             if (a.category != b.category)
                                 return a.category < b.category;
                             if (a.primary != b.primary)
                                 return a.primary < b.primary;
                             if (a.secondary != b.secondary)
                                 return a.secondary < b.secondary;
                             return a.index < b.index;
                         });

        for (size_t seq = 0; seq < ranked.size(); ++seq)
            program_.instrs[ranked[seq].index].sourceIndex = static_cast<int>(seq);
    }

    // What formFragmentIfBlocks needs to know of the IR.
    void noteBranches(const IRInstruction& inst, size_t from)
    {
        for (size_t i = from; i < program_.instrs.size(); ++i) {
            VInstr& vi = program_.instrs[i];
            if (readsNeighbours(vi.op) && !inst.arms.empty()) {
                vi.arms = static_cast<int>(branchArms_.size());
                branchArms_.push_back(inst.arms);
            }
            if (vi.op == VOp::SelPred && inst.op == IROp::Select) {
                vi.joinCond = inst.operands[0];
                vi.branch = inst.branch;
            }
        }
    }

    // Every texture read and derivative: an implicit level of detail comes from
    // the pixels next to this one.
    static bool readsNeighbours(VOp op)
    {
        return op == VOp::Tex || op == VOp::Txp || op == VOp::TexBias || op == VOp::TexLod ||
               op == VOp::TexGrad || op == VOp::Ddx || op == VOp::Ddy;
    }

    // Forms real IF blocks from the predicated selects of one condition
    // (docs/design/shader-compiler-branches.md, section 3).  A calculation
    // moves into an arm when everything that depends on it is in that arm.
    void formFragmentIfBlocks()
    {
        if (ifBlocks_ == 0 || profile_ != GeneralProfile::Fragment) return;
        for (const VInstr& vi : program_.instrs)
            if (isRegionBoundary(vi.op)) return;      // no block around or inside a loop yet
        // From the end: the join of an outer branch comes after those inside it.
        for (size_t last = program_.instrs.size(); last-- > 0;)
            if (isJoin(program_.instrs[last]))
                if (const size_t added = formIfBlock(last)) {
                    ++ifBlocksFormed_;
                    last += added;                    // the arms may hold blocks of their own
                }
    }

    static bool isJoin(const VInstr& vi)
    {
        return vi.op == VOp::SelPred && vi.joinCond != InvalidIRValue && !vi.selPerLane && !vi.selCcPreset &&
               vi.predicate == 0 && !vi.ccUpdate && !vi.dst.none && !vi.dst.output && !vi.dst.address;
    }

    static bool sameSource(const VSrc& a, const VSrc& b)
    {
        return a.kind == b.kind && a.index == b.index && a.fp16 == b.fp16 && a.neg == b.neg && a.abs == b.abs &&
               a.swizzle == b.swizzle && a.literal == b.literal;
    }

    // Operations of the source: a fused multiply-add is two, a copy is none
    // (most are loads of an input or a constant that go into their reader).
    static int branchWork(const VInstr& vi)
    {
        if (vi.op == VOp::Mov) return 0;
        return vi.op == VOp::Mad || vi.op == VOp::SelPred || vi.op == VOp::Ftoi ? 2 : 1;
    }

    // The block of the selects that can stand where `last` stands.  Returns how
    // many instructions longer the program is up to the end of the block, or 0
    // if there is no block.
    size_t formIfBlock(size_t last)
    {
        auto& code = program_.instrs;
        const VSrc cond = code[last].srcs[0];
        const auto writesTemp = [](const VInstr& vi) { return !vi.dst.none && !vi.dst.output && !vi.dst.address; };
        const auto reads = [](const VInstr& vi, int reg) {
            return std::any_of(vi.srcs.begin(), vi.srcs.end(),
                               [&](const VSrc& s) { return s.kind == VSrcKind::Temp && s.index == reg; });
        };
        // b must stay behind a: read after write, write after read or write.
        const auto depends = [&](const VInstr& a, const VInstr& b) {
            if (writesTemp(a) && (reads(b, a.dst.index) || (writesTemp(b) && b.dst.index == a.dst.index))) return true;
            return writesTemp(b) && reads(a, b.dst.index);
        };

        size_t begin = last;
        while (begin > 0 && !isRegionBoundary(code[begin - 1].op)) --begin;

        // 1. The selects of the join.
        std::vector<size_t> joins{last};
        for (size_t i = last; i-- > begin;) {
            const VInstr& vi = code[i];
            // The condition must be the same value for all of them.
            if (cond.kind == VSrcKind::Temp && writesTemp(vi) && vi.dst.index == cond.index) break;
            if (!isJoin(vi) || vi.joinCond != code[last].joinCond || !sameSource(vi.srcs[0], cond)) continue;
            bool free = true;
            for (size_t j = i + 1; j <= last && free; ++j) free = !depends(vi, code[j]);
            if (free) joins.push_back(i);
        }
        std::reverse(joins.begin(), joins.end());
        // Each result is a register that nothing used before.
        for (size_t i = 0; i < joins.size();) {
            const int reg = code[joins[i]].dst.index;
            bool fresh = !(cond.kind == VSrcKind::Temp && cond.index == reg);
            for (size_t j = 0; j <= last && fresh; ++j)
                fresh = !(reads(code[j], reg) || (j != joins[i] && writesTemp(code[j]) && code[j].dst.index == reg));
            if (fresh) ++i;
            else joins.erase(joins.begin() + static_cast<std::ptrdiff_t>(i));
        }
        if (joins.empty() || joins.back() != last) return 0;

        // 2. The arms, backwards: all that depends on an instruction comes after it.
        enum : char { Outside, True, False, Join };
        std::vector<char> place(code.size(), Outside);
        std::set<int> branches;
        for (const size_t j : joins) {
            place[j] = Join;
            if (code[j].branch != 0) branches.insert(code[j].branch);
        }
        bool killBehind = false;
        std::array<int, 4> work{}, count{};
        for (size_t i = last; i-- > begin;) {
            const VInstr& vi = code[i];
            if (place[i] == Join) continue;
            if (vi.op == VOp::Kil) { killBehind = true; continue; }
            if (!writesTemp(vi) || vi.ccUpdate || vi.predicate != 0 || vi.dst.outputPin || vi.stubCoIssuePartner ||
                vi.stubFenceBefore || vi.stubFenceBrBefore)
                continue;
            char side = Outside;
            bool ok = true, read = false;
            for (size_t j = i + 1; j < code.size() && ok; ++j) {
                if (!depends(vi, code[j])) continue;
                const bool reader = reads(code[j], vi.dst.index);
                if (j > last) { ok = !reader; continue; }     // a later write stays behind it
                char where = place[j];
                if (where == Join) {
                    const auto from = [&](int n) {
                        const VSrc& s = code[j].srcs[n];
                        return s.kind == VSrcKind::Temp && s.index == vi.dst.index;
                    };
                    where = from(0) || from(1) == from(2) ? Outside : from(1) ? True : False;
                }
                ok = where != Outside && (side == Outside || side == where);
                side = where;
                read = read || reader;
            }
            if (!ok || !read) continue;
            if (readsNeighbours(vi.op) &&
                (readsHaveEffect_ || killBehind || vi.arms < 0 ||
                 std::none_of(branchArms_[static_cast<size_t>(vi.arms)].begin(),
                              branchArms_[static_cast<size_t>(vi.arms)].end(), [&](const std::pair<int, bool>& arm) {
                     return branches.count(arm.first) != 0 && arm.second == (side == True);
                 })))
                continue;
            place[i] = side;
            work[side] += branchWork(vi);
            ++count[side];
        }
        if (count[True] + count[False] == 0) return 0;

        // 3. Does it pay?  The limit of the established compiler for now; the cost
        // of an IF on the PS3 is not measured yet.
        constexpr int kLeastWork = 40;
        if (ifBlocks_ < 2 && work[True] + work[False] < kLeastWork) return 0;

        // 4. Write it.  An output is not written inside a block: such a join goes
        // to a register of its own, which is copied behind the end.
        std::vector<VInstr> stores;
        for (const size_t j : joins) {
            if (!code[j].dst.outputPin) continue;
            VInstr store;
            store.dst = code[j].dst;
            store.srcs[0].kind = VSrcKind::Temp;
            store.srcs[0].index = nextVReg_++;
            store.srcs[0].fp16 = code[j].dst.fp16;
            if (code[j].dst.fp16) program_.vregToFp16[store.srcs[0].index] = true;
            code[j].dst.index = store.srcs[0].index;
            code[j].dst.outputPin = false;
            code[j].dst.preferredPhys = -1;
            stores.push_back(store);
        }
        const bool both = count[True] != 0 && count[False] != 0;
        const char first = count[True] != 0 ? True : False, second = first == True ? False : True;
        std::vector<VInstr> out;
        const auto put = [&](char side) {
            for (size_t i = begin; i < last; ++i)
                if (place[i] == side) out.push_back(code[i]);
        };
        const auto take = [&](char side) {
            for (const size_t j : joins) {
                // Only what the emission of a select uses: it does not round a
                // half value that lies in a full register, so this does not.
                VInstr mov;
                mov.dst = code[j].dst;
                mov.sat = code[j].sat;
                mov.srcs[0] = code[j].srcs[side == True ? 1 : 2];
                out.push_back(mov);
            }
        };
        const auto marker = [&](VOp op) {
            VInstr m;
            m.op = op;
            m.dst.none = true;
            m.dst.index = -1;
            m.dst.writemask = op == VOp::IfBegin ? 0x1 : 0;
            if (op == VOp::IfBegin) {
                m.srcs[0] = cond;
                m.killTestEq = first == False;
            }
            out.push_back(m);
        };
        put(Outside);
        if (!both) take(second);
        marker(VOp::IfBegin);
        put(first);
        take(first);
        if (both) {
            marker(VOp::IfElse);
            put(second);
            take(second);
        }
        marker(VOp::IfEnd);
        out.insert(out.end(), stores.begin(), stores.end());
        const size_t was = last + 1 - begin, now = out.size();
        code.erase(code.begin() + static_cast<std::ptrdiff_t>(begin), code.begin() + static_cast<std::ptrdiff_t>(last + 1));
        code.insert(code.begin() + static_cast<std::ptrdiff_t>(begin), out.begin(), out.end());
        return now - was;
    }

    void applyOrderingPass()
    {
        if ((profile_ != GeneralProfile::Vertex &&
             profile_ != GeneralProfile::Fragment) ||
            program_.instrs.size() < 2)
            return;

        const bool dumpOrder = std::getenv("RSX_DUMP_ORDER") != nullptr;
        if (dumpOrder) {
            for (size_t i = 0; i < program_.instrs.size(); ++i) {
                const VInstr& vi = program_.instrs[i];
                std::fprintf(stderr, "pre[%zu] op=%d dstOut=%d dstIdx=%d mask=%x src0=%d/%d src1=%d/%d src2=%d/%d\n",
                             i,
                             static_cast<int>(vi.op),
                             vi.dst.output ? 1 : 0,
                             vi.dst.index,
                             vi.dst.writemask,
                             static_cast<int>(vi.srcs[0].kind), vi.srcs[0].index,
                             static_cast<int>(vi.srcs[1].kind), vi.srcs[1].index,
                             static_cast<int>(vi.srcs[2].kind), vi.srcs[2].index);
            }
        }

        struct Node
        {
            size_t index = 0;
            int readyTime = 0;
            int bankA = 0;
            int bankB = 0;
            bool resourceOverflow = false;
            bool schedulableNow = true;
            int slack = 0;
            int sourceIndex = 0;
            int demandOrder = std::numeric_limits<int>::max();
        };

        const auto better = [](const Node& a, const Node& b) {
            if (a.bankA != b.bankA) return a.bankA < b.bankA;
            if (a.bankB != b.bankB) return a.bankB < b.bankB;
            if (a.resourceOverflow != b.resourceOverflow)
                return !a.resourceOverflow && b.resourceOverflow;
            if (a.schedulableNow != b.schedulableNow)
                return a.schedulableNow && !b.schedulableNow;
            if (a.demandOrder != b.demandOrder)
                return a.demandOrder < b.demandOrder;
            if (a.slack != b.slack) return a.slack < b.slack;
            return a.sourceIndex > b.sourceIndex;
        };

        // FP-specific latency deferred until an FP dependency-chain fixture
        // constrains it.
        const auto latencyFor = [&](const VInstr& vi) {
            switch (vi.op) {
            case VOp::Tex:
            case VOp::Txp:
            case VOp::TexBias:
            case VOp::TexLod:
            case VOp::TexGrad:
            case VOp::Txl:
            case VOp::Lit:
                return 4;
            case VOp::Dp4:
                return 4;
            case VOp::Lg2:
            case VOp::Ex2:
            case VOp::Rcp:
            case VOp::Sin:
            case VOp::Cos:
            case VOp::DivSqrt:
            case VOp::Nrm:
            case VOp::DivR:
                return 4;
            case VOp::Rsq:
                return 3;
            case VOp::Dp2:
            case VOp::Dp3:
                return 2;
            case VOp::Mul:
            case VOp::Mad:
            case VOp::Mov:
            case VOp::Min:
            case VOp::Max:
            case VOp::Frc:
            case VOp::Flr:
            case VOp::Ssg:
            case VOp::Sge:
            case VOp::Slt:
            case VOp::Sgt:
            case VOp::Sle:
            case VOp::Seq:
            case VOp::Sne:
            case VOp::SelPred:
            case VOp::Sfl:
                return 1;
            case VOp::Add:
                return 4;
            }
            return 1;
        };

        const auto sourceBankPressure = [&](const VInstr& vi) {
            if (profile_ == GeneralProfile::Fragment)
                return std::pair<int, int>{0, 0};
            const int bankA = 0;
            const int bankB = vi.dst.output ? 1 : 0;
            return std::pair<int, int>{bankA, bankB};
        };

        const size_t n = program_.instrs.size();
        std::vector<int> indegree(n, 0);
        std::vector<std::vector<size_t>> consumers(n);

        // Dependency edges, per register, over ALL writers and readers.
        //
        // The previous form kept ONE producer per temp register
        // (`tempProducer[reg] = i`) and gave a consumer a RAW edge to that
        // single most-recent write.  A vector built lane by lane is SEVERAL
        // partial-writemask writes to the SAME register - exactly what
        // lowerVecConstruct emits - so a consumer was constrained only by
        // the LAST lane write, and every earlier lane was free to be
        // scheduled BELOW the instruction that reads it.
        //
        // Measured on test_02_add (scheduler-partial-write-raw): `float3 result = col1 +
        // col2` had its ADD emitted at instruction 11 while col2.y was
        // written at 15 and col1.x at the last instruction, so the sum read
        // stale registers and the shader rendered a near-constant colour.
        // On the corpus this repaired 9 shaders to pixel-identical against
        // the established compiler and moved none of the 27 that already matched.
        //
        // It also explains WHICH shaders were wrong: an op that writes its
        // whole result in one instruction has a single producer and cannot
        // lose an edge, while anything that computes a SCALAR and places it
        // into a lane (dot products, sin/cos/pow) is a partial write.
        // Vertex outputs live in their own register file; give them a key
        // space that cannot collide with a temp index.
        constexpr int kOutputKeyBase = 1 << 16;
        constexpr int kConditionKey = 2 << 16;
        // The ADDRESS registers, as one key: ARL writes, a relative read
        // reads.  One key for both A0 and A1 and for every lane - the
        // established compiler keeps every ARL ahead of every relative read that
        // follows it in source order, and a lane-precise model would buy
        // reorderings the established compiler never shows (dynamic-uniform-array-index).
        constexpr int kAddressKey = 3 << 16;
        std::unordered_map<int, std::vector<size_t>> writers, readers;
        const auto link = [&](size_t from, size_t to) {
            // A self-edge is FATAL, not merely redundant: indegree never
            // reaches zero, the node is never ready, and the scheduling
            // loop below can make no progress.  It arises whenever an
            // instruction reads and writes the same register (`ADD R0.x,
            // R0, R1` - most of the sin/cos and dot-product lowerings),
            // because the read is recorded before the WAR walk below.
            if (from == to)
                return;
            auto& deps = consumers[from];
            if (std::find(deps.begin(), deps.end(), to) == deps.end()) {
                deps.push_back(to);
                ++indegree[to];
            }
        };

        const auto readsConditionRegister = [](const VInstr& vi) {
            return vi.predicate != 0 || vi.op == VOp::Kil ||
                   vi.op == VOp::Ftoi || vi.op == VOp::SelPred || vi.op == VOp::Brk ||
                   vi.op == VOp::IfBegin;
        };
        const auto writesConditionRegister = [](const VInstr& vi) {
            return vi.ccUpdate || vi.op == VOp::Kil ||
                   vi.op == VOp::Ftoi || vi.op == VOp::SelPred || vi.op == VOp::Brk;
        };
        // Loop region markers are full barriers: every instruction before one
        // stays before it, every instruction after stays after.
        {
            size_t lastBarrier = n;
            for (size_t i = 0; i < n; ++i) {
                const VOp op = program_.instrs[i].op;
                const bool barrier = isRegionBoundary(op);
                if (lastBarrier != n) link(lastBarrier, i);
                if (barrier) {
                    for (size_t j = (lastBarrier == n ? 0 : lastBarrier); j < i; ++j) link(j, i);
                    lastBarrier = i;
                }
            }
        }
        // With IF blocks a texture read or a derivative stays on its side of
        // each discard (shader-compiler-branches.md, section 4).  Programs
        // without blocks keep the order they have always had.
        if (ifBlocksFormed_ != 0) {
            size_t lastKill = n;
            for (size_t i = 0; i < n; ++i) {
                const VOp op = program_.instrs[i].op;
                if (op == VOp::Kil) {
                    for (size_t j = lastKill == n ? 0 : lastKill; j < i; ++j)
                        if (readsNeighbours(program_.instrs[j].op)) link(j, i);
                    lastKill = i;
                } else if (lastKill != n && readsNeighbours(op)) {
                    link(lastKill, i);
                }
            }
        }

        for (size_t i = 0; i < n; ++i) {
            const VInstr& vi = program_.instrs[i];
            for (const VSrc& src : vi.srcs) {
                if (src.kind != VSrcKind::Temp)
                    continue;
                for (size_t w : writers[src.index])      // RAW
                    link(w, i);
                readers[src.index].push_back(i);
            }
            if (readsConditionRegister(vi)) {
                for (size_t w : writers[kConditionKey])
                    link(w, i);
                readers[kConditionKey].push_back(i);
            }
            if (writesConditionRegister(vi)) {
                for (size_t w : writers[kConditionKey])
                    link(w, i);
                for (size_t r : readers[kConditionKey])
                    link(r, i);
                writers[kConditionKey].push_back(i);
            }
            if (std::any_of(vi.srcs.begin(), vi.srcs.end(),
                            [](const VSrc& s) { return s.relative; })) {
                for (size_t w : writers[kAddressKey])      // RAW
                    link(w, i);
                readers[kAddressKey].push_back(i);
            }
            if (vi.op == VOp::Arl) {
                for (size_t w : writers[kAddressKey])      // WAW
                    link(w, i);
                for (size_t r : readers[kAddressKey])      // WAR
                    link(r, i);
                writers[kAddressKey].push_back(i);
            }
            if (!vi.dst.none && !vi.dst.address) {
                // OUTPUT destinations belong in this graph too, and used
                // to be excluded from it: two stores to the same output
                // were two writes to one register with no edge between
                // them, and the scheduler was free to commit them in
                // either order.  Measured on fp_discard_two_f
                // (post-discard-output-restores): `o = c; if (..) discard; o = o*d; if (..)
                // discard; o = o+d;` emitted all three stores and put the
                // FIRST one last, so every surviving pixel read `o = c`.
                //
                // Outputs get a key space DISJOINT from the temps', in
                // both profiles.  It is tempting to share it on the
                // fragment side, where a destination of OUTPUT n occupies
                // TEMP n on the hardware - but this pass runs BEFORE
                // allocatePhysicalTemps, so `dst.index` here is a VIRTUAL
                // register id and virtual 0 has nothing to do with R0.
                // Sharing the key ordered stores against unrelated
                // virtual registers that happened to be numbered 0, and
                // moved six fragment schedules to constrain nothing.  The
                // physical aliasing is the allocator's question, not the
                // scheduler's.
                const int key = vi.dst.output
                    ? (kOutputKeyBase + vi.dst.index)
                    : vi.dst.index;
                for (size_t w : writers[key]) {
                    // WAW.  For an OUTPUT destination the edge is added
                    // only when the two masks share a lane: a program
                    // assembles an output lane by lane (`oColor.xyz =
                    // ...; oColor.w = 1;`) and those writes commute, so
                    // ordering them would move thirty vertex schedules to
                    // constrain nothing.  Temps keep the unconditional
                    // edge they have always had - tightening that rule is
                    // its own change with its own fence.
                    if (vi.dst.output &&
                        (program_.instrs[w].dst.writemask &
                         vi.dst.writemask) == 0)
                        continue;
                    link(w, i);
                }
                for (size_t r : readers[key])   // WAR
                    link(r, i);
                writers[key].push_back(i);

                // REPEATED STORES TO ONE OUTPUT KEEP PROGRAM ORDER
                // (repeated-output-store).
                //
                // lowerStoreOutput's lane-by-lane branches do not emit a
                // dst.output instruction: they compose the colour into a
                // TEMP and pin it to the output's register.  A program
                // that stores its output more than once therefore has one
                // pinned vreg PER STORE, all landing on the same physical
                // slot, and the graph above - keyed on the virtual
                // register - sees no relation between them at all.  With
                // nothing ordering them, all of the stores are ready at
                // once and the tie-break, which prefers the LATEST
                // instruction in program order, emits them BACKWARDS: the
                // first store wins because it is written last.  Measured
                // on fp_output_stored_thrice_f, which painted its FIRST
                // value where the established compiler paints its third, kills
                // agreeing exactly.
                //
                // The edge is SUPPLEMENTAL, keyed on the pinned slot in
                // the output key space, and the per-vreg tracking above is
                // left exactly as it was: a pinned colour value is still an
                // ordinary temp with ordinary readers, and replacing its
                // key would drop the RAW and WAR edges it needs as one.
                //
                // Same mask rule as a real output store: two writes that
                // share no lane commute, which is what lets a colour be
                // assembled lane by lane without being serialised against
                // itself.
                if (!vi.dst.output && vi.dst.outputPin &&
                    vi.dst.preferredPhys >= 0) {
                    const int slot = vi.dst.fp16 ? (vi.dst.preferredPhys >> 1)
                                                 : vi.dst.preferredPhys;
                    const int pinKey = kOutputKeyBase + slot;
                    for (size_t w : writers[pinKey]) {
                        if ((program_.instrs[w].dst.writemask &
                             vi.dst.writemask) == 0)
                            continue;
                        link(w, i);
                    }
                    writers[pinKey].push_back(i);
                }
            }
        }

        // Demand order is a cost ranking ONLY among dependency-ready nodes.
        // The RAW/WAR/WAW, output and condition-code edges above remain the
        // authority; no operand pairing or floating-point association changes.
        std::vector<int> demandOrder(n, std::numeric_limits<int>::max());
        int killDemandCount = 0;
        if (profile_ == GeneralProfile::Fragment) {
            std::unordered_set<int> singleUse;
            for (const auto& [value, reg] : program_.valueToVReg) {
                if (useCount_[value] == 1)
                    singleUse.insert(reg);
            }
            singleUse.insert(singleUseProductTemps_.begin(), singleUseProductTemps_.end());
            const auto accumulator = [](const VInstr& vi) -> const VSrc* {
                if (vi.op == VOp::Add) return &vi.srcs[0];
                if (vi.op == VOp::Mad) return &vi.srcs[2];
                return nullptr;
            };
            std::vector<size_t> previous(n, n);
            std::vector<int> chainLength(n, 0);
            std::vector<bool> extended(n, false);
            for (size_t i = 0; i < n; ++i) {
                const VSrc* acc = accumulator(program_.instrs[i]);
                if (!acc) continue;
                chainLength[i] = 1;
                if (acc->kind != VSrcKind::Temp || !singleUse.count(acc->index))
                    continue;
                const auto& defs = writers[acc->index];
                const auto& uses = readers[acc->index];
                if (defs.size() != 1 || uses.size() != 1 || defs[0] >= i ||
                    !accumulator(program_.instrs[defs[0]]))
                    continue;
                previous[i] = defs[0];
                chainLength[i] += chainLength[defs[0]];
                extended[defs[0]] = true;
            }

            // Trigger: a left-deep Add/Mad chain with at least two links,
            // each intermediate accumulator having exactly one IR use and
            // one virtual read. Negated Add sources (subtraction) count too.
            // Walk each expression depth-first in source operand order,
            // visiting the prior partial sum before producing the next term.
            // The whole transitive subtree outranks unrelated ready work,
            // which keeps INT_MAX. A shared value with a late non-chain use
            // can therefore live longer; independent expressions move later.
            std::vector<std::vector<size_t>> predecessors(n);
            for (size_t i = 0; i < n; ++i)
                for (size_t next : consumers[i])
                    predecessors[next].push_back(i);
            int nextDemand = 0;
            const auto visit = [&](const auto& self, size_t i) -> void {
                if (demandOrder[i] != std::numeric_limits<int>::max()) return;
                if (previous[i] != n) self(self, previous[i]);
                const VInstr& vi = program_.instrs[i];
                for (const VSrc& src : vi.srcs) {
                    if (src.kind != VSrcKind::Temp) continue;
                    for (size_t def : writers[src.index])
                        if (def < i) self(self, def);
                }
                // Include non-value dependencies without restating their
                // rules. Every original edge points forward in source order.
                for (size_t pred : predecessors[i])
                    if (pred < i) self(self, pred);
                demandOrder[i] = nextDemand++;
            };
            // Prioritize a kill only when finishing it can retire a temporary
            // produced earlier. Literal/input-only kills have no such live
            // range: retain their prior ranking (including the established compiler's
            // output MOV before an unconditional KIL).
            // A predicated node also consumes the preceding CC writer's
            // inputs. Track that value dependency separately from the graph's
            // conservative CC ordering edges; an unrelated old CC write must
            // not make an otherwise input-only kill demand a temporary.
            std::vector<bool> hasTempPrerequisite(n, false);
            size_t ccWriter = n;
            for (size_t i = 0; i < n; ++i) {
                const VInstr& vi = program_.instrs[i];
                for (const VSrc& src : vi.srcs) {
                    if (src.kind != VSrcKind::Temp) continue;
                    const auto defs = writers.find(src.index);
                    if (defs != writers.end() && !defs->second.empty() &&
                        defs->second.front() < i)
                        hasTempPrerequisite[i] = true;
                }
                if (vi.predicate != 0 && ccWriter != n)
                    hasTempPrerequisite[i] = hasTempPrerequisite[i] ||
                                             hasTempPrerequisite[ccWriter];
                if (writesConditionRegister(vi)) ccWriter = i;
                // visit still keeps every dependency edge, including output
                // and CC ordering. Only the cost ranking is restricted.
                if (vi.op == VOp::Kil && hasTempPrerequisite[i]) visit(visit, i);
            }
            killDemandCount = nextDemand;
            for (size_t i = 0; i < n; ++i)
                if (chainLength[i] >= 3 && !extended[i]) visit(visit, i);
        }

        if (profile_ == GeneralProfile::Fragment && orderForFewLive_) {
            std::vector<VInstr> ordered;
            ordered.reserve(n);
            for (size_t i : orderForFewLive(program_.instrs, consumers, keepReads_))
                ordered.push_back(program_.instrs[i]);
            if (ordered.size() == n)
                program_.instrs = std::move(ordered);
            return;
        }

        std::vector<int> readyTime(n, 0);
        std::vector<bool> scheduled(n, false);
        std::vector<Node> ready;
        ready.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            if (indegree[i] == 0) {
                Node node;
                node.index = i;
                node.demandOrder = demandOrder[i];
                node.readyTime = 0;
                node.sourceIndex = profile_ == GeneralProfile::Fragment
                    ? static_cast<int>(i)
                    : program_.instrs[i].sourceIndex;
                const auto [bankA, bankB] = sourceBankPressure(program_.instrs[i]);
                node.bankA = bankA;
                node.bankB = bankB;
                ready.push_back(node);
            }
        }

        std::vector<VInstr> ordered;
        ordered.reserve(n);
        int curCycle = 0;
        while (ordered.size() < n) {
            // Latency estimates must not fill the TEX-to-KIL gap with fog
            // preloads and lengthen their live ranges. Advancing this model
            // emits no NOP; hardware dependencies still serialize the reads.
            // Restrict this preference to the fragment kill subtree.
            int killReadyTime = std::numeric_limits<int>::max();
            for (const Node& node : ready)
                if (!scheduled[node.index] && node.demandOrder < killDemandCount)
                    killReadyTime = std::min(killReadyTime, node.readyTime);
            if (killReadyTime != std::numeric_limits<int>::max())
                curCycle = std::max(curCycle, killReadyTime);
            auto bestIt = ready.end();
            Node bestNode;
            bool found = false;
            int nextCycle = std::numeric_limits<int>::max();
            // Within a demand-ordered accumulation chain a later node does not
            // overtake an earlier one that only waits on modelled latency:
            // with a shared operand (one x for every step(k, x) term) each
            // next term was ready first and the partial sums fell further
            // behind, one live term per link (accumulation-order: 3/6/11/16
            // registers for N = 2/8/24/40).  Unrelated work still fills the
            // gap; the latency model emits no NOP.
            int blockedDemand = std::numeric_limits<int>::max();
            for (const Node& node : ready)
                if (!scheduled[node.index] && node.readyTime > curCycle)
                    blockedDemand = std::min(blockedDemand, node.demandOrder);

            for (auto it = ready.begin(); it != ready.end(); ++it) {
                if (scheduled[it->index])
                    continue;
                if (it->readyTime > curCycle) {
                    nextCycle = std::min(nextCycle, it->readyTime);
                    continue;
                }
                if (it->demandOrder != std::numeric_limits<int>::max() &&
                    it->demandOrder > blockedDemand)
                    continue;

                Node cand = *it;
                cand.schedulableNow = true;
                cand.slack = std::max(0, curCycle - cand.readyTime);

                if (!found || better(cand, bestNode)) {
                    bestNode = cand;
                    bestIt = it;
                    found = true;
                }
            }

            if (!found) {
                if (nextCycle == std::numeric_limits<int>::max()) {
                    // Nothing is ready and no future cycle can change that:
                    // the graph cannot be drained.  This used to spin
                    // forever, which turned a dependency-graph defect into
                    // a HANG - the rig's staging timeout then presented it
                    // as "those shaders are missing from the log", which is
                    // the worst possible way to meet a compiler bug.
                    // Refuse loudly instead; a graph that cannot be
                    // scheduled is a defect in this pass either way.
                    // Unconditional: this sits inside
                    // `while (ordered.size() < n)`, so there is always at
                    // least one instruction left to blame.  An `if` here
                    // would send the next reader hunting for the case that
                    // falls through to a spin, and there isn't one.
                    program_.diagnostics.push_back(
                        "nv40-general: instruction scheduler could not drain its "
                        "dependency graph (" + std::to_string(n - ordered.size()) +
                        " of " + std::to_string(n) +
                        " instructions unschedulable); refusing");
                    program_.loweringFailed = true;
                    return;
                }
                curCycle = nextCycle;
                continue;
            }

            const size_t idx = bestNode.index;
            scheduled[idx] = true;
            ordered.push_back(program_.instrs[idx]);
            ready.erase(bestIt);

            const int completeCycle = curCycle + latencyFor(program_.instrs[idx]);
            for (size_t consumer : consumers[idx]) {
                readyTime[consumer] = std::max(readyTime[consumer], completeCycle);
                if (--indegree[consumer] == 0) {
                    Node node;
                    node.index = consumer;
                    node.demandOrder = demandOrder[consumer];
                    node.readyTime = readyTime[consumer];
                    node.sourceIndex = profile_ == GeneralProfile::Fragment
                        ? static_cast<int>(consumer)
                        : program_.instrs[consumer].sourceIndex;
                    const auto [bankA, bankB] = sourceBankPressure(program_.instrs[consumer]);
                    node.bankA = bankA;
                    node.bankB = bankB;
                    ready.push_back(node);
                }
            }

            ++curCycle;
        }

        // The schedule above is latency-driven and knows nothing about
        // register pressure: it pulls independent work early and keeps its
        // results live.  On a long predicated fragment program that can need
        // more temps than the hardware has (a five-layer skybox: 114 live at
        // once in the scheduled order, 17 in the order it was lowered in).
        // The lowered order is a valid order by construction, so when the
        // schedule would not fit the encodable temp range and the lowered
        // order would, keep the lowered order.  Programs whose schedule fits
        // are untouched.
        // The same holds for a vertex program against its 32 temporaries
        // (vp-register-budget): a schedule past R31 is refused, the lowered
        // order may fit.
        const int encodableTemps = profile_ == GeneralProfile::Fragment ? kFpEncodableTemps
                                                                       : kVpEncodableTemps;
        const int scheduledPeak = peakLiveCount(ordered);
        const int loweredPeak = peakLiveCount(program_.instrs);
        if (scheduledPeak >= encodableTemps && loweredPeak < encodableTemps)
        {
            if (dumpOrder)
                std::fprintf(stderr, "ordering: schedule needs %d live temps, lowered order %d; keeping the lowered order\n",
                             scheduledPeak, loweredPeak);
            return;
        }
        // FRAGMENT: a fragment program's register count limits how many
        // fragments the hardware keeps in flight - the same latency this
        // schedule is trying to hide - so a schedule that keeps more values
        // live than the lowered order can be a loss.  The peak live count
        // only estimates the emitted register count, so the choice is made
        // on the emitted program (lowerFragmentProgramGeneral): this pass
        // reports that the lowered order looks better, and a second build
        // asked to keep it is compared against the scheduled one.
        if (profile_ == GeneralProfile::Fragment && loweredPeak <= scheduledPeak)
        {
            loweredOrderFewerLive_ = true;
            if (keepLoweredOrder_)
            {
                if (dumpOrder)
                    std::fprintf(stderr, "ordering: schedule needs %d live temps, lowered order %d; keeping the lowered order (requested)\n",
                                 scheduledPeak, loweredPeak);
                return;
            }
        }

        program_.instrs = std::move(ordered);
    }

    // FP temp registers the encoding can address (the bound
    // emitFragmentVirtual enforces on the finished program as
    // kFpEncodedTempRegisterLimit).
    static constexpr int kFpEncodableTemps = 48;
    // An EXCLUSIVE threshold, like kFpEncodableTemps above: the first peak
    // live count that does not fit the vertex engine's 32 temporaries
    // (R0-R31; the emitter refuses past R31).
    static constexpr int kVpEncodableTemps = 33;

    // An order of `instrs` that keeps few components live at once.  Every
    // edge in `consumers` is kept.
    //
    // Start: depth first from the instructions nothing reads, so that one
    // result is finished before the next is begun (fetch, dot product, next
    // fetch, instead of all fetches first); of the operands the one whose own
    // calculation needs the most beyond its result comes first.  Then single
    // instructions are moved within their dependencies while that does not
    // raise the peak, or at the same peak the sum of fourth powers of the live
    // count.  With `keepReads` the reads of one texture keep their order.  The
    // moves come from a fixed sequence and are limited by number, so that one
    // source gives one program on every host.
    static std::vector<size_t> orderForFewLive(const std::vector<VInstr>& instrs,
                                               std::vector<std::vector<size_t>> consumers,
                                               bool keepReads)
    {
        const size_t n = instrs.size();
        std::vector<std::vector<size_t>> before(n);
        for (size_t i = 0; i < n; ++i)
            for (size_t next : consumers[i])
                before[next].push_back(i);

        // The temps each instruction touches, as dense numbers, and what a
        // live one costs: three components and more take a register.
        std::unordered_map<int, size_t> number;
        std::vector<int> mask;
        std::vector<std::vector<size_t>> touched(n);
        std::vector<int> touches;
        std::vector<std::vector<size_t>> written(n);
        const auto touch = [&](size_t i, int temp) {
            const auto [it, isNew] = number.emplace(temp, mask.size());
            if (isNew) {
                mask.push_back(0);
                touches.push_back(0);
            }
            if (std::find(touched[i].begin(), touched[i].end(), it->second) == touched[i].end()) {
                touched[i].push_back(it->second);
                ++touches[it->second];
            }
            return it->second;
        };
        for (size_t i = 0; i < n; ++i) {
            const VInstr& vi = instrs[i];
            if (!vi.dst.none && !vi.dst.output && !vi.dst.address) {
                const size_t t = touch(i, vi.dst.index);
                mask[t] |= vi.dst.writemask;
                written[i].push_back(t);
            }
            for (const VSrc& src : vi.srcs)
                if (src.kind == VSrcKind::Temp)
                    touch(i, src.index);
        }
        std::vector<int> cost(mask.size());
        for (size_t t = 0; t < mask.size(); ++t) {
            int lanes = 0;
            for (int bit = mask[t]; bit; bit &= bit - 1) ++lanes;
            cost[t] = lanes >= 3 ? 4 : std::max(lanes, 1);
        }

        using Score = std::pair<int, uint64_t>;
        std::vector<int> left;
        const auto score = [&](const std::vector<size_t>& order) {
            left = touches;
            int live = 0;
            Score result{0, 0};
            for (size_t i : order) {
                for (size_t t : touched[i])
                    if (left[t] == touches[t]) live += cost[t];
                for (size_t t : touched[i])
                    if (--left[t] == 0) live -= cost[t];
                result.first = std::max(result.first, live);
                const uint64_t square = static_cast<uint64_t>(live) * static_cast<uint64_t>(live);
                result.second += square * square;
            }
            return result;
        };

        // What each instruction's own tree needs, operands largest first.
        std::vector<int> size(n, 0), need(n, 0);
        for (size_t i = 0; i < n; ++i) {
            for (size_t t : written[i]) size[i] += cost[t];
            std::vector<size_t> operands = before[i];
            std::stable_sort(operands.begin(), operands.end(),
                             [&](size_t a, size_t b) { return need[a] > need[b]; });
            int held = 0;
            need[i] = size[i];
            for (size_t p : operands) {
                need[i] = std::max(need[i], held + need[p]);
                held += size[p];
            }
            need[i] = std::max(need[i], held);
        }
        std::unordered_map<int, size_t> lastRead;
        for (size_t i = 0; i < n && keepReads; ++i) {
            if (!fragmentFetch(instrs[i].op)) continue;
            const auto [it, isFirst] = lastRead.emplace(instrs[i].texUnit, i);
            if (isFirst) continue;
            before[i].push_back(it->second);
            consumers[it->second].push_back(i);
            it->second = i;
        }
        const auto depthFirst = [&](const auto& first) {
            std::vector<size_t> order;
            std::vector<bool> done(n, false);
            const auto visit = [&](const auto& self, size_t i) -> void {
                if (done[i]) return;
                done[i] = true;
                std::vector<size_t> operands = before[i];
                std::stable_sort(operands.begin(), operands.end(), first);
                for (size_t p : operands) self(self, p);
                order.push_back(i);
            };
            for (size_t i = 0; i < n; ++i)
                if (consumers[i].empty()) visit(visit, i);
            return order;
        };

        std::vector<size_t> best(n);
        for (size_t i = 0; i < n; ++i) best[i] = i;
        Score bestScore = score(best);
        const auto consider = [&](std::vector<size_t> order) {
            const Score s = score(order);
            if (order.size() == n && s < bestScore) {
                best = std::move(order);
                bestScore = s;
            }
        };
        consider(depthFirst([&](size_t a, size_t b) { return need[a] - size[a] > need[b] - size[b]; }));
        consider(depthFirst([&](size_t a, size_t b) { return need[a] > need[b]; }));
        consider(depthFirst([](size_t a, size_t b) { return a < b; }));

        constexpr int kMoves = 2000;
        uint32_t state = 1;
        const auto draw = [&](size_t below) {
            state = state * 1664525u + 1013904223u;
            return static_cast<size_t>((state >> 8) % static_cast<uint32_t>(below));
        };
        std::vector<size_t> at(n);
        for (int move = 0; move < kMoves && n > 2; ++move) {
            for (size_t k = 0; k < n; ++k) at[best[k]] = k;
            const size_t from = draw(n);
            const size_t i = best[from];
            size_t low = 0, high = n - 1;
            for (size_t p : before[i]) low = std::max(low, at[p] + 1);
            for (size_t c : consumers[i]) high = std::min(high, at[c] - 1);
            const size_t kind = draw(3);
            if (low >= high) continue;
            const size_t to = kind == 0 ? low : kind == 1 ? high : low + draw(high - low + 1);
            if (to == from) continue;
            std::vector<size_t> order = best;
            order.erase(order.begin() + static_cast<std::ptrdiff_t>(from));
            order.insert(order.begin() + static_cast<std::ptrdiff_t>(to), i);
            const Score s = score(order);
            if (s <= bestScore) {
                best = std::move(order);
                bestScore = s;
            }
        }
        return best;
    }

    // Peak number of virtual temps live at once in `instrs`, counted the way
    // allocatePhysicalTemps counts it: a value lives from its first
    // definition to its last read, a value never read lives for its own
    // instruction.
    static int peakLiveCount(const std::vector<VInstr>& instrs)
    {
        const size_t n = instrs.size();
        std::unordered_map<int, size_t> firstDef, lastUse;
        for (size_t i = 0; i < n; ++i) {
            const VInstr& vi = instrs[i];
            if (!vi.dst.none && !vi.dst.output && !vi.dst.address &&
                !firstDef.count(vi.dst.index))
                firstDef[vi.dst.index] = i;
            for (const VSrc& src : vi.srcs)
                if (src.kind == VSrcKind::Temp)
                    lastUse[src.index] = i;
        }
        std::vector<int> defsAt(n + 1, 0), diesAt(n + 1, 0);
        for (const auto& [v, d] : firstDef) {
            const auto l = lastUse.find(v);
            const size_t end = (l == lastUse.end() || l->second < d) ? d : l->second;
            ++defsAt[d];
            ++diesAt[end];
        }
        int occ = 0, peak = 0;
        for (size_t i = 0; i < n; ++i) {
            occ += defsAt[i];
            peak = std::max(peak, occ);
            occ -= diesAt[i];
        }
        return peak;
    }

    void countUses()
    {
        std::unordered_map<IRValueID, IRValueID> laneSelectionSource;
        std::unordered_map<IRValueID, const IRInstruction*> sums;   // value + or - something
        for (const auto& block : entry_.blocks) {
            if (!block) continue;
            for (const auto& instPtr : block->instructions) {
                if (!instPtr) continue;
                const bool terminator =
                    instPtr->op == IROp::Branch ||
                    instPtr->op == IROp::CondBranch;
                if (instPtr->result != InvalidIRValue)
                    definedValues_.insert(instPtr->result);
                // Only a selection from ONE source preserves the cast's
                // lane provenance. A constructor/multi-source shuffle or
                // a run-time vector selector is deliberately not a link.
                bool laneSelection = instPtr->op == IROp::VecShuffle &&
                                     instPtr->operands.size() == 1;
                if (instPtr->op == IROp::VecExtract &&
                    instPtr->resultType.componentCount() == 1 &&
                    (instPtr->operands.size() == 1 || instPtr->operands.size() == 2)) {
                    int lane = instPtr->componentIndex;
                    laneSelection = (instPtr->operands.size() == 1 ||
                                     constantIndex(instPtr->operands[1], lane)) &&
                                    lane >= 0 && lane < 4;
                }
                if (instPtr->op == IROp::Add || instPtr->op == IROp::Sub)
                    sums[instPtr->result] = instPtr.get();
                if (laneSelection && instPtr->result != InvalidIRValue)
                    laneSelectionSource[instPtr->result] = instPtr->operands[0];
                if (instPtr->op == IROp::LoadUniform &&
                    instPtr->arrayIndexKind ==
                        IRInstruction::ArrayIndexKind::Dynamic &&
                    !instPtr->operands.empty())
                    ++dynamicIndexUses_[instPtr->operands[0]];
                for (IRValueID id : instPtr->operands) {
                    ++useCount_[id];
                    users_[id].push_back(instPtr.get());
                    // A flattened program drops the branch terminators,
                    // so a condition read only by its own brc and by a
                    // discard has ONE real consumer.  Counting the brc
                    // would refuse the fusion the established compiler performs on
                    // every simple `if (a < b) discard;`.
                    if (!terminator)
                        ++nonTermUseCount_[id];
                }
            }
        }

        // FP-LOOP: a value defined BEFORE a loop region and read inside it is
        // read again by the next iteration, so no lowering may consume it in
        // place (a single-use fold that rewrites its register): one more use.
        for (const auto& block : entry_.blocks) {
            if (!block) continue;
            bool inRegion = false;
            std::unordered_set<IRValueID> regionDefs;
            for (const auto& instPtr : block->instructions) {
                if (!instPtr) continue;
                if (instPtr->op == IROp::LoopBegin) { inRegion = true; regionDefs.clear(); continue; }
                if (instPtr->op == IROp::LoopEnd) { inRegion = false; continue; }
                if (!inRegion) continue;
                for (IRValueID id : instPtr->operands)
                    if (!regionDefs.count(id)) { ++useCount_[id]; ++nonTermUseCount_[id]; }
                if (instPtr->result != InvalidIRValue) regionDefs.insert(instPtr->result);
            }
        }

        // Credit a selection's source only after EVERY use of its result
        // has been proven index-only. The worklist visits each qualifying
        // selection once; a mixed value/index consumer stops propagation.
        auto indexUses = dynamicIndexUses_;
        std::vector<IRValueID> pending;
        std::unordered_set<IRValueID> selected;   // read through a lane selection, which needs its register
        for (const auto& entry : indexUses) {
            const auto uses = useCount_.find(entry.first);
            if (entry.second > 0 && uses != useCount_.end() &&
                entry.second == uses->second && indexOnlyValues_.insert(entry.first).second)
                pending.push_back(entry.first);
        }
        for (size_t cursor = 0; cursor < pending.size(); ++cursor) {
            const auto selection = laneSelectionSource.find(pending[cursor]);
            IRValueID source = InvalidIRValue;
            if (selection != laneSelectionSource.end()) {
                source = selection->second;
                selected.insert(source);
                if (offsetIndexRoots_.count(pending[cursor])) offsetIndexRoots_.insert(source);
            } else if (const auto found = sums.find(pending[cursor]);
                       profile_ == GeneralProfile::Vertex && found != sums.end() &&
                       !selected.count(pending[cursor]) && found->second->operands.size() == 2 && found->second->resultType.baseType == IRType::Int32 &&
                       !found->second->resultType.isVector() && !found->second->resultType.isMatrix()) {
                const IRInstruction* sum = found->second;
                int offset = 0;
                const int constant = rsx_cg::foldConstantIndex(entry_, sum->operands[1], offset) ? 1
                    : sum->op == IROp::Add && rsx_cg::foldConstantIndex(entry_, sum->operands[0], offset) ? 0 : -1;
                if (constant < 0) continue;
                if (sum->op == IROp::Sub) offset = -offset;
                source = sum->operands[1 - constant];
                indexOffsetOf_[pending[cursor]] = {source, offset};
                offsetIndexRoots_.insert(source);
            } else {
                continue;
            }
            const auto uses = useCount_.find(source);
            if (uses != useCount_.end() && ++indexUses[source] == uses->second &&
                indexOnlyValues_.insert(source).second)
                pending.push_back(source);
        }
    }

    void seedParameters()
    {
        int nextVpMatrixConst = 256;
        int nextVpUniformConst = 467;
        std::map<IRValueID, rsx_cg::VpUniformStructShape> structShapes;
        if (profile_ == GeneralProfile::Vertex) {
            std::string diagnostic;
            auto shapes = rsx_cg::classifyVpUniformStructShapes(module_, entry_, diagnostic);
            if (!shapes) {
                program_.diagnostics.push_back(diagnostic);
                program_.loweringFailed = true;
                return;
            }
            structShapes = std::move(*shapes);
        }
        const std::set<IRValueID> vpRead = rsx_cg::vpStructReadGlobals(module_, entry_);
        // An unread, unpinned VP uniform takes no register (see vpReadUniforms).
        const auto vpUnread = [&](IRValueID id, const void* binding) {
            return profile_ == GeneralProfile::Vertex && !binding && !vpRead.count(id);
        };
        // Each profile has its own unit rules (fp_sampler_bindings.h); the
        // container builds the same layout, so units and records agree.
        const auto samplerLayout = profile_ == GeneralProfile::Vertex
            ? rsx_cg::buildVpSamplerLayout(module_, entry_)
            : rsx_cg::buildFpSamplerLayout(module_, entry_);
        for (const auto& load : samplerLayout.arrayLoads) {
            samplerUnit_[load.first] = load.second;
            samplerType_[load.first] = IRType::Sampler2D;
        }
        if (!samplerLayout.diagnostics.empty()) {
            program_.loweringFailed = true;
            program_.diagnostics.insert(program_.diagnostics.end(),
                samplerLayout.diagnostics.begin(), samplerLayout.diagnostics.end());
        }
        // Array uniforms widen the FP slot numbering: an array parameter
        // takes one inline-const slot per element, so every later
        // parameter's and every file-scope uniform's slot is computed from
        // the shared rule rather than from its index (array_uniforms.h).
        const std::vector<unsigned> fpParamSlotBases =
            rsx_cg::fpParameterSlotBases(entry_);
        unsigned nextFpGlobalSlot = rsx_cg::fpFirstGlobalSlot(entry_);
        // How the entry reaches each array uniform, classified BEFORE any
        // resource is assigned: a VP array with a run-time index anywhere
        // is laid out as a contiguous block (all elements referenced), one
        // with constant indices only per referenced element - the same
        // rule the container declares from (array_uniforms.h), so the
        // container shape and the registers cannot disagree.  A fragment
        // program has no indexed constants and refuses by name.
        const rsx_cg::ArrayUniformUses arrayUses =
            rsx_cg::classifyArrayUniformUses(entry_);
        const auto explicitBindings = profile_ == GeneralProfile::Vertex
            ? rsx_cg::resolveVpExplicitUniformBindings(entry_, module_)
            : rsx_cg::VpExplicitUniformBindings{};
        struct PendingMatrix {
            IRValueID valueId;
            std::string name;
            int rows = 0;
            int cols = 0;
            int arraySize = 0;
            int fixedBase = -1;
        };
        std::vector<PendingMatrix> pendingMatrices;
        const auto layoutArrayUniform = [&](IRValueID owner, const std::string& name,
                                            const IRTypeInfo& type,
                                            unsigned fpSlotBase,
                                            bool isParameter,
                                            const rsx_cg::ExplicitUniformBinding* binding) {
            const char* where = isParameter ? "parameter" : "uniform";
            if (profile_ == GeneralProfile::Vertex && type.isMatrix() &&
                matrixDimsSupported(type) &&
                (type.elementType == IRType::Float32 ||
                 type.elementType == IRType::Float16)) {
                if (binding) {
                    for (size_t k = 0; k < binding->registers.size(); ++k)
                        if (binding->registers[k] >= 0)
                            arrayElementSrcs_[owner][static_cast<int>(k)] =
                                uniformSrc(binding->registers[k], false);
                    return;
                }
                pendingMatrices.push_back(PendingMatrix{owner, name,
                    type.matrixRows, type.matrixCols, type.arraySize});
                return;
            }
            if (!rsx_cg::arrayElementLowered(type)) {
                program_.diagnostics.push_back(
                    std::string("nv40-general: array ") + where + " '" + name +
                    "' has an element type this lowering does not lay out "
                    "(only scalar and vector elements are); refusing");
                program_.loweringFailed = true;
                return;
            }
            const auto useIt = arrayUses.find(owner);
            const rsx_cg::ArrayUniformUse use =
                useIt != arrayUses.end() ? useIt->second : rsx_cg::ArrayUniformUse{};
            if (use.dynamic && profile_ == GeneralProfile::Fragment) {
                program_.diagnostics.push_back(
                    "nv40-general-fp: array " + std::string(where) + " '" +
                    name + "' is indexed at run time; a fragment program "
                    "has no indexed constants (the established compiler refuses this "
                    "too: C6013, only arrays of texcoords may be indexed "
                    "in this profile); refusing");
                program_.loweringFailed = true;
                return;
            }
            const int count = type.arraySize;
            if (profile_ == GeneralProfile::Vertex) {
                // The shared walk: referenced elements only, DESCENDING
                // from c467 in ASCENDING element order, or the whole
                // array as one contiguous block under a run-time index.
                // A run-time read resolves against the block's base
                // (element 0) with the address register added.
                const std::vector<int> regs = binding ? binding->registers :
                    rsx_cg::vpArrayElementRegisters(use, count, nextVpUniformConst);
                for (int k = 0; k < count; ++k) {
                    if (regs[static_cast<size_t>(k)] >= 0)
                        arrayElementSrcs_[owner][k] =
                            uniformSrc(regs[static_cast<size_t>(k)], false);
                }
            } else {
                // Every element has its own inline-const slot, used or
                // not, so the container's one-record-per-element table
                // and the emitter's slot numbering line up.
                for (int k = 0; k < count; ++k)
                    arrayElementSrcs_[owner][k] =
                        uniformSrc(static_cast<int>(fpSlotBase + k), true);
            }
        };
        // An initialised array carries one default per element (measured on
        // the established compiler: float4(1,2,3,4) and float4(5,6,7,8) on
        // their own records).
        const auto addArrayDefaults = [&](const auto& array, unsigned base) {
            const unsigned count = rsx_cg::fpUniformSlotCount(array.type);
            const unsigned cols = static_cast<unsigned>(array.type.componentCount());
            for (unsigned k = 0; k < count && array.initialValue.size() >= (k + 1) * cols; ++k)
                program_.fpUniformDefaults[base + k] = {
                    std::vector<float>(array.initialValue.begin() + k * cols,
                                       array.initialValue.begin() + (k + 1) * cols),
                    cols};
        };
        std::unordered_set<std::string> seenUniformNames;
        const auto globalIsRead = [&](IRValueID id) {
            for (const auto& block : entry_.blocks) {
                if (!block) continue;
                for (const auto& inst : block->instructions)
                    if (inst && inst->op == IROp::LoadUniform && inst->uniformSource == id)
                        return true;
            }
            return false;
        };
        const bool dumpOrder = std::getenv("RSX_DUMP_ORDER") != nullptr;
        for (size_t pi = 0; pi < entry_.parameters.size(); ++pi) {
            const auto& p = entry_.parameters[pi];
            const std::string sem = toUpper(p.semanticName);
            // Parameters have no IRValue in the entry table; without
            // this their widths are unobservable downstream and every
            // reader used to silently assume Float4.
            if (!p.type.isMatrix())
                valueWidth_[p.valueId] = p.type.componentCount();
            if (p.storage == StorageQualifier::Uniform &&
                !seenUniformNames.insert(p.name).second) {
                continue;
            }
            const auto* binding = explicitBindings.find(p.valueId);
            if (binding && !p.type.isArray() && binding->registers[0] < 0)
                continue;
            if (p.storage == StorageQualifier::Uniform && p.type.isArray()) {
                if (isSamplerIRType(p.type.baseType)) continue;   // units, from samplerLayout.arrayLoads
                if (profile_ == GeneralProfile::Fragment) addArrayDefaults(p, fpParamSlotBases[pi]);
                layoutArrayUniform(p.valueId, p.name, p.type, fpParamSlotBases[pi], true,
                                   binding);
                continue;
            }
            // An `inout` parameter starts as the input of its semantic; what
            // the program stores in it goes out through StoreOutput.
            const bool inOut = p.storage == StorageQualifier::InOut &&
                               !p.type.isArray() && !p.type.isMatrix() &&
                               !isSamplerIRType(p.type.baseType);
            if (inOut && p.inferredSemantic && valueUsedInEntry(p.valueId)) {
                // The semantic here is that of the output.  The input is a
                // TEXCOORD of its own.
                program_.diagnostics.push_back(
                    "nv40-general: 'inout' parameter '" + p.name + "' has no semantic and its input is read; "
                    "the implicit input binding is not implemented (implicit-output-binding); refusing");
                program_.loweringFailed = true;
                continue;
            }
            if (profile_ == GeneralProfile::Vertex &&
                (p.storage == StorageQualifier::In || inOut ||
                 p.storage == StorageQualifier::None)) {
                if (p.type.isMatrix()) {
                    if (valueUsedInEntry(p.valueId)) {
                        if (p.type.isArray()) {
                            program_.diagnostics.push_back(
                                "nv40-general: varying matrix array input is not lowered; refusing");
                            program_.loweringFailed = true;
                        } else {
                            bindVertexMatrixInput(p.valueId, p.type, sem, p.semanticIndex,
                                                  p.name, p.rawSemanticName);
                        }
                    }
                    continue;
                }
                const int idx = vertexInputIndex(sem, p.semanticIndex);
                if (idx >= 0)
                    program_.valueToSource[p.valueId] = inputSrc(idx);
            } else if (profile_ == GeneralProfile::Fragment &&
                       (p.storage == StorageQualifier::In || inOut ||
                        p.storage == StorageQualifier::None)) {
                if (p.type.isMatrix()) {
                    if (valueUsedInEntry(p.valueId)) {
                        if (p.type.isArray()) {
                            program_.diagnostics.push_back(
                                "nv40-general: varying matrix array input is not lowered; refusing");
                            program_.loweringFailed = true;
                        } else {
                            bindFragmentMatrixInput(p.valueId, p.type, sem, p.semanticIndex,
                                                    p.name, p.rawSemanticName);
                        }
                    }
                    continue;
                }
                const int idx = fragmentInputSrc(sem, p.semanticIndex);
                if (idx >= 0)
                    program_.valueToSource[p.valueId] = fragmentInputSource(idx, sem);
                noteTexcoordWidth(idx, p.type.componentCount());
            } else if (profile_ == GeneralProfile::Vertex &&
                       p.storage == StorageQualifier::Uniform &&
                       p.type.isMatrix()) {
                if (vpUnread(p.valueId, binding)) continue;
                pendingMatrices.push_back(PendingMatrix{p.valueId, p.name,
                                                        p.type.matrixRows,
                                                        p.type.matrixCols, 0,
                                                        binding ? binding->registers[0] : -1});
            } else if (profile_ == GeneralProfile::Fragment &&
                       p.storage == StorageQualifier::Uniform &&
                       p.type.isMatrix()) {
                const unsigned base = fpParamSlotBases[pi];
                const int rows = std::max(1, p.type.matrixRows);
                const int cols = std::max(1, p.type.matrixCols);
                MatrixValue mv;
                mv.rows = rows;
                mv.cols = cols;
                for (int row = 0; row < rows; ++row) {
                    mv.rowSrcs.push_back(uniformSrc(static_cast<int>(base + row), true));
                    // A matrix entry parameter's DEFAULT lives on the rows,
                    // one slot each, the same as a file-scope matrix
                    // (uniform-default-records A1).  Without this the reflection table is
                    // right and every row's inline constant is zero, so an
                    // unpatched shader multiplies by a zero matrix - the
                    // exact failure A3 fixed for file-scope matrices, which
                    // this branch did not inherit.  Seeding at the base slot
                    // instead would put row 0's columns in every row.
                    const size_t first =
                        static_cast<size_t>(row) * static_cast<size_t>(cols);
                    if (p.initialValue.size() >= first + static_cast<size_t>(cols)) {
                        program_.fpUniformDefaults[base + row] = {
                            std::vector<float>(
                                p.initialValue.begin() +
                                    static_cast<std::ptrdiff_t>(first),
                                p.initialValue.begin() +
                                    static_cast<std::ptrdiff_t>(first + cols)),
                            static_cast<unsigned>(cols)};
                    }
                }
                matrixValues_[p.valueId] = mv;
            } else if (profile_ == GeneralProfile::Vertex &&
                       p.storage == StorageQualifier::Uniform &&
                       isSamplerIRType(p.type.baseType)) {
                // A vertex sampler names a texture unit and takes NO c[]
                // register: every uniform after it keeps its c467-descending
                // slot on the established compiler.  Falling into the branch below
                // handed it one and moved each later uniform down by one.
                samplerUnit_[p.valueId] = samplerLayout.unit(p.valueId);
                samplerType_[p.valueId] = p.type.baseType;
            } else if (profile_ == GeneralProfile::Vertex &&
                       p.storage == StorageQualifier::Uniform) {
                if (vpUnread(p.valueId, binding)) continue;
                program_.valueToSource[p.valueId] =
                    uniformSrc(binding ? binding->registers[0] : nextVpUniformConst--, false);
            } else if (profile_ == GeneralProfile::Fragment &&
                       p.storage == StorageQualifier::Uniform &&
                       isSamplerIRType(p.type.baseType)) {
                samplerUnit_[p.valueId] = samplerLayout.unit(p.valueId);
                samplerType_[p.valueId] = p.type.baseType;
            } else if (profile_ == GeneralProfile::Fragment &&
                       p.storage == StorageQualifier::Uniform) {
                // The slot is the parameter's index unless an earlier
                // array parameter widened the numbering (shared rule).
                program_.valueToSource[p.valueId] =
                    uniformSrc(static_cast<int>(fpParamSlotBases[pi]), true);
                // A uniform entry parameter declared with a DEFAULT carries
                // it into the inline const block, exactly as an initialised
                // file-scope uniform does (uniform-default-records A1).  Both places
                // matter and they are independent: the parameter table is
                // what cgGetParameterDefaultValue returns, this is what an
                // UNPATCHED shader computes with.  Getting only the first
                // right renders black while the reflection reads correctly -
                // the failure the matrix rows had in A3.
                // A matrix entry parameter never reaches this branch - it
                // is handled above, where its rows are seeded individually.
                if (!p.initialValue.empty())
                    program_.fpUniformDefaults[fpParamSlotBases[pi]] = {
                        p.initialValue,
                        static_cast<unsigned>(p.type.componentCount())};
            }
        }

        for (const auto& g : module_.globals) {
            // A member of a file-scope struct is read by its bare id, like a
            // parameter: float2(s.x, s.x) needs its width.
            if (g.valueId != InvalidIRValue && !g.type.isMatrix() && !g.type.isArray())
                valueWidth_[g.valueId] = g.type.componentCount();
            if (g.storage != StorageQualifier::Uniform)
                continue;
            const auto shape = structShapes.find(g.valueId);
            if (shape != structShapes.end()) {
                const uint64_t count = uint64_t(shape->second.extent) * shape->second.stride;
                const int64_t first = int64_t(nextVpUniformConst) + 1 - static_cast<int64_t>(count);
                std::string diagnostic;
                auto layout = first >= 256
                    ? rsx_cg::bindVpUniformStructLayout(shape->second, static_cast<uint32_t>(first), diagnostic)
                    : std::optional<rsx_cg::VpUniformStructLayout>{};
                if (!layout) {
                    program_.diagnostics.push_back("vp-struct-array-layout: exhausted automatic constant registers");
                    program_.loweringFailed = true;
                    return;
                }
                nextVpUniformConst = static_cast<int>(first) - 1;
                program_.uniformStructLayouts.emplace(g.valueId, std::move(*layout));
                continue;
            }
            if (g.uniformStructMember) {
                const auto& origin = *g.uniformStructMember;
                auto layout = program_.uniformStructLayouts.find(origin.root);
                if (layout != program_.uniformStructLayouts.end()) {
                    std::string diagnostic;
                    auto reg = rsx_cg::vpUniformStructRegister(layout->second, origin.element, origin.leaf, 0, diagnostic);
                    if (!reg) {
                        program_.diagnostics.push_back(diagnostic);
                        program_.loweringFailed = true;
                        return;
                    }
                    program_.valueToSource[g.valueId] = uniformSrc(static_cast<int>(*reg), false);
                    continue;
                }
            }
            const auto* binding = explicitBindings.find(g.valueId);
            // A pinned global can still be read by an inlined helper when
            // an entry uniform shadows its name. It owns a separate source.
            // So does an unpinned one that a helper actually READS: a
            // flattened `uniform input IN` parameter takes the name IN.b,
            // and a helper naming the file-scope IN.b reads the global (the
            // established compiler lists both).  An unread shadowed global still takes
            // no source, so it costs no VP register.
            // A global that takes no source still OWNS its FP slots: the
            // container numbers every non-sampler uniform global in this
            // order (cg_container_fp.cpp), so skipping one without
            // reserving its slots shifted every later global's records onto
            // its neighbour's const block (a helper read the right uniform,
            // but the runtime patched the wrong record).
            const auto reserveFpSlots = [&]() {
                if (profile_ != GeneralProfile::Fragment || isSamplerIRType(g.type.baseType))
                    return;
                nextFpGlobalSlot += (g.type.isArray() || g.type.isMatrix())
                    ? rsx_cg::fpUniformSlotCount(g.type) : 1u;
            };
            if (!seenUniformNames.insert(g.name).second && !binding &&
                !globalIsRead(g.valueId)) {
                reserveFpSlots();
                continue;
            }
            if (binding && !g.type.isArray() && binding->registers[0] < 0) {
                reserveFpSlots();
                continue;
            }
            if (g.type.isArray()) {
                if (isSamplerIRType(g.type.baseType)) continue;   // units, from samplerLayout.arrayLoads
                unsigned base = 0;
                if (profile_ == GeneralProfile::Fragment) {
                    base = nextFpGlobalSlot;
                    const unsigned count = rsx_cg::fpUniformSlotCount(g.type);
                    for (unsigned k = 0; k < count; ++k)
                        program_.fpGlobalUniformSlots.push_back(base + k);
                    addArrayDefaults(g, base);
                    nextFpGlobalSlot += count;
                }
                layoutArrayUniform(g.valueId, g.name, g.type, base, false, binding);
                continue;
            }
            if (profile_ == GeneralProfile::Vertex && g.type.isMatrix()) {
                if (vpUnread(g.valueId, binding)) continue;
                pendingMatrices.push_back(PendingMatrix{g.valueId, g.name,
                                                        g.type.matrixRows,
                                                        g.type.matrixCols, 0,
                                                        binding ? binding->registers[0] : -1});
            } else if (profile_ == GeneralProfile::Fragment && g.type.isMatrix()) {
                const unsigned base = nextFpGlobalSlot;
                const int rows = std::max(1, g.type.matrixRows);
                const int cols = std::max(1, g.type.matrixCols);
                MatrixValue mv;
                mv.rows = rows;
                mv.cols = cols;
                for (int row = 0; row < rows; ++row) {
                    program_.fpGlobalUniformSlots.push_back(base + row);
                    mv.rowSrcs.push_back(uniformSrc(static_cast<int>(base + row), true));
                    // An INITIALISED matrix carries one default per ROW, the
                    // same shape the array branch above uses per element.
                    // Without this the inline const block for every row is
                    // zero-filled and an unpatched shader computes with a zero
                    // matrix while the reflection table says otherwise - the
                    // established compiler puts [0.25,0.5,0.75,0] and so on into the
                    // ucode (measured, uniform-default-records A3; predicted from this
                    // site in review before it was reproduced).
                    const size_t rowBase =
                        static_cast<size_t>(row) * static_cast<size_t>(cols);
                    if (g.initialValue.size() >= rowBase + static_cast<size_t>(cols)) {
                        program_.fpUniformDefaults[base + row] = {
                            std::vector<float>(
                                g.initialValue.begin() +
                                    static_cast<std::ptrdiff_t>(rowBase),
                                g.initialValue.begin() +
                                    static_cast<std::ptrdiff_t>(rowBase +
                                        static_cast<size_t>(cols))),
                            static_cast<unsigned>(cols)};
                    }
                }
                nextFpGlobalSlot += rows;
                matrixValues_[g.valueId] = mv;
            } else if (profile_ == GeneralProfile::Vertex &&
                       isSamplerIRType(g.type.baseType)) {
                // Same rule as the entry-parameter sampler above: a unit,
                // never a c[] register.
                samplerUnit_[g.valueId] = samplerLayout.unit(g.valueId);
                samplerType_[g.valueId] = g.type.baseType;
            } else if (profile_ == GeneralProfile::Vertex) {
                if (vpUnread(g.valueId, binding)) continue;
                program_.valueToSource[g.valueId] =
                    uniformSrc(binding ? binding->registers[0] : nextVpUniformConst--, false);
            } else if (profile_ == GeneralProfile::Fragment &&
                       isSamplerIRType(g.type.baseType)) {
                samplerUnit_[g.valueId] = samplerLayout.unit(g.valueId);
                samplerType_[g.valueId] = g.type.baseType;
            } else if (profile_ == GeneralProfile::Fragment) {
                // File-scope uniforms are numbered after every entry
                // parameter, in declaration order - the numbering
                // cg_container_fp.cpp reverses when it walks
                // module.globals.  This branch did not exist, so an FP
                // file-scope uniform had no source at all and the shader
                // refused (or, before the id spaces were separated, read
                // whatever function value shared its id).
                const unsigned slot = nextFpGlobalSlot++;
                program_.valueToSource[g.valueId] = uniformSrc(
                    static_cast<int>(slot), true);
                program_.fpGlobalUniformSlots.push_back(slot);
                if (!g.initialValue.empty())
                    program_.fpUniformDefaults[slot] = {
                        g.initialValue,
                        static_cast<unsigned>(g.type.componentCount())};
            }
        }
        for (auto it = pendingMatrices.begin(); it != pendingMatrices.end(); ++it) {
            if (it->arraySize > 0) {
                const auto use = arrayUses.find(it->valueId);
                const auto regs = rsx_cg::vpMatrixArrayElementRegisters(
                    use == arrayUses.end() ? rsx_cg::ArrayUniformUse{} : use->second,
                    it->arraySize, it->rows, nextVpMatrixConst);
                for (int k = 0; k < it->arraySize; ++k)
                    if (regs[static_cast<size_t>(k)] >= 0)
                        arrayElementSrcs_[it->valueId][k] =
                            uniformSrc(regs[static_cast<size_t>(k)], false);
                continue;
            }
            const int base = it->fixedBase >= 0 ? it->fixedBase : nextVpMatrixConst;
            matrixUniformBase_[it->valueId] = base;
            matrixUniformRows_[it->valueId] = std::max(1, it->rows);
            MatrixValue mv;
            mv.rows = std::max(1, it->rows);
            mv.cols = std::max(1, it->cols);
            for (int row = 0; row < mv.rows; ++row)
                mv.rowSrcs.push_back(uniformSrc(base + row, false));
            matrixValues_[it->valueId] = mv;
            if (dumpOrder) {
                std::fprintf(stderr, "matrix %s -> c[%d]\n",
                             it->name.c_str(), base);
            }
            if (it->fixedBase < 0) nextVpMatrixConst += it->rows;
        }
        program_.nextVpLiteralConst = nextVpUniformConst;
        program_.vpConstFloor = nextVpMatrixConst;
    }

    // A SCALAR operand must REPLICATE its own component across all four
    // lanes.  The property belongs to the VALUE, not to the instruction
    // reading it or to the kind of source it came from, so it is applied
    // here - the one place every operand is resolved - rather than at each
    // emit site.  Fixing emit sites one at a time leaves the same bug
    // waiting in the next opcode; the vita-cg-compiler team needed a
    // scalar-value set consulted at 13 read sites for exactly this reason,
    // and this lowering is lucky enough to have a single choke point.
    //
    // Each source kind fails differently without it, which is what the
    // three channels of sd_scalar_broadcast.fcg measured on hardware:
    //   LITERAL   {c,0,0,0} under identity -> lanes past x read ZERO
    //   UNIFORM   the slot holds four real values -> lanes past x read the
    //             WRONG COMPONENT (measured: `uv * u_scale.x` read
    //             u_scale.y on lane y, a ratio of 1.58 against the
    //             established compiler rather than a zero)
    //   TEMP      a scalar lives in .x only -> lanes past x read a lane
    //             that was never written (measured: pinned at 0)
    //
    // REPLICATE swizzle[0], do not force lane 0: a width-1 value can be a
    // LANE EXTRACT whose component is already selected (`uv.y` carries
    // swizzle[0] == 1), and forcing {0,0,0,0} there would silently read the
    // wrong lane.  For a width-1 value only swizzle[0] is meaningful, so
    // replicating it is always the identity-preserving choice.
    static void broadcastScalar(VSrc& src)
    {
        if (src.kind == VSrcKind::None)
            return;
        const uint8_t c = src.swizzle[0];
        src.swizzle = {c, c, c, c};
    }

    const IRInstruction* definitionOf(IRValueID id) const
    {
        const auto it = defMap_.find(id);
        return it != defMap_.end() ? it->second : nullptr;
    }

    bool tryResolveSourceDefinition(IRValueID id, VSrc& out)
    {
        const IRInstruction* def = definitionOf(id);
        if (!def || def->result != id)
            return false;

        switch (def->op) {
        case IROp::VecShuffle: {
            if (def->operands.empty())
                return false;
            VSrc src = resolve(def->operands[0]);
            if (src.kind == VSrcKind::None)
                return false;
            assignSwizzle(src, def->swizzleMask,
                          def->resultType.componentCount());
            out = src;
            program_.valueToSource[id] = out;
            valueWidth_[id] = def->resultType.componentCount();
            return true;
        }
        case IROp::VecExtract: {
            if (def->operands.empty())
                return false;
            VSrc src = resolve(def->operands[0]);
            if (src.kind == VSrcKind::None)
                return false;
            int lane = def->componentIndex;
            if (def->operands.size() >= 2)
                constantIndex(def->operands[1], lane);
            lane = std::max(0, std::min(3, lane));
            assignSwizzle(src, lane, 1);
            out = src;
            program_.valueToSource[id] = out;
            valueWidth_[id] = def->resultType.componentCount();
            return true;
        }
        default:
            return false;
        }
    }

    VSrc resolve(IRValueID id)
    {
        const auto finish = [&](VSrc src) {
            if (valueWidthOf(id) == 1)
                broadcastScalar(src);
            return src;
        };
        const auto srcIt = program_.valueToSource.find(id);
        if (srcIt != program_.valueToSource.end()) {
            return finish(srcIt->second);
        }
        const auto regIt = program_.valueToVReg.find(id);
        if (regIt != program_.valueToVReg.end()) {
            VSrc src = tempSrc(regIt->second);
            const auto fp16It = program_.vregToFp16.find(regIt->second);
            src.fp16 = fp16It != program_.vregToFp16.end() && fp16It->second;
            return finish(src);
        }

        const IRValue* value = entry_.getValue(id);
        if (auto* constant = dynamic_cast<const IRConstant*>(value)) {
            VSrc src = literalSrc(*constant);
            return finish(src);
        }

        VSrc deferred;
        if (tryResolveSourceDefinition(id, deferred))
            return finish(deferred);

        // REFUSE, do not paper over it.  Returning an empty source here used
        // to encode as SRC_REG_TYPE_INPUT with no index - i.e. a read of
        // vertex attribute 0 - so a lowering that quietly dropped a value
        // produced a shader that computed against the wrong register with no
        // diagnostic and no input-mask bit.  23 of 27 vertex shaders were
        // miscompiled that way.  Name the value and what produced it so the
        // next dropped lowering hands its author the culprit.
        std::string what = "nv40-general: operand %" + std::to_string(id) +
                           " could not be resolved";
        if (value)
            what += " (defined by " + value->toString() + ")";
        else if (const IRInstruction* def = definitionOf(id))
            what += " (defined by " + def->toString() + ")";
        what += "; refusing rather than emitting an empty source";
        program_.diagnostics.push_back(what);
        program_.loweringFailed = true;
        return noneSrc();
    }

    int define(IRValueID id)
    {
        const auto it = program_.valueToVReg.find(id);
        if (it != program_.valueToVReg.end())
            return it->second;
        const int vreg = nextVReg_++;
        program_.valueToVReg[id] = vreg;
        program_.vregToFp16[vreg] = false;
        return vreg;
    }

    int newVReg()
    {
        const int vreg = nextVReg_++;
        program_.vregToFp16[vreg] = false;
        return vreg;
    }

    void lowerMergedReturnSelect(const MergedReturnSelect& merge)
    {
        if (!merge.trueStore || !merge.falseStore ||
            merge.trueStore->operands.empty() ||
            merge.falseStore->operands.empty())
            return;
        if (valueWidthOf(merge.cond) != 1) {
            program_.diagnostics.push_back(
                "nv40-general: merged return condition is not scalar; refusing");
            program_.loweringFailed = true;
            return;
        }

        const std::string sem = toUpper(merge.trueStore->semanticName);
        const int outIndex = fragmentOutputIndex(sem, merge.trueStore->semanticIndex);
        if (outIndex < 0) {
            program_.diagnostics.push_back(
                "nv40-general: unsupported output semantic " +
                merge.trueStore->semanticName);
            program_.loweringFailed = true;
            return;
        }

        const IRValueID trueVal = merge.trueStore->operands[0];
        const IRValueID falseVal = merge.falseStore->operands[0];
        const int outMask = storeOutputMask(*merge.trueStore, trueVal);
        const int selected = newVReg();

        VInstr sel;
        sel.op = VOp::SelPred;
        sel.dst.index = selected;
        sel.dst.writemask = outMask;
        sel.srcs[0] = resolve(merge.cond);
        {
            const uint8_t c = sel.srcs[0].swizzle[0];
            sel.srcs[0].swizzle = {c, c, c, c};
        }
        sel.srcs[1] = resolve(trueVal);
        sel.srcs[2] = resolve(falseVal);
        // Merged returns are fragment-only (see the early profile guard).
        // Physical output 1 is DEPTH; COLOR1 starts at physical output 2.
        if (outIndex == 1) {
            for (size_t i : {size_t{1}, size_t{2}}) {
                const uint8_t lane = sel.srcs[i].swizzle[0];
                sel.srcs[i].swizzle = {lane, lane, lane, lane};
            }
        }
        program_.instrs.push_back(sel);

        VInstr out;
        out.op = VOp::Mov;
        out.dst.output = true;
        out.dst.index = outIndex;
        out.dst.writemask = outMask;
        // This is the ONE colour store that does not come from
        // lowerStoreOutput - a merged conditional return builds it here -
        // so it needs the half stamp explicitly.  Without it a
        // `half4 main(): COLOR` whose two returns merge into a select
        // ACCEPTS with the colour in fp32 R0 and outputFromH0 clear, which
        // is worse than the refusal it replaced.  Found in review.
        markHalfColourDest(out, outIndex);
        out.srcs[0] = tempSrc(selected);
        program_.instrs.push_back(out);
    }

    std::string unsupportedInstructionDiagnostic(const IRInstruction& inst) const
    {
        std::string message = std::string("nv40-general: unsupported IR op ") +
                              irOpToString(inst.op);
        if (inst.op == IROp::Call && !inst.targetName.empty())
            message += " @" + inst.targetName;
        return message + " (entry '" + entry_.name + "', result " +
               inst.resultType.toString() + ")";
    }

    void lowerInstruction(const IRInstruction& inst)
    {
        // The entry's value table only holds constants and named
        // values - getValue() returns null for ordinary instruction
        // results, so their widths were unobservable downstream and
        // every reader silently assumed Float4 (measured: the
        // conservative vec-construct guard exists because of it).
        // Every instruction knows its own result type right here;
        // record it once, centrally, before dispatch.
        if (inst.result != InvalidIRValue && !inst.resultType.isMatrix())
            valueWidth_[inst.result] = inst.resultType.componentCount();
        switch (inst.op) {
        case IROp::LoadAttribute:
        case IROp::LoadVarying:
            lowerInputLoad(inst);
            return;
        case IROp::VecShuffle:
            lowerVecShuffle(inst);
            return;
        case IROp::VecExtract:
            lowerVecExtract(inst);
            return;
        case IROp::VecInsert:
            lowerVecInsert(inst);
            return;
        case IROp::VecConstruct:
            lowerVecConstruct(inst);
            return;
        case IROp::Saturate:
            lowerUnary(inst, VOp::Mov, true);
            return;
        case IROp::Add:
            if (indexOffsetOf_.count(inst.result)) return;   // part of the constant address
            lowerBinary(inst, VOp::Add);
            return;
        case IROp::Sub:
            if (indexOffsetOf_.count(inst.result)) return;
            lowerBinary(inst, VOp::Add, true);
            return;
        case IROp::Mul:
            lowerBinary(inst, VOp::Mul);
            return;
        case IROp::Div:
            lowerDiv(inst);
            return;
        case IROp::Mad:
            lowerTernary(inst, VOp::Mad);
            return;
        case IROp::LoadUniform:
            lowerLoadUniform(inst);
            return;
        case IROp::MatConstruct:
            lowerMatConstruct(inst);
            return;
        case IROp::MatMul:
            lowerMatMul(inst);
            return;
        case IROp::MatVecMul:
            lowerMatVecMul(inst);
            return;
        case IROp::VecMatMul:
            lowerVecMatMul(inst);
            return;
        case IROp::Transpose:
            lowerTranspose(inst);
            return;
        case IROp::Lit:
            lowerLit(inst);
            return;
        case IROp::Sin:
            lowerUnary(inst, VOp::Sin, false);
            return;
        case IROp::Cos:
            lowerUnary(inst, VOp::Cos, false);
            return;
        case IROp::Ddx:
            lowerDerivative(inst, VOp::Ddx);
            return;
        case IROp::Ddy:
            lowerDerivative(inst, VOp::Ddy);
            return;
        case IROp::PackHalf2:     lowerPack(inst, VOp::Pk2h,  false, "pack_2half");     return;
        case IROp::UnpackHalf2:   lowerPack(inst, VOp::Up2h,  true,  "unpack_2half");   return;
        case IROp::PackUByte4:    lowerPack(inst, VOp::Pk4ub, false, "pack_4ubyte");    return;
        case IROp::UnpackUByte4:  lowerPack(inst, VOp::Up4ub, true,  "unpack_4ubyte");  return;
        case IROp::PackByte4:     lowerPack(inst, VOp::Pk4b,  false, "pack_4byte");     return;
        case IROp::UnpackByte4:   lowerPack(inst, VOp::Up4b,  true,  "unpack_4byte");   return;
        case IROp::PackUShort2:   lowerPack(inst, VOp::Pk2us, false, "pack_2ushort");   return;
        case IROp::UnpackUShort2: lowerPack(inst, VOp::Up2us, true,  "unpack_2ushort"); return;
        case IROp::Tan:
            lowerTan(inst);
            return;
        case IROp::Asin:
            lowerAsinAcos(inst, /*acos=*/false);
            return;
        case IROp::Acos:
            lowerAsinAcos(inst, /*acos=*/true);
            return;
        case IROp::Atan:
            lowerAtan(inst);
            return;
        case IROp::Atan2:
            lowerAtan2(inst);
            return;
        case IROp::Cross:
            lowerCross(inst);
            return;
        case IROp::Exp:
            lowerExpLog(inst, /*base2=*/false, /*isLog=*/false);
            return;
        case IROp::Exp2:
            lowerExpLog(inst, /*base2=*/true, /*isLog=*/false);
            return;
        case IROp::Log:
            lowerExpLog(inst, /*base2=*/false, /*isLog=*/true);
            return;
        case IROp::Log2:
            lowerExpLog(inst, /*base2=*/true, /*isLog=*/true);
            return;
        case IROp::Log10:
            lowerExpLog(inst, /*base2=*/false, /*isLog=*/true,
                        /*base10=*/true);
            return;
        case IROp::RSqrt:
            lowerUnary(inst, VOp::Rsq, false);
            return;
        case IROp::Length:
            lowerLength(inst);
            return;
        case IROp::Normalize:
            lowerNormalize(inst);
            return;
        case IROp::Pow:
            lowerPow(inst);
            return;
        case IROp::Dot:
            // The width that picks DP4 over DP3 is the OPERANDS', not the
            // result's.  A dot product's result is a SCALAR, always, so
            // `resultType.componentCount() >= 4` was never true and every
            // dot lowered to DP3 - a 4D dot silently dropping its w term.
            // test_42_dot4 was the only shader in the corpus with one, and
            // it was the last general-path mismatch in the set
            // (operand-lane-width).
            {
                // ... and a 2-wide dot is DP2, not DP3 over a register
                // whose third lane nothing wrote (two-lane-dot): the
                // operands are written with a two-lane mask, so DP3
                // reads x*x + y*y + whatever the allocator left in z.
                // The established compiler emits DP2 here.  Width 1 keeps its old
                // spelling until someone measures the established compiler on a
                // scalar dot; guessing it into this commit would be the
                // same mistake in the other direction.
                const int w =
                    std::max(valueWidthOf(inst.operands[0]),
                             inst.operands.size() > 1
                                 ? valueWidthOf(inst.operands[1]) : 0);
                // The vertex unit has no DP2 opcode: MUL and ADD there, as
                // the established compiler has it.  It was a DP3, which
                // added the product of the third lanes.
                if (w == 2 && profile_ != GeneralProfile::Fragment && inst.operands.size() > 1 &&
                    inst.result != InvalidIRValue) {
                    VSrc a = resolve(inst.operands[0]), b = resolve(inst.operands[1]);
                    // A literal operand can hold a zero for the third lane:
                    // one DP3, where the established compiler takes two.
                    if (a.kind == VSrcKind::Literal || b.kind == VSrcKind::Literal) {
                        VSrc& lit = b.kind == VSrcKind::Literal ? b : a;
                        const auto lane = [&](int k) {
                            return lit.literalLanes > 1 ? lit.literal[lit.swizzle[k]] : lit.literal[0];
                        };
                        lit.literal = {lane(0), lane(1), 0.0f, 0.0f};
                        lit.literalLanes = 4;
                        lit.swizzle = {0, 1, 2, 3};
                        VSrc& other = b.kind == VSrcKind::Literal ? a : b;
                        other.swizzle = {other.swizzle[0], other.swizzle[1], other.swizzle[0], other.swizzle[0]};
                        VInstr dp;
                        dp.op = VOp::Dp3;
                        dp.dst.index = define(inst.result);
                        dp.dst.writemask = 0x1;
                        dp.srcs[0] = a;
                        dp.srcs[1] = b;
                        program_.instrs.push_back(dp);
                        return;
                    }
                    emitVertexDot2(a, b, define(inst.result), newVReg());
                    return;
                }
                const bool dp2 = (w == 2 &&
                                  profile_ == GeneralProfile::Fragment);
                lowerBinary(inst, w >= 4 ? VOp::Dp4
                                : dp2    ? VOp::Dp2
                                         : VOp::Dp3);
            }
            return;
        case IROp::Min:
            lowerBinary(inst, VOp::Min);
            return;
        case IROp::Max:
            lowerBinary(inst, VOp::Max);
            return;
        case IROp::Clamp:
            lowerClamp(inst);
            return;
        case IROp::Lerp:
            lowerLerp(inst);
            return;
        case IROp::Step:
            lowerStep(inst);
            return;
        case IROp::SmoothStep:
            lowerSmoothStep(inst);
            return;
        case IROp::Distance:
            lowerDistance(inst);
            return;
        case IROp::Reflect:
            lowerReflect(inst);
            return;
        case IROp::FaceForward:
            lowerFaceForward(inst);
            return;
        case IROp::Refract:
            lowerRefract(inst);
            return;
        case IROp::CmpLe:
            lowerCmpLE(inst);
            return;
        case IROp::CmpLt:
            lowerBinary(inst, VOp::Slt);
            return;
        case IROp::CmpGt:
            lowerBinary(inst, VOp::Sgt);
            return;
        case IROp::CmpGe:
            lowerBinary(inst, VOp::Sge);
            return;
        case IROp::CmpEq:
            lowerBinary(inst, VOp::Seq);
            return;
        case IROp::CmpNe:
            lowerBinary(inst, VOp::Sne);
            return;
        case IROp::Neg:
            lowerMovWithModifier(inst, true, false);
            return;
        // Logical ops act on the 0/1 booleans the comparison
        // lowerings produce (the frontend types them bool/bvec):
        // AND is multiplication, OR is max, NOT is 1-x.  All
        // component-wise, so bvec operands work unchanged.
        case IROp::LogicalAnd:
            if (comparisonLogicalValues_.count(inst.result)) {
                lowerComparisonLogical(inst, false);
                return;
            }
            lowerBinary(inst, VOp::Mul);
            return;
        case IROp::LogicalOr:
            if (comparisonLogicalValues_.count(inst.result)) {
                lowerComparisonLogical(inst, true);
                return;
            }
            lowerBinary(inst, VOp::Max);
            return;
        case IROp::LogicalNot:
            lowerLogicalNot(inst);
            return;
        case IROp::Abs:
            lowerMovWithModifier(inst, false, true);
            return;
        case IROp::Frac:
            lowerUnary(inst, VOp::Frc, false);
            return;
        case IROp::Floor:
            lowerUnary(inst, VOp::Flr, false);
            return;
        case IROp::Ceil:
            lowerCeil(inst);
            return;
        case IROp::Round:
            lowerRound(inst);
            return;
        case IROp::Sign:
            lowerSign(inst);
            return;
        case IROp::Trunc:
            lowerTrunc(inst);
            return;
        case IROp::Sqrt:
            lowerSqrt(inst);
            return;
        case IROp::Mod:
            lowerMod(inst);
            return;
        case IROp::FloatToHalf:
            lowerPrecisionCast(inst, true);
            return;
        case IROp::HalfToFloat:
            lowerPrecisionCast(inst, false);
            return;
        case IROp::FloatToInt:
            lowerFloatToInt(inst);
            return;
        case IROp::IntToFloat:
            lowerIntToFloat(inst);
            return;
        case IROp::Select:
            lowerSelect(inst);
            return;
        case IROp::TexSample:
            lowerTex(inst);
            return;
        case IROp::TexSampleProj:
            lowerTex(inst, VOp::Txp);
            return;
        case IROp::TexSampleBias:
            lowerTex(inst, VOp::TexBias);
            return;
        case IROp::TexSampleLod:
            // A vertex tex2Dlod is the vertex fetch; a fragment one is TXL
            // with the coordinate's w as the LOD (measured on the established compiler).
            if (profile_ == GeneralProfile::Vertex) {
                lowerVpFetch(inst, VOp::Txl);
                return;
            }
            lowerTex(inst, VOp::TexLod);
            return;
        case IROp::TexSampleGrad:
            if (profile_ == GeneralProfile::Vertex) {
                // The vertex fetch has a level and no derivatives.  The
                // front end has warned that they have no effect.
                lowerVpFetch(inst, VOp::Tex);
                return;
            }
            lowerTex(inst, VOp::TexGrad);
            return;
        case IROp::StoreOutput:
            lowerStoreOutput(inst);
            return;
        case IROp::Discard:
            lowerDiscard(inst);
            return;
        case IROp::LoopCarry:
            lowerLoopCarry(inst);
            return;
        case IROp::LoopBegin:
        case IROp::LoopEnd: {
            VInstr marker;
            marker.op = inst.op == IROp::LoopBegin ? VOp::LoopBegin : VOp::LoopEnd;
            marker.dst.none = true;
            marker.dst.index = -1;
            marker.dst.writemask = 0;
            marker.loopCount = inst.componentIndex;
            program_.instrs.push_back(marker);
            ++addressRegion_;
            return;
        }
        case IROp::LoopBreakIf:
            lowerLoopBreak(inst);
            return;
        case IROp::LoopLatch:
            lowerLoopLatch(inst);
            return;
        case IROp::LoopOut: {
            const auto it = program_.valueToVReg.find(inst.operands.empty() ? InvalidIRValue : inst.operands[0]);
            if (it == program_.valueToVReg.end()) {
                program_.diagnostics.push_back("nv40-general: loop-out of a value that is not a carry; refusing");
                program_.loweringFailed = true;
                return;
            }
            program_.valueToVReg[inst.result] = it->second;
            return;
        }
        case IROp::Return:
        case IROp::Comment:
        case IROp::Nop:
            return;
        case IROp::Bitcast:
            // Only a bool source is lowered; every other bitcast
            // keeps the named refusal below (signedness, uint casts).
            if (lowerBoolBitcast(inst)) return;
            [[fallthrough]];
        default:
            if (std::string msg = profileUnsupportedDiagnostic(inst);
                !msg.empty())
            {
                program_.diagnostics.push_back(msg);
                program_.loweringFailed = true;
                return;
            }
            // An op we do not implement is a REFUSAL, not a note.  This used
            // to push a diagnostic and return while the caller emitted the
            // remaining instructions and exited 0, so a shader using discard,
            // sqrt, floor or a comparison silently lost it.  Three shaders
            // still exited 0 this way after resolve() began refusing, because
            // an unimplemented op whose result nothing reads leaves nothing
            // unresolved downstream - discard has no result at all.
            program_.diagnostics.push_back(unsupportedInstructionDiagnostic(inst));
            program_.loweringFailed = true;
            return;
        }
    }

    // Record a TEXCOORD's DECLARED width, keyed by the input-source code
    // fragmentInputSrc already resolved, so the spellings this accepts
    // cannot drift from the ones that populate the read mask (TEX0 is
    // TEXCOORD0).
    void noteTexcoordWidth(int inputSrcCode, int components)
    {
        if (inputSrcCode < NVFX_FP_OP_INPUT_SRC_TC(0) ||
            inputSrcCode > NVFX_FP_OP_INPUT_SRC_TC(9))
            return;
        int& w = program_.texcoordDeclaredWidth[
            inputSrcCode - NVFX_FP_OP_INPUT_SRC_TC(0)];
        w = std::max(w, components);
    }

    bool valueUsedInEntry(IRValueID id) const
    {
        for (const auto& block : entry_.blocks) {
            if (!block) continue;
            for (const auto& inst : block->instructions) {
                if (!inst) continue;
                for (IRValueID op : inst->operands)
                    if (op == id) return true;
            }
        }
        return false;
    }

    void bindFragmentMatrixInput(IRValueID valueId, const IRTypeInfo& type,
                                 const std::string& sem, int baseSemIdx,
                                 const std::string& inputName,
                                 const std::string& rawSemanticName)
    {
        const int rows = std::max(1, type.matrixRows);
        const int cols = std::max(1, type.matrixCols);
        const bool repeated = (sem == "FOG" || sem == "FOGC" || sem == "FOGFRAC" ||
                               sem == "WPOS" || sem == "POSITION" || sem == "FACE" ||
                               sem == "DIFFUSE" || sem == "SPECULAR");
        int limit = 0;
        if (sem == "TEXCOORD" || sem == "TEX") limit = 10;
        else if (sem == "COLOR" || sem == "COL") limit = 2;
        else if (!repeated) {
            const std::string semantic = !rawSemanticName.empty()
                ? rawSemanticName
                : (sem.empty() ? "<none>" : sem + std::to_string(baseSemIdx));
            program_.diagnostics.push_back(
                "nv40-general: unsupported matrix input semantic '" + semantic +
                "' for entry '" + entry_.name + "' input '" + inputName +
                "' (" + type.toString() + ")");
            program_.loweringFailed = true;
            return;
        }
        if (limit > 0 && (baseSemIdx < 0 || baseSemIdx + rows > limit)) {
            program_.diagnostics.push_back(
                "C5102: input semantic attribute \"" + sem +
                "\" has too big of a numeric index (" +
                std::to_string(baseSemIdx + rows - 1) + ")");
            program_.loweringFailed = true;
            return;
        }
        MatrixValue mv;
        mv.rows = rows;
        mv.cols = cols;
        mv.rowSrcs.reserve(static_cast<size_t>(rows));
        for (int row = 0; row < rows; ++row) {
            const int rowSemIdx = repeated ? baseSemIdx : (baseSemIdx + row);
            const int idx = fragmentInputSrc(sem, rowSemIdx);
            if (idx < 0) {
                program_.diagnostics.push_back(
                    "nv40-general: unsupported matrix input semantic '" + sem +
                    std::to_string(rowSemIdx) + "' for entry '" + entry_.name +
                    "' input '" + inputName + "' (" + type.toString() + ")");
                program_.loweringFailed = true;
                return;
            }
            mv.rowSrcs.push_back(fragmentInputSource(idx, sem));
            noteTexcoordWidth(idx, cols);
        }
        matrixValues_[valueId] = std::move(mv);
    }

    void bindVertexMatrixInput(IRValueID valueId, const IRTypeInfo& type,
                               const std::string& sem, int baseSemIdx,
                               const std::string& inputName,
                               const std::string& rawSemanticName)
    {
        const int rows = std::max(1, type.matrixRows);
        const int cols = std::max(1, type.matrixCols);
        const bool repeated = (sem == "POSITION" || sem == "NORMAL" ||
                               sem == "TANGENT" || sem == "BINORMAL" ||
                               sem == "DIFFUSE" || sem == "SPECULAR");
        int limit = 0;
        if (sem == "TEXCOORD" || sem == "TEX") limit = 8;
        else if (sem == "ATTR" || sem.empty()) limit = 16;
        else if (sem == "COLOR" || sem == "COL") limit = 2;
        else if (!repeated) {
            const std::string semantic = !rawSemanticName.empty()
                ? rawSemanticName
                : (sem.empty() ? "<none>" : sem + std::to_string(baseSemIdx));
            program_.diagnostics.push_back(
                "nv40-general: unsupported matrix input semantic '" + semantic +
                "' for entry '" + entry_.name + "' input '" + inputName +
                "' (" + type.toString() + ")");
            program_.loweringFailed = true;
            return;
        }
        if (limit > 0 && (baseSemIdx < 0 || baseSemIdx + rows > limit)) {
            const std::string attrName = sem.empty() ? "ATTR" : sem;
            program_.diagnostics.push_back(
                "C5102: input semantic attribute \"" + attrName +
                "\" has too big of a numeric index (" +
                std::to_string(baseSemIdx + rows - 1) + ")");
            program_.loweringFailed = true;
            return;
        }
        MatrixValue mv;
        mv.rows = rows;
        mv.cols = cols;
        mv.rowSrcs.reserve(static_cast<size_t>(rows));
        for (int row = 0; row < rows; ++row) {
            const int rowSemIdx = repeated ? baseSemIdx : (baseSemIdx + row);
            const int idx = vertexInputIndex(sem, rowSemIdx);
            if (idx < 0 || idx >= 16) {
                program_.diagnostics.push_back(
                    "nv40-general: unsupported matrix input semantic '" + sem +
                    std::to_string(rowSemIdx) + "' for entry '" + entry_.name +
                    "' input '" + inputName + "' (" + type.toString() + ")");
                program_.loweringFailed = true;
                return;
            }
            mv.rowSrcs.push_back(inputSrc(idx));
        }
        matrixValues_[valueId] = std::move(mv);
    }

    void lowerInputLoad(const IRInstruction& inst)
    {
        const std::string sem = toUpper(inst.semanticName);
        if (inst.resultType.isMatrix()) {
            if (inst.resultType.isArray()) {
                program_.diagnostics.push_back(
                    "nv40-general: varying matrix array input is not lowered; refusing");
                program_.loweringFailed = true;
                return;
            }
            std::string inputName = inst.structParamName;
            if (!inst.fieldName.empty()) {
                if (!inputName.empty()) inputName += ".";
                inputName += inst.fieldName;
            }
            if (inputName.empty()) inputName = inst.targetName;
            if (inputName.empty()) inputName = "%" + std::to_string(inst.result);
            if (profile_ == GeneralProfile::Fragment)
                bindFragmentMatrixInput(inst.result, inst.resultType, sem, inst.semanticIndex,
                                        inputName, inst.rawSemanticName);
            else
                bindVertexMatrixInput(inst.result, inst.resultType, sem, inst.semanticIndex,
                                      inputName, inst.rawSemanticName);
            return;
        }
        if (inst.fieldName.find('[') != std::string::npos)
        {
            // Array element validity is a LIVE-input rule. An unused tail
            // outside the semantic range must not reject a valid first read.
            const bool vertex = profile_ == GeneralProfile::Vertex;
            int limit = 0;
            if (sem == "TEXCOORD") limit = vertex ? 8 : 10;
            else if (sem == "COLOR") limit = 2;
            else if (vertex && (sem == "ATTR" || sem.empty())) limit = 16;   // empty: a member without a semantic
            else if (!inst.structParamName.empty() &&
                     !(vertex && (sem == "POSITION" || sem == "NORMAL" ||
                       sem == "TANGENT" || sem == "BINORMAL" ||
                       sem == "DIFFUSE" || sem == "SPECULAR")) &&
                     !(!vertex && (sem == "FOG" || sem == "FOGC")))
            {
                program_.diagnostics.push_back("input array semantic '" + sem +
                    "' has no modelled array binding in our compiler (input-array-semantic-binding)");
                program_.loweringFailed = true;
                return;
            }
            if (inst.semanticIndex < 0 || (limit && inst.semanticIndex >= limit))
            {
                program_.diagnostics.push_back("C5102: input array semantic index exceeds its resource range");
                program_.loweringFailed = true;
                return;
            }
        }
        const int idx = profile_ == GeneralProfile::Vertex
            ? vertexInputIndex(sem, inst.semanticIndex)
            : fragmentInputSrc(sem, inst.semanticIndex);
        if (idx < 0) {
            std::string inputName = inst.structParamName;
            if (!inst.fieldName.empty()) {
                if (!inputName.empty()) inputName += ".";
                inputName += inst.fieldName;
            }
            if (inputName.empty()) inputName = inst.targetName;
            if (inputName.empty()) inputName = "%" + std::to_string(inst.result);
            const std::string semantic = !inst.rawSemanticName.empty()
                ? inst.rawSemanticName
                : (inst.semanticName.empty() ? "<none>"
                   : inst.semanticName + std::to_string(inst.semanticIndex));
            program_.diagnostics.push_back(
                "nv40-general: unsupported input semantic '" + semantic +
                "' for entry '" + entry_.name + "' input '" + inputName +
                "' (" + inst.resultType.toString() + ")");
            return;
        }
        program_.valueToSource[inst.result] = profile_ == GeneralProfile::Fragment
            ? fragmentInputSource(idx, sem) : inputSrc(idx);
        if (profile_ == GeneralProfile::Fragment)
            noteTexcoordWidth(idx, inst.resultType.componentCount());
        // Inputs have no IRValue in the entry table, so their width is
        // otherwise unobservable downstream (the old default silently
        // read as Float4).  Record the declared width here; every width
        // consumer checks this map before falling back.
        valueWidth_[inst.result] = inst.resultType.componentCount();
    }

    void lowerVecShuffle(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        VSrc src = resolve(inst.operands[0]);
        assignSwizzle(src, inst.swizzleMask, inst.resultType.componentCount());
        program_.valueToSource[inst.result] = src;
    }

    // The integer value of a constant operand, for an index rather than a
    // number: an array or matrix subscript arrives as int32 here.
    bool constantIndex(IRValueID id, int& out) const
    {
        const IRValue* value = entry_.getValue(id);
        auto* constant = dynamic_cast<const IRConstant*>(value);
        if (!constant) return false;
        if (std::holds_alternative<int32_t>(constant->value))
            out = std::get<int32_t>(constant->value);
        else if (std::holds_alternative<uint32_t>(constant->value))
            out = static_cast<int>(std::get<uint32_t>(constant->value));
        else if (std::holds_alternative<float>(constant->value)) {
            const float f = std::get<float>(constant->value);
            if (static_cast<float>(static_cast<int>(f)) != f) return false;
            out = static_cast<int>(f);
        } else {
            return false;
        }
        return true;
    }

    void lowerVecExtract(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;

        // `m[r]` on a matrix is the whole row source - not a lane of
        // something.  Without this a uniform-matrix operand resolved to
        // nothing and the program refused to lower (uniform-matrix-row-index).  The row
        // is OPERAND 1: the IR for m[0] and m[2] differs only there, and
        // both carry componentIndex 0, so reading the field would compile
        // every row as row 0.
        if (inst.operands.size() >= 2 && !inst.resultType.isMatrix()) {
            const auto matIt = matrixValues_.find(inst.operands[0]);
            if (matIt != matrixValues_.end()) {
                int row = 0;
                if (constantIndex(inst.operands[1], row) &&
                    row >= 0 && row < matIt->second.rows) {
                    program_.valueToSource[inst.result] =
                        matIt->second.rowSrcs[static_cast<size_t>(row)];
                    return;
                }
                program_.diagnostics.push_back(
                    "nv40-general: matrix row index is not a constant in range (varying-matrix-row-index); refusing");
                program_.loweringFailed = true;
                return;
            }
        }

        // Indexed extraction carries the selector as operand 1; its
        // componentIndex remains zero, just as for matrix rows above.
        int lane = inst.componentIndex;
        if (inst.operands.size() >= 2)
            constantIndex(inst.operands[1], lane);
        lane = std::max(0, std::min(3, lane));
        VSrc src = resolve(inst.operands[0]);
        assignSwizzle(src, lane, 1);
        program_.valueToSource[inst.result] = src;
    }

    void appendInsertMove(VInstr move)
    {
        move.preservePartialOutputMask = true;
        if (!program_.instrs.empty()) {
            VInstr& prior = program_.instrs.back();
            const VSrc& a = prior.srcs[0];
            const VSrc& b = move.srcs[0];
            // Merge only adjacent ordinary MOVs with disjoint writes and
            // the same source storage. Swizzles remain lane-specific.
            // A self-read must stay sequential: MOV v.x,v.y; MOV v.z,v.x
            // cannot become a simultaneous two-lane MOV.
            if (prior.op == VOp::Mov && !prior.dst.output && !prior.dst.none &&
                !prior.dst.address && !prior.dst.outputPin && !prior.dst.fp16 &&
                prior.dst.preferredPhys == -1 && prior.dst.index == move.dst.index &&
                !(prior.dst.writemask & move.dst.writemask) &&
                !prior.sat && !prior.ccUpdate && prior.predicate == 0 &&
                !prior.disablePc && prior.fpScale == 0 && prior.fpPrecisionOverride == -1 &&
                !prior.stubFenceBefore && !prior.stubFenceBrBefore &&
                a.kind == b.kind && a.index == b.index && a.fp16 == b.fp16 &&
                a.embeddedUniform == b.embeddedUniform && a.literalLanes == b.literalLanes &&
                std::memcmp(a.literal.data(), b.literal.data(), sizeof(a.literal)) == 0 &&
                a.neg == b.neg && a.abs == b.abs && a.relative == b.relative &&
                a.addrReg == b.addrReg && a.addrLane == b.addrLane &&
                !(b.kind == VSrcKind::Temp && b.index == move.dst.index)) {
                for (int lane = 0; lane < 4; ++lane)
                    if (move.dst.writemask & (1 << lane))
                        prior.srcs[0].swizzle[lane] = b.swizzle[lane];
                prior.dst.writemask |= move.dst.writemask;
                prior.preservePartialOutputMask = true;
                return;
            }
        }
        program_.instrs.push_back(move);
    }

    // FP: `c.r += 0.1` reads c.r and then replaces it, so the vector has
    // two readers (the element read and the insert) and the insert used to
    // copy the other three lanes into a new register first.  The base can
    // be written in place when nothing can read it afterwards: its other
    // readers are element or swizzle selections already lowered, and every
    // reader of those selections is already lowered into a register of its
    // own (or is this insert).  A reader that is anything else - a select
    // keeping the base as its other arm, a store, a value still to come, a
    // read inside a loop region (counted twice by useCount_) - keeps the copy.
    bool baseDiesAtInsert(const IRInstruction& inst, int baseVreg) const
    {
        if (profile_ != GeneralProfile::Fragment) return false;
        // A half vector keeps the copy: its register's bank and precision
        // belong to the writers already in it (markHalfComputation), and a
        // half lane written into a full-precision fetch result does not
        // merge with its neighbours.
        if (inst.resultType.elementType == IRType::Float16) return false;
        const IRValueID base = inst.operands[0];
        const auto materialised = [&](IRValueID v) {
            const auto r = program_.valueToVReg.find(v);
            if (r == program_.valueToVReg.end() || r->second == baseVreg) return false;
            const auto a = program_.valueToSource.find(v);
            return a == program_.valueToSource.end() ||
                   !(a->second.kind == VSrcKind::Temp && a->second.index == baseVreg);
        };
        const auto bu = users_.find(base);
        const auto bc = useCount_.find(base);
        if (bu == users_.end() || bc == useCount_.end() || bu->second.size() != bc->second)
            return false;
        for (const IRInstruction* u : bu->second) {
            if (u == &inst) continue;
            const bool selection =
                (u->op == IROp::VecExtract || u->op == IROp::VecShuffle) &&
                u->operands.size() == 1 && u->result != InvalidIRValue;
            if (!selection || !lowered_.count(u)) return false;
            const auto vu = users_.find(u->result);
            const auto vc = useCount_.find(u->result);
            if (vu == users_.end()) continue;
            if (vc == useCount_.end() || vu->second.size() != vc->second) return false;
            for (const IRInstruction* w : vu->second) {
                if (w == &inst) continue;
                if (!lowered_.count(w) || w->result == InvalidIRValue || !materialised(w->result))
                    return false;
            }
        }
        // No other value shares the base's register (an earlier in-place
        // insert leaves its own base mapped there: that one is dead by this
        // same rule only if it has no reader left, which its count says).
        for (const auto& [v, reg] : program_.valueToVReg) {
            if (reg != baseVreg || v == base) continue;
            const auto vu = users_.find(v);
            if (vu == users_.end()) continue;
            for (const IRInstruction* w : vu->second)
                if (w != &inst && !lowered_.count(w)) return false;
        }
        return true;
    }

    void lowerVecInsert(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        const auto baseIt = program_.valueToVReg.find(inst.operands[0]);
        const int lane = std::max(0, std::min(3, inst.componentIndex));
        const int laneMask = 1 << lane;

        const auto isOutputParam = [&](IRValueID id) {
            for (const auto& p : entry_.parameters) {
                if (p.valueId == id && p.storage == StorageQualifier::Out)
                    return true;
            }
            return false;
        };

        if (baseIt == program_.valueToVReg.end()) {
            // The base is a value that lives in a SOURCE register rather
            // than a temp: a varying passed straight through with one lane
            // overridden, `float4 c = color; c.x = 0.5;`.  Returning here
            // left the insert's result undefined and the consuming store
            // refused with "operand could not be resolved" - the general
            // path's half of literal-lane-insert, filed as partial-varying-materialization.
            //
            // Materialise the base into a temp, masked to the lanes the
            // insert does NOT write, then write the lane.  That is the
            // established compiler's shape for the same source (`MOV R0.yzw, f[TEX0]`
            // then `MOV R0.x, {0.5,0,0,0}.x`), and it avoids copying a lane
            // that is about to be overwritten.
            // NOTHING TO COPY.  Two bases carry no value to preserve: an
            // OUT parameter, and an UNINITIALISED declaration - `half4 c;
            // c.xyz = ...; c.a = ...;` builds its whole value by inserts,
            // and the base %n has no producer anywhere in the function.
            // Both want the same emission: define the result and write
            // the lane, copying nothing.  th06_add is the second
            // (half-precision-lowering); the established compiler agrees, never materialising `c`
            // at all and writing R0.w and R0.xyz from the two chains.
            //
            // "No producer" is checked against every instruction's result,
            // NOT against "the lowering has not resolved it yet": a base
            // whose own lowering failed must still fall through to the
            // refusal below, or this turns a dropped computation into a
            // partial value.
            // Constants live in the IR value table, not the instruction
            // result set. They are initialized bases with lanes to preserve.
            const bool constantBase = dynamic_cast<const IRConstant*>(
                entry_.getValue(inst.operands[0])) != nullptr;
            const bool nothingToCopy =
                isOutputParam(inst.operands[0]) ||
                (!constantBase && !program_.valueToSource.count(inst.operands[0]) &&
                 !definedValues_.count(inst.operands[0]));
            if (!nothingToCopy) {
                if (!constantBase && !program_.valueToSource.count(inst.operands[0]))
                    return;
                const int baseReg = define(inst.result);
                program_.valueToVReg[inst.result] = baseReg;

                VInstr base;
                base.op = VOp::Mov;
                base.dst.index = baseReg;
                base.dst.writemask = 0xf & ~laneMask;
                base.srcs[0] = resolve(inst.operands[0]);
                program_.instrs.push_back(base);

                VInstr lane_;
                lane_.op = VOp::Mov;
                lane_.dst.index = baseReg;
                lane_.dst.writemask = laneMask;
                lane_.srcs[0] = resolve(inst.operands[1]);
                // NOT forced to {0,0,0,0}: resolve() has already
                // replicated swizzle[0] for a width-1 value, which for a
                // LANE EXTRACT is the lane it selected.  Forcing lane 0
                // here made `color.y = lit.y` emit `MOV R0.y, R16.x` -
                // the red channel broadcast into green and blue
                // (operand-lane-width's remaining four).  broadcastScalar's own
                // comment warns against exactly this.
                appendInsertMove(lane_);
                return;
            }

            const int resultReg = define(inst.result);
            program_.valueToVReg[inst.result] = resultReg;

            VInstr vi;
            vi.op = VOp::Mov;
            vi.dst.index = resultReg;
            vi.dst.writemask = laneMask;
            vi.srcs[0] = resolve(inst.operands[1]);
            // NOT forced to {0,0,0,0}: resolve() has already
            // replicated swizzle[0] for a width-1 value, which for a
            // LANE EXTRACT is the lane it selected.  Forcing lane 0
            // here made `color.y = lit.y` emit `MOV R0.y, R16.x` -
            // the red channel broadcast into green and blue
            // (operand-lane-width's remaining four).  broadcastScalar's own
            // comment warns against exactly this.
            appendInsertMove(vi);
            return;
        }

        // VecInsert creates a new SSA value. Reusing the base's vreg is
        // valid only when no other IR consumer can still observe the base.
        // In particular, a flattened conditional retains it as the else
        // arm: overwriting it here makes both SelPred arms the then value.
        if (useCount_[inst.operands[0]] > 1 && !baseDiesAtInsert(inst, baseIt->second)) {
            const int resultReg = define(inst.result);
            VInstr copy;
            copy.op = VOp::Mov;
            copy.dst.index = resultReg;
            // Absent vector lanes must stay absent: a producer fold can
            // send this mask directly to a vertex TEXCOORD export.
            copy.dst.writemask =
                ((1 << inst.resultType.componentCount()) - 1) & ~laneMask;
            copy.srcs[0] = resolve(inst.operands[0]);
            // A scalar .x insert replaces every declared lane.
            if (copy.dst.writemask != 0)
                program_.instrs.push_back(copy);

            VInstr insert;
            insert.op = VOp::Mov;
            insert.dst.index = resultReg;
            insert.dst.writemask = laneMask;
            insert.srcs[0] = resolve(inst.operands[1]);
            appendInsertMove(insert);
            return;
        }

        if (!program_.instrs.empty()) {
            VInstr& producer = program_.instrs.back();
            if (!producer.dst.output &&
                producer.dst.index == baseIt->second &&
                useCount_[inst.operands[0]] == 1)
                producer.dst.writemask &= ~laneMask;
        }

        program_.valueToVReg[inst.result] = baseIt->second;
        VInstr vi;
        vi.op = VOp::Mov;
        vi.dst.index = baseIt->second;
        vi.dst.writemask = laneMask;
        vi.srcs[0] = resolve(inst.operands[1]);
        // NOT forced to {0,0,0,0}: resolve() has already
        // replicated swizzle[0] for a width-1 value, which for a
        // LANE EXTRACT is the lane it selected.  Forcing lane 0
        // here made `color.y = lit.y` emit `MOV R0.y, R16.x` -
        // the red channel broadcast into green and blue
        // (operand-lane-width's remaining four).  broadcastScalar's own
        // comment warns against exactly this.
        appendInsertMove(vi);
    }

    void lowerVecConstruct(const IRInstruction& inst)
    {
        if (tryFoldPowDotVecConstruct(inst))
            return;
        if (deferVpLodCoordConstruct(inst))
            return;

        if (inst.result == InvalidIRValue || inst.operands.empty() ||
            inst.operands.size() > 4)
            return;

        const int resultWidth = inst.resultType.componentCount();

        // Fast path, preserved from the original lowering: float4(vec3
        // already in a vreg, scalar) aliases the base register and writes
        // only .w - one instruction, at the cost of mutating the base
        // vreg in place. Only a single-use vec3 can be consumed this way:
        // two float4 constructions must retain their separate .w values.
        // The scalar-partner check is PROOF the shape fits:
        // an unresolved value's component mask defaults to Float4, so a
        // wide reading proves nothing, but a scalar reading proves a
        // narrow partner.  Everything else takes the general packer
        // below, which is where float4(float2, float2) - the silent
        // wrong-lane miscompile found in review - now emits correctly
        // instead of refusing.
        if (inst.operands.size() == 2 && resultWidth == 4) {
            const int tailMask = valueComponentMask(inst.operands[1]);
            const bool tailIsScalar =
                tailMask != 0 && (tailMask & (tailMask - 1)) == 0;
            const auto baseIt = program_.valueToVReg.find(inst.operands[0]);
            if (tailIsScalar && valueWidthOf(inst.operands[0]) == 3 &&
                useCount_[inst.operands[0]] == 1 &&
                baseIt != program_.valueToVReg.end()) {
                program_.valueToVReg[inst.result] = baseIt->second;
                VInstr vi;
                vi.op = VOp::Mov;
                vi.dst.index = baseIt->second;
                vi.dst.writemask = 0x8;
                vi.srcs[0] = resolve(inst.operands[1]);
                // NOT forced to {0,0,0,0}: resolve() has already
                // replicated swizzle[0] for a width-1 value, which for a
                // LANE EXTRACT is the lane it selected.  Forcing lane 0
                // here made `color.y = lit.y` emit `MOV R0.y, R16.x` -
                // the red channel broadcast into green and blue
                // (operand-lane-width's remaining four).  broadcastScalar's own
                // comment warns against exactly this.
                program_.instrs.push_back(vi);
                return;
            }
        }

        // Scalar broadcast: float3(s), float4(s) and the spelled-out
        // float3(s, s, s) are ONE MOV with the scalar replicated into every
        // result lane.  The established compiler emits exactly that for both spellings
        // (`MOVR R0.xyz, R0.z` for a .rgb store from a texture's .b) and its
        // two containers are byte-identical, so one path serves both here.
        // Before this the single-operand form fell into the packer below,
        // whose width sum (1) never matches a wider result, and refused;
        // that refusal was itself the honest replacement for a silent
        // miscompile that dropped the store (struct-member-lvalue-swizzle), and this is the
        // third and correct state (scalar-constructor-broadcast).  resolve() replicates
        // swizzle[0] for a width-1 value, so the lane a scalar EXTRACT
        // selected is the lane broadcast - never lane 0 forced.
        if (resultWidth > 1) {
            bool sameScalar = valueWidthOf(inst.operands[0]) == 1;
            for (size_t i = 1; sameScalar && i < inst.operands.size(); i++)
                sameScalar = inst.operands[i] == inst.operands[0];
            if (sameScalar) {
                // Lane-only consumers can read the broadcast's source
                // directly, just as they read a .xxx shuffle. Materialising
                // it first gives struct-field inserts an extra vector copy.
                // Keep half materialisation explicit: a half-typed input
                // can still need rounding when moved from a varying.
                const IRInstruction* scalarDef = definitionOf(inst.operands[0]);
                const IRValue* scalarValue = entry_.getValue(inst.operands[0]);
                const IRTypeInfo* scalarType = scalarDef ? &scalarDef->resultType :
                    (scalarValue ? &scalarValue->type : nullptr);
                bool laneOnly = scalarType &&
                    inst.resultType.elementType == IRType::Float32 &&
                    scalarType->elementType == inst.resultType.elementType;
                bool hasReader = false;
                for (const auto& block : entry_.blocks) {
                    if (!block) continue;
                    for (const auto& use : block->instructions) {
                        if (!use) continue;
                        for (IRValueID operand : use->operands) {
                            if (operand != inst.result) continue;
                            hasReader = true;
                            if (use->op != IROp::VecExtract &&
                                use->op != IROp::VecShuffle)
                                laneOnly = false;
                        }
                    }
                }
                if (laneOnly && hasReader) {
                    program_.valueToSource[inst.result] = resolve(inst.operands[0]);
                    return;
                }
                const int dstReg = define(inst.result);
                VInstr vi;
                vi.op = VOp::Mov;
                vi.dst.index = dstReg;
                vi.dst.writemask = componentMaskForWidth(resultWidth);
                vi.srcs[0] = resolve(inst.operands[0]);
                program_.instrs.push_back(vi);
                return;
            }
        }

        // General packer: one MOV per operand into contiguous lanes.
        // Requires every operand's width to be KNOWN from the IR value
        // table and the widths to sum to the result width; anything less
        // refuses loudly - never a plausible container with wrong lanes.
        int widths[4] = {0, 0, 0, 0};
        int total = 0;
        bool known = true;
        for (size_t i = 0; i < inst.operands.size(); i++) {
            const int w = valueWidthOf(inst.operands[i]);
            if (w < 1 || w > 4) {
                known = false;
                break;
            }
            widths[i] = w;
            total += w;
        }
        if (!known || total != resultWidth) {
            std::string what = "nv40-general: vec construction with operand widths (";
            for (size_t i = 0; i < inst.operands.size(); i++) {
                if (i) what += ",";
                const int w = valueWidthOf(inst.operands[i]);
                what += w ? std::to_string(w) : std::string("?");
            }
            what += ") for a " + std::to_string(resultWidth) +
                    "-wide result; refusing rather than packing the wrong lanes";
            program_.diagnostics.push_back(what);
            program_.loweringFailed = true;
            return;
        }

        const int dstReg = define(inst.result);
        int off = 0;
        for (size_t i = 0; i < inst.operands.size(); i++) {
            const int w = widths[i];
            VInstr vi;
            vi.op = VOp::Mov;
            vi.dst.index = dstReg;
            vi.dst.writemask = ((1 << w) - 1) << off;
            vi.srcs[0] = resolve(inst.operands[i]);
            // Compose swizzles: dest lane off+j reads the operand's j-th
            // logical component, which sits at the source's swizzle[j].
            const std::array<uint8_t, 4> orig = vi.srcs[0].swizzle;
            std::array<uint8_t, 4> sw = {orig[0], orig[0], orig[0], orig[0]};
            for (int j = 0; j < w; j++)
                sw[off + j] = orig[j];
            vi.srcs[0].swizzle = sw;
            program_.instrs.push_back(vi);
            off += w;
        }
    }

    bool tryFoldPowDotVecConstruct(const IRInstruction& inst)
    {
        if (profile_ != GeneralProfile::Fragment ||
            inst.result == InvalidIRValue ||
            inst.operands.size() != 4 ||
            inst.operands[0] != inst.operands[1] ||
            inst.operands[0] != inst.operands[2] ||
            !isLiteralOne(inst.operands[3]))
            return false;

        const auto powRegIt = program_.valueToVReg.find(inst.operands[0]);
        if (powRegIt == program_.valueToVReg.end() ||
            program_.instrs.size() < 5)
            return false;

        const int powReg = powRegIt->second;
        const size_t ex2Idx = program_.instrs.size() - 1;
        const size_t mulIdx = ex2Idx - 1;
        const size_t lg2Idx = ex2Idx - 2;
        const VInstr ex2 = program_.instrs[ex2Idx];
        const VInstr mul = program_.instrs[mulIdx];
        const VInstr lg2 = program_.instrs[lg2Idx];
        if (ex2.op != VOp::Ex2 || ex2.dst.index != powReg ||
            mul.op != VOp::Mul || mul.dst.index != powReg ||
            lg2.op != VOp::Lg2 || lg2.dst.index != powReg ||
            lg2.srcs[0].kind != VSrcKind::Temp)
            return false;

        const int maxReg = lg2.srcs[0].index;
        size_t maxIdx = 0;
        bool foundMax = false;
        for (size_t i = 0; i < lg2Idx; ++i) {
            const VInstr& vi = program_.instrs[i];
            if (vi.op == VOp::Max && !vi.dst.output && vi.dst.index == maxReg) {
                maxIdx = i;
                foundMax = true;
            }
        }
        if (!foundMax || program_.instrs[maxIdx].srcs[0].kind != VSrcKind::Temp)
            return false;

        const VInstr maxInstr = program_.instrs[maxIdx];
        const int dotReg = maxInstr.srcs[0].index;
        size_t dotIdx = 0;
        bool foundDot = false;
        for (size_t i = 0; i < maxIdx; ++i) {
            const VInstr& vi = program_.instrs[i];
            if (vi.op == VOp::Dp3 && !vi.dst.output && vi.dst.index == dotReg) {
                dotIdx = i;
                foundDot = true;
            }
        }
        if (!foundDot)
            return false;

        const VInstr dot = program_.instrs[dotIdx];
        if (dot.srcs[0].kind != VSrcKind::Input ||
            dot.srcs[1].kind != VSrcKind::Input)
            return false;

        std::vector<VInstr> rewritten;
        rewritten.reserve(program_.instrs.size() + 1);
        rewritten.insert(rewritten.end(), program_.instrs.begin(),
                         program_.instrs.begin() + static_cast<std::ptrdiff_t>(dotIdx));

        VInstr loadRhs;
        loadRhs.op = VOp::Mov;
        loadRhs.dst.index = powReg;
        loadRhs.dst.writemask = 0x7;
        loadRhs.srcs[0] = dot.srcs[1];
        rewritten.push_back(loadRhs);

        VInstr alpha;
        alpha.op = VOp::Mov;
        alpha.dst.index = powReg;
        alpha.dst.writemask = 0x8;
        alpha.srcs[0] = resolve(inst.operands[3]);
        alpha.srcs[0].swizzle = {0, 0, 0, 0};
        rewritten.push_back(alpha);

        VInstr foldedDot;
        foldedDot.op = VOp::Dp3;
        foldedDot.dst.index = powReg;
        foldedDot.dst.writemask = 0x1;
        foldedDot.srcs[0] = dot.srcs[0];
        foldedDot.srcs[1] = tempSrc(powReg);
        foldedDot.stubFenceBefore = true;
        rewritten.push_back(foldedDot);

        VInstr foldedMax = maxInstr;
        foldedMax.dst.index = powReg;
        foldedMax.dst.writemask = 0x1;
        foldedMax.srcs[0] = tempSrc(powReg);
        if (foldedMax.srcs[1].kind == VSrcKind::Literal ||
            foldedMax.srcs[1].kind == VSrcKind::Uniform)
            broadcastScalar(foldedMax.srcs[1]);   // the limit can be k.y
        rewritten.push_back(foldedMax);

        VInstr foldedLg2 = lg2;
        foldedLg2.dst.index = powReg;
        foldedLg2.dst.writemask = 0x1;
        foldedLg2.srcs[0] = tempSrc(powReg);
        rewritten.push_back(foldedLg2);

        VInstr foldedMul = mul;
        foldedMul.dst.index = powReg;
        foldedMul.dst.writemask = 0x1;
        foldedMul.srcs[0] = tempSrc(powReg);
        rewritten.push_back(foldedMul);

        VInstr foldedEx2 = ex2;
        foldedEx2.dst.index = powReg;
        foldedEx2.dst.writemask = 0x7;
        foldedEx2.srcs[0] = tempSrc(powReg);
        // This fold broadcasts one computed exponent to RGB.
        // PS3_475 fp_pow_computed_literal_f emits EX2.xyz src0.xyzw at +160
        // after MUL.x at +128: demand is scalar, the register is not a splat.
        foldedEx2.scalarSourceDemandMask = 0x1;
        foldedEx2.preservePartialOutputMask = true;
        rewritten.push_back(foldedEx2);

        program_.instrs = std::move(rewritten);
        program_.valueToVReg[inst.result] = powReg;
        return true;
    }

    // float -> half and half -> float.  NV40 has no conversion opcode:
    // the conversion IS the register file the value lands in, so both are
    // a MOV whose destination is an H or an R register, and the precision
    // of every later instruction follows from its operands.  MEASURED on
    // the established compiler compiling th06_mod, which never emits a conversion at
    // all - it writes `MOVH H0, f[TEX2]` and then reads H0.w in a MADH,
    // so the ftoh in the IR is absorbed by the register the value was
    // already loaded into.
    //
    // Ours emits the MOV.  That is one instruction more than the
    // established compiler wherever the source is already in the right file, and it
    // is the honest first slice: the fold is a peephole over this, not a
    // different lowering (half-precision-lowering).
    void lowerPrecisionCast(const IRInstruction& inst, bool toHalf)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        VInstr vi;
        vi.op = VOp::Mov;
        vi.dst.index = define(inst.result);
        vi.dst.writemask = componentMask(inst.resultType);
        if (profile_ != GeneralProfile::Fragment) {
            // Vertex programs have 32-bit float registers only (no FP16
            // register bank), so float <-> half casts lower as FP32 copies.
            vi.dst.fp16 = false;
            program_.vregToFp16[vi.dst.index] = false;
            vi.srcs[0] = resolve(inst.operands[0]);
            program_.instrs.push_back(vi);
            return;
        }
        vi.dst.fp16 = toHalf;
        if (!toHalf)
            vi.fpPrecisionOverride = 1;
        program_.vregToFp16[vi.dst.index] = toHalf;
        vi.srcs[0] = resolve(inst.operands[0]);
        program_.instrs.push_back(vi);
    }

    // THE SCALAR UNIT COMPUTES ONE LANE (scalar-unit-lane-selection).
    //
    // RCP, RSQ, SIN, COS, LG2 and EX2 read a single source COMPONENT and
    // write that one result into EVERY enabled destination lane.  So a
    // vector argument needs one instruction per lane, each selecting its
    // own component - which is exactly what the established compiler emits: sin on a
    // float4 is four SINRs, `SINR R0.y, R0.y` and so on.
    //
    // Emitted as one full-mask instruction instead, `sin(v)` computes
    // sin(v.x) and stores it in x, y, z AND w.  It compiles, it declares
    // the right register count, it survives the dead-store and collision
    // censuses because the register IS written - and three lanes are
    // silently wrong.  Measured against the established compiler: sin 1 instruction
    // where the established compiler emits 5, pow 7 where it emits 25; being three
    // times SHORTER than the established compiler is what exposed it.  The rig had
    // never seen it because every corpus use of these ops is on a scalar.
    //
    // lowerDiv's literal 1/x fast path uses the same per-lane helper for
    // vector reciprocals.  DIVR instead has a vector numerator and a scalar
    // denominator: lowerDiv uses it for scalar divisors at every result
    // width, and keeps per-lane RCP plus MUL for vector denominators.
    static bool isScalarUnitOp(VOp op)
    {
        return fpScalarSourceIndex(op) >= 0;
    }

    static int laneCount(int mask)
    {
        int n = 0;
        for (int lane = 0; lane < 4; ++lane)
            if (mask & (1 << lane))
                ++n;
        return n;
    }

    // One instruction per enabled lane.  The source component is composed
    // through the operand's OWN swizzle - `arg.swizzle[lane]`, not `lane` -
    // so a value already arriving swizzled selects the right thing, the
    // same composition lowerDiv uses.
    void emitScalarUnitPerLane(const VInstr& instruction)
    {
        const int mask = instruction.dst.writemask;
        const bool partial = laneCount(mask) > 1;
        for (int lane = 0; lane < 4; ++lane) {
            if (!(mask & (1 << lane)))
                continue;
            VInstr vi = instruction;
            vi.dst.writemask = 1 << lane;
            for (VSrc& src : vi.srcs) {
                if (src.kind == VSrcKind::None) continue;
                const uint8_t comp = src.swizzle[lane];
                src.swizzle = {comp, comp, comp, comp};
            }
            vi.scalarSourceDemandMask = 0;
            // The value is now assembled from several partial writes, so
            // the store-output fold must not take the last one and widen
            // its mask to the output's - that would put one lane's result
            // in every lane and leave the rest in a register nothing reads.
            vi.preservePartialOutputMask |= partial;
            program_.instrs.push_back(vi);
        }
    }

    void emitScalarUnitPerLane(VOp op, int dstVreg, int mask, const VSrc& arg,
                               bool sat)
    {
        VInstr vi;
        vi.op = op;
        vi.dst.index = dstVreg;
        vi.dst.writemask = mask;
        vi.srcs[0] = arg;
        vi.sat = sat;
        emitScalarUnitPerLane(vi);
    }

    void lowerUnary(const IRInstruction& inst, VOp op, bool sat)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        const int mask = componentMask(inst.resultType);
        VSrc arg = resolve(inst.operands[0]);
        const bool clamp = sat && !isPreclampedFragmentColor(arg);
        // A SINGLE-LANE result keeps its exact previous shape, so nothing
        // that uses these ops on a float moves a byte.
        if (isScalarUnitOp(op) && laneCount(mask) > 1) {
            emitScalarUnitPerLane(op, define(inst.result), mask, arg, clamp);
            return;
        }
        VInstr vi;
        vi.op = op;
        vi.dst.index = define(inst.result);
        vi.dst.writemask = mask;
        vi.srcs[0] = arg;
        vi.sat = clamp;
        program_.instrs.push_back(vi);
    }

    void lowerDerivative(const IRInstruction& inst, VOp op)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        if (profile_ != GeneralProfile::Fragment) {
            program_.diagnostics.push_back(
                "nv40-general: screen-space derivatives are fragment-only");
            program_.loweringFailed = true;
            return;
        }

        const int mask = componentMask(inst.resultType);
        const VSrc src = resolve(inst.operands[0]);
        if (src.kind == VSrcKind::None)
            return;   // resolve() has refused
        const int result = define(inst.result);
        if (mask & ~0x3) {
            // NV40's DDX/DDY produce two lanes.  A float3/float4 derivative
            // is two of them, measured on the established compiler:
            //   DDXR R1.xy, R0.zwzw;  MOVR R1.zw, R1.xyxy;  DDXR R1.xy, R0;
            // (float3: DDYR R1.x, R0.zwzw; MOVR R1.z, R1.xyxy; DDYR R1.xy, R0).
            // The high lanes go first, through a temp, into z(w).
            const bool four = (mask & 0x8) != 0;
            VInstr hi;
            hi.op = op;
            hi.dst.index = newVReg();
            hi.dst.writemask = four ? 0x3 : 0x1;
            hi.srcs[0] = src;
            hi.srcs[0].swizzle = {src.swizzle[2], src.swizzle[3], src.swizzle[2], src.swizzle[3]};
            program_.instrs.push_back(hi);
            VInstr mov;
            mov.op = VOp::Mov;
            mov.dst.index = result;
            mov.dst.writemask = four ? 0xC : 0x4;
            mov.srcs[0] = tempSrc(hi.dst.index);
            mov.srcs[0].swizzle = {0, 1, 0, 1};
            program_.instrs.push_back(mov);
        }

        VInstr vi;
        vi.op = op;
        vi.dst.index = result;
        vi.dst.writemask = mask & 0x3;
        vi.srcs[0] = src;
        program_.instrs.push_back(vi);
    }

    // The pack/unpack family (pack-unpack-intrinsics): one instruction each, fragment
    // only.  Measured on the established compiler (C:/cgdev/pack-probe, 2026-09-07):
    //
    //   * a PACK reads its argument directly - an input register with its
    //     swizzle (TEX0.yyyy for a scalar smear, TEX0.zwzw), or the temp a
    //     fetch or an expression produced - and writes the lanes its
    //     consumer reads;
    //   * an UNPACK never reads an input register: an input argument is
    //     staged through a MOV into a temp (MOV R0.x <- TEX0; UP4UB R0 <-
    //     R0), while a temp is read directly; it writes the lanes the
    //     program consumes and stays prec=0 even into a half local;
    //   * under sce_vp_rsx the established compiler refuses the family (C1115 for the
    //     packs, C5201 for the unpacks); so does this.
    //
    // Not modelled here, and named in pack-unpack-test.sh: when a pack's
    // result goes straight to the colour output the established compiler first moves
    // the argument into an H register (MOV H0.xy <- TEX0 prec=1; PK2H
    // R0.xyzw <- H0) - that MOV is the half-temp allocation of half-temporary-allocation.
    // A byte difference with the same pixels.  The FENCBR the established compiler
    // puts before an arithmetic reader of a pack result is fencePackedReads
    // below, with its contract stated there.
    void lowerPack(const IRInstruction& inst, VOp op, bool unpack, const char* name)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        if (profile_ != GeneralProfile::Fragment) {
            program_.diagnostics.push_back(
                std::string("nv40-general: ") + name +
                " is fragment-only - the established compiler refuses it under sce_vp_rsx "
                "(C1115 / C5201); refusing rather than emitting a vertex "
                "instruction the hardware does not have");
            program_.loweringFailed = true;
            return;
        }

        VSrc src = resolve(inst.operands[0]);
        // The established compiler reads an IDENTITY-PREFIX operand with the identity
        // swizzle - nrm.xy of a float3 is TEX0.xyzw, and an unpack's lane-x
        // scalar is R0.xyzw - and a replicated or permuted one as written
        // (TEX0.zwzw, R0.yyyy).  A pack of a SCALAR is the exception: it
        // smears the lane (TEX0.yyyy, H0.xxxx).  resolve() fills the lanes
        // beyond the operand's width by replication (xyyy, xxxx); undo that
        // for a prefix so the words match.
        const int width = operandWidth(inst.operands[0]);
        if (unpack || width >= 2)
            fillIdentityPrefix(src, width);
        if (unpack && src.kind == VSrcKind::Input) {
            // Stage the input through a temp, identity swizzle, only the
            // lane the unpack reads; the unpack keeps the source swizzle.
            const int staged = newVReg();
            VInstr mov;
            mov.op = VOp::Mov;
            mov.dst.index = staged;
            mov.dst.writemask = 1 << (src.swizzle[0] & 3);
            mov.srcs[0] = src;
            mov.srcs[0].swizzle[0] = 0; mov.srcs[0].swizzle[1] = 1;
            mov.srcs[0].swizzle[2] = 2; mov.srcs[0].swizzle[3] = 3;
            mov.srcs[0].neg = false;
            mov.srcs[0].abs = false;
            program_.instrs.push_back(mov);
            VSrc fromTemp = tempSrc(staged);
            for (int i = 0; i < 4; ++i) fromTemp.swizzle[i] = src.swizzle[i];
            fromTemp.neg = src.neg;
            fromTemp.abs = src.abs;
            src = fromTemp;
        }

        VInstr vi;
        vi.op = op;
        vi.dst.index = define(inst.result);
        // An unpack writes the lanes the program consumes (UP4UB R0.xy for
        // .xy, R0.yz for .gb, UP2H R0.x for .x); a pack yields one float.
        vi.dst.writemask = unpack ? consumedLanes(inst.result, componentMask(inst.resultType))
                                  : componentMask(inst.resultType);
        vi.srcs[0] = src;
        // Measured prec=0 on every member, INCLUDING unpack_2half, whose IR
        // result is half2: pinned as an explicit override so a pass that
        // stamps half-typed results with FLOAT16 (half-temporary-allocation) leaves the
        // packed-data instructions alone (review).
        vi.fpPrecisionOverride = NVFX_FP_PRECISION_FP32;
        program_.instrs.push_back(vi);
    }

    int operandWidth(IRValueID id) const
    {
        const auto def = defMap_.find(id);
        if (def != defMap_.end() && def->second)
            return def->second->resultType.componentCount();
        const IRValue* value = entry_.getValue(id);
        return value ? value->type.componentCount() : 4;
    }

    static void fillIdentityPrefix(VSrc& src, int width)
    {
        if (width <= 0 || width > 4) return;
        for (int i = 0; i < width; ++i)
            if (src.swizzle[i] != i) return;
        for (int i = width; i < 4; ++i)
            src.swizzle[i] = static_cast<uint8_t>(i);
    }

    // The lanes of `value` that the program reads: the union over its
    // consumers of the lanes a shuffle or an extract names, or every lane
    // as soon as one consumer reads it whole.  `full` is the value's own
    // mask, returned when nothing narrower is provable.
    int consumedLanes(IRValueID value, int full) const
    {
        int lanes = 0;
        for (const auto& block : entry_.blocks) {
            if (!block) continue;
            for (const auto& instPtr : block->instructions) {
                if (!instPtr) continue;
                const IRInstruction& use = *instPtr;
                bool reads = false;
                for (IRValueID id : use.operands) reads |= id == value;
                if (!reads) continue;
                if (use.op == IROp::VecShuffle && use.operands.size() == 1) {
                    const int n = use.resultType.componentCount();
                    for (int i = 0; i < n && i < 4; ++i)
                        lanes |= 1 << ((use.swizzleMask >> (2 * i)) & 3);
                } else if (use.op == IROp::VecExtract && use.operands.size() == 1) {
                    lanes |= 1 << (use.componentIndex & 3);
                } else {
                    return full;
                }
            }
        }
        return lanes ? (lanes & full) : full;
    }

    // PASS CONTRACT, not an measurement rule: mark the first non-MOV, non-unpack
    // reader of each pack result - in IR order, since this runs before
    // applyOrderingPass - with a FENCBR.  It reproduces the three measured
    // shapes where the established compiler fences (PK4UB R0.x; FENCBR; MUL R0 <-
    // R0.xxxx: pack-unpack-intrinsics, C:/cgdev/pack-probe r03/r11/r12 against r02/p1,
    // none before an unpack reader or the output store).  It is NOT the
    // established compiler's whole rule: on two packs read by one ADD the established compiler
    // emits no fence, and a packed value COPIED by a MOV and then read
    // arithmetically is fenced by the established compiler but not here (review:
    // review, build/review-pack-probes).  What a missing fence on such a
    // reader costs is UNMEASURED timing semantics, not a proven no-op: the
    // two-pack measurement defeats a universal rule, it does not make the
    // MOV-propagated case safe.  The exact rule is a follow-up with those
    // shapes as rows.
    void fencePackedReads()
    {
        std::vector<int> packed;
        for (VInstr& vi : program_.instrs) {
            const bool isPack = vi.op == VOp::Pk2h || vi.op == VOp::Pk4ub ||
                                vi.op == VOp::Pk4b || vi.op == VOp::Pk2us;
            const bool isUnpack = vi.op == VOp::Up2h || vi.op == VOp::Up4ub ||
                                  vi.op == VOp::Up4b || vi.op == VOp::Up2us;
            if (!isPack && !isUnpack && vi.op != VOp::Mov && !vi.dst.output) {
                for (const VSrc& src : vi.srcs) {
                    if (src.kind != VSrcKind::Temp) continue;
                    if (std::find(packed.begin(), packed.end(), src.index) != packed.end()) {
                        vi.stubFenceBrBefore = true;
                        packed.erase(std::find(packed.begin(), packed.end(), src.index));
                        break;
                    }
                }
            }
            if (!vi.dst.none && !vi.dst.output && !vi.dst.address) {
                auto it = std::find(packed.begin(), packed.end(), vi.dst.index);
                if (it != packed.end()) packed.erase(it);
                if (isPack) packed.push_back(vi.dst.index);
            }
        }
    }

    // abs()/neg() are SOURCE MODIFIERS on NV40, not instructions: emit
    // a MOV whose source carries the modifier.  One instruction today;
    // the optimization-level work can later fold the modifier into the
    // consumer.  Order note: the hardware applies negate AFTER abs when
    // both are set, so Abs must CLEAR an inherited negate
    // (abs(-x) == abs(x)) while Neg toggles it.
    void lowerMovWithModifier(const IRInstruction& inst, bool neg, bool abs)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        VInstr vi;
        vi.op = VOp::Mov;
        vi.dst.index = define(inst.result);
        vi.dst.writemask = componentMask(inst.resultType);
        vi.srcs[0] = resolve(inst.operands[0]);
        if (abs) {
            vi.srcs[0].abs = true;
            vi.srcs[0].neg = false;
        }
        if (neg)
            vi.srcs[0].neg = !vi.srcs[0].neg;
        program_.instrs.push_back(vi);
    }

    static VSrc floatLit(float v)
    {
        VSrc s;
        s.kind = VSrcKind::Literal;
        s.literal = {v, v, v, v};
        s.swizzle = {0, 0, 0, 0};
        return s;
    }

    // CF-2 (general-path-discard): a fragment kill.
    //
    // The guard arrives as an operand from materialiseDiscardGuards -
    // the conjunction of the branch conditions on the path that reaches
    // this discard - and `guardIsNegated` says the kill fires where that
    // guard is FALSE.  Everything the established compiler does here was measured
    // before it was written; the shapes are in the CF-2 note.
    void lowerDiscard(const IRInstruction& inst)
    {
        if (profile_ != GeneralProfile::Fragment) {
            program_.diagnostics.push_back(
                "nv40-general: discard is fragment-only");
            program_.loweringFailed = true;
            return;
        }

        VInstr kil;
        kil.op = VOp::Kil;
        kil.dst.none = true;
        kil.dst.writemask = 0x1;
        kil.killTestEq = inst.guardIsNegated;

        if (inst.operands.empty()) {
            // Unconditional.  The established compiler does NOT encode an
            // always-kill: it MATERIALISES a true condition (a MOV of
            // 1.0 into the condition register with cc_update) and then
            // uses the same KIL.  There is exactly one KIL spelling, so
            // there is exactly one here too.
            kil.killFused = VOp::Mov;
            kil.srcs[0] = floatLit(1.0f);
            kil.fpPrecisionOverride = NVFX_FP_PRECISION_FX12;
            program_.instrs.push_back(kil);
            return;
        }

        const IRValueID guard = inst.operands[0];
        const auto vregIt = program_.valueToVReg.find(guard);
        const auto useIt = nonTermUseCount_.find(guard);
        const unsigned uses =
            useIt == nonTermUseCount_.end() ? 0u : useIt->second;
        const bool soleConsumer = (uses <= 1);

        // Fuse the guard's producer into the kill when it is the last
        // instruction emitted and nothing else reads its result: the
        // established compiler retargets that instruction to the condition register
        // and never writes the general register at all.
        bool fused = false;
        if (!program_.instrs.empty() && vregIt != program_.valueToVReg.end()) {
            const VInstr& last = program_.instrs.back();
            const bool fusable =
                !last.dst.none && !last.dst.output &&
                last.dst.index == vregIt->second &&
                last.op != VOp::SelPred && last.op != VOp::Kil &&
                last.op != VOp::Tex && last.op != VOp::Txp && last.op != VOp::TexBias &&
                last.op != VOp::TexLod && last.op != VOp::TexGrad && last.fpScale == 0 &&
                !last.stubFenceBefore && !last.stubFenceBrBefore;
            if (fusable && soleConsumer) {
                kil.killFused = last.op;
                kil.srcs = last.srcs;
                kil.sat = last.sat;
                kil.fpPrecisionOverride =
                    fusedPrecision(guard, last.op, kil.killTestEq, true);
                program_.instrs.pop_back();
                fused = true;
            }
        }

        if (!fused) {
            // Not the last instruction, or read by something else: keep
            // the guard where it is and move a copy of it into the
            // condition register.  One instruction longer than the
            // established compiler, which reuses the CC in that case - measured,
            // and deliberately out of CF-2's first slice.
            VSrc src = resolve(guard);
            if (src.kind == VSrcKind::None) {
                program_.diagnostics.push_back(
                    "nv40-general: discard guard is unresolved");
                program_.loweringFailed = true;
                return;
            }
            kil.killFused = VOp::Mov;
            kil.srcs[0] = src;
            kil.fpPrecisionOverride = NVFX_FP_PRECISION_FX12;
        }

        program_.instrs.push_back(kil);
    }

    // FP-LOOP slice 1.  A carry is one register for the whole region: its
    // initial value is copied in ONCE, before the LOOP; the body reads it;
    // the latch writes the next value back.
    void lowerLoopCarry(const IRInstruction& inst)
    {
        if (inst.operands.size() != 1) {
            program_.diagnostics.push_back("nv40-general: a loop carry without its initial value; refusing");
            program_.loweringFailed = true;
            return;
        }
        const int width = inst.resultType.componentCount();
        const int vreg = define(inst.result);
        VInstr mov;
        mov.op = VOp::Mov;
        mov.dst.index = vreg;
        mov.dst.writemask = (1 << width) - 1;
        mov.srcs[0] = resolve(inst.operands[0]);
        program_.instrs.push_back(mov);
    }

    // The exit test.  The guard's producer is fused into the condition-
    // register write when it is the instruction just emitted and nothing
    // else reads it (the established compiler's SLTRC + BRK); otherwise a MOV of the
    // guard sets the condition register.  The break fires where the guard
    // is zero (guardIsNegated: the source condition failed) or non-zero.
    void lowerLoopBreak(const IRInstruction& inst)
    {
        VInstr brk;
        brk.op = VOp::Brk;
        brk.dst.none = true;
        brk.dst.index = -1;
        brk.dst.writemask = 0x1;
        brk.killTestEq = inst.guardIsNegated;
        if (inst.operands.size() != 1) {
            program_.diagnostics.push_back("nv40-general: loop break without a guard; refusing");
            program_.loweringFailed = true;
            return;
        }
        const IRValueID guard = inst.operands[0];
        const auto vregIt = program_.valueToVReg.find(guard);
        const auto useIt = nonTermUseCount_.find(guard);
        const bool soleConsumer = useIt == nonTermUseCount_.end() || useIt->second <= 1;
        bool fused = false;
        if (!program_.instrs.empty() && vregIt != program_.valueToVReg.end() && soleConsumer) {
            const VInstr& last = program_.instrs.back();
            const bool comparison =
                last.op == VOp::Slt || last.op == VOp::Sgt || last.op == VOp::Sle ||
                last.op == VOp::Sge || last.op == VOp::Seq || last.op == VOp::Sne;
            if (comparison && !last.dst.none && !last.dst.output &&
                last.dst.index == vregIt->second && last.predicate == 0 &&
                !last.ccUpdate && last.fpScale == 0 && !last.sat &&
                !last.stubFenceBefore && !last.stubFenceBrBefore &&
                last.fpPrecisionOverride < 0) {
                brk.killFused = last.op;
                brk.srcs = last.srcs;
                program_.instrs.pop_back();
                fused = true;
            }
        }
        if (!fused) {
            VSrc src = resolve(guard);
            if (src.kind == VSrcKind::None) {
                program_.diagnostics.push_back("nv40-general: loop break guard is unresolved");
                program_.loweringFailed = true;
                return;
            }
            brk.killFused = VOp::Mov;
            brk.srcs[0] = src;
        }
        program_.instrs.push_back(brk);
    }

    // A carry whose next value is computed by ONE instruction of the body
    // takes it in place: that instruction writes the carry's register and
    // the latch copy is not emitted (`amp *= 0.5` is one MUL on the carry,
    // as the established compiler emits it).  That holds only where nothing
    // after the instruction still needs the old value: no later read of the
    // carry, and no later break, because a break leaves the loop with the
    // carries as the iteration found them.
    bool writeCarryInPlace(int carry, int width, const VSrc& next)
    {
        if (profile_ != GeneralProfile::Fragment || next.kind != VSrcKind::Temp ||
            next.neg || next.abs || next.fp16 || next.index == carry ||
            singleUseProductTemps_.count(next.index))
            return false;
        for (int l = 0; l < width; ++l)
            if (next.swizzle[l] != l) return false;
        auto& code = program_.instrs;
        size_t begin = code.size();
        for (size_t i = code.size(); i-- > 0;)
            if (code[i].op == VOp::LoopBegin) { begin = i; break; }
        if (begin == code.size()) return false;
        const int mask = (1 << width) - 1;
        size_t def = code.size();
        for (size_t i = 0; i < code.size(); ++i) {
            const VInstr& vi = code[i];
            if (vi.dst.none || vi.dst.output || vi.dst.address) continue;
            if (vi.dst.index == carry && i > begin) return false;
            if (vi.dst.index != next.index) continue;
            if (def != code.size() || i < begin) return false;      // one definition, inside the region
            def = i;
        }
        if (def == code.size()) return false;
        const VInstr& d = code[def];
        if (d.dst.writemask != mask || d.dst.fp16 || d.dst.preferredPhys >= 0 || d.dst.outputPin ||
            d.predicate != 0 || d.stubCoIssuePartner || d.op == VOp::SelPred)
            return false;
        for (size_t i = def + 1; i < code.size(); ++i) {
            if (isRegionBoundary(code[i].op))
                return false;
            for (const VSrc& src : code[i].srcs)
                if (src.kind == VSrcKind::Temp && src.index == carry) return false;
        }
        code[def].dst.index = carry;
        for (size_t i = def + 1; i < code.size(); ++i)
            for (VSrc& src : code[i].srcs)
                if (src.kind == VSrcKind::Temp && src.index == next.index) src.index = carry;
        for (auto& kv : program_.valueToVReg)
            if (kv.second == next.index) kv.second = carry;
        for (auto& kv : program_.valueToSource)
            if (kv.second.kind == VSrcKind::Temp && kv.second.index == next.index) kv.second.index = carry;
        return true;
    }

    // Every carry takes its next value IN PARALLEL: a next value that is
    // another carry's register is copied aside first, so a swap (a <- b,
    // b <- a) does not collapse.  A self-copy with the identity swizzle is
    // dropped.
    void lowerLoopLatch(const IRInstruction& inst)
    {
        if (inst.operands.size() % 2 != 0) {
            program_.diagnostics.push_back("nv40-general: malformed loop latch; refusing");
            program_.loweringFailed = true;
            return;
        }
        struct Copy { int dst; int width; VSrc src; };
        std::vector<Copy> copies;
        std::unordered_set<int> carryRegs;
        for (size_t i = 0; i < inst.operands.size(); i += 2) {
            const auto it = program_.valueToVReg.find(inst.operands[i]);
            if (it == program_.valueToVReg.end()) {
                program_.diagnostics.push_back("nv40-general: loop latch names a carry with no register; refusing");
                program_.loweringFailed = true;
                return;
            }
            carryRegs.insert(it->second);
        }
        for (size_t i = 0; i < inst.operands.size(); i += 2) {
            const int dst = program_.valueToVReg[inst.operands[i]];
            const int width = std::max(1, valueWidthOf(inst.operands[i]));
            VSrc src = resolve(inst.operands[i + 1]);
            if (src.kind == VSrcKind::None) return;   // resolve() has refused
            copies.push_back({dst, width, src});
        }
        for (Copy& c : copies) {
            if (c.src.kind != VSrcKind::Temp || !carryRegs.count(c.src.index) || c.src.index == c.dst)
                continue;
            const int staged = newVReg();
            VInstr mov;
            mov.op = VOp::Mov;
            mov.dst.index = staged;
            mov.dst.writemask = (1 << c.width) - 1;
            mov.srcs[0] = c.src;
            program_.instrs.push_back(mov);
            c.src = tempSrc(staged);
            if (c.width == 1) broadcastScalar(c.src);
        }
        for (size_t k = 0; k < copies.size(); ++k) {
            const Copy c = copies[k];
            if (c.src.kind == VSrcKind::Temp && c.src.index == c.dst && !c.src.neg && !c.src.abs) {
                bool identity = true;
                for (int l = 0; l < c.width; ++l) identity = identity && c.src.swizzle[l] == l;
                if (identity) continue;
            }
            if (writeCarryInPlace(c.dst, c.width, c.src)) {
                // the value now lives in this carry: a later copy of it reads it there
                for (size_t m = k + 1; m < copies.size(); ++m)
                    if (copies[m].src.kind == VSrcKind::Temp && copies[m].src.index == c.src.index)
                        copies[m].src.index = c.dst;
                continue;
            }
            VInstr mov;
            mov.op = VOp::Mov;
            mov.dst.index = c.dst;
            mov.dst.writemask = (1 << c.width) - 1;
            mov.srcs[0] = c.src;
            program_.instrs.push_back(mov);
        }
    }

    // Precision of the instruction fused into a kill, as MEASURED - not
    // as derived, because nobody in this room has a mechanism for the
    // SGE case and a tidy rule would be a rule the established compiler does not
    // follow.  The established compiler:
    //
    //   - demotes a LONE comparison feeding a kill to fx12, when the
    //     test is NE and the condition register has no other consumer;
    //   - does NOT demote SGE, ever, in that position;
    //   - does NOT demote a NEGATED lone comparison (test EQ);
    //   - DOES keep fx12 for a `&&` / `||` chain link whatever the test,
    //     because those combiners are fx12 in their own right;
    //   - keeps fp32 whenever the condition register drives something
    //     else as well (a predicated write after the kill).
    //
    // Everything else keeps the default.  In particular an arbitrary
    // arithmetic guard is NOT demoted: fx12 is s1.10 and would clamp a
    // value the shader may legitimately compute outside [-2, 2).
    int fusedPrecision(IRValueID guard, VOp fusedOp, bool testEq,
                       bool soleConsumer) const
    {
        const auto defIt = defMap_.find(guard);
        const IROp defOp =
            defIt == defMap_.end() ? IROp::Nop : defIt->second->op;

        const bool combiner =
            (defOp == IROp::LogicalAnd || defOp == IROp::LogicalOr) &&
            (fusedOp == VOp::Mul || fusedOp == VOp::Max ||
             fusedOp == VOp::Add);
        if (combiner)
            return NVFX_FP_PRECISION_FX12;

        const bool comparison =
            fusedOp == VOp::Slt || fusedOp == VOp::Sgt ||
            fusedOp == VOp::Sle || fusedOp == VOp::Seq ||
            fusedOp == VOp::Sne;
        if (comparison && !testEq && soleConsumer)
            return NVFX_FP_PRECISION_FX12;
        return -1;
    }

    void lowerComparisonLogical(const IRInstruction& inst, bool isOr)
    {
        VInstr vi;
        vi.op = isOr ? VOp::Add : VOp::Mul;
        vi.dst.index = define(inst.result);
        vi.dst.writemask = 1;
        vi.srcs[0] = resolve(inst.operands[0]);
        vi.srcs[1] = resolve(inst.operands[1]);
        vi.sat = isOr;
        vi.fpPrecisionOverride = NVFX_FP_PRECISION_FX12;
        vi.ccUpdate = true; // Existing CC dependency edges include this def.
        program_.instrs.push_back(vi);
    }

    void lowerLogicalNot(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        VInstr vi;
        vi.op = VOp::Add;
        vi.dst.index = define(inst.result);
        vi.dst.writemask = componentMask(inst.resultType);
        vi.srcs[0] = floatLit(1.0f);
        vi.srcs[1] = resolve(inst.operands[0]);
        vi.srcs[1].neg = !vi.srcs[1].neg;
        program_.instrs.push_back(vi);
    }

    // ceil(x) = -floor(-x): FLR into a temp with the source negated,
    // then a negated MOV into the result.
    void lowerCeil(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        const int mask = componentMask(inst.resultType);
        const int t = newVReg();
        VInstr flr;
        flr.op = VOp::Flr;
        flr.dst.index = t;
        flr.dst.writemask = mask;
        flr.srcs[0] = resolve(inst.operands[0]);
        flr.srcs[0].neg = !flr.srcs[0].neg;
        program_.instrs.push_back(flr);

        VInstr mov;
        mov.op = VOp::Mov;
        mov.dst.index = define(inst.result);
        mov.dst.writemask = mask;
        mov.srcs[0] = tempSrc(t);
        mov.srcs[0].neg = true;
        program_.instrs.push_back(mov);
    }

    // round(x) = floor(x + 0.5), the Cg stdlib expansion.
    void lowerRound(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        const int mask = componentMask(inst.resultType);
        const int t = newVReg();
        VInstr add;
        add.op = VOp::Add;
        add.dst.index = t;
        add.dst.writemask = mask;
        add.srcs[0] = resolve(inst.operands[0]);
        add.srcs[1] = floatLit(0.5f);
        program_.instrs.push_back(add);

        VInstr flr;
        flr.op = VOp::Flr;
        flr.dst.index = define(inst.result);
        flr.dst.writemask = mask;
        flr.srcs[0] = tempSrc(t);
        program_.instrs.push_back(flr);
    }

    // sign(x) = (x > 0) - (x < 0): 1/0/-1 with sign(0) == 0.
    void lowerSign(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        const int mask = componentMask(inst.resultType);
        const int gt = newVReg();
        const int lt = newVReg();

        VInstr a;
        a.op = VOp::Sgt;
        a.dst.index = gt;
        a.dst.writemask = mask;
        a.srcs[0] = resolve(inst.operands[0]);
        a.srcs[1] = floatLit(0.0f);
        program_.instrs.push_back(a);

        VInstr b;
        b.op = VOp::Slt;
        b.dst.index = lt;
        b.dst.writemask = mask;
        b.srcs[0] = resolve(inst.operands[0]);
        b.srcs[1] = floatLit(0.0f);
        program_.instrs.push_back(b);

        VInstr sub;
        sub.op = VOp::Add;
        sub.dst.index = define(inst.result);
        sub.dst.writemask = mask;
        sub.srcs[0] = tempSrc(gt);
        sub.srcs[1] = tempSrc(lt);
        sub.srcs[1].neg = true;
        program_.instrs.push_back(sub);
    }

    // trunc(x) = floor(|x|) * sign(x).
    void lowerTrunc(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        const int mask = componentMask(inst.resultType);
        const int mag = newVReg();
        VInstr flr;
        flr.op = VOp::Flr;
        flr.dst.index = mag;
        flr.dst.writemask = mask;
        flr.srcs[0] = resolve(inst.operands[0]);
        flr.srcs[0].abs = true;
        flr.srcs[0].neg = false;
        program_.instrs.push_back(flr);

        const int gt = newVReg();
        const int lt = newVReg();
        VInstr a;
        a.op = VOp::Sgt;
        a.dst.index = gt;
        a.dst.writemask = mask;
        a.srcs[0] = resolve(inst.operands[0]);
        a.srcs[1] = floatLit(0.0f);
        program_.instrs.push_back(a);

        VInstr b;
        b.op = VOp::Slt;
        b.dst.index = lt;
        b.dst.writemask = mask;
        b.srcs[0] = resolve(inst.operands[0]);
        b.srcs[1] = floatLit(0.0f);
        program_.instrs.push_back(b);

        VInstr sgn;
        sgn.op = VOp::Add;
        sgn.dst.index = gt;
        sgn.dst.writemask = mask;
        sgn.srcs[0] = tempSrc(gt);
        sgn.srcs[1] = tempSrc(lt);
        sgn.srcs[1].neg = true;
        program_.instrs.push_back(sgn);

        VInstr mul;
        mul.op = VOp::Mul;
        mul.dst.index = define(inst.result);
        mul.dst.writemask = mask;
        mul.srcs[0] = tempSrc(mag);
        mul.srcs[1] = tempSrc(gt);
        program_.instrs.push_back(mul);
    }

    void lowerFloatToInt(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        {
            // `float i = 1; u[int(i)]`: the cast of a constant that only
            // array indices consume folds into those constant reads on
            // both profiles (array_uniforms.h) and emits nothing.
            const auto dynIt = dynamicIndexUses_.find(inst.result);
            const auto useIt = useCount_.find(inst.result);
            int folded = 0;
            if (dynIt != dynamicIndexUses_.end() && dynIt->second > 0 &&
                useIt != useCount_.end() && useIt->second == dynIt->second &&
                rsx_cg::foldConstantIndex(entry_, inst.result, folded))
                return;
        }
        if (profile_ != GeneralProfile::Fragment) {
            // A cast that ONLY a run-time array index consumes is the ARL
            // itself: the established compiler emits `ARL A0.x, v.x` for u[int(idx)]
            // (ARL floors) and `MUL R0.x, ...; ARL A0.x, R0.x` for a
            // computed index, never a float-to-int sequence.  Any other
            // consumer needs the integer value in a register, which this
            // profile does not lower - and int(idx) + 1 is the shape the
            // established compiler lowers as a full truncation before its ARL.
            // Of an absolute value trunc is floor.
            const IRInstruction* from = definitionOf(inst.operands[0]);
            while (from && from->op == IROp::VecShuffle && from->operands.size() == 1)
                from = definitionOf(from->operands[0]);
            const bool notNegative = from && from->op == IROp::Abs;
            // u[k] alone takes the ARL from x itself, so -1 < x < 0 reads u[-1]
            // and not u[0]; the established compiler does the same (measured).
            // With an offset, u[k + 5], the cut is needed and stays complete.
            // A second read u[k] does not prove that k is not negative: it can
            // be the arm of a ?: that is not selected, or have the weight 0.
            if (indexOnlyValues_.count(inst.result) && (notNegative || !offsetIndexRoots_.count(inst.result))) {
                indexValueOf_[inst.result] = inst.operands[0];
                // Lane selections resolve their operand before the array
                // read. Alias the proven cast now, preserving the source's
                // swizzle; FLR/stride/ARL still handles the index conversion.
                program_.valueToSource[inst.result] = resolve(inst.operands[0]);
                return;
            }
            // floor(|x|) * sign(x), three instructions; the established
            // compiler spends four (a condition write and a predicated
            // negation).  An unsigned target is floor(x) (measured).
            const int mask = componentMask(inst.resultType);
            const IRType element = inst.resultType.isVector() ? inst.resultType.elementType
                                                              : inst.resultType.baseType;
            VInstr flr;
            flr.op = VOp::Flr;
            flr.dst.writemask = mask;
            flr.srcs[0] = resolve(inst.operands[0]);
            if (element == IRType::UInt32 || notNegative) {
                flr.dst.index = define(inst.result);
                program_.instrs.push_back(flr);
                return;
            }
            const int magnitude = newVReg();
            flr.dst.index = magnitude;
            flr.srcs[0].abs = true;
            flr.srcs[0].neg = false;
            program_.instrs.push_back(flr);
            const int sign = newVReg();
            VInstr ssg;
            ssg.op = VOp::Ssg;
            ssg.dst.index = sign;
            ssg.dst.writemask = mask;
            ssg.srcs[0] = resolve(inst.operands[0]);
            program_.instrs.push_back(ssg);
            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = define(inst.result);
            mul.dst.writemask = mask;
            mul.srcs[0] = tempSrc(magnitude);
            mul.srcs[1] = tempSrc(sign);
            program_.instrs.push_back(mul);
            return;
        }

        const int mask = componentMask(inst.resultType);
        const int result = define(inst.result);
        const VSrc arg = resolve(inst.operands[0]);

        // An unsigned target is floor(x), as in the vertex profile (measured).
        if ((inst.resultType.isVector() ? inst.resultType.elementType : inst.resultType.baseType) == IRType::UInt32) {
            VInstr flr;
            flr.op = VOp::Flr;
            flr.dst.index = result;
            flr.dst.writemask = mask;
            flr.srcs[0] = arg;
            program_.instrs.push_back(flr);
            return;
        }
        // A vector converts in one: the condition register and the negation
        // under it work lane by lane.
        if (laneCount(mask) > 1) {
            VInstr vi;
            vi.op = VOp::Ftoi;
            vi.dst.index = result;
            vi.dst.writemask = mask;
            vi.srcs[0] = arg;
            program_.instrs.push_back(vi);
            return;
        }

        for (int lane = 0; lane < 4; ++lane) {
            if (!(mask & (1 << lane)))
                continue;

            const uint8_t comp = arg.swizzle[lane];
            VInstr vi;
            vi.op = VOp::Ftoi;
            vi.dst.index = result;
            vi.dst.writemask = 1 << lane;
            vi.srcs[0] = arg;
            vi.srcs[0].swizzle = {comp, comp, comp, comp};
            vi.preservePartialOutputMask = laneCount(mask) > 1;
            program_.instrs.push_back(vi);
        }
    }

    // int(b) of a comparison result: a boolean is already 0 or 1 in both
    // stages, so the conversion is a move (lcd-pass-0's `int(fmod(y, h) > t)` was
    // refused on the unresolved bitcast).  Returns false for any other
    // bitcast, which falls through to the default named refusal.
    bool lowerBoolBitcast(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return false;
        const IRValue* source = entry_.getValue(inst.operands[0]);
        const IRTypeInfo* from = nullptr;
        if (const auto it = defMap_.find(inst.operands[0]); it != defMap_.end() && it->second)
            from = &it->second->resultType;
        else if (source)
            from = &source->type;
        else
            for (const auto& parameter : entry_.parameters)
                if (parameter.valueId == inst.operands[0]) from = &parameter.type;
        const IRType element = !from ? IRType::Void
            : (from->isVector() ? from->elementType : from->baseType);
        if (element != IRType::Bool) return false;
        VInstr mov;
        mov.op = VOp::Mov;
        mov.dst.index = define(inst.result);
        mov.dst.writemask = componentMask(inst.resultType);
        mov.srcs[0] = resolve(inst.operands[0]);
        program_.instrs.push_back(mov);
        return true;
    }

    void lowerIntToFloat(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;

        VInstr mov;
        mov.op = VOp::Mov;
        mov.dst.index = define(inst.result);
        mov.dst.writemask = componentMask(inst.resultType);
        mov.srcs[0] = resolve(inst.operands[0]);
        // A vertex program holds an int as an integral float (its ops are
        // float ops on integral values), so the conversion is the value:
        // `float(i + 1)` of a loop induction (VP-CF).  No fence: that is the
        // fragment ftoi/itof pairing below.
        if (profile_ != GeneralProfile::Fragment) {
            program_.instrs.push_back(mov);
            return;
        }
        // The conversion itself is a copy.  The fence belongs to the reads of
        // a float-to-int sequence (measured: every itof probe with one has an
        // ftoi in front), not to a sum or a floor of other values.
        const IRInstruction* from = definitionOf(inst.operands[0]);
        while (from && from->op == IROp::VecShuffle && from->operands.size() == 1)
            from = definitionOf(from->operands[0]);
        mov.stubFenceBrBefore = !from || from->op == IROp::FloatToInt;
        program_.instrs.push_back(mov);
    }

    // Direct sqrt uses the measured native DIVSQR(abs(x), x) shape. Two
    // approximate operations RCP(RSQ(x)) lose low bits on the residue probe.
    // Consumer-scale instruction selection is separate from this lowering.
    void lowerSqrt(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        const int mask = componentMask(inst.resultType);
        const int result = define(inst.result);
        const VSrc arg = resolve(inst.operands[0]);
        if (profile_ != GeneralProfile::Fragment) {
            const int rsqTemp = newVReg();
            for (int lane = 0; lane < 4; ++lane) {
                if (!(mask & (1 << lane))) continue;
                VInstr rsq;
                rsq.op = VOp::Rsq;
                rsq.dst.index = rsqTemp;
                rsq.dst.writemask = 1 << lane;
                rsq.srcs[0] = arg;
                const uint8_t comp = rsq.srcs[0].swizzle[lane];
                rsq.srcs[0].swizzle = {comp, comp, comp, comp};
                program_.instrs.push_back(rsq);

                VInstr rcp;
                rcp.op = VOp::Rcp;
                rcp.dst.index = result;
                rcp.dst.writemask = 1 << lane;
                rcp.srcs[0] = tempSrc(rsqTemp);
                rcp.srcs[0].swizzle = {static_cast<uint8_t>(lane), static_cast<uint8_t>(lane),
                                       static_cast<uint8_t>(lane), static_cast<uint8_t>(lane)};
                program_.instrs.push_back(rcp);
            }
            return;
        }
        VInstr root;
        root.op = VOp::DivSqrt;
        root.dst.index = result;
        root.dst.writemask = mask;
        root.srcs[0] = root.srcs[1] = arg;
        root.srcs[0].abs = true;
        root.srcs[0].neg = false; // abs(d), including a negated source view.
        emitScalarUnitPerLane(root);
    }

    // mod(x, y) = x - y * floor(x / y), scalar divisor only for now:
    // RCP is a scalar op, so a vector divisor needs per-lane RCPs that
    // belong to a later slice.  Fragment only for the same reason.
    void lowerMod(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        if (profile_ != GeneralProfile::Fragment ||
            valueWidthOf(inst.operands[1]) != 1) {
            program_.diagnostics.push_back(
                "nv40-general: mod lowering needs a fragment profile and a "
                "scalar divisor; refusing");
            program_.loweringFailed = true;
            return;
        }
        const int mask = componentMask(inst.resultType);
        const int r = newVReg();
        VInstr rcp;
        rcp.op = VOp::Rcp;
        rcp.dst.index = r;
        rcp.dst.writemask = 0x1;
        rcp.srcs[0] = resolve(inst.operands[1]);
        program_.instrs.push_back(rcp);

        const int q = newVReg();
        VInstr mul;
        mul.op = VOp::Mul;
        mul.dst.index = q;
        mul.dst.writemask = mask;
        mul.srcs[0] = resolve(inst.operands[0]);
        mul.srcs[1] = tempSrc(r);
        mul.srcs[1].swizzle = {0, 0, 0, 0};
        program_.instrs.push_back(mul);

        VInstr flr;
        flr.op = VOp::Flr;
        flr.dst.index = q;
        flr.dst.writemask = mask;
        flr.srcs[0] = tempSrc(q);
        program_.instrs.push_back(flr);

        VInstr mad;
        mad.op = VOp::Mad;
        mad.dst.index = define(inst.result);
        mad.dst.writemask = mask;
        mad.srcs[0] = tempSrc(q);
        mad.srcs[0].neg = true;
        mad.srcs[1] = resolve(inst.operands[1]);
        broadcastScalar(mad.srcs[1]);
        mad.srcs[2] = resolve(inst.operands[0]);
        program_.instrs.push_back(mad);
    }

    void lowerDiv(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        if (inst.resultType.isMatrix()) {
            lowerBinary(inst, VOp::DivR);
            return;
        }
        // 1/x keeps its single-instruction form - for a SCALAR.  On a
        // vector it is one RCP per lane like every other scalar-unit op
        // (scalar-unit-lane-selection).  General x/y division below uses DIVR for scalars,
        // but literal 1/x remains the scalar reciprocal shape.
        if (isLiteralOne(inst.operands[0])) {
            const int mask = componentMask(inst.resultType);
            if (laneCount(mask) > 1) {
                emitScalarUnitPerLane(VOp::Rcp, define(inst.result), mask,
                                      resolve(inst.operands[1]), false);
                return;
            }
            VInstr vi;
            vi.op = VOp::Rcp;
            vi.dst.index = define(inst.result);
            vi.dst.writemask = mask;
            vi.srcs[0] = resolve(inst.operands[1]);
            program_.instrs.push_back(vi);
            return;
        }
        const int mask = componentMask(inst.resultType);
        // k / y with k = 2, 4, 8, 0.5, 0.25 or 0.125 and a run-time scalar y
        // is ONE reciprocal carrying k as its destination scale: the established compiler
        // emits 0.5 / u.x as RCPR_D2 and 4.0 / u.x as RCPR_M4 (measured, also
        // for a varying y and under a following ADD).  16, 0.0625, a negative
        // or any other k has no scale and keeps the DIVR below, as there.
        if (profile_ == GeneralProfile::Fragment && laneCount(mask) == 1 &&
            valueWidthOf(inst.operands[1]) == 1 && !scalarFloatLiteral(inst.operands[1])) {
            const std::optional<float> k = scalarFloatLiteral(inst.operands[0]);
            const std::optional<int> scale = k ? scaleCodeFor(*k) : std::nullopt;
            if (scale && *scale != NVFX_FP_OP_DST_SCALE_1X) {
                VInstr vi;
                vi.op = VOp::Rcp;
                vi.dst.index = define(inst.result);
                vi.dst.writemask = mask;
                vi.srcs[0] = resolve(inst.operands[1]);
                vi.fpScale = *scale;
                program_.instrs.push_back(vi);
                return;
            }
        }
        const std::optional<float> divisorLiteral =
            scalarFloatLiteral(inst.operands[1]);
        if (divisorLiteral && *divisorLiteral != 0.0f &&
            std::isfinite(*divisorLiteral)) {
            // The established compiler folds division by any non-zero scalar literal
            // divisor to multiplication by the reciprocal at every width.
            // test_83's finite differences show /0.01 becoming MULR by
            // {100}, and a float3 / 0.01 measurement probe does the same vector
            // MULR - no DIVR and no per-lane RCPR.  Compute the reciprocal in
            // double and round once to float: /3.0 emits 0x3eaaaaab, the
            // correctly rounded reciprocal, and a float divide can pick a
            // neighboring bit pattern for harder constants.
            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = define(inst.result);
            mul.dst.writemask = mask;
            mul.srcs[0] = resolve(inst.operands[0]);
            mul.srcs[1] = floatLit(
                static_cast<float>(1.0 / static_cast<double>(*divisorLiteral)));
            program_.instrs.push_back(mul);
            return;
        }
        // A literal VECTOR divisor folds the same way, lane by lane: the
        // established compiler emits a / float4(2, 3, 4, 5) as one MUL by {0.5,
        // 0.33333334, 0.25, 0.2} in both profiles (measured).  A zero lane
        // keeps the per-lane reciprocal path below (the established compiler keeps
        // that one lane's RCP).
        {
            VSrc d = resolve(inst.operands[1]);
            bool foldable = d.kind == VSrcKind::Literal && !d.abs && !d.neg && !d.relative;
            for (int lane = 0; lane < 4 && foldable; ++lane) {
                if (!(mask & (1 << lane))) continue;
                const float v = d.literal[d.swizzle[lane] & 3];
                if (v == 0.0f || !std::isfinite(v)) foldable = false;
            }
            if (foldable) {
                bool done[4] = {false, false, false, false};
                for (int lane = 0; lane < 4; ++lane) {
                    if (!(mask & (1 << lane))) continue;
                    const int c = d.swizzle[lane] & 3;
                    if (done[c]) continue;
                    done[c] = true;
                    d.literal[c] = static_cast<float>(1.0 / static_cast<double>(d.literal[c]));
                }
                VInstr mul;
                mul.op = VOp::Mul;
                mul.dst.index = define(inst.result);
                mul.dst.writemask = mask;
                mul.srcs[0] = resolve(inst.operands[0]);
                mul.srcs[1] = d;
                program_.instrs.push_back(mul);
                return;
            }
        }
        // A dynamic SCALAR divisor uses DIVR (0x3A) at every numerator
        // width.  The numerator is vector-valued; only the denominator's
        // first swizzled component is scalar.  A VECTOR divisor keeps the
        // per-lane RCP plus MUL shape: direct float3/float3 emits three
        // RCPRs and one MULR.  divr-opcode-test pins both cases.
        const int divisorWidth = valueWidthOf(inst.operands[1]);
        if (divisorWidth < 1 || divisorWidth > 4) {
            program_.diagnostics.push_back(
                "nv40-general: div by a divisor of unknown width; refusing");
            program_.loweringFailed = true;
            return;
        }
        // DIVR belongs to the fragment unit. Vertex division uses one
        // scalar RCP per denominator lane followed by vector MUL; the
        // scalar denominator case broadcasts the temporary's x below.
        // Keep the existing reciprocal/literal fast paths for both stages.
        if (profile_ == GeneralProfile::Fragment &&
            (laneCount(mask) == 1 || divisorWidth == 1)) {
            VInstr div;
            div.op = VOp::DivR;
            div.dst.index = define(inst.result);
            div.dst.writemask = mask;
            div.srcs[0] = resolve(inst.operands[0]);
            div.srcs[1] = resolve(inst.operands[1]);
            if (laneCount(mask) > 1) {
                const uint8_t comp = div.srcs[1].swizzle[0];
                div.srcs[1].swizzle = {comp, comp, comp, comp};
            }
            program_.instrs.push_back(div);
            return;
        }

        // One reciprocal per DISTINCT divisor component: a / float4(b.x, b.x,
        // b.y, b.y) takes two RCPs on the established compiler, not four (measured); the
        // multiply reads each lane's reciprocal through its swizzle.
        // A later divide by the SAME value reuses those reciprocals while they
        // are still intact (scalefx divides several vectors by one: the
        // established compiler computes each reciprocal once).
        const VSrc divisor = resolve(inst.operands[1]);
        std::array<uint8_t, 4> rcpLane = {0, 1, 2, 3};
        int r = -1;
        if (const auto hit = reciprocals_.find(inst.operands[1]);
            profile_ == GeneralProfile::Fragment &&
            hit != reciprocals_.end() && reciprocalsIntact(hit->second)) {
            bool all = true;
            for (int lane = 0; lane < divisorWidth && all; lane++) {
                const int at = hit->second.laneOfComp[divisor.swizzle[lane] & 3];
                if (at < 0) all = false;
                else rcpLane[static_cast<size_t>(lane)] = static_cast<uint8_t>(at);
            }
            if (all) r = hit->second.vreg;
        }
        if (r < 0) {
            Reciprocals rec;
            rec.vreg = r = newVReg();
            for (int lane = 0; lane < divisorWidth; lane++) {
                const uint8_t comp = divisor.swizzle[lane];
                if (rec.laneOfComp[comp & 3] >= 0) {
                    rcpLane[static_cast<size_t>(lane)] = static_cast<uint8_t>(rec.laneOfComp[comp & 3]);
                    continue;
                }
                rec.laneOfComp[comp & 3] = lane;
                VInstr rcp;
                rcp.op = VOp::Rcp;
                rcp.dst.index = r;
                rcp.dst.writemask = 1 << lane;
                rcp.srcs[0] = divisor;
                rcp.srcs[0].swizzle = {comp, comp, comp, comp};
                rec.at.push_back(program_.instrs.size());
                program_.instrs.push_back(rcp);
            }
            reciprocals_[inst.operands[1]] = rec;
        }
        VInstr mul;
        mul.op = VOp::Mul;
        mul.dst.index = define(inst.result);
        mul.dst.writemask = mask;
        mul.srcs[0] = resolve(inst.operands[0]);
        mul.srcs[1] = tempSrc(r);
        if (divisorWidth == 1)
            mul.srcs[1].swizzle = {0, 0, 0, 0};
        else
            mul.srcs[1].swizzle = rcpLane;
        program_.instrs.push_back(mul);
    }

    void lowerBinary(const IRInstruction& inst, VOp op, bool negateRhs = false)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        if (inst.resultType.isMatrix()) {
            MatrixValue left, right;
            const bool leftMatrix = matrixRows(inst.operands[0], left);
            const bool rightMatrix = matrixRows(inst.operands[1], right);
            const auto matchesResult = [&](const MatrixValue& matrix) {
                return matrix.rows == inst.resultType.matrixRows &&
                       matrix.cols == inst.resultType.matrixCols &&
                       matrix.rowSrcs.size() == static_cast<size_t>(matrix.rows);
            };
            const bool addRows = op == VOp::Add && !negateRhs &&
                leftMatrix && rightMatrix && matchesResult(left) && matchesResult(right);
            const bool scaleRows = op == VOp::Mul && !negateRhs &&
                leftMatrix != rightMatrix &&
                matchesResult(leftMatrix ? left : right) &&
                valueWidthOf(inst.operands[leftMatrix ? 1 : 0]) == 1;
            const auto floatMatrixOperand = [&](IRValueID id) {
                const IRTypeInfo* type = nullptr;
                if (const IRInstruction* def = definitionOf(id))
                    type = &def->resultType;
                else if (const IRValue* value = entry_.getValue(id))
                    type = &value->type;
                else {
                    for (const auto& p : entry_.parameters)
                        if (p.valueId == id) type = &p.type;
                    for (const auto& g : module_.globals)
                        if (g.valueId == id) type = &g.type;
                }
                return type && type->isMatrix() && !type->isArray() &&
                       type->elementType == IRType::Float32;
            };
            // Cg arithmetic is component-wise; mul() remains the separate
            // matrix-product operation. Only float matrices gain these forms.
            // Keep the existing vertex half-matrix add/scale paths unchanged.
            const bool scalarRows = leftMatrix != rightMatrix &&
                matchesResult(leftMatrix ? left : right) &&
                valueWidthOf(inst.operands[leftMatrix ? 1 : 0]) == 1;
            const bool floatRows = (op == VOp::Add || op == VOp::Mul || op == VOp::DivR) &&
                (scalarRows || (leftMatrix && rightMatrix &&
                               matchesResult(left) && matchesResult(right))) &&
                inst.resultType.elementType == IRType::Float32 &&
                (!leftMatrix || floatMatrixOperand(inst.operands[0])) &&
                (!rightMatrix || floatMatrixOperand(inst.operands[1]));
            if (matrixDimsSupported(inst.resultType) &&
                ((profile_ == GeneralProfile::Vertex && (addRows || scaleRows)) ||
                 floatRows)) {
                VSrc scalar;
                if (scalarRows) {
                    scalar = resolve(inst.operands[leftMatrix ? 1 : 0]);
                    const uint8_t component = scalar.swizzle[0];
                    scalar.swizzle = {component, component, component, component};
                }
                MatrixValue result;
                result.rows = inst.resultType.matrixRows;
                result.cols = inst.resultType.matrixCols;
                // MatrixValue stores rows, not one vector register. Keep that
                // representation through arithmetic for the existing matvecmul.
                for (int row = 0; row < result.rows; ++row) {
                    VInstr vi;
                    vi.op = op;
                    vi.dst.index = newVReg();
                    vi.dst.writemask = componentMaskForWidth(result.cols);
                    vi.srcs[0] = leftMatrix ? left.rowSrcs[row] : scalar;
                    vi.srcs[1] = rightMatrix ? right.rowSrcs[row] : scalar;
                    vi.srcs[1].neg = vi.srcs[1].neg != negateRhs;
                    if (op == VOp::DivR) {
                        // Apply the same scalar/vector division policy to each
                        // row without pretending the matrix is one register.
                        emitMatrixRowDivision(vi, rightMatrix ? result.cols : 1,
                            rightMatrix ? std::nullopt : scalarFloatLiteral(inst.operands[1]),
                            !leftMatrix && isLiteralOne(inst.operands[0]));
                    } else {
                        program_.instrs.push_back(vi);
                    }
                    result.rowSrcs.push_back(tempSrc(vi.dst.index));
                }
                matrixValues_[inst.result] = result;
                return;
            }
            program_.diagnostics.push_back(
                "nv40-general: matrix arithmetic is not yet lowered "
                "(matrix-array-layout arithmetic slice); refusing");
            program_.loweringFailed = true;
            return;
        }
        if (profile_ == GeneralProfile::Fragment &&
            op == VOp::Max && tryFoldDotMax(inst))
            return;
        if (profile_ == GeneralProfile::Fragment &&
            op == VOp::Mul && tryFoldScaledLengthWithLiteral(inst))
            return;
        if (profile_ == GeneralProfile::Fragment &&
            op == VOp::Add && !negateRhs && tryFuseAddWithMul(inst))
            return;
        VInstr vi;
        vi.op = op;
        vi.dst.index = define(inst.result);
        vi.dst.writemask = componentMask(inst.resultType);
        vi.srcs[0] = resolve(inst.operands[0]);
        vi.srcs[1] = resolve(inst.operands[1]);
        vi.srcs[1].neg = vi.srcs[1].neg != negateRhs;
        program_.instrs.push_back(vi);
    }

    void emitMatrixRowDivision(VInstr row, int divisorWidth,
                               std::optional<float> divisorLiteral, bool numeratorOne)
    {
        if (numeratorOne) {
            emitScalarUnitPerLane(VOp::Rcp, row.dst.index, row.dst.writemask,
                                  row.srcs[1], false);
            return;
        }
        if (divisorLiteral && *divisorLiteral != 0.0f && std::isfinite(*divisorLiteral)) {
            row.op = VOp::Mul;
            row.srcs[1] = floatLit(static_cast<float>(1.0 / static_cast<double>(*divisorLiteral)));
            program_.instrs.push_back(row);
            return;
        }
        if (profile_ == GeneralProfile::Fragment &&
            (laneCount(row.dst.writemask) == 1 || divisorWidth == 1)) {
            row.op = VOp::DivR;
            program_.instrs.push_back(row);
            return;
        }
        const int reciprocal = newVReg();
        for (int lane = 0; lane < divisorWidth; ++lane) {
            VInstr rcp;
            rcp.op = VOp::Rcp;
            rcp.dst.index = reciprocal;
            rcp.dst.writemask = 1 << lane;
            rcp.srcs[0] = row.srcs[1];
            const uint8_t component = rcp.srcs[0].swizzle[lane];
            rcp.srcs[0].swizzle = {component, component, component, component};
            program_.instrs.push_back(rcp);
        }
        row.op = VOp::Mul;
        row.srcs[1] = tempSrc(reciprocal);
        if (divisorWidth == 1) row.srcs[1].swizzle = {0, 0, 0, 0};
        program_.instrs.push_back(row);
    }

    bool tryFoldDotMax(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || !isLiteralZero(inst.operands[1]))
            return false;
        for (const auto& block : entry_.blocks) {
            if (!block) continue;
            for (const auto& instPtr : block->instructions) {
                if (!instPtr || instPtr->op != IROp::Pow)
                    continue;
                if (!instPtr->operands.empty() &&
                    instPtr->operands[0] == inst.result)
                    return false;
            }
        }
        const auto dotRegIt = program_.valueToVReg.find(inst.operands[0]);
        if (dotRegIt == program_.valueToVReg.end() ||
            program_.instrs.empty())
            return false;

        const int dotReg = dotRegIt->second;
        VInstr dot = program_.instrs.back();
        if (dot.op != VOp::Dp3 || dot.dst.output ||
            dot.dst.index != dotReg ||
            dot.srcs[0].kind != VSrcKind::Input ||
            dot.srcs[1].kind != VSrcKind::Input)
            return false;

        program_.instrs.pop_back();

        VInstr loadRhs;
        loadRhs.op = VOp::Mov;
        loadRhs.dst.index = dotReg;
        loadRhs.dst.writemask = 0x7;
        loadRhs.srcs[0] = dot.srcs[1];
        program_.instrs.push_back(loadRhs);

        VInstr foldedDot;
        foldedDot.op = VOp::Dp3;
        foldedDot.dst.index = dotReg;
        foldedDot.dst.writemask = 0x1;
        foldedDot.srcs[0] = dot.srcs[0];
        foldedDot.srcs[1] = tempSrc(dotReg);
        program_.instrs.push_back(foldedDot);

        VInstr maxv;
        maxv.op = VOp::Max;
        maxv.dst.index = define(inst.result);
        maxv.dst.writemask = componentMask(inst.resultType);
        maxv.srcs[0] = tempSrc(dotReg);
        maxv.srcs[0].swizzle = {0, 0, 0, 0};
        maxv.srcs[1] = resolve(inst.operands[1]);
        maxv.srcs[1].swizzle = {0, 0, 0, 0};
        maxv.stubFenceBrBefore = true;
        program_.instrs.push_back(maxv);
        return true;
    }

    bool tryFoldScaledLengthWithLiteral(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 ||
            laneCount(componentMask(inst.resultType)) != 1 ||
            program_.instrs.size() < 4)
            return false;

        for (int litOperand = 0; litOperand < 2; ++litOperand) {
            const std::optional<float> scale =
                scalarFloatLiteral(inst.operands[litOperand]);
            if (!scale)
                continue;

            const IRValueID lengthValue = inst.operands[1 - litOperand];
            if (useCount_[lengthValue] != 1)
                continue;
            const auto lengthRegIt = program_.valueToVReg.find(lengthValue);
            if (lengthRegIt == program_.valueToVReg.end())
                continue;

            VInstr& broadcast = program_.instrs[program_.instrs.size() - 1];
            VInstr& sqrt = program_.instrs[program_.instrs.size() - 2];
            VInstr& dp = program_.instrs[program_.instrs.size() - 3];
            if (broadcast.op != VOp::Mov || broadcast.dst.output ||
                broadcast.dst.index != lengthRegIt->second ||
                broadcast.srcs[0].kind != VSrcKind::Temp ||
                broadcast.srcs[0].swizzle != std::array<uint8_t, 4>{0, 0, 0, 0})
                continue;

            const int lenSqReg = broadcast.srcs[0].index;
            if (sqrt.op != VOp::DivSqrt || sqrt.dst.output ||
                sqrt.dst.index != lenSqReg || sqrt.dst.writemask != 0x1 ||
                sqrt.srcs[0].kind != VSrcKind::Temp ||
                sqrt.srcs[0].index != lenSqReg ||
                sqrt.srcs[1].kind != VSrcKind::Temp ||
                sqrt.srcs[1].index != lenSqReg)
                continue;
            if ((dp.op != VOp::Dp2 && dp.op != VOp::Dp3 && dp.op != VOp::Dp4) ||
                dp.dst.output || dp.dst.index != lenSqReg ||
                dp.dst.writemask != 0x1)
                continue;

            // the established compiler lowers length(x) * literal as reciprocal square root
            // followed by DIVR literal, rsq.  test_83 exposed the one-ULP
            // difference from the mathematically equivalent DIVSQR/MUL path.
            program_.instrs.pop_back();
            program_.instrs.pop_back();

            VInstr rsq;
            rsq.op = VOp::Rsq;
            rsq.dst.index = lenSqReg;
            rsq.dst.writemask = 0x1;
            rsq.srcs[0] = tempSrc(lenSqReg);
            program_.instrs.push_back(rsq);

            VInstr div;
            div.op = VOp::DivR;
            div.dst.index = define(inst.result);
            div.dst.writemask = componentMask(inst.resultType);
            div.srcs[0] = floatLit(*scale);
            div.srcs[1] = tempSrc(lenSqReg);
            div.srcs[1].swizzle = {0, 0, 0, 0};
            program_.instrs.push_back(div);
            return true;
        }

        return false;
    }

    bool tryFuseAddWithMul(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || program_.instrs.empty())
            return false;

        for (int mulOperand = 0; mulOperand < 2; ++mulOperand) {
            const IRValueID mulValue = inst.operands[mulOperand];
            const auto regIt = program_.valueToVReg.find(mulValue);
            if (regIt == program_.valueToVReg.end() || useCount_[mulValue] != 1)
                continue;

            VInstr& producer = program_.instrs.back();
            if (producer.op != VOp::Mul ||
                producer.dst.output ||
                producer.dst.index != regIt->second)
                continue;

            producer.op = VOp::Mad;
            producer.srcs[2] = resolve(inst.operands[1 - mulOperand]);
            producer.dst.index = define(inst.result);
            producer.dst.writemask = componentMask(inst.resultType);
            // A scalar product added to a vector: its factors have only the
            // lane they select, smoothstep() writes x alone.
            if (valueWidthOf(mulValue) == 1 && laneCount(producer.dst.writemask) > 1) {
                broadcastScalar(producer.srcs[0]);
                broadcastScalar(producer.srcs[1]);
            }
            return true;
        }

        return false;
    }

    void lowerTernary(const IRInstruction& inst, VOp op)
    {
        if (inst.operands.size() < 3 || inst.result == InvalidIRValue) return;
        VInstr vi;
        vi.op = op;
        vi.dst.index = define(inst.result);
        vi.dst.writemask = componentMask(inst.resultType);
        vi.srcs[0] = resolve(inst.operands[0]);
        vi.srcs[1] = resolve(inst.operands[1]);
        vi.srcs[2] = resolve(inst.operands[2]);
        program_.instrs.push_back(vi);
    }

    // The element's source is its first ROW when its type is a matrix.
    // Preserve that shape for static, folded and relative indexed loads.
    void bindArrayElement(const IRInstruction& inst, const VSrc& base)
    {
        if (inst.resultType.isMatrix()) {
            MatrixValue mv;
            mv.rows = inst.resultType.matrixRows;
            mv.cols = inst.resultType.matrixCols;
            for (int row = 0; row < mv.rows; ++row) {
                VSrc source = base;
                source.index += row;
                mv.rowSrcs.push_back(source);
            }
            matrixValues_[inst.result] = mv;
        } else {
            program_.valueToSource[inst.result] = base;
            valueWidth_[inst.result] = inst.resultType.componentCount();
        }
    }

    void lowerLoadUniform(const IRInstruction& inst)
    {
        if (inst.result == InvalidIRValue)
            return;
        if (samplerUnit_.count(inst.result))
            return; // A sampler element names a unit, never a numeric source.
        if (inst.uniformStructRead) {
            const auto& read = *inst.uniformStructRead;
            const auto layout = program_.uniformStructLayouts.find(inst.uniformSource);
            int element = inst.componentIndex;
            const bool constant = inst.arrayIndexKind == IRInstruction::ArrayIndexKind::Constant ||
                (!inst.operands.empty() && rsx_cg::foldConstantIndex(entry_, inst.operands[0], element));
            if (layout != program_.uniformStructLayouts.end()) {
                std::string diagnostic;
                auto reg = rsx_cg::vpUniformStructRegister(layout->second,
                    constant ? static_cast<uint32_t>(element) : 0u, read.leaf, read.row, diagnostic);
                if (!reg) {
                    program_.diagnostics.push_back(diagnostic);
                    program_.loweringFailed = true;
                    return;
                }
                const auto base = uniformSrc(static_cast<int>(*reg), false);
                if (constant) bindArrayElement(inst, base);
                else lowerDynamicArrayReadAt(inst, base, static_cast<int>(layout->second.shape.stride));
                return;
            }
            // Optimisation may fold the only dynamic index. Then the root
            // stays on the old per-member allocation, like a literal index.
            if (constant && element >= 0 && read.row == 0) {
                for (const auto& g : module_.globals) {
                    if (!g.uniformStructMember) continue;
                    const auto& origin = *g.uniformStructMember;
                    if (origin.root == inst.uniformSource && origin.element == uint32_t(element) && origin.leaf == read.leaf) {
                        IRInstruction folded = inst;
                        folded.uniformStructRead.reset();
                        folded.arrayIndexKind = IRInstruction::ArrayIndexKind::None;
                        folded.uniformSource = g.valueId;
                        folded.targetName = g.name;
                        folded.componentIndex = 0;
                        folded.operands.clear();
                        lowerLoadUniform(folded);
                        return;
                    }
                }
            }
            program_.diagnostics.push_back("vp-struct-array-layout: missing layout or invalid folded element");
            program_.loweringFailed = true;
            return;
        }
        // An ARRAY element, parameter or file-scope alike: the builder
        // named how it was chosen, the constructor laid the elements out
        // (or failed the program for a run-time index), and this reads
        // the element's own source.  Nothing here may fall through to a
        // scalar source - that read element 0 for every index.
        using Kind = IRInstruction::ArrayIndexKind;
        if (inst.arrayIndexKind == Kind::Constant) {
            const auto arrIt = arrayElementSrcs_.find(inst.uniformSource);
            if (arrIt != arrayElementSrcs_.end()) {
                const auto elIt = arrIt->second.find(inst.componentIndex);
                if (elIt != arrIt->second.end()) {
                    bindArrayElement(inst, elIt->second);
                    return;
                }
            }
            if (!program_.loweringFailed) {
                program_.diagnostics.push_back(
                    "nv40-general: element " +
                    std::to_string(inst.componentIndex) + " of array uniform '" +
                    inst.targetName + "' has no source; refusing rather than "
                    "aliasing it to the base");
                program_.loweringFailed = true;
            }
            return;
        }
        if (inst.arrayIndexKind == Kind::Dynamic) {
            // A constant the builder did not fold (`int i = 1; u[i]`) is
            // a constant index here as it was in the classification, on
            // both profiles; out of range refuses as the established compiler does.
            int folded = 0;
            if (!inst.operands.empty() &&
                rsx_cg::foldConstantIndex(entry_, inst.operands[0], folded)) {
                const auto arrIt = arrayElementSrcs_.find(inst.uniformSource);
                if (arrIt != arrayElementSrcs_.end()) {
                    const auto elIt = arrIt->second.find(folded);
                    if (elIt != arrIt->second.end()) {
                        bindArrayElement(inst, elIt->second);
                        return;
                    }
                }
                if (!program_.loweringFailed) {
                    program_.diagnostics.push_back(
                        "nv40-general: array index " + std::to_string(folded) +
                        " out of bounds for array uniform '" + inst.targetName +
                        "' (the established compiler refuses this too: C1068); refusing");
                    program_.loweringFailed = true;
                }
                return;
            }
            if (profile_ == GeneralProfile::Vertex && !inst.operands.empty())
                lowerDynamicArrayRead(inst);
            else if (!program_.loweringFailed) {
                // The constructor already refused a fragment program; keep
                // the load from resolving in case it did not see the array.
                program_.diagnostics.push_back(
                    "nv40-general: run-time index into array uniform '" +
                    inst.targetName + "' is not lowered; refusing");
                program_.loweringFailed = true;
            }
            return;
        }
        for (const auto& g : module_.globals) {
            if (g.valueId != inst.uniformSource)
                continue;
            // ARRAY uniforms.  The builder says how the element was chosen
            // (IRInstruction::arrayIndexKind), so each shape gets its own
            // named answer rather than one refusal - and none of them may
            // fall through to the scalar source below, which would read
            // element zero for every index (found in review: offsets[1]
            // emitted reading the base).  Per-element sources land with
            // the array-uniform slice (constant-uniform-array-index); until then the constant
            // case still refuses, by name.
            if (g.type.isArray()) {
                // Only the BARE array reaches here (indexed loads were
                // answered above): passing a whole array on, or naming it
                // without an index, has no per-element meaning.
                program_.diagnostics.push_back(
                    "nv40-general: array uniform '" + inst.targetName +
                    "' is used without an index (as a whole array); refusing");
                program_.loweringFailed = true;
                return;
            }
            if (inst.componentIndex != 0) {
                program_.diagnostics.push_back(
                    "nv40-general: ldunif of '" + inst.targetName +
                    "' carries component index " +
                    std::to_string(inst.componentIndex) +
                    " on a non-array uniform; refusing");
                program_.loweringFailed = true;
                return;
            }
            const auto samplerIt = samplerUnit_.find(g.valueId);
            if (samplerIt != samplerUnit_.end()) {
                // A sampler is not a value with a source; it names a unit.
                samplerUnit_[inst.result] = samplerIt->second;
                samplerType_[inst.result] = g.type.baseType;
                return;
            }
            const auto mIt = matrixUniformBase_.find(g.valueId);
            if (mIt != matrixUniformBase_.end()) {
                matrixUniformBase_[inst.result] = mIt->second;
                const auto rIt = matrixUniformRows_.find(g.valueId);
                if (rIt != matrixUniformRows_.end())
                    matrixUniformRows_[inst.result] = rIt->second;
                const auto mvIt = matrixValues_.find(g.valueId);
                if (mvIt != matrixValues_.end())
                    matrixValues_[inst.result] = mvIt->second;
                return;
            }
            // FP global matrices have registered row sources but no VP
            // constant-register base. Preserve those rows on the loaded
            // value instead of falling through to the scalar source map.
            // Every VP matrix global also has a base and returns above.
            const auto mvIt = matrixValues_.find(g.valueId);
            if (mvIt != matrixValues_.end()) {
                matrixValues_[inst.result] = mvIt->second;
                return;
            }
            const auto sIt = program_.valueToSource.find(g.valueId);
            if (sIt != program_.valueToSource.end()) {
                program_.valueToSource[inst.result] = sIt->second;
                return;
            }
            break;
        }
        program_.diagnostics.push_back(
            "nv40-general: ldunif of '" + inst.targetName +
            "' has no registered uniform source; refusing");
        program_.loweringFailed = true;
    }

    // A VP array element chosen at run time (dynamic-uniform-array-index): the value is the
    // array's block base read through an address-register lane, and the
    // lane is loaded by an ARL from the index.  Measured on the established compiler:
    //   - lanes are handed out in order of FIRST USE, A0.x..w then A1.x..w,
    //     whatever component the index came from (int(idx.y) alone is
    //     `ARL A0.x, v.yyyy`); the same index value read twice keeps its
    //     lane and its one ARL;
    //   - index values read from ONE input register share ONE ARL, whose
    //     writemask grows a lane per value and whose swizzle starts as the
    //     first value's broadcast and takes each later value's component
    //     in that value's lane (idx.x then idx.y: A0.xy, v.xyxx; idx.y then
    //     idx.x: A0.xy, v.yxyy).  A temp index keeps an ARL of its own: a
    //     vector temp is written lane by lane and a merged ARL could be
    //     scheduled ahead of a later lane's write;
    //   - a ninth value is refused by name: the established compiler reuses a lane
    //     whose value is dead, and that allocation is not lowered here.
    void lowerDynamicArrayRead(const IRInstruction& inst)
    {
        const auto arrIt = arrayElementSrcs_.find(inst.uniformSource);
        if (arrIt == arrayElementSrcs_.end() ||
            arrIt->second.find(0) == arrIt->second.end()) {
            if (!program_.loweringFailed) {
                program_.diagnostics.push_back(
                    "nv40-general-vp: run-time index into array uniform '" +
                    inst.targetName + "' but the array has no contiguous "
                    "block; refusing rather than reading past it");
                program_.loweringFailed = true;
            }
            return;
        }
        const VSrc base = arrIt->second.at(0);
        const int stride = inst.resultType.isMatrix() ? inst.resultType.matrixRows : 1;
        lowerDynamicArrayReadAt(inst, base, stride);
    }

    // Shared address emitter: struct fields supply an element-major base and
    // stride; ordinary arrays retain the same conversion and lane policy.
    void lowerDynamicArrayReadAt(const IRInstruction& inst, const VSrc& base, int stride)
    {
        // The index: through a cast the index alone consumed, to the
        // float the established compiler feeds the ARL.
        IRValueID indexValue = inst.operands[0];
        int offset = 0;
        for (auto sum = indexOffsetOf_.find(indexValue); sum != indexOffsetOf_.end();
             sum = indexOffsetOf_.find(indexValue)) {
            offset += sum->second.second;
            indexValue = sum->second.first;
        }
        for (auto peel = indexValueOf_.find(indexValue);
             peel != indexValueOf_.end(); peel = indexValueOf_.find(indexValue))
            indexValue = peel->second;
        VSrc index = resolve(indexValue);
        // A register number has no room for this constant: add it instead.
        if (const int first = base.index + offset * stride;
            offset != 0 && (first < 0 || first > 467) && index.kind != VSrcKind::None &&
            index.kind != VSrcKind::Literal && !index.relative) {
            VInstr add;
            add.op = VOp::Add;
            add.dst.index = newVReg();
            add.dst.writemask = 0x1;
            add.srcs[0] = index;
            add.srcs[1] = floatLit(static_cast<float>(offset));
            program_.instrs.push_back(add);
            index = tempSrc(add.dst.index);
            index.swizzle = {0, 0, 0, 0};
            offset = 0;
        }
        if (index.kind == VSrcKind::Literal) {
            // Constants fold above; a literal here is one that did not
            // (a vector literal, or a non-integral one).
            if (!program_.loweringFailed) {
                program_.diagnostics.push_back(
                    "nv40-general-vp: the run-time index into array uniform '" +
                    inst.targetName + "' is a literal this lowering cannot "
                    "fold to an element; refusing");
                program_.loweringFailed = true;
            }
            return;
        }
        if (index.kind == VSrcKind::None || index.relative) {
            if (!program_.loweringFailed) {
                program_.diagnostics.push_back(
                    "nv40-general-vp: the run-time index into array uniform '" +
                    inst.targetName + "' has no register source; refusing");
                program_.loweringFailed = true;
            }
            return;
        }
        const uint8_t component = index.swizzle[0];
        unsigned version = 0;
        if (index.kind == VSrcKind::Temp) {
            for (const VInstr& prior : program_.instrs) {
                if (!prior.dst.none && !prior.dst.output && !prior.dst.address &&
                    prior.dst.index == index.index &&
                    (prior.dst.writemask & (1 << component)))
                    ++version;
            }
        }

        int lane = -1;
        for (size_t i = 0; i < addressLanes_.size(); ++i) {
            const AddressLane& al = addressLanes_[i];
            if (al.kind == index.kind && al.index == index.index &&
                al.component == component && al.neg == index.neg &&
                al.abs == index.abs && al.version == version && al.stride == stride &&
                al.region == addressRegion_) {
                lane = static_cast<int>(i);
                break;
            }
        }
        if (lane < 0) {
            if (addressLanes_.size() >= 8) {
                program_.diagnostics.push_back(
                    "nv40-general-vp: run-time array indices need more than "
                    "the eight address register lanes (A0.xyzw, A1.xyzw); "
                    "reusing a lane whose value is dead is not lowered; "
                    "refusing");
                program_.loweringFailed = true;
                return;
            }
            lane = static_cast<int>(addressLanes_.size());
            const int addrReg = lane / 4;
            const int addrLane = lane % 4;
            AddressLane al;
            al.kind = index.kind;
            al.index = index.index;
            al.component = component;
            al.neg = index.neg;
            al.abs = index.abs;
            al.version = version;
            al.stride = stride;
            al.region = addressRegion_;
            // Join the ARL already loading this register, if there is one
            // and it targets the same address register.
            size_t joinAt = program_.instrs.size();
            if (stride == 1 && index.kind != VSrcKind::Temp) {
                for (const AddressLane& prev : addressLanes_) {
                    if (prev.stride == 1 && prev.kind == index.kind && prev.index == index.index &&
                        prev.neg == index.neg && prev.abs == index.abs &&
                        prev.region == addressRegion_ &&
                        prev.arlAt < program_.instrs.size() &&
                        program_.instrs[prev.arlAt].op == VOp::Arl &&
                        program_.instrs[prev.arlAt].dst.index == addrReg) {
                        joinAt = prev.arlAt;
                        break;
                    }
                }
            }
            if (joinAt < program_.instrs.size()) {
                VInstr& arl = program_.instrs[joinAt];
                arl.dst.writemask |= (1 << addrLane);
                arl.srcs[0].swizzle[static_cast<size_t>(addrLane)] = component;
                al.arlAt = joinAt;
            } else {
                VInstr arl;
                arl.op = VOp::Arl;
                arl.dst.address = true;
                arl.dst.index = addrReg;
                arl.dst.writemask = 1 << addrLane;
                arl.srcs[0] = index;
                arl.srcs[0].swizzle = {component, component, component, component};
                if (stride != 1) {
                    // PS3_475 emits FLR(index), MUL(rowCount), ARL.
                    // Flooring AFTER scaling selects the wrong row for
                    // fractional indices (1.75 * 4 -> row 7, not row 4).
                    VInstr floor;
                    floor.op = VOp::Flr;
                    floor.dst.index = newVReg();
                    floor.dst.writemask = 1;
                    floor.srcs[0] = arl.srcs[0];
                    program_.instrs.push_back(floor);
                    VInstr scale;
                    scale.op = VOp::Mul;
                    scale.dst.index = newVReg();
                    scale.dst.writemask = 1;
                    scale.srcs[0] = tempSrc(floor.dst.index);
                    scale.srcs[0].swizzle = {0,0,0,0};
                    scale.srcs[1] = floatLit(static_cast<float>(stride));
                    program_.instrs.push_back(scale);
                    arl.srcs[0] = tempSrc(scale.dst.index);
                    arl.srcs[0].swizzle = {0,0,0,0};
                }
                al.arlAt = program_.instrs.size();
                program_.instrs.push_back(arl);
            }
            addressLanes_.push_back(al);
        }

        VSrc read = base;
        read.index += offset * stride;
        read.relative = true;
        read.addrReg = static_cast<uint8_t>(lane / 4);
        read.addrLane = static_cast<uint8_t>(lane % 4);
        bindArrayElement(inst, read);
    }

    bool matrixDimsSupported(const IRTypeInfo& type) const
    {
        const int minDimension = type.elementType == IRType::Float32 ? 1 : 2;
        return type.isMatrix() &&
               type.matrixRows >= minDimension && type.matrixRows <= 4 &&
               type.matrixCols >= minDimension && type.matrixCols <= 4;
    }

    void lowerMatConstruct(const IRInstruction& inst)
    {
        if (inst.result == InvalidIRValue || !matrixDimsSupported(inst.resultType)) {
            program_.diagnostics.push_back(
                "nv40-general: matrix constructor shape is unsupported; refusing");
            program_.loweringFailed = true;
            return;
        }

        const int rows = inst.resultType.matrixRows;
        const int cols = inst.resultType.matrixCols;
        MatrixValue mv;
        mv.rows = rows;
        mv.cols = cols;

        if (static_cast<int>(inst.operands.size()) == rows) {
            for (IRValueID operand : inst.operands) {
                const int width = valueWidthOf(operand);
                if (width != cols) {
                    program_.diagnostics.push_back(
                        "nv40-general: matrix row constructor operand width " +
                        std::to_string(width) + " does not match " +
                        std::to_string(cols) + "; refusing");
                    program_.loweringFailed = true;
                    return;
                }
                mv.rowSrcs.push_back(resolve(operand));
            }
            matrixValues_[inst.result] = mv;
            return;
        }

        if (static_cast<int>(inst.operands.size()) != rows * cols) {
            program_.diagnostics.push_back(
                "nv40-general: matrix constructor operand count " +
                std::to_string(inst.operands.size()) + " does not match " +
                std::to_string(rows) + " rows or " +
                std::to_string(rows * cols) + " scalars; refusing");
            program_.loweringFailed = true;
            return;
        }

        size_t operandIndex = 0;
        for (int row = 0; row < rows; ++row) {
            // A row of float constants is one literal source, the same row a
            // folded constant matrix gives (matrixRows below): nothing is
            // computed for it.  It used to be copied into a register a lane
            // at a time, four MOVs for a row the consumer reads once.
            {
                VSrc literalRow;
                literalRow.kind = VSrcKind::Literal;
                literalRow.literalLanes = static_cast<uint8_t>(cols);
                bool constantRow = true;
                for (int col = 0; col < cols && constantRow; ++col) {
                    const auto* constant = dynamic_cast<const IRConstant*>(
                        entry_.getValue(inst.operands[operandIndex + static_cast<size_t>(col)]));
                    const float* value = constant ? std::get_if<float>(&constant->value) : nullptr;
                    if (!value || constant->type.isVector() || constant->type.isMatrix())
                        constantRow = false;
                    else
                        literalRow.literal[col] = *value;
                }
                // A row holding both +0 and -0 stays on the lane-by-lane
                // path: the literal block is packed by float equality, which
                // would give both lanes the first zero's sign.
                bool plusZero = false, minusZero = false;
                for (int col = 0; col < cols && constantRow; ++col)
                    if (literalRow.literal[col] == 0.0f)
                        (std::signbit(literalRow.literal[col]) ? minusZero : plusZero) = true;
                if (plusZero && minusZero)
                    constantRow = false;
                if (constantRow) {
                    mv.rowSrcs.push_back(literalRow);
                    operandIndex += static_cast<size_t>(cols);
                    continue;
                }
            }
            const int rowReg = newVReg();
            mv.rowSrcs.push_back(tempSrc(rowReg));
            for (int col = 0; col < cols; ++col, ++operandIndex) {
                VInstr vi;
                vi.op = VOp::Mov;
                vi.dst.index = rowReg;
                vi.dst.writemask = 1 << col;
                vi.srcs[0] = resolve(inst.operands[operandIndex]);
                program_.instrs.push_back(vi);
            }
        }
        matrixValues_[inst.result] = mv;
    }

    bool matrixRows(IRValueID value, MatrixValue& out) const
    {
        const auto it = matrixValues_.find(value);
        if (it != matrixValues_.end()) {
            out = it->second;
            return true;
        }
        // A folded file-scope const matrix (`const static float3x3 W =
        // float3x3(...)`, the xbr family) reaches here as an IRConstant whose
        // floats are the initialiser in row order: each row is one literal
        // source, as a MatConstruct of literals would give.
        const auto* constant = dynamic_cast<const IRConstant*>(entry_.getValue(value));
        if (!constant || !constant->type.isMatrix() || constant->type.arraySize != 0)
            return false;
        const int rows = constant->type.matrixRows, cols = constant->type.matrixCols;
        if (rows < 1 || rows > 4 || cols < 1 || cols > 4)
            return false;
        // Algebraic simplification represents a folded matrix zero/one as
        // a matrix-typed scalar float. Materialize that splat in every cell,
        // just as the unfolded matrix constructor does. This is a storage
        // representation rule, not a new arithmetic simplification.
        const bool splat = constant->type.elementType == IRType::Float32 &&
            std::holds_alternative<float>(constant->value);
        const auto* floats = std::get_if<std::vector<float>>(&constant->value);
        if (!splat && (!floats || floats->size() != static_cast<size_t>(rows * cols)))
            return false;
        out = MatrixValue{};
        out.rows = rows;
        out.cols = cols;
        for (int r = 0; r < rows; ++r) {
            VSrc row;
            row.kind = VSrcKind::Literal;
            for (int c = 0; c < cols; ++c)
                row.literal[c] = splat ? std::get<float>(constant->value) :
                    (*floats)[static_cast<size_t>(r * cols + c)];
            row.literalLanes = static_cast<uint8_t>(cols);
            out.rowSrcs.push_back(row);
        }
        return true;
    }

    void lowerRowVecMatProduct(IRValueID resultValue,
                               const VSrc& vec,
                               int vecWidth,
                               const MatrixValue& mat,
                               int resultWidth,
                               int resultReg,
                               bool fpVectorProduct = false)
    {
        const int mask = componentMaskForWidth(resultWidth);
        int accumulator = resultReg;
        for (int j = 0; j < vecWidth; ++j) {
            // FP mul(v,M), measured on 2x2/3x3/4x4: start with row 1,
            // add row 0, then rows 2/3. Keep VP and matrix products intact.
            const int row = fpVectorProduct && j < 2 ? 1 - j : j;
            VInstr vi;
            vi.op = (j == 0) ? VOp::Mul : VOp::Mad;
            vi.dst.index = fpVectorProduct && j + 1 < vecWidth
                ? newVReg() : resultReg;
            if (fpVectorProduct && j + 1 < vecWidth)
                singleUseProductTemps_.insert(vi.dst.index);
            vi.dst.writemask = mask;
            vi.srcs[0] = vec;
            const uint8_t c = vec.swizzle[row];
            vi.srcs[0].swizzle = {c, c, c, c};
            vi.srcs[1] = mat.rowSrcs[static_cast<size_t>(row)];
            if (j != 0)
                vi.srcs[2] = tempSrc(accumulator);
            accumulator = vi.dst.index;
            program_.instrs.push_back(vi);
        }
        if (resultValue != InvalidIRValue)
            program_.valueToVReg[resultValue] = resultReg;
    }

    bool isFloat32Matrix(IRValueID value) const
    {
        // Constants are values of the function; a matrix built or calculated
        // by an instruction is known only by that instruction.
        if (const auto* operand = entry_.getValue(value))
            return operand->type.elementType == IRType::Float32;
        const IRInstruction* def = definitionOf(value);
        return def && def->resultType.elementType == IRType::Float32;
    }

    // One row of a product of two constant matrices, calculated here instead
    // of at run time.  The order and the rounding are those of the
    // instructions lowerRowVecMatProduct would emit, and of the established
    // compiler: every product and every sum is rounded to float, from the
    // first row of the right matrix to the last.  Refused (the row is then
    // calculated at run time as before): a row that is not all literal, a
    // result that is not finite, and a result row with both +0 and -0, which
    // the literal block cannot hold (see lowerMatConstruct).
    static bool constantProductRow(const VSrc& left, int leftCols,
                                   const MatrixValue& right, VSrc& out)
    {
        const auto literal = [](const VSrc& src) {
            return src.kind == VSrcKind::Literal && !src.neg && !src.abs;
        };
        const auto lane = [](const VSrc& src, int index) {
            return src.literalLanes > 1 ? src.literal[src.swizzle[index]] : src.literal[0];
        };
        if (!literal(left))
            return false;
        for (const VSrc& row : right.rowSrcs)
            if (!literal(row))
                return false;
        VSrc result;
        result.kind = VSrcKind::Literal;
        result.literalLanes = static_cast<uint8_t>(right.cols);
        bool plusZero = false, minusZero = false;
        for (int col = 0; col < right.cols; ++col) {
            float sum = 0.0f;
            for (int k = 0; k < leftCols; ++k) {
                // The casts keep each step in float on every host.
                const float product = static_cast<float>(
                    static_cast<double>(lane(left, k)) *
                    static_cast<double>(lane(right.rowSrcs[static_cast<size_t>(k)], col)));
                sum = k == 0 ? product
                             : static_cast<float>(static_cast<double>(sum) +
                                                  static_cast<double>(product));
            }
            if (!std::isfinite(sum))
                return false;
            if (sum == 0.0f)
                (std::signbit(sum) ? minusZero : plusZero) = true;
            result.literal[col] = sum;
        }
        if (plusZero && minusZero)
            return false;
        out = result;
        return true;
    }

    void lowerMatMul(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue ||
            !matrixDimsSupported(inst.resultType)) {
            program_.diagnostics.push_back(
                "nv40-general: matrix multiply shape is unsupported; refusing");
            program_.loweringFailed = true;
            return;
        }

        MatrixValue left;
        MatrixValue right;
        if (!matrixRows(inst.operands[0], left) ||
            !matrixRows(inst.operands[1], right)) {
            program_.diagnostics.push_back(
                "nv40-general: matmul operands must be matrix values; refusing");
            program_.loweringFailed = true;
            return;
        }
        if (left.cols != right.rows ||
            inst.resultType.matrixRows != left.rows ||
            inst.resultType.matrixCols != right.cols ||
            left.rowSrcs.size() != static_cast<size_t>(left.rows) ||
            right.rowSrcs.size() != static_cast<size_t>(right.rows)) {
            program_.diagnostics.push_back(
                "nv40-general: matmul dimensions do not line up; refusing");
            program_.loweringFailed = true;
            return;
        }

        MatrixValue result;
        result.rows = inst.resultType.matrixRows;
        result.cols = inst.resultType.matrixCols;
        const bool foldable = inst.resultType.elementType == IRType::Float32 &&
            isFloat32Matrix(inst.operands[0]) && isFloat32Matrix(inst.operands[1]);
        for (int row = 0; row < result.rows; ++row) {
            VSrc literalRow;
            if (foldable && constantProductRow(left.rowSrcs[static_cast<size_t>(row)],
                                               left.cols, right, literalRow)) {
                result.rowSrcs.push_back(literalRow);
                continue;
            }
            const int rowReg = newVReg();
            result.rowSrcs.push_back(tempSrc(rowReg));
            lowerRowVecMatProduct(InvalidIRValue,
                                  left.rowSrcs[static_cast<size_t>(row)],
                                  left.cols,
                                  right,
                                  result.cols,
                                  rowReg);
        }
        matrixValues_[inst.result] = result;
    }

    // Whether the first `width` lanes of two sources are known to be the same
    // value at the same place in the program.  Not known for a read through the
    // address register.
    static bool readsSameValue(const VSrc& a, const VSrc& b, int width)
    {
        if (a.kind != b.kind || a.index != b.index || a.fp16 != b.fp16 ||
            a.embeddedUniform != b.embeddedUniform || a.neg != b.neg || a.abs != b.abs ||
            a.relative || b.relative)
            return false;
        if (a.kind == VSrcKind::Literal &&
            (a.literalLanes != b.literalLanes ||
             std::memcmp(a.literal.data(), b.literal.data(), sizeof(a.literal)) != 0))
            return false;
        return std::equal(a.swizzle.begin(), a.swizzle.begin() + width, b.swizzle.begin());
    }

    void lowerMatVecMul(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 ||
            inst.result == InvalidIRValue) {
            program_.diagnostics.push_back(
                "nv40-general: matvecmul shape is unsupported; refusing");
            program_.loweringFailed = true;
            return;
        }
        MatrixValue mat;
        if (!matrixRows(inst.operands[0], mat)) {
            program_.diagnostics.push_back(
                "nv40-general: matvecmul matrix source is not a matrix value");
            program_.loweringFailed = true;
            return;
        }
        const int vecWidth = valueWidthOf(inst.operands[1]);
        const int resultWidth = inst.resultType.componentCount();
        if (mat.cols != vecWidth || mat.rows != resultWidth ||
            mat.rowSrcs.size() != static_cast<size_t>(mat.rows)) {
            program_.diagnostics.push_back(
                "nv40-general: matvecmul dimensions do not line up; refusing");
            program_.loweringFailed = true;
            return;
        }
        const int result = define(inst.result);
        VSrc vec = resolve(inst.operands[1]);
        if (profile_ == GeneralProfile::Vertex && mat.cols == 2) {
            for (int row = mat.rows - 1; row >= 0; --row) {
                // VP has no DP2. Keep the two-lane product separate from
                // the result so it cannot overwrite an earlier row or a
                // source that is still live for subsequent row reductions.
                const int dot = newVReg();
                emitVertexDot2(vec, mat.rowSrcs[static_cast<size_t>(row)], dot);
                VInstr mov;
                mov.op = VOp::Mov;
                mov.dst.index = result;
                mov.dst.writemask = 1 << row;
                mov.srcs[0] = tempSrc(dot);
                mov.srcs[0].swizzle = {0, 0, 0, 0};
                program_.instrs.push_back(mov);
            }
            return;
        }
        // One dot product writes every lane it is asked for, so rows that are
        // the same value (float4x3(e, e, e, e)) share one.
        int written = 0;
        for (int row = mat.rows - 1; row >= 0; --row) {
            if (written & (1 << row)) continue;
            const VSrc& source = mat.rowSrcs[static_cast<size_t>(row)];
            VInstr dp;
            dp.op = dotReductionOp(mat.cols);
            dp.dst.index = result;
            dp.dst.writemask = 1 << row;
            for (int other = row - 1; other >= 0; --other)
                if (readsSameValue(source, mat.rowSrcs[static_cast<size_t>(other)], mat.cols))
                    dp.dst.writemask |= 1 << other;
            written |= dp.dst.writemask;
            dp.srcs[0] = vec;
            dp.srcs[1] = source;
            program_.instrs.push_back(dp);
        }
    }

    // mul(v, M) - a ROW vector times a matrix.  Component i of the
    // result is dot(v, column_i), but columns are not addressable as
    // single const registers; the same product IS addressable as a
    // linear combination of ROWS:
    //     result = v.x*M[0] + v.y*M[1] + v.z*M[2] + v.w*M[3]
    // which is one MUL and three MADs, fully vectorized, no transpose.
    void lowerVecMatMul(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue)
            return;
        MatrixValue mat;
        // A folded static-const matrix is an IRConstant, not a registered
        // uniform. Preserve every row instead of resolving it as one vector
        // (literalSrc is deliberately limited to four components).
        if (profile_ == GeneralProfile::Fragment &&
            matrixValues_.find(inst.operands[1]) == matrixValues_.end()) {
            const auto* constant = dynamic_cast<const IRConstant*>(
                entry_.getValue(inst.operands[1]));
            if (constant && matrixDimsSupported(constant->type) &&
                std::holds_alternative<std::vector<float>>(constant->value)) {
                const auto& values = std::get<std::vector<float>>(constant->value);
                if (values.size() == static_cast<size_t>(constant->type.componentCount())) {
                    MatrixValue folded;
                    folded.rows = constant->type.matrixRows;
                    folded.cols = constant->type.matrixCols;
                    for (int row = 0; row < folded.rows; ++row) {
                        VSrc src;
                        src.kind = VSrcKind::Literal;
                        src.literalLanes = static_cast<uint8_t>(folded.cols);
                        for (int col = 0; col < folded.cols; ++col)
                            src.literal[col] = values[row * folded.cols + col];
                        folded.rowSrcs.push_back(src);
                    }
                    matrixValues_[inst.operands[1]] = folded;
                }
            }
        }
        if (!matrixRows(inst.operands[1], mat)) {
            program_.diagnostics.push_back(
                "nv40-general: vecmatmul matrix source is not a matrix value; refusing");
            program_.loweringFailed = true;
            return;
        }
        const int vecWidth = valueWidthOf(inst.operands[0]);
        const int resultWidth = inst.resultType.componentCount();
        if (vecWidth != mat.rows ||
            resultWidth != mat.cols ||
            mat.rowSrcs.size() != static_cast<size_t>(mat.rows)) {
            program_.diagnostics.push_back(
                "nv40-general: vecmatmul dimensions do not line up; refusing");
            program_.loweringFailed = true;
            return;
        }

        const int result = define(inst.result);
        const VSrc vec = resolve(inst.operands[0]);
        lowerRowVecMatProduct(inst.result, vec, vecWidth, mat, resultWidth,
                              result, profile_ == GeneralProfile::Fragment);
    }

    void lowerTranspose(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue ||
            !matrixDimsSupported(inst.resultType)) {
            program_.diagnostics.push_back(
                "nv40-general: transpose shape is unsupported; refusing");
            program_.loweringFailed = true;
            return;
        }
        MatrixValue inMat;
        if (!matrixRows(inst.operands[0], inMat)) {
            program_.diagnostics.push_back(
                "nv40-general: transpose operand is not a matrix value; refusing");
            program_.loweringFailed = true;
            return;
        }
        if (inMat.cols != inst.resultType.matrixRows ||
            inMat.rows != inst.resultType.matrixCols ||
            inMat.rowSrcs.size() != static_cast<size_t>(inMat.rows)) {
            program_.diagnostics.push_back(
                "nv40-general: transpose dimensions do not match result; refusing");
            program_.loweringFailed = true;
            return;
        }

        MatrixValue res;
        res.rows = inMat.cols;
        res.cols = inMat.rows;
        for (int r = 0; r < res.rows; ++r) {
            const int rowReg = newVReg();
            for (int c = 0; c < res.cols; ++c) {
                VInstr mov;
                mov.op = VOp::Mov;
                mov.dst.index = rowReg;
                mov.dst.writemask = 1 << c;
                mov.srcs[0] = inMat.rowSrcs[static_cast<size_t>(c)];
                uint8_t swz = inMat.rowSrcs[static_cast<size_t>(c)].swizzle[r];
                mov.srcs[0].swizzle = {swz, swz, swz, swz};
                program_.instrs.push_back(mov);
            }
            res.rowSrcs.push_back(tempSrc(rowReg));
        }
        matrixValues_[inst.result] = res;
    }

    void lowerLength(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;

        const int width = valueWidthOf(inst.operands[0]);
        // Vertex: the squared length the way the vertex normalize reduces it
        // (DP3/DP4, or MUL+ADD for two lanes: the vertex unit has no DP2),
        // then sqrt as RCP(RSQ), as the vertex sqrt is lowered.  It was
        // left undefined, and the program refused on the missing operand.
        if (profile_ != GeneralProfile::Fragment && width > 1) {
            VSrc src = resolve(inst.operands[0]);
            const int lenSq = newVReg();
            if (width == 2) {
                emitVertexDot2(src, src, lenSq);
            } else {
                if (width != 4) composeDp3Swizzle(src);
                VInstr dp;
                dp.op = width == 4 ? VOp::Dp4 : VOp::Dp3;
                dp.dst.index = lenSq;
                dp.dst.writemask = 0x1;
                dp.srcs[0] = src;
                dp.srcs[1] = src;
                program_.instrs.push_back(dp);
            }
            const int rsqTemp = newVReg();
            VInstr rsq;
            rsq.op = VOp::Rsq;
            rsq.dst.index = rsqTemp;
            rsq.dst.writemask = 0x1;
            rsq.srcs[0] = tempSrc(lenSq);
            rsq.srcs[0].swizzle = {0, 0, 0, 0};
            program_.instrs.push_back(rsq);
            const int root = newVReg();
            VInstr rcp;
            rcp.op = VOp::Rcp;
            rcp.dst.index = root;
            rcp.dst.writemask = 0x1;
            rcp.srcs[0] = tempSrc(rsqTemp);
            rcp.srcs[0].swizzle = {0, 0, 0, 0};
            program_.instrs.push_back(rcp);
            VInstr broadcast;
            broadcast.op = VOp::Mov;
            broadcast.dst.index = define(inst.result);
            broadcast.dst.writemask = componentMask(inst.resultType);
            broadcast.srcs[0] = tempSrc(root);
            broadcast.srcs[0].swizzle = {0, 0, 0, 0};
            program_.instrs.push_back(broadcast);
            return;
        }
        if (width == 1) {
            VInstr absValue;
            absValue.op = VOp::Mov;
            absValue.dst.index = define(inst.result);
            absValue.dst.writemask = componentMask(inst.resultType);
            absValue.srcs[0] = resolve(inst.operands[0]);
            absValue.srcs[0].abs = true;
            program_.instrs.push_back(absValue);
            return;
        }

        const int reduceWidth = dotReductionWidth(width);
        const int reduceMask = componentMaskForWidth(reduceWidth);
        const int lenSq = newVReg();
        VInstr load;
        load.op = VOp::Mov;
        load.dst.index = lenSq;
        load.dst.writemask = reduceMask;
        load.srcs[0] = resolve(inst.operands[0]);
        program_.instrs.push_back(load);

        VInstr dp;
        dp.op = dotReductionOp(reduceWidth);
        dp.dst.index = lenSq;
        dp.dst.writemask = 0x1;
        dp.srcs[0] = tempSrc(lenSq);
        dp.srcs[1] = tempSrc(lenSq);
        program_.instrs.push_back(dp);

        VInstr sqrt;
        sqrt.op = VOp::DivSqrt;
        sqrt.dst.index = lenSq;
        sqrt.dst.writemask = 0x1;
        sqrt.srcs[0] = tempSrc(lenSq);
        sqrt.srcs[0].abs = true;
        sqrt.srcs[1] = tempSrc(lenSq);
        program_.instrs.push_back(sqrt);

        const int result = define(inst.result);
        VInstr broadcast;
        broadcast.op = VOp::Mov;
        broadcast.dst.index = result;
        broadcast.dst.writemask = componentMask(inst.resultType);
        broadcast.srcs[0] = tempSrc(lenSq);
        broadcast.srcs[0].swizzle = {0, 0, 0, 0};
        program_.instrs.push_back(broadcast);
    }

    void lowerNormalize(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        if (profile_ != GeneralProfile::Fragment) {
            lowerVertexNormalize(inst);
            return;
        }

        const int result = define(inst.result);
        VSrc src = resolve(inst.operands[0]);
        if (valueWidthOf(inst.operands[0]) == 1 || inst.resultType.componentCount() == 1) {
            // Scalar normalize(x) = sign(x) = (x > 0) - (x < 0): +1, -1, or 0.
            const int gt = newVReg();
            VInstr cmpGt;
            cmpGt.op = VOp::Sgt;
            cmpGt.dst.index = gt;
            cmpGt.dst.writemask = 0x1;
            cmpGt.srcs[0] = src;
            cmpGt.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(cmpGt);

            const int lt = newVReg();
            VInstr cmpLt;
            cmpLt.op = VOp::Slt;
            cmpLt.dst.index = lt;
            cmpLt.dst.writemask = 0x1;
            cmpLt.srcs[0] = src;
            cmpLt.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(cmpLt);

            VInstr diff;
            diff.op = VOp::Add;
            diff.dst.index = result;
            diff.dst.writemask = 0x1;
            diff.srcs[0] = tempSrc(gt);
            diff.srcs[1] = tempSrc(lt);
            diff.srcs[1].neg = true;
            program_.instrs.push_back(diff);
            return;
        }
        const int width = dotReductionWidth(valueWidthOf(inst.operands[0]));
        const int mask = componentMaskForWidth(width);
        // A half-precision three-component normalize is one instruction
        // (the established compiler: NRMH R0.xyz, v for a half input, temp,
        // uniform, negated or swizzled operand; a float operand keeps the
        // dot product and divide, as do two and four components).
        // The front end types normalize's result as float whatever its
        // operand, and a half value promoted to a float local keeps its
        // value id, so the argument expression's declared type, recorded
        // by the IR builder, decides.
        if (width == 3 && (inst.resultType.elementType == IRType::Float16 || inst.halfArgument)) {
            VInstr nrm;
            nrm.op = VOp::Nrm;
            nrm.dst.index = result;
            nrm.dst.writemask = mask;
            nrm.srcs[0] = src;
            nrm.fpPrecisionOverride = FLOAT16;
            nrm.disablePc = true;
            program_.instrs.push_back(nrm);
            return;
        }
        // The squared length is a value of its own: the result then starts
        // at the divide, where it can take the register of an operand that
        // dies there (DIVSQR R1.xyz, R1, R0.w in the established compiler).
        const int dotReg = newVReg();
        const int dotLaneMask = 0x1;
        const uint8_t dotLane = 0;

        VInstr dp;
        dp.op = dotReductionOp(width);
        dp.dst.index = dotReg;
        dp.dst.writemask = dotLaneMask;
        dp.srcs[0] = src;
        dp.srcs[1] = src;
        dp.disablePc = true;
        program_.instrs.push_back(dp);

        // The divide reads the operand where it is (measured on the
        // established compiler: DP3 R0.w, v, v; DIVSQR R0.xyz, v, R0.w for
        // a temp, an input and a uniform operand): no copy into the result.
        VInstr norm;
        norm.op = VOp::DivSqrt;
        norm.dst.index = result;
        norm.dst.writemask = mask;
        norm.srcs[0] = src;
        norm.srcs[1] = tempSrc(dotReg);
        norm.srcs[1].swizzle = {dotLane, dotLane, dotLane, dotLane};
        program_.instrs.push_back(norm);
    }

    // VP has no DP2. Both operands remain live; the caller supplies a distinct
    // temporary. Collapse the product to x only when BOTH selected pairs repeat.
    // With a register of its own for the products the result has one writer,
    // so the sum can go straight to an output.
    void emitVertexDot2(const VSrc& lhs, const VSrc& rhs, int result, int products = -1)
    {
        if (products < 0) products = result;
        const bool sameLane = lhs.swizzle[0] == lhs.swizzle[1] &&
                              rhs.swizzle[0] == rhs.swizzle[1];
        VInstr product;
        product.op = VOp::Mul;
        product.dst.index = products;
        product.dst.writemask = sameLane ? 0x1 : 0x3;
        product.srcs[0] = lhs;
        product.srcs[1] = rhs;
        program_.instrs.push_back(product);

        VInstr sum;
        sum.op = VOp::Add;
        sum.dst.index = result;
        sum.dst.writemask = 0x1;
        sum.srcs[0] = tempSrc(products);
        sum.srcs[0].swizzle = {0, 0, 0, 0};
        sum.srcs[1] = tempSrc(products);
        const uint8_t secondLane = sameLane ? 0 : 1;
        sum.srcs[1].swizzle = {secondLane, secondLane, secondLane, secondLane};
        program_.instrs.push_back(sum);
    }

    void lowerVertexNormalize(const IRInstruction& inst)
    {
        VInstr delayedPositionMov;
        bool hasDelayedPositionMov = false;
        if (!program_.instrs.empty()) {
            const VInstr& prev = program_.instrs.back();
            if (prev.op == VOp::Mov && prev.dst.output &&
                prev.dst.index == NV40_VP_INST_DEST_POS) {
                delayedPositionMov = prev;
                hasDelayedPositionMov = true;
                program_.instrs.pop_back();
            }
        }

        const int result = define(inst.result);
        VSrc src = resolve(inst.operands[0]);
        const int width = valueWidthOf(inst.operands[0]);
        if (width == 1 || inst.resultType.componentCount() == 1) {
            const int gt = newVReg();
            VInstr cmpGt;
            cmpGt.op = VOp::Sgt;
            cmpGt.dst.index = gt;
            cmpGt.dst.writemask = 0x1;
            cmpGt.srcs[0] = src;
            cmpGt.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(cmpGt);

            const int lt = newVReg();
            VInstr cmpLt;
            cmpLt.op = VOp::Slt;
            cmpLt.dst.index = lt;
            cmpLt.dst.writemask = 0x1;
            cmpLt.srcs[0] = src;
            cmpLt.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(cmpLt);

            VInstr diff;
            diff.op = VOp::Add;
            diff.dst.index = result;
            diff.dst.writemask = 0x1;
            diff.srcs[0] = tempSrc(gt);
            diff.srcs[1] = tempSrc(lt);
            diff.srcs[1].neg = true;
            program_.instrs.push_back(diff);
            if (hasDelayedPositionMov)
                program_.instrs.push_back(delayedPositionMov);
            return;
        }
        if (width == 2) {
            // VP has no DP2. Match the established compiler's two-lane square/reduce,
            // preserving the operand's selected lanes and source modifiers.
            // The result vreg is distinct from the operand, which is still
            // live through the final multiply (including in-place source IR).
            emitVertexDot2(src, src, result);
        } else {
            const bool fourLanes = width == 4;
            // float4 length includes w, and its final multiply must retain w.
            if (!fourLanes)
                composeDp3Swizzle(src);

            VInstr dp;
            dp.op = fourLanes ? VOp::Dp4 : VOp::Dp3;
            dp.dst.index = result;
            dp.dst.writemask = 0x1;
            dp.srcs[0] = src;
            dp.srcs[1] = src;
            program_.instrs.push_back(dp);
        }

        VInstr rsq;
        rsq.op = VOp::Rsq;
        rsq.dst.index = result;
        rsq.dst.writemask = 0x1;
        rsq.srcs[0] = tempSrc(result);
        rsq.srcs[0].swizzle = {0, 0, 0, 0};
        program_.instrs.push_back(rsq);

        if (hasDelayedPositionMov)
            program_.instrs.push_back(delayedPositionMov);

        VInstr mul;
        mul.op = VOp::Mul;
        mul.dst.index = result;
        mul.dst.writemask = componentMask(inst.resultType);
        mul.srcs[0] = tempSrc(result);
        mul.srcs[0].swizzle = {0, 0, 0, 0};
        mul.srcs[1] = src;
        program_.instrs.push_back(mul);
    }

    void lowerPow(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        VInstr delayedPositionMov;
        bool hasDelayedPositionMov = false;
        if (profile_ == GeneralProfile::Vertex && !program_.instrs.empty()) {
            const VInstr& prev = program_.instrs.back();
            if (prev.op == VOp::Mov && prev.dst.output &&
                prev.dst.index == NV40_VP_INST_DEST_POS) {
                delayedPositionMov = prev;
                hasDelayedPositionMov = true;
                program_.instrs.pop_back();
            }
        }

        // pow(x, 1) is x and pow(x, 0) is 1 on the established compiler (constant-exponent-pow):
        // no instruction at all, so the value is an ALIAS of its source and
        // the consumer reads x (or the literal) directly - a MOV through a
        // temporary would be a byte the established compiler does not emit.
        float aliasExponent = 0.0f;
        if (literalFloatOf(inst.operands[1], aliasExponent) &&
            (aliasExponent == 0.0f || aliasExponent == 1.0f)) {
            program_.valueToSource[inst.result] =
                aliasExponent == 0.0f ? floatLit(1.0f) : resolve(inst.operands[0]);
            if (hasDelayedPositionMov)
                program_.instrs.push_back(delayedPositionMov);
            return;
        }

        const int temp = define(inst.result);
        VSrc base = resolve(inst.operands[0]);
        // resolve() already broadcasts a SCALAR base's own lane, and a VECTOR
        // base keeps its lanes: every path below reads each lane explicitly.
        // Vertex programs used to force .xxxx on a vector base, so
        // pow(u, 2.5) wrote pow(u.x, 2.5) into every lane (vp-pow-vector-lanes).
        const auto baseRegIt = program_.valueToVReg.find(inst.operands[0]);
        if (baseRegIt != program_.valueToVReg.end() &&
            useCount_[inst.operands[0]] == 1 &&
            !program_.instrs.empty()) {
            VInstr& producer = program_.instrs.back();
            if (!producer.dst.output &&
                producer.op == VOp::Mov &&
                // Only an unconditional, unmodified copy can disappear.
                // In particular, pow(saturate(x), e) must clamp BEFORE
                // LG2; bypassing MOV_sat silently changes the base.
                !producer.sat && !producer.ccUpdate &&
                producer.predicate == 0 && producer.fpScale == 0 &&
                producer.fpPrecisionOverride < 0 && !producer.dst.fp16 &&
                producer.dst.index == baseRegIt->second &&
                producer.dst.writemask == 0x1) {
                base = producer.srcs[0];
                program_.instrs.pop_back();
            }
        }
        // A CONSTANT exponent follows the established compiler's table, measured on
        // the established compiler (constant-exponent-pow, 2026-09-15, hair-shader probe; FP and
        // VP): 0 and 1 are aliases (above); 2 -> MUL x, x (vectors
        // too); 3 -> MUL, MUL; -1 -> RCP; -0.5 -> RSQ; 0.5 -> DIVSQR |x|, x in
        // FP and RSQ + RCP in VP; in FP 4 / 8 / 0.25 / 0.125 and -2 / -4 / -8
        // / -0.25 fold the multiply into LG2's output scale (M2 M4 M8 D4 D8)
        // with EX2 reading the negated log for a negative exponent; every
        // other exponent (5, 6, 16, 32, 1.5, 0.75, -3, a variable) is the
        // LG2 / MUL / EX2 chain below.  The first six rows carry VALUE, not
        // shape: LG2 of a NEGATIVE base is NaN, so pow(dot(t, h), 2) painted
        // NaN where the established compiler's MUL paints a number (Boy_HairFp, 1369
        // pixels).  Vertex vectors follow the same table, per lane where the
        // unit is scalar (the established compiler, 2026-09-25: VP float4 pow 2 -> 1 MUL,
        // 3 -> 2 MUL, -1 -> 4 RCP, 0.5 -> 4 RSQ + 4 RCP, -0.5 -> 4 RSQ).
        float exponent = 0.0f;
        if (literalFloatOf(inst.operands[1], exponent)) {
            const int mask = componentMask(inst.resultType);
            const bool fragment = profile_ == GeneralProfile::Fragment;
            auto finish = [&]() {
                if (hasDelayedPositionMov)
                    program_.instrs.push_back(delayedPositionMov);
            };
            auto emitVec = [&](VOp op, int dst, const VSrc& a, const VSrc* b) {
                VInstr vi;
                vi.op = op;
                vi.dst.index = dst;
                vi.dst.writemask = mask;
                vi.srcs[0] = a;
                if (b) vi.srcs[1] = *b;
                program_.instrs.push_back(vi);
            };
            if (exponent == 2.0f) {
                emitVec(VOp::Mul, temp, base, &base);
                finish();
                return;
            }
            if (exponent == 3.0f) {
                const int square = newVReg();
                emitVec(VOp::Mul, square, base, &base);
                VSrc squareSrc = tempSrc(square);
                if (laneCount(mask) == 1) {
                    // The established compiler reads the square as a scalar (.x), the
                    // same source view its x*(x*x) spelling produces.
                    uint8_t lane = 0;
                    while (lane < 4 && !(mask & (1 << lane))) ++lane;
                    squareSrc.swizzle = {lane, lane, lane, lane};
                }
                emitVec(VOp::Mul, temp, base, &squareSrc);
                finish();
                return;
            }
            if (exponent == -1.0f) {
                emitScalarUnitPerLane(VOp::Rcp, temp, mask, base, false);
                finish();
                return;
            }
            if (exponent == -0.5f) {
                emitScalarUnitPerLane(VOp::Rsq, temp, mask, base, false);
                finish();
                return;
            }
            if (exponent == 0.5f) {
                if (fragment) {
                    VInstr root;
                    root.op = VOp::DivSqrt;
                    root.dst.index = temp;
                    root.dst.writemask = mask;
                    root.srcs[0] = root.srcs[1] = base;
                    root.srcs[0].abs = true;
                    root.srcs[0].neg = false;
                    emitScalarUnitPerLane(root);
                } else {
                    const int rsq = newVReg();
                    emitScalarUnitPerLane(VOp::Rsq, rsq, mask, base, false);
                    const VSrc rsqSrc = tempSrc(rsq);
                    emitScalarUnitPerLane(VOp::Rcp, temp, mask, rsqSrc, false);
                }
                finish();
                return;
            }
            if (fragment && laneCount(mask) == 1) {
                const float magnitude = std::fabs(exponent);
                int scale = -1;
                if (magnitude == 2.0f) scale = NVFX_FP_OP_DST_SCALE_2X;
                else if (magnitude == 4.0f) scale = NVFX_FP_OP_DST_SCALE_4X;
                else if (magnitude == 8.0f) scale = NVFX_FP_OP_DST_SCALE_8X;
                else if (magnitude == 0.25f) scale = NVFX_FP_OP_DST_SCALE_INV_4X;
                else if (magnitude == 0.125f) scale = NVFX_FP_OP_DST_SCALE_INV_8X;
                if (scale >= 0) {
                    VInstr scaledLg2;
                    scaledLg2.op = VOp::Lg2;
                    scaledLg2.dst.index = temp;
                    scaledLg2.dst.writemask = mask;
                    scaledLg2.srcs[0] = base;
                    scaledLg2.fpScale = scale;
                    program_.instrs.push_back(scaledLg2);
                    VInstr ex2;
                    ex2.op = VOp::Ex2;
                    ex2.dst.index = temp;
                    ex2.dst.writemask = mask;
                    ex2.srcs[0] = tempSrc(temp);
                    ex2.srcs[0].neg = exponent < 0.0f;
                    program_.instrs.push_back(ex2);
                    finish();
                    return;
                }
            }
        }

        // A VECTOR pow is one chain PER LANE (scalar-unit-lane-selection): both LG2 and
        // EX2 are scalar-unit instructions that read a single source
        // component, so the full-mask form computed pow(base.x, e) and
        // stored it in every lane.  The established compiler emits the same per-lane
        // shape - LG2, a scalar MUL into a scratch, then EX2 writing that
        // one lane.  A scalar pow keeps its previous three-instruction
        // form exactly, so nothing that raises a float moves a byte.
        // Vertex programs too: the established compiler emits LG2 / MUL / EX2 per lane
        // for a VP float4 pow(u, 2.5) (the established compiler, 2026-09-25).
        const int powMask = componentMask(inst.resultType);
        if (laneCount(powMask) > 1) {
            VSrc exponent = resolve(inst.operands[1]);
            // A scalar exponent keeps the lane resolve() broadcast (a uniform
            // scalar such as colorShine.w is NOT lane x); only a literal's
            // value sits in lane x by construction.
            const bool exponentIsScalar =
                exponent.kind == VSrcKind::Literal ||
                valueWidthOf(inst.operands[1]) == 1;
            const int scratch = newVReg();
            for (int lane = 0; lane < 4; ++lane) {
                if (!(powMask & (1 << lane)))
                    continue;
                const uint8_t baseComp = base.swizzle[lane];

                VInstr laneLg2;
                laneLg2.op = VOp::Lg2;
                laneLg2.dst.index = scratch;
                laneLg2.dst.writemask = 0x1;
                laneLg2.srcs[0] = base;
                laneLg2.srcs[0].swizzle = {baseComp, baseComp,
                                           baseComp, baseComp};
                program_.instrs.push_back(laneLg2);

                VInstr laneMul;
                laneMul.op = VOp::Mul;
                laneMul.dst.index = scratch;
                laneMul.dst.writemask = 0x1;
                laneMul.srcs[0] = tempSrc(scratch);
                laneMul.srcs[0].swizzle = {0, 0, 0, 0};
                laneMul.srcs[1] = exponent;
                if (exponentIsScalar) {
                    if (exponent.kind == VSrcKind::Literal)
                        laneMul.srcs[1].swizzle = {0, 0, 0, 0};
                } else {
                    const uint8_t e = exponent.swizzle[lane];
                    laneMul.srcs[1].swizzle = {e, e, e, e};
                }
                program_.instrs.push_back(laneMul);

                VInstr laneEx2;
                laneEx2.op = VOp::Ex2;
                laneEx2.dst.index = temp;
                laneEx2.dst.writemask = 1 << lane;
                laneEx2.srcs[0] = tempSrc(scratch);
                laneEx2.srcs[0].swizzle = {0, 0, 0, 0};
                laneEx2.preservePartialOutputMask = true;
                program_.instrs.push_back(laneEx2);
            }
            if (hasDelayedPositionMov)
                program_.instrs.push_back(delayedPositionMov);
            return;
        }

        VInstr lg2;
        lg2.op = VOp::Lg2;
        lg2.dst.index = temp;
        lg2.dst.writemask = componentMask(inst.resultType);
        lg2.srcs[0] = base;
        program_.instrs.push_back(lg2);

        if (hasDelayedPositionMov)
            program_.instrs.push_back(delayedPositionMov);

        VInstr mul;
        mul.op = VOp::Mul;
        mul.dst.index = temp;
        mul.dst.writemask = componentMask(inst.resultType);
        mul.srcs[0] = tempSrc(temp);
        if (profile_ == GeneralProfile::Vertex)
            mul.srcs[0].swizzle = {0, 0, 0, 0};
        mul.srcs[1] = resolve(inst.operands[1]);
        // resolve() already broadcasts a scalar exponent's OWN lane.  Forcing
        // .x here read colorShine.x where the source said colorShine.w
        // (gcm multiple_context fpshader, 621 pixels off on the rig -
        // scalar-uniform-lane); a literal has its value in lane x already.
        if (mul.srcs[1].kind == VSrcKind::Literal)
            mul.srcs[1].swizzle = {0, 0, 0, 0};
        program_.instrs.push_back(mul);

        VInstr ex2;
        ex2.op = VOp::Ex2;
        ex2.dst.index = temp;
        ex2.dst.writemask = componentMask(inst.resultType);
        ex2.srcs[0] = tempSrc(temp);
        if (profile_ == GeneralProfile::Vertex)
            ex2.srcs[0].swizzle = {0, 0, 0, 0};
        program_.instrs.push_back(ex2);
    }

    // exp / exp2 / log / log2 / log10 (integer-float-conversion, unsafe-select-predication).
    //
    // NV40 has EX2 and LG2 and nothing else in this family, so the
    // natural-base pair is one of those plus a constant multiply.  WHICH
    // SIDE the multiply goes on and WHAT the constant is are read from the
    // established compiler's own listings rather than derived - a constant this file
    // chose for itself would round differently in the last bit and be a
    // shape we could never be byte-identical on:
    //
    //   exp(x)    MULR by 0x3fb8aa3a (log2 e), then EX2R
    //   exp2(x)   EX2R alone
    //   log(x)    LG2R, then MULR by 0x3f317218 (ln 2)
    //   log2(x)   LG2R alone
    //   log10(x)  LG2R, then MULR by 0x3e9a209b (1 / log2(10))
    //
    // The established compiler puts a FENCBR between log's LG2 and the multiply that
    // READS the register the LG2 has just written.  Fragment only: FENCBR
    // is an FP encoding, and the VP path reaches EX2/LG2 through the scalar
    // slot, which is why the sources are scalarised there - the same
    // handling lowerPow already relies on for this pair of opcodes.
    void lowerExpLog(const IRInstruction& inst, bool base2, bool isLog,
                     bool base10 = false)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;

        // WRITTEN BY THEIR BITS, NOT BY THEIR VALUES.  log2(e) correctly
        // rounded to float32 is 0x3fb8aa3b; the established compiler emits 0x3fb8aa3a,
        // the value one ULP BELOW.  Spelling the constant
        // `1.4426950408889634f` therefore compiles to the right number and
        // the wrong bytes - measured, on the first build of this lowering.
        // ln(2) and 1/log2(10) are written the same way so the next
        // reader is not left guessing which constants were checked.
        constexpr float kLog2E = 1.4426949024200439453125f;   // 0x3fb8aa3a
        constexpr float kLn2   = 0.693147182464599609375f;    // 0x3f317218
        const float kInvLog2Of10 = floatFromBits(0x3e9a209bu);

        const int temp = define(inst.result);
        const uint8_t mask = componentMask(inst.resultType);
        const bool vertex = profile_ == GeneralProfile::Vertex;
        const VSrc arg = resolve(inst.operands[0]);

        // ONE INSTRUCTION PER LANE.  EX2 and LG2 are SCALAR-UNIT
        // instructions: they read a single source COMPONENT and write that
        // one result into every enabled destination lane.  So a vector
        // `exp2(v)` emitted as one EX2 with a four-lane writemask computes
        // exp2(v.x) and stores it in x, y, z AND w - three lanes silently
        // wrong.  The established compiler says so in its own bytes: for a float4 it
        // emits four EX2Rs, each naming its own component (EX2R R0.y, R0.y
        // and so on).  This is the same family as distinct-varying-sources's one-input
        // rule - an encoding that reads less than the writemask suggests.
        //
        // exp's multiply is per lane too, because it feeds the scalar
        // unit's single source: the established compiler scales into a scratch .x and
        // reads that.  log's multiply is an ordinary vector ALU op and
        // stays ONE instruction covering every lane, after the fence.
        // ONE PER-LANE PATH.  exp2, log2 and log's LG2 are exactly what
        // emitScalarUnitPerLane emits, so they use it rather than carrying a
        // second copy of the rule - which is how the swizzle composition came
        // to be right in one place and wrong in the other.
        if (isLog || base2) {
            emitScalarUnitPerLane(isLog ? VOp::Lg2 : VOp::Ex2, temp, mask,
                                  arg, false);
        } else {
            // exp is the one shape the helper cannot express: the scale
            // feeds the scalar unit's single source, so the established compiler puts
            // it in a scratch .x per lane and reads that back.  The source
            // component is still composed through the operand's OWN
            // swizzle - `arg.swizzle[lane]`, never the raw lane, or
            // `exp(v.wzyx)` would scale v.x where v.w belongs.
            const bool partial = laneCount(mask) > 1;
            for (int lane = 0; lane < 4; ++lane) {
                if (!(mask & (1 << lane)))
                    continue;
                const uint8_t comp = arg.swizzle[lane];
                const int scaled = newVReg();

                VInstr mul;
                mul.op = VOp::Mul;
                mul.dst.index = scaled;
                mul.dst.writemask = 0x1;
                mul.srcs[0] = arg;
                mul.srcs[0].swizzle = {comp, comp, comp, comp};
                mul.srcs[1] = floatLit(kLog2E);
                program_.instrs.push_back(mul);

                VInstr ex2;
                ex2.op = VOp::Ex2;
                ex2.dst.index = temp;
                ex2.dst.writemask = static_cast<uint8_t>(1 << lane);
                ex2.srcs[0] = tempSrc(scaled);
                ex2.srcs[0].swizzle = {0, 0, 0, 0};
                ex2.preservePartialOutputMask = partial;
                program_.instrs.push_back(ex2);
            }
        }

        if (isLog && !base2) {
            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = temp;
            mul.dst.writemask = mask;
            mul.srcs[0] = tempSrc(temp);
            // LG2 wrote one lane each: a vector reads them all.
            if (vertex && laneCount(mask) == 1)
                mul.srcs[0].swizzle = {0, 0, 0, 0};
            mul.srcs[1] = floatLit(base10 ? kInvLog2Of10 : kLn2);
            mul.stubFenceBrBefore = !vertex;
            program_.instrs.push_back(mul);
        }
    }

    // tan(x) = sin(x) / cos(x) (integer-float-conversion).  That is what the established compiler
    // computes - MOVR, MOVR, SINR, COSR, DIVR - and the shape is worth
    // stating because a polynomial approximation would have been the other
    // reasonable guess and it is not what the established compiler does.
    //
    // SIN and COS are scalar-unit ops, so they go per lane through the
    // shared helper.  Scalar tan then uses DIVR; vector tan stays on the
    // established compiler's vector-divide shape, per-lane RCP plus vector MUL.
    void lowerTan(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        const int mask = componentMask(inst.resultType);
        const VSrc arg = resolve(inst.operands[0]);

        const int sinReg = newVReg();
        const int cosReg = newVReg();
        emitScalarUnitPerLane(VOp::Sin, sinReg, mask, arg, false);
        emitScalarUnitPerLane(VOp::Cos, cosReg, mask, arg, false);

        if (profile_ == GeneralProfile::Vertex || laneCount(mask) > 1) {
            const int rcpReg = newVReg();
            emitScalarUnitPerLane(VOp::Rcp, rcpReg, mask,
                                  tempSrc(cosReg), false);

            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = define(inst.result);
            mul.dst.writemask = mask;
            mul.srcs[0] = tempSrc(sinReg);
            mul.srcs[1] = tempSrc(rcpReg);
            program_.instrs.push_back(mul);
            return;
        }

        VInstr div;
        div.op = VOp::DivR;
        div.dst.index = define(inst.result);
        div.dst.writemask = mask;
        div.srcs[0] = tempSrc(sinReg);
        div.srcs[1] = tempSrc(cosReg);
        program_.instrs.push_back(div);
    }

    int emitAtanMinimaxPolynomial(int t, int mask)
    {
        static constexpr uint32_t kCoeffBits[] = {
            0xbc5cdd30u, // -0.01348046958
            0x3d6b6d55u, //  0.05747731403
            0xbdf84c31u, // -0.1212390736
            0x3e4854c9u, //  0.1956359297
            0xbeaa7e45u, // -0.3329946101, fitted, not exactly -1/3
            0x3f7fffb7u, //  0.9999956489, fitted, not 1.0
        };

        const int u = newVReg();
        VInstr square;
        square.op = VOp::Mul;
        square.dst.index = u;
        square.dst.writemask = mask;
        square.srcs[0] = tempSrc(t);
        square.srcs[1] = tempSrc(t);
        program_.instrs.push_back(square);

        const int poly = newVReg();
        VInstr seed;
        seed.op = VOp::Mad;
        seed.dst.index = poly;
        seed.dst.writemask = mask;
        seed.srcs[0] = floatLit(floatFromBits(kCoeffBits[0]));
        seed.srcs[1] = tempSrc(u);
        seed.srcs[2] = floatLit(floatFromBits(kCoeffBits[1]));
        program_.instrs.push_back(seed);
        for (size_t i = 2; i < std::size(kCoeffBits); ++i) {
            VInstr mad;
            mad.op = VOp::Mad;
            mad.dst.index = poly;
            mad.dst.writemask = mask;
            mad.srcs[0] = tempSrc(poly);
            mad.srcs[1] = tempSrc(u);
            mad.srcs[2] = floatLit(floatFromBits(kCoeffBits[i]));
            program_.instrs.push_back(mad);
        }

        const int angle = newVReg();
        VInstr base;
        base.op = VOp::Mul;
        base.dst.index = angle;
        base.dst.writemask = mask;
        base.srcs[0] = tempSrc(poly);
        base.srcs[1] = tempSrc(t);
        program_.instrs.push_back(base);
        return angle;
    }

    // Degree-11 odd Chebyshev-node minimax polynomial for atan(t) on [0, 1],
    // derived by interpolating atan(t) at the 6 positive roots of T_12(t)
    // (max float32 error ~2.85e-6 on [0, 1]).  Written with at most one
    // literal operand per VP instruction to avoid two-constant VP conflicts.
    int emitVpAtanPolynomial(int t, int mask)
    {
        static constexpr float kCoeffs[] = {
            -0.0131303821f, // t^11
             0.0565899852f, // t^9
            -0.1204485852f, // t^7
             0.1953465900f, // t^5
            -0.3329571103f, // t^3
             0.9999948346f, // t^1
        };

        const int u = newVReg();
        VInstr sq;
        sq.op = VOp::Mul;
        sq.dst.index = u;
        sq.dst.writemask = mask;
        sq.srcs[0] = tempSrc(t);
        sq.srcs[1] = tempSrc(t);
        program_.instrs.push_back(sq);

        const int poly = newVReg();
        VInstr first;
        first.op = VOp::Mul;
        first.dst.index = poly;
        first.dst.writemask = mask;
        first.srcs[0] = tempSrc(u);
        first.srcs[1] = floatLit(kCoeffs[0]);
        program_.instrs.push_back(first);

        VInstr second;
        second.op = VOp::Add;
        second.dst.index = poly;
        second.dst.writemask = mask;
        second.srcs[0] = tempSrc(poly);
        second.srcs[1] = floatLit(kCoeffs[1]);
        program_.instrs.push_back(second);

        for (size_t i = 2; i < std::size(kCoeffs); ++i) {
            VInstr mad;
            mad.op = VOp::Mad;
            mad.dst.index = poly;
            mad.dst.writemask = mask;
            mad.srcs[0] = tempSrc(poly);
            mad.srcs[1] = tempSrc(u);
            mad.srcs[2] = floatLit(kCoeffs[i]);
            program_.instrs.push_back(mad);
        }

        const int angle = newVReg();
        VInstr scale;
        scale.op = VOp::Mul;
        scale.dst.index = angle;
        scale.dst.writemask = mask;
        scale.srcs[0] = tempSrc(poly);
        scale.srcs[1] = tempSrc(t);
        program_.instrs.push_back(scale);
        return angle;
    }

    // atan(x), read from the established compiler before implementation, shares atan2's
    // fitted minimax polynomial exactly.  The scalar form uses DIVR, while
    // vectors follow the established compiler's vector-divide rule: per-lane RCP plus a
    // vector MUL.  The constants are not Taylor coefficients - notably the
    // leading term is 0x3f7fffb7, fitted and not 1.0.
    void lowerAtan(const IRInstruction& inst)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;
        if (profile_ == GeneralProfile::Vertex) {
            static constexpr float kPiOver2 = 1.5707963268f;
            const int mask = componentMask(inst.resultType);
            const bool vector = laneCount(mask) > 1;
            const VSrc arg = resolve(inst.operands[0]);

            const int argReg = newVReg();
            VInstr load;
            load.op = VOp::Mov;
            load.dst.index = argReg;
            load.dst.writemask = mask;
            load.srcs[0] = arg;
            program_.instrs.push_back(load);

            VSrc absArg = tempSrc(argReg);
            absArg.abs = true;

            const int minReg = newVReg();
            VInstr minv;
            minv.op = VOp::Min;
            minv.dst.index = minReg;
            minv.dst.writemask = mask;
            minv.srcs[0] = absArg;
            minv.srcs[1] = floatLit(1.0f);
            program_.instrs.push_back(minv);

            const int maxReg = newVReg();
            VInstr maxv;
            maxv.op = VOp::Max;
            maxv.dst.index = maxReg;
            maxv.dst.writemask = mask;
            maxv.srcs[0] = absArg;
            maxv.srcs[1] = floatLit(1.0f);
            program_.instrs.push_back(maxv);

            const int invMax = newVReg();
            emitScalarUnitPerLane(VOp::Rcp, invMax, mask, tempSrc(maxReg), false);

            const int t = newVReg();
            VInstr ratio;
            ratio.op = VOp::Mul;
            ratio.dst.index = t;
            ratio.dst.writemask = mask;
            ratio.srcs[0] = tempSrc(minReg);
            ratio.srcs[1] = tempSrc(invMax);
            program_.instrs.push_back(ratio);

            const int poly = emitVpAtanPolynomial(t, mask);

            // |x| > 1 -> pi/2 - P(1/|x|), else P(|x|).
            const int gtOne = newVReg();
            VInstr cmpGt;
            cmpGt.op = VOp::Sgt;
            cmpGt.dst.index = gtOne;
            cmpGt.dst.writemask = mask;
            cmpGt.srcs[0] = absArg;
            cmpGt.srcs[1] = floatLit(1.0f);
            program_.instrs.push_back(cmpGt);

            const int complAngle = newVReg();
            VInstr complInst;
            complInst.op = VOp::Add;
            complInst.dst.index = complAngle;
            complInst.dst.writemask = mask;
            complInst.srcs[0] = tempSrc(poly);
            complInst.srcs[0].neg = true;
            complInst.srcs[1] = floatLit(kPiOver2);
            program_.instrs.push_back(complInst);

            const int mag = newVReg();
            VInstr selMag;
            selMag.op = VOp::SelPred;
            selMag.dst.index = mag;
            selMag.dst.writemask = mask;
            selMag.selPerLane = vector;
            selMag.srcs[0] = tempSrc(gtOne);
            selMag.srcs[1] = tempSrc(complAngle);
            selMag.srcs[2] = tempSrc(poly);
            program_.instrs.push_back(selMag);

            // x < 0 -> -mag, else +mag.
            const int isNeg = newVReg();
            VInstr cmpNeg;
            cmpNeg.op = VOp::Slt;
            cmpNeg.dst.index = isNeg;
            cmpNeg.dst.writemask = mask;
            cmpNeg.srcs[0] = tempSrc(argReg);
            cmpNeg.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(cmpNeg);

            VSrc negMag = tempSrc(mag);
            negMag.neg = true;
            VInstr selSign;
            selSign.op = VOp::SelPred;
            selSign.dst.index = define(inst.result);
            selSign.dst.writemask = mask;
            selSign.selPerLane = vector;
            selSign.srcs[0] = tempSrc(isNeg);
            selSign.srcs[1] = negMag;
            selSign.srcs[2] = tempSrc(mag);
            program_.instrs.push_back(selSign);
            return;
        }
        if (profile_ != GeneralProfile::Fragment) {
            program_.diagnostics.push_back(
                "nv40-general: VP atan lowering deferred");
            program_.loweringFailed = true;
            return;
        }

        static constexpr uint32_t kPiOver2Bits = 0x3fc90fdbu;

        const int mask = componentMask(inst.resultType);
        const bool vector = laneCount(mask) > 1;
        const VSrc arg = resolve(inst.operands[0]);

        const int argReg = newVReg();
        VInstr load;
        load.op = VOp::Mov;
        load.dst.index = argReg;
        load.dst.writemask = mask;
        load.srcs[0] = arg;
        program_.instrs.push_back(load);

        VSrc absArg = tempSrc(argReg);
        absArg.abs = true;

        const int minReg = newVReg();
        VInstr minv;
        minv.op = VOp::Min;
        minv.dst.index = minReg;
        minv.dst.writemask = mask;
        minv.srcs[0] = absArg;
        minv.srcs[1] = floatLit(1.0f);
        program_.instrs.push_back(minv);

        const int maxReg = newVReg();
        VInstr maxv;
        maxv.op = VOp::Max;
        maxv.dst.index = maxReg;
        maxv.dst.writemask = mask;
        maxv.srcs[0] = absArg;
        maxv.srcs[1] = floatLit(1.0f);
        program_.instrs.push_back(maxv);

        const int t = newVReg();
        if (vector) {
            const int invMax = newVReg();
            emitScalarUnitPerLane(VOp::Rcp, invMax, mask, tempSrc(maxReg),
                                  false);
            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = t;
            mul.dst.writemask = mask;
            mul.srcs[0] = tempSrc(minReg);
            mul.srcs[1] = tempSrc(invMax);
            program_.instrs.push_back(mul);
        } else {
            VInstr div;
            div.op = VOp::DivR;
            div.dst.index = t;
            div.dst.writemask = mask;
            div.srcs[0] = tempSrc(minReg);
            div.srcs[1] = tempSrc(maxReg);
            program_.instrs.push_back(div);
        }

        const int angle = emitAtanMinimaxPolynomial(t, mask);
        const int result = define(inst.result);
        std::array<uint8_t, 4> laneSwizzle = {0, 1, 2, 3};

        VInstr absGtOne;
        absGtOne.op = VOp::Sgt;
        absGtOne.dst.none = true;
        absGtOne.dst.writemask = mask;
        absGtOne.srcs[0] = absArg;
        absGtOne.srcs[1] = floatLit(1.0f);
        absGtOne.ccUpdate = true;
        program_.instrs.push_back(absGtOne);

        VInstr quad;
        quad.op = VOp::Add;
        quad.dst.index = angle;
        quad.dst.writemask = mask;
        quad.srcs[0] = tempSrc(angle);
        quad.srcs[0].neg = true;
        quad.srcs[1] = floatLit(floatFromBits(kPiOver2Bits));
        quad.predicate = NVFX_COND_NE;
        quad.predicateSwizzle = laneSwizzle;
        program_.instrs.push_back(quad);

        VInstr signCond;
        signCond.op = VOp::Mov;
        signCond.dst.none = true;
        signCond.dst.writemask = mask;
        signCond.srcs[0] = tempSrc(argReg);
        signCond.ccUpdate = true;
        program_.instrs.push_back(signCond);

        VInstr out;
        out.op = VOp::Mov;
        out.dst.index = result;
        out.dst.writemask = mask;
        out.srcs[0] = tempSrc(angle);
        program_.instrs.push_back(out);

        VInstr negOut;
        negOut.op = VOp::Mov;
        negOut.dst.index = result;
        negOut.dst.writemask = mask;
        negOut.srcs[0] = tempSrc(angle);
        negOut.srcs[0].neg = true;
        negOut.predicate = NVFX_COND_LT;
        negOut.predicateSwizzle = laneSwizzle;
        negOut.stubFenceBrBefore = true;
        program_.instrs.push_back(negOut);
    }

    int emitAsinAcosBase(int xReg, int mask)
    {
        static constexpr uint32_t kCoeffBits[] = {
            0xbc996e30u, // -0.018729299, fitted
            0x3d981627u, //  0.074261002, fitted
            0xbe593484u, // -0.21211439, fitted
            0x3fc90da4u, //  1.5707288, fitted, not exact pi/2
        };

        VSrc absX = tempSrc(xReg);
        absX.abs = true;

        const int oneMinusAbs = newVReg();
        VInstr delta;
        delta.op = VOp::Add;
        delta.dst.index = oneMinusAbs;
        delta.dst.writemask = mask;
        delta.srcs[0] = absX;
        delta.srcs[0].neg = true;
        delta.srcs[1] = floatLit(1.0f);
        program_.instrs.push_back(delta);

        const int poly = newVReg();
        VInstr seed;
        seed.op = VOp::Mad;
        seed.dst.index = poly;
        seed.dst.writemask = mask;
        seed.srcs[0] = absX;
        seed.srcs[1] = floatLit(floatFromBits(kCoeffBits[0]));
        seed.srcs[2] = floatLit(floatFromBits(kCoeffBits[1]));
        program_.instrs.push_back(seed);
        for (size_t i = 2; i < std::size(kCoeffBits); ++i) {
            VInstr mad;
            mad.op = VOp::Mad;
            mad.dst.index = poly;
            mad.dst.writemask = mask;
            mad.srcs[0] = absX;
            mad.srcs[1] = tempSrc(poly);
            mad.srcs[2] = floatLit(floatFromBits(kCoeffBits[i]));
            program_.instrs.push_back(mad);
        }

        const int base = newVReg();
        if (laneCount(mask) > 1) {
            // The vector measurement often shares the sqrt side with DIVSQR when
            // asin and acos appear together: compute sqrt(delta) as
            // delta / sqrt(delta), then multiply by the fitted polynomial.
            // DIVSQR(poly, delta) would divide by sqrt(delta), which is the
            // reciprocal of the required factor.
            const int sqrtDelta = newVReg();
            VInstr divsqrt;
            divsqrt.op = VOp::DivSqrt;
            divsqrt.dst.index = sqrtDelta;
            divsqrt.dst.writemask = mask;
            divsqrt.srcs[0] = divsqrt.srcs[1] = tempSrc(oneMinusAbs);
            divsqrt.srcs[0].abs = true;
            emitScalarUnitPerLane(divsqrt);

            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = base;
            mul.dst.writemask = mask;
            mul.srcs[0] = tempSrc(poly);
            mul.srcs[1] = tempSrc(sqrtDelta);
            program_.instrs.push_back(mul);
        } else {
            const int rsqReg = newVReg();
            VInstr rsq;
            rsq.op = VOp::Rsq;
            rsq.dst.index = rsqReg;
            rsq.dst.writemask = mask;
            rsq.srcs[0] = tempSrc(oneMinusAbs);
            program_.instrs.push_back(rsq);

            VInstr div;
            div.op = VOp::DivR;
            div.dst.index = base;
            div.dst.writemask = mask;
            div.srcs[0] = tempSrc(poly);
            div.srcs[1] = tempSrc(rsqReg);
            program_.instrs.push_back(div);
        }
        return base;
    }

    // asin/acos share a fitted polynomial read from the established compiler.  The
    // 0x3fc90da4 coefficient is not exact pi/2; exact pi/2 and pi are used
    // later only for the sign/quadrant repair and are kept by bits too.
    void lowerAsinAcos(const IRInstruction& inst, bool acos)
    {
        if (inst.operands.empty() || inst.result == InvalidIRValue) return;

        static constexpr uint32_t kPiOver2Bits = 0x3fc90fdbu;
        static constexpr uint32_t kPiBits = 0x40490fdbu;

        // The vertex unit has no DIV/DIVSQR and no output scale: the same
        // fitted polynomial, sqrt(1-|x|) as RCP(RSQ) per lane the way the
        // vertex sqrt is lowered (exact at 1-|x| = 0: RCP(+inf) = 0), and the
        // sign doubled with an ADD.  Numerically the fragment sequence;
        // not byte-compared with the established compiler's vertex code.
        if (profile_ != GeneralProfile::Fragment) {
            const int mask = componentMask(inst.resultType);
            const int result = define(inst.result);
            const int xReg = newVReg();
            VInstr load;
            load.op = VOp::Mov;
            load.dst.index = xReg;
            load.dst.writemask = mask;
            load.srcs[0] = resolve(inst.operands[0]);
            program_.instrs.push_back(load);

            static constexpr uint32_t kCoeffBits[] = {
                0xbc996e30u, 0x3d981627u, 0xbe593484u, 0x3fc90da4u,
            };
            VSrc absX = tempSrc(xReg);
            absX.abs = true;
            const int delta = newVReg();
            VInstr sub;
            sub.op = VOp::Add;
            sub.dst.index = delta;
            sub.dst.writemask = mask;
            sub.srcs[0] = absX;
            sub.srcs[0].neg = true;
            sub.srcs[1] = floatLit(1.0f);
            program_.instrs.push_back(sub);

            const int poly = newVReg();
            VInstr seed;
            seed.op = VOp::Mad;
            seed.dst.index = poly;
            seed.dst.writemask = mask;
            seed.srcs[0] = absX;
            seed.srcs[1] = floatLit(floatFromBits(kCoeffBits[0]));
            seed.srcs[2] = floatLit(floatFromBits(kCoeffBits[1]));
            program_.instrs.push_back(seed);
            for (size_t i = 2; i < std::size(kCoeffBits); ++i) {
                VInstr mad;
                mad.op = VOp::Mad;
                mad.dst.index = poly;
                mad.dst.writemask = mask;
                mad.srcs[0] = absX;
                mad.srcs[1] = tempSrc(poly);
                mad.srcs[2] = floatLit(floatFromBits(kCoeffBits[i]));
                program_.instrs.push_back(mad);
            }

            const int rsqTemp = newVReg();
            const int root = newVReg();
            for (int lane = 0; lane < 4; ++lane) {
                if (!(mask & (1 << lane))) continue;
                const uint8_t l = static_cast<uint8_t>(lane);
                VInstr rsq;
                rsq.op = VOp::Rsq;
                rsq.dst.index = rsqTemp;
                rsq.dst.writemask = 1 << lane;
                rsq.srcs[0] = tempSrc(delta);
                rsq.srcs[0].swizzle = {l, l, l, l};
                program_.instrs.push_back(rsq);
                VInstr rcp;
                rcp.op = VOp::Rcp;
                rcp.dst.index = root;
                rcp.dst.writemask = 1 << lane;
                rcp.srcs[0] = tempSrc(rsqTemp);
                rcp.srcs[0].swizzle = {l, l, l, l};
                program_.instrs.push_back(rcp);
            }
            const int base = newVReg();
            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = base;
            mul.dst.writemask = mask;
            mul.srcs[0] = tempSrc(poly);
            mul.srcs[1] = tempSrc(root);
            program_.instrs.push_back(mul);

            const int sign = newVReg();
            VInstr slt;
            slt.op = VOp::Slt;
            slt.dst.index = sign;
            slt.dst.writemask = mask;
            slt.srcs[0] = tempSrc(xReg);
            slt.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(slt);
            const int doubledSign = newVReg();
            VInstr twice;
            twice.op = VOp::Add;
            twice.dst.index = doubledSign;
            twice.dst.writemask = mask;
            twice.srcs[0] = tempSrc(sign);
            twice.srcs[1] = tempSrc(sign);
            program_.instrs.push_back(twice);

            if (acos) {
                // acos = (base - 2s*base) + s*pi
                const int signedBase = newVReg();
                VInstr repair;
                repair.op = VOp::Mad;
                repair.dst.index = signedBase;
                repair.dst.writemask = mask;
                repair.srcs[0] = tempSrc(doubledSign);
                repair.srcs[0].neg = true;
                repair.srcs[1] = tempSrc(base);
                repair.srcs[2] = tempSrc(base);
                program_.instrs.push_back(repair);
                VInstr out;
                out.op = VOp::Mad;
                out.dst.index = result;
                out.dst.writemask = mask;
                out.srcs[0] = tempSrc(sign);
                out.srcs[1] = floatLit(floatFromBits(kPiBits));
                out.srcs[2] = tempSrc(signedBase);
                program_.instrs.push_back(out);
                return;
            }
            // asin = p - 2s*p with p = pi/2 - base
            const int positive = newVReg();
            VInstr pos;
            pos.op = VOp::Add;
            pos.dst.index = positive;
            pos.dst.writemask = mask;
            pos.srcs[0] = tempSrc(base);
            pos.srcs[0].neg = true;
            pos.srcs[1] = floatLit(floatFromBits(kPiOver2Bits));
            program_.instrs.push_back(pos);
            VInstr out;
            out.op = VOp::Mad;
            out.dst.index = result;
            out.dst.writemask = mask;
            out.srcs[0] = tempSrc(doubledSign);
            out.srcs[0].neg = true;
            out.srcs[1] = tempSrc(positive);
            out.srcs[2] = tempSrc(positive);
            program_.instrs.push_back(out);
            return;
        }

        const int mask = componentMask(inst.resultType);
        const int result = define(inst.result);
        const VSrc arg = resolve(inst.operands[0]);
        const int xReg = newVReg();

        VInstr load;
        load.op = VOp::Mov;
        load.dst.index = xReg;
        load.dst.writemask = mask;
        load.srcs[0] = arg;
        program_.instrs.push_back(load);

        const int base = emitAsinAcosBase(xReg, mask);

        if (acos) {
            const int sign = newVReg();
            VInstr signValue;
            signValue.op = VOp::Slt;
            signValue.dst.index = sign;
            signValue.dst.writemask = mask;
            signValue.srcs[0] = tempSrc(xReg);
            signValue.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(signValue);

            const int doubledSign = newVReg();
            VInstr scaleSign;
            scaleSign.op = VOp::Mov;
            scaleSign.dst.index = doubledSign;
            scaleSign.dst.writemask = mask;
            scaleSign.srcs[0] = tempSrc(sign);
            scaleSign.fpScale = NVFX_FP_OP_DST_SCALE_2X;
            program_.instrs.push_back(scaleSign);

            const int signedBase = newVReg();
            VInstr baseRepair;
            baseRepair.op = VOp::Mad;
            baseRepair.dst.index = signedBase;
            baseRepair.dst.writemask = mask;
            baseRepair.srcs[0] = tempSrc(doubledSign);
            baseRepair.srcs[0].neg = true;
            baseRepair.srcs[1] = tempSrc(base);
            baseRepair.srcs[2] = tempSrc(base);
            program_.instrs.push_back(baseRepair);

            VInstr out;
            out.op = VOp::Mad;
            out.dst.index = result;
            out.dst.writemask = mask;
            out.srcs[0] = tempSrc(sign);
            out.srcs[1] = floatLit(floatFromBits(kPiBits));
            out.srcs[2] = tempSrc(signedBase);
            out.stubFenceBrBefore = true;
            program_.instrs.push_back(out);
            return;
        }

        const int positive = newVReg();
        VInstr pos;
        pos.op = VOp::Add;
        pos.dst.index = positive;
        pos.dst.writemask = mask;
        pos.srcs[0] = tempSrc(base);
        pos.srcs[0].neg = true;
        pos.srcs[1] = floatLit(floatFromBits(kPiOver2Bits));
        program_.instrs.push_back(pos);

        const int doubledSign = newVReg();
        VInstr signValue;
        signValue.op = VOp::Slt;
        signValue.dst.index = doubledSign;
        signValue.dst.writemask = mask;
        signValue.srcs[0] = tempSrc(xReg);
        signValue.srcs[1] = floatLit(0.0f);
        signValue.fpScale = NVFX_FP_OP_DST_SCALE_2X;
        program_.instrs.push_back(signValue);

        VInstr out;
        out.op = VOp::Mad;
        out.dst.index = result;
        out.dst.writemask = mask;
        out.srcs[0] = tempSrc(doubledSign);
        out.srcs[0].neg = true;
        out.srcs[1] = tempSrc(positive);
        out.srcs[2] = tempSrc(positive);
        out.stubFenceBrBefore = true;
        program_.instrs.push_back(out);
    }

    // atan2(y, x) (integer-float-conversion), read from the established compiler before implementation.
    //
    // The established compiler computes t = min(abs(y), abs(x)) / max(abs(y), abs(x)),
    // then evaluates a five-MADR Horner polynomial in u = t*t and multiplies
    // by t.  The six polynomial coefficients are a minimax fit, NOT the
    // Taylor series: 0x3f7fffb7 is 0.9999956489, not 1.0, and 0xbeaa7e45 is
    // near -1/3 but deliberately not exactly -1/3.  Keep every constant by
    // its measured bits; pi/2 and pi are the correctly rounded floats but
    // stay in the same table so the reader does not have to infer which
    // constants were measured and which were derived.
    //
    // DIVR takes a scalar denominator. Scalar atan2 uses DIVR; vector atan2
    // has a vector denominator: one RCP per divisor lane and one
    // vector MUL.  The quadrant repair writes CC with SGTRC and then uses
    // predicated ADDR/MOVR.  For vectors those predicates read CC per lane,
    // not CC.x broadcast.
    void lowerAtan2(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        if (profile_ == GeneralProfile::Vertex) {
            static constexpr float kPiOver2 = 1.5707963268f;
            static constexpr float kPi = 3.1415926536f;
            const int mask = componentMask(inst.resultType);
            const bool vector = laneCount(mask) > 1;
            const VSrc y = resolve(inst.operands[0]);
            const VSrc x = resolve(inst.operands[1]);

            const int yReg = newVReg();
            VInstr loadY;
            loadY.op = VOp::Mov;
            loadY.dst.index = yReg;
            loadY.dst.writemask = mask;
            loadY.srcs[0] = y;
            program_.instrs.push_back(loadY);

            const int xReg = newVReg();
            VInstr loadX;
            loadX.op = VOp::Mov;
            loadX.dst.index = xReg;
            loadX.dst.writemask = mask;
            loadX.srcs[0] = x;
            program_.instrs.push_back(loadX);

            VSrc absY = tempSrc(yReg);
            absY.abs = true;
            VSrc absX = tempSrc(xReg);
            absX.abs = true;

            const int minReg = newVReg();
            VInstr minv;
            minv.op = VOp::Min;
            minv.dst.index = minReg;
            minv.dst.writemask = mask;
            minv.srcs[0] = absY;
            minv.srcs[1] = absX;
            program_.instrs.push_back(minv);

            const int maxReg = newVReg();
            VInstr maxv;
            maxv.op = VOp::Max;
            maxv.dst.index = maxReg;
            maxv.dst.writemask = mask;
            maxv.srcs[0] = absY;
            maxv.srcs[1] = absX;
            program_.instrs.push_back(maxv);

            const int invMax = newVReg();
            emitScalarUnitPerLane(VOp::Rcp, invMax, mask, tempSrc(maxReg), false);

            const int t = newVReg();
            VInstr ratio;
            ratio.op = VOp::Mul;
            ratio.dst.index = t;
            ratio.dst.writemask = mask;
            ratio.srcs[0] = tempSrc(minReg);
            ratio.srcs[1] = tempSrc(invMax);
            program_.instrs.push_back(ratio);

            const int poly = emitVpAtanPolynomial(t, mask);

            // |y| > |x| -> pi/2 - P(|x|/|y|), else P(|y|/|x|).
            const int yGtX = newVReg();
            VInstr cmpYX;
            cmpYX.op = VOp::Sgt;
            cmpYX.dst.index = yGtX;
            cmpYX.dst.writemask = mask;
            cmpYX.srcs[0] = absY;
            cmpYX.srcs[1] = absX;
            program_.instrs.push_back(cmpYX);

            const int complAngle = newVReg();
            VInstr complInst;
            complInst.op = VOp::Add;
            complInst.dst.index = complAngle;
            complInst.dst.writemask = mask;
            complInst.srcs[0] = tempSrc(poly);
            complInst.srcs[0].neg = true;
            complInst.srcs[1] = floatLit(kPiOver2);
            program_.instrs.push_back(complInst);

            const int firstQuad = newVReg();
            VInstr selOct;
            selOct.op = VOp::SelPred;
            selOct.dst.index = firstQuad;
            selOct.dst.writemask = mask;
            selOct.selPerLane = vector;
            selOct.srcs[0] = tempSrc(yGtX);
            selOct.srcs[1] = tempSrc(complAngle);
            selOct.srcs[2] = tempSrc(poly);
            program_.instrs.push_back(selOct);

            // x < 0 -> pi - firstQuad, else firstQuad.
            const int xNeg = newVReg();
            VInstr cmpX;
            cmpX.op = VOp::Slt;
            cmpX.dst.index = xNeg;
            cmpX.dst.writemask = mask;
            cmpX.srcs[0] = tempSrc(xReg);
            cmpX.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(cmpX);

            const int piMinus = newVReg();
            VInstr piInst;
            piInst.op = VOp::Add;
            piInst.dst.index = piMinus;
            piInst.dst.writemask = mask;
            piInst.srcs[0] = tempSrc(firstQuad);
            piInst.srcs[0].neg = true;
            piInst.srcs[1] = floatLit(kPi);
            program_.instrs.push_back(piInst);

            const int halfPlane = newVReg();
            VInstr selX;
            selX.op = VOp::SelPred;
            selX.dst.index = halfPlane;
            selX.dst.writemask = mask;
            selX.selPerLane = vector;
            selX.srcs[0] = tempSrc(xNeg);
            selX.srcs[1] = tempSrc(piMinus);
            selX.srcs[2] = tempSrc(firstQuad);
            program_.instrs.push_back(selX);

            // y < 0 -> -halfPlane, else +halfPlane.
            const int yNeg = newVReg();
            VInstr cmpY;
            cmpY.op = VOp::Slt;
            cmpY.dst.index = yNeg;
            cmpY.dst.writemask = mask;
            cmpY.srcs[0] = tempSrc(yReg);
            cmpY.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(cmpY);

            VSrc negHalf = tempSrc(halfPlane);
            negHalf.neg = true;
            VInstr selY;
            selY.op = VOp::SelPred;
            selY.dst.index = define(inst.result);
            selY.dst.writemask = mask;
            selY.selPerLane = vector;
            selY.srcs[0] = tempSrc(yNeg);
            selY.srcs[1] = negHalf;
            selY.srcs[2] = tempSrc(halfPlane);
            program_.instrs.push_back(selY);
            return;
        }
        if (profile_ != GeneralProfile::Fragment) {
            program_.diagnostics.push_back(
                "nv40-general: VP atan2 lowering deferred");
            program_.loweringFailed = true;
            return;
        }

        static constexpr uint32_t kCoeffBits[] = {
            0xbc5cdd30u, // -0.01348046958
            0x3d6b6d55u, //  0.05747731403
            0xbdf84c31u, // -0.1212390736
            0x3e4854c9u, //  0.1956359297
            0xbeaa7e45u, // -0.3329946101, fitted, not exactly -1/3
            0x3f7fffb7u, //  0.9999956489, fitted, not 1.0
        };
        static constexpr uint32_t kPiOver2Bits = 0x3fc90fdbu;
        static constexpr uint32_t kPiBits = 0x40490fdbu;

        const int mask = componentMask(inst.resultType);
        const bool vector = laneCount(mask) > 1;
        const VSrc y = resolve(inst.operands[0]);
        const VSrc x = resolve(inst.operands[1]);

        const int yReg = newVReg();
        VInstr loadY;
        loadY.op = VOp::Mov;
        loadY.dst.index = yReg;
        loadY.dst.writemask = mask;
        loadY.srcs[0] = y;
        program_.instrs.push_back(loadY);

        const int xReg = newVReg();
        VInstr loadX;
        loadX.op = VOp::Mov;
        loadX.dst.index = xReg;
        loadX.dst.writemask = mask;
        loadX.srcs[0] = x;
        program_.instrs.push_back(loadX);

        VSrc absY = tempSrc(yReg);
        absY.abs = true;
        VSrc absX = tempSrc(xReg);
        absX.abs = true;

        const int minReg = newVReg();
        VInstr minv;
        minv.op = VOp::Min;
        minv.dst.index = minReg;
        minv.dst.writemask = mask;
        minv.srcs[0] = absY;
        minv.srcs[1] = absX;
        program_.instrs.push_back(minv);

        const int maxReg = newVReg();
        VInstr maxv;
        maxv.op = VOp::Max;
        maxv.dst.index = maxReg;
        maxv.dst.writemask = mask;
        maxv.srcs[0] = absY;
        maxv.srcs[1] = absX;
        program_.instrs.push_back(maxv);

        const int t = newVReg();
        if (vector) {
            const int invMax = newVReg();
            emitScalarUnitPerLane(VOp::Rcp, invMax, mask, tempSrc(maxReg),
                                  false);
            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = t;
            mul.dst.writemask = mask;
            mul.srcs[0] = tempSrc(minReg);
            mul.srcs[1] = tempSrc(invMax);
            program_.instrs.push_back(mul);
        } else {
            VInstr div;
            div.op = VOp::DivR;
            div.dst.index = t;
            div.dst.writemask = mask;
            div.srcs[0] = tempSrc(minReg);
            div.srcs[1] = tempSrc(maxReg);
            program_.instrs.push_back(div);
        }

        const int u = newVReg();
        VInstr square;
        square.op = VOp::Mul;
        square.dst.index = u;
        square.dst.writemask = mask;
        square.srcs[0] = tempSrc(t);
        square.srcs[1] = tempSrc(t);
        program_.instrs.push_back(square);

        const int poly = newVReg();
        VInstr seed;
        seed.op = VOp::Mad;
        seed.dst.index = poly;
        seed.dst.writemask = mask;
        seed.srcs[0] = floatLit(floatFromBits(kCoeffBits[0]));
        seed.srcs[1] = tempSrc(u);
        seed.srcs[2] = floatLit(floatFromBits(kCoeffBits[1]));
        program_.instrs.push_back(seed);
        for (size_t i = 2; i < std::size(kCoeffBits); ++i) {
            VInstr mad;
            mad.op = VOp::Mad;
            mad.dst.index = poly;
            mad.dst.writemask = mask;
            mad.srcs[0] = tempSrc(poly);
            mad.srcs[1] = tempSrc(u);
            mad.srcs[2] = floatLit(floatFromBits(kCoeffBits[i]));
            program_.instrs.push_back(mad);
        }

        const int angle = define(inst.result);
        VInstr base;
        base.op = VOp::Mul;
        base.dst.index = angle;
        base.dst.writemask = mask;
        base.srcs[0] = tempSrc(poly);
        base.srcs[1] = tempSrc(t);
        program_.instrs.push_back(base);

        std::array<uint8_t, 4> laneSwizzle = {0, 1, 2, 3};

        VInstr yGtX;
        yGtX.op = VOp::Sgt;
        yGtX.dst.none = true;
        yGtX.dst.writemask = mask;
        yGtX.srcs[0] = absY;
        yGtX.srcs[1] = absX;
        yGtX.ccUpdate = true;
        program_.instrs.push_back(yGtX);

        VInstr quad;
        quad.op = VOp::Add;
        quad.dst.index = angle;
        quad.dst.writemask = mask;
        quad.srcs[0] = tempSrc(angle);
        quad.srcs[0].neg = true;
        quad.srcs[1] = floatLit(floatFromBits(kPiOver2Bits));
        quad.predicate = NVFX_COND_NE;
        quad.predicateSwizzle = laneSwizzle;
        program_.instrs.push_back(quad);

        VInstr xCond;
        xCond.op = VOp::Mov;
        xCond.dst.none = true;
        xCond.dst.writemask = mask;
        xCond.srcs[0] = tempSrc(xReg);
        xCond.ccUpdate = true;
        program_.instrs.push_back(xCond);

        VInstr xFix;
        xFix.op = VOp::Add;
        xFix.dst.index = angle;
        xFix.dst.writemask = mask;
        xFix.srcs[0] = tempSrc(angle);
        xFix.srcs[0].neg = true;
        xFix.srcs[1] = floatLit(floatFromBits(kPiBits));
        xFix.predicate = NVFX_COND_LT;
        xFix.predicateSwizzle = laneSwizzle;
        program_.instrs.push_back(xFix);

        VInstr yCond;
        yCond.op = VOp::Mov;
        yCond.dst.none = true;
        yCond.dst.writemask = mask;
        yCond.srcs[0] = tempSrc(yReg);
        yCond.ccUpdate = true;
        program_.instrs.push_back(yCond);

        VInstr yFix;
        yFix.op = VOp::Mov;
        yFix.dst.index = angle;
        yFix.dst.writemask = mask;
        yFix.srcs[0] = tempSrc(angle);
        yFix.srcs[0].neg = true;
        yFix.predicate = NVFX_COND_LT;
        yFix.predicateSwizzle = laneSwizzle;
        yFix.stubFenceBrBefore = true;
        program_.instrs.push_back(yFix);
    }

    // cross(a, b) = a.yzx * b.zxy - a.zxy * b.yzx (integer-float-conversion).
    //
    // Two instructions: the second product into a temp, then a MAD that
    // negates it.  That is the established compiler's arithmetic too - MULR then MADR
    // with a negated third operand - and the MOVs it emits around them are
    // operand legalisation, which this path does for itself: `a` and `b`
    // are usually both varyings, and a fragment instruction has ONE input
    // selector (distinct-varying-sources), so legalizeInputOperands has to copy one of
    // them into a temp before either instruction can name both.
    //
    // The result is a float3; the w lane is not this op's business.
    void lowerCross(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        const VSrc a = resolve(inst.operands[0]);
        const VSrc b = resolve(inst.operands[1]);
        const int mask = componentMask(inst.resultType) & 0x7;

        // yzx and zxy, composed through each operand's own swizzle - never
        // the raw component, the rule the whole afternoon turned on.
        const auto rotate = [](const VSrc& s, int by) {
            VSrc r = s;
            for (int lane = 0; lane < 3; ++lane)
                r.swizzle[lane] = s.swizzle[(lane + by) % 3];
            r.swizzle[3] = s.swizzle[3];
            return r;
        };

        const int t = newVReg();
        VInstr mul;
        mul.op = VOp::Mul;
        mul.dst.index = t;
        mul.dst.writemask = mask;
        mul.srcs[0] = rotate(a, 2);      // a.zxy
        mul.srcs[1] = rotate(b, 1);      // b.yzx
        program_.instrs.push_back(mul);

        VInstr mad;
        mad.op = VOp::Mad;
        mad.dst.index = define(inst.result);
        mad.dst.writemask = mask;
        mad.srcs[0] = rotate(a, 1);      // a.yzx
        mad.srcs[1] = rotate(b, 2);      // b.zxy
        mad.srcs[2] = tempSrc(t);
        mad.srcs[2].neg = true;
        program_.instrs.push_back(mad);
    }

    void lowerClamp(const IRInstruction& inst)
    {
        if (inst.operands.size() < 3 || inst.result == InvalidIRValue) return;

        if (profile_ == GeneralProfile::Vertex) {
            if (isLiteralZero(inst.operands[1]) && isLiteralOne(inst.operands[2])) {
                lowerUnary(inst, VOp::Mov, true);
                return;
            }
            const int minReg = newVReg();
            VInstr minv;
            minv.op = VOp::Min;
            minv.dst.index = minReg;
            minv.dst.writemask = componentMask(inst.resultType);
            minv.srcs[0] = resolve(inst.operands[0]);
            minv.srcs[1] = resolve(inst.operands[2]);
            program_.instrs.push_back(minv);

            VInstr maxv;
            maxv.op = VOp::Max;
            maxv.dst.index = define(inst.result);
            maxv.dst.writemask = componentMask(inst.resultType);
            maxv.srcs[0] = tempSrc(minReg);
            maxv.srcs[1] = resolve(inst.operands[1]);
            program_.instrs.push_back(maxv);
            return;
        }

        // clamp(x, 0, 1) of a COMPUTED value SATURATES, as the established compiler
        // emits it: it folds the clamp into the producing instruction
        // (EX2R_sat in crt-ddt's GAMMA_OUT, DIVR_SAT for clamp(a / b, 0, 1)),
        // so a NaN lane becomes 0.  Min-then-max sends a NaN lane to 1 on the
        // GPU (min(NaN, 1) = 1), and the pixel judge saw exactly those lanes
        // paint full white where the established compiler paints black.  A clamp of a
        // plain input, uniform or constant keeps min-then-max: the established compiler
        // does that too there (MINR then MAXR for clamp(t.z, 0, 1)), and a NaN
        // input lane gives 1 on both.
        // The established compiler's rule, measured: it folds the saturate into the
        // instruction that PRODUCES the clamped value when that value has no
        // other use - MULR_SAT for clamp(t.z * 2, 0, 1), MOVR_SAT for
        // clamp(float2(t.x, t.y), 0, 1), DIVR_SAT, EX2R_sat - and keeps MIN
        // then MAX when the value is shared (clamp(t.z, 0, 1) beside other
        // reads of t).  So saturate only when the clamp operand's own
        // definition is a single-use producer (not a load, swizzle or lane
        // pick, which is a shared input); anything unresolved keeps min/max.
        const IRInstruction* clampSource = definitionOf(inst.operands[0]);
        const auto uses = useCount_.find(inst.operands[0]);
        const bool computedSource = clampSource && clampSource->result == inst.operands[0] &&
            clampSource->op != IROp::LoadAttribute && clampSource->op != IROp::LoadUniform &&
            clampSource->op != IROp::VecShuffle && clampSource->op != IROp::VecExtract &&
            uses != useCount_.end() && uses->second == 1;
        if (computedSource && isLiteralZero(inst.operands[1]) && isLiteralOne(inst.operands[2])) {
            lowerUnary(inst, VOp::Mov, true);
            return;
        }

        const int result = define(inst.result);
        VInstr load;
        load.op = VOp::Mov;
        load.dst.index = result;
        load.dst.preferredPhys = 1;
        load.dst.writemask = componentMask(inst.resultType);
        load.srcs[0] = resolve(inst.operands[0]);
        program_.instrs.push_back(load);

        VInstr minv;
        minv.op = VOp::Min;
        minv.dst.index = result;
        minv.dst.writemask = componentMask(inst.resultType);
        minv.srcs[0] = resolve(inst.operands[2]);
        minv.srcs[1] = tempSrc(result);
        minv.stubFenceBefore = true;
        program_.instrs.push_back(minv);

        VInstr lo;
        lo.op = VOp::Mov;
        lo.dst.index = newVReg();
        lo.dst.preferredPhys = 0;
        lo.dst.writemask = componentMask(inst.resultType);
        lo.srcs[0] = resolve(inst.operands[1]);
        program_.instrs.push_back(lo);

        VInstr maxv;
        maxv.op = VOp::Max;
        maxv.dst.index = result;
        maxv.dst.writemask = componentMask(inst.resultType);
        maxv.srcs[0] = tempSrc(lo.dst.index);
        maxv.srcs[1] = tempSrc(result);
        program_.instrs.push_back(maxv);
    }

    void lowerLerp(const IRInstruction& inst)
    {
        if (profile_ == GeneralProfile::Vertex) {
            const int width = inst.resultType.componentCount();
            if (inst.operands.size() != 3 || inst.result == InvalidIRValue ||
                width < 1 || width > 4) {
                program_.diagnostics.push_back(
                    "nv40-general: VP lerp requires scalar/vector operands; refusing");
                program_.loweringFailed = true;
                return;
            }

            // Match the established compiler's delta formula, not a*(1-t)+b*t. Preserve
            // separate MUL/ADD rounding as on our expanded VP arithmetic
            // path; selector-feasible MAD contraction is a separate debt.
            const VSrc a = resolve(inst.operands[0]);
            const VSrc b = resolve(inst.operands[1]);
            const VSrc t = resolve(inst.operands[2]);
            const int mask = componentMask(inst.resultType);
            const int deltaReg = newVReg();
            VInstr delta;
            delta.op = VOp::Add;
            delta.dst.index = deltaReg;
            delta.dst.writemask = mask;
            delta.srcs[0] = b;
            delta.srcs[1] = a;
            delta.srcs[1].neg = !delta.srcs[1].neg;
            program_.instrs.push_back(delta);

            const int productReg = newVReg();
            VInstr product;
            product.op = VOp::Mul;
            product.dst.index = productReg;
            product.dst.writemask = mask;
            product.srcs[0] = tempSrc(deltaReg);
            product.srcs[1] = t;
            program_.instrs.push_back(product);

            VInstr add;
            add.op = VOp::Add;
            add.dst.index = define(inst.result);
            add.dst.writemask = mask;
            add.srcs[0] = a;
            add.srcs[1] = tempSrc(productReg);
            program_.instrs.push_back(add);
            return;
        }
        if (profile_ != GeneralProfile::Fragment ||
            inst.operands.size() < 3 || inst.result == InvalidIRValue) {
            program_.diagnostics.push_back(
                "nv40-general: only FP lerp lowering is supported");
            return;
        }

        const int tReg = newVReg();
        VInstr loadT;
        loadT.op = VOp::Mov;
        loadT.dst.index = tReg;
        loadT.dst.writemask = componentMask(inst.resultType);
        loadT.srcs[0] = resolve(inst.operands[2]);
        program_.instrs.push_back(loadT);

        const int result = define(inst.result);
        VInstr loadA;
        loadA.op = VOp::Mov;
        loadA.dst.index = result;
        loadA.dst.writemask = componentMask(inst.resultType);
        loadA.srcs[0] = resolve(inst.operands[0]);
        program_.instrs.push_back(loadA);

        const int deltaReg = newVReg();
        VInstr delta;
        delta.op = VOp::Add;
        delta.dst.index = deltaReg;
        delta.dst.writemask = componentMask(inst.resultType);
        delta.srcs[0] = resolve(inst.operands[1]);
        delta.srcs[1] = tempSrc(result);
        delta.srcs[1].neg = true;
        delta.stubFenceBefore = true;
        program_.instrs.push_back(delta);

        VInstr mad;
        mad.op = VOp::Mad;
        mad.dst.index = result;
        mad.dst.writemask = componentMask(inst.resultType);
        mad.srcs[0] = tempSrc(tReg);
        mad.srcs[1] = tempSrc(deltaReg);
        mad.srcs[2] = tempSrc(result);
        program_.instrs.push_back(mad);
    }

    void lowerStep(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) {
            program_.diagnostics.push_back(
                "nv40-general: step needs an edge and a value; refusing");
            program_.loweringFailed = true;
            return;
        }
        // VP: step(edge, x) is one `SGE x, edge` (measured on the established
        // compiler: `SGE o[TEX1].x, v[ATTR2].z, c[..].x` for step(0.5, n.z)).
        // It used to be refused outright.
        if (profile_ != GeneralProfile::Fragment) {
            VInstr cmp;
            cmp.op = VOp::Sge;
            cmp.dst.index = define(inst.result);
            cmp.dst.writemask = componentMask(inst.resultType);
            cmp.srcs[0] = resolve(inst.operands[1]);
            cmp.srcs[1] = resolve(inst.operands[0]);
            program_.instrs.push_back(cmp);
            return;
        }

        const int edgeReg = newVReg();
        VInstr loadEdge;
        loadEdge.op = VOp::Mov;
        loadEdge.dst.index = edgeReg;
        loadEdge.dst.writemask = componentMask(inst.resultType);
        loadEdge.srcs[0] = resolve(inst.operands[0]);
        program_.instrs.push_back(loadEdge);

        const int cmpReg = define(inst.result);
        VInstr cmp;
        cmp.op = VOp::Sge;
        cmp.dst.index = cmpReg;
        cmp.dst.preferredPhys = 0;
        cmp.dst.writemask = componentMask(inst.resultType);
        cmp.dst.fp16 = true;
        cmp.fpPrecisionOverride = FLOAT32;
        cmp.srcs[0] = resolve(inst.operands[1]);
        cmp.srcs[1] = tempSrc(edgeReg);
        program_.instrs.push_back(cmp);

        VInstr mov;
        mov.op = VOp::Mov;
        mov.dst.index = cmpReg;
        mov.dst.writemask = componentMask(inst.resultType);
        mov.srcs[0] = tempSrc(cmpReg);
        mov.srcs[0].fp16 = true;
        mov.fpPrecisionOverride = FIXED12;
        mov.stubFenceBrBefore = true;
        program_.instrs.push_back(mov);
    }

    std::optional<float> scalarFloatLiteral(IRValueID id) const
    {
        const IRValue* value = entry_.getValue(id);
        auto* constant = dynamic_cast<const IRConstant*>(value);
        if (!constant)
            return std::nullopt;
        if (std::holds_alternative<float>(constant->value))
            return std::get<float>(constant->value);
        if (std::holds_alternative<int32_t>(constant->value))
            return static_cast<float>(std::get<int32_t>(constant->value));
        if (std::holds_alternative<uint32_t>(constant->value))
            return static_cast<float>(std::get<uint32_t>(constant->value));
        if (std::holds_alternative<bool>(constant->value))
            return std::get<bool>(constant->value) ? 1.0f : 0.0f;
        return std::nullopt;
    }

    static std::optional<int> dstScaleForReciprocal(float span)
    {
        if (span == 1.0f)    return NVFX_FP_OP_DST_SCALE_1X;
        if (span == 0.5f)    return NVFX_FP_OP_DST_SCALE_2X;
        if (span == 0.25f)   return NVFX_FP_OP_DST_SCALE_4X;
        if (span == 0.125f)  return NVFX_FP_OP_DST_SCALE_8X;
        if (span == 2.0f)    return NVFX_FP_OP_DST_SCALE_INV_2X;
        if (span == 4.0f)    return NVFX_FP_OP_DST_SCALE_INV_4X;
        if (span == 8.0f)    return NVFX_FP_OP_DST_SCALE_INV_8X;
        return std::nullopt;
    }

    void emitSmoothStepPolynomial(int result, int t, int mask)
    {
        const float kThree = floatFromBits(0x40400000u);

        const int twoT = newVReg();
        VInstr scale;
        scale.op = VOp::Mov;
        scale.dst.index = twoT;
        scale.dst.writemask = mask;
        scale.srcs[0] = tempSrc(t);
        scale.fpScale = NVFX_FP_OP_DST_SCALE_2X;
        program_.instrs.push_back(scale);

        const int tSquared = newVReg();
        VInstr square;
        square.op = VOp::Mul;
        square.dst.index = tSquared;
        square.dst.writemask = mask;
        square.srcs[0] = tempSrc(t);
        square.srcs[1] = tempSrc(t);
        program_.instrs.push_back(square);

        const int factor = newVReg();
        VInstr factorInst;
        factorInst.op = VOp::Add;
        factorInst.dst.index = factor;
        factorInst.dst.writemask = mask;
        factorInst.srcs[0] = tempSrc(twoT);
        factorInst.srcs[0].neg = true;
        factorInst.srcs[1] = floatLit(kThree);
        program_.instrs.push_back(factorInst);

        VInstr out;
        out.op = VOp::Mul;
        out.dst.index = result;
        out.dst.writemask = mask;
        out.srcs[0] = tempSrc(tSquared);
        out.srcs[1] = tempSrc(factor);
        program_.instrs.push_back(out);
    }

    // smoothstep(edge0, edge1, x) = t*t*(3 - 2*t), where
    // t = saturate((x - edge0) / (edge1 - edge0)).
    //
    // The established compiler probe uses scalar literal edges 0.25 and 0.75; the established compiler
    // folds 1/(0.75 - 0.25) into ADDR_2X_sat instead of emitting DIVR.
    // Keep that measured shape when the span maps to NV40's destination
    // scale field.  The scalar generic fallback uses DIVR_sat for the clamp;
    // vector edges use the established compiler's per-lane RCP plus vector MUL.
    void lowerSmoothStep(const IRInstruction& inst)
    {
        if (inst.operands.size() < 3 || inst.result == InvalidIRValue) {
            program_.diagnostics.push_back(
                "nv40-general: smoothstep requires three operands");
            program_.loweringFailed = true;
            return;
        }

        const int mask = componentMask(inst.resultType);
        const int result = define(inst.result);

        if (profile_ == GeneralProfile::Vertex) {
            const int spanWidth =
                std::max(valueWidthOf(inst.operands[0]),
                         valueWidthOf(inst.operands[1]));
            if (spanWidth < 1 || spanWidth > 4) {
                program_.diagnostics.push_back(
                    "nv40-general: smoothstep edge span has unknown width; refusing");
                program_.loweringFailed = true;
                return;
            }
            const int spanMask = spanWidth == 1 ? 0x1 : mask;
            const VSrc e0 = resolve(inst.operands[0]);
            const VSrc e1 = resolve(inst.operands[1]);
            const VSrc x = resolve(inst.operands[2]);
            VSrc negE0 = e0;
            negE0.neg = !negE0.neg;

            const int span = newVReg();
            VInstr spanInst;
            spanInst.op = VOp::Add;
            spanInst.dst.index = span;
            spanInst.dst.writemask = spanMask;
            spanInst.srcs[0] = e1;
            spanInst.srcs[1] = negE0;
            program_.instrs.push_back(spanInst);

            const int invSpan = newVReg();
            emitScalarUnitPerLane(VOp::Rcp, invSpan, spanMask,
                                  tempSrc(span), false);

            const int delta = newVReg();
            VInstr deltaInst;
            deltaInst.op = VOp::Add;
            deltaInst.dst.index = delta;
            deltaInst.dst.writemask = mask;
            deltaInst.srcs[0] = x;
            deltaInst.srcs[1] = negE0;
            program_.instrs.push_back(deltaInst);

            const int ratio = newVReg();
            VInstr ratioInst;
            ratioInst.op = VOp::Mul;
            ratioInst.dst.index = ratio;
            ratioInst.dst.writemask = mask;
            ratioInst.srcs[0] = tempSrc(delta);
            ratioInst.srcs[1] = tempSrc(invSpan);
            if (spanWidth == 1)
                ratioInst.srcs[1].swizzle = {0, 0, 0, 0};
            program_.instrs.push_back(ratioInst);

            // VP has no saturate modifier or destination 2x scale:
            // clamp explicitly with MAX(0) / MIN(1), then t * t * (3 - 2 * t).
            const int clampedLo = newVReg();
            VInstr loInst;
            loInst.op = VOp::Max;
            loInst.dst.index = clampedLo;
            loInst.dst.writemask = mask;
            loInst.srcs[0] = tempSrc(ratio);
            loInst.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(loInst);

            const int t = newVReg();
            VInstr hiInst;
            hiInst.op = VOp::Min;
            hiInst.dst.index = t;
            hiInst.dst.writemask = mask;
            hiInst.srcs[0] = tempSrc(clampedLo);
            hiInst.srcs[1] = floatLit(1.0f);
            program_.instrs.push_back(hiInst);

            const int tSq = newVReg();
            VInstr sqInst;
            sqInst.op = VOp::Mul;
            sqInst.dst.index = tSq;
            sqInst.dst.writemask = mask;
            sqInst.srcs[0] = tempSrc(t);
            sqInst.srcs[1] = tempSrc(t);
            program_.instrs.push_back(sqInst);

            const int twoT = newVReg();
            VInstr twoInst;
            twoInst.op = VOp::Add;
            twoInst.dst.index = twoT;
            twoInst.dst.writemask = mask;
            twoInst.srcs[0] = tempSrc(t);
            twoInst.srcs[1] = tempSrc(t);
            program_.instrs.push_back(twoInst);

            const int factor = newVReg();
            VInstr factorInst;
            factorInst.op = VOp::Add;
            factorInst.dst.index = factor;
            factorInst.dst.writemask = mask;
            factorInst.srcs[0] = tempSrc(twoT);
            factorInst.srcs[0].neg = true;
            factorInst.srcs[1] = floatLit(3.0f);
            program_.instrs.push_back(factorInst);

            VInstr out;
            out.op = VOp::Mul;
            out.dst.index = result;
            out.dst.writemask = mask;
            out.srcs[0] = tempSrc(tSq);
            out.srcs[1] = tempSrc(factor);
            program_.instrs.push_back(out);
            return;
        }

        if (profile_ != GeneralProfile::Fragment) {
            program_.diagnostics.push_back(
                "nv40-general: only FP/VP smoothstep lowering is supported");
            program_.loweringFailed = true;
            return;
        }

        const int t = newVReg();

        const std::optional<float> edge0 = scalarFloatLiteral(inst.operands[0]);
        const std::optional<float> edge1 = scalarFloatLiteral(inst.operands[1]);
        if (edge0 && edge1) {
            const float span = *edge1 - *edge0;
            const std::optional<int> scale = dstScaleForReciprocal(span);
            if (scale) {
                VInstr clamp;
                clamp.op = VOp::Add;
                clamp.dst.index = t;
                clamp.dst.writemask = mask;
                clamp.srcs[0] = resolve(inst.operands[2]);
                clamp.srcs[1] = floatLit(-*edge0);
                clamp.sat = true;
                clamp.fpScale = *scale;
                program_.instrs.push_back(clamp);

                emitSmoothStepPolynomial(result, t, mask);
                return;
            }
        }

        const int spanWidth =
            std::max(valueWidthOf(inst.operands[0]),
                     valueWidthOf(inst.operands[1]));
        if (spanWidth < 1 || spanWidth > 4) {
            program_.diagnostics.push_back(
                "nv40-general: smoothstep edge span has unknown width; refusing");
            program_.loweringFailed = true;
            return;
        }
        const int spanMask = spanWidth == 1 ? 0x1 : mask;

        const int span = newVReg();
        VInstr spanInst;
        spanInst.op = VOp::Add;
        spanInst.dst.index = span;
        spanInst.dst.writemask = spanMask;
        spanInst.srcs[0] = resolve(inst.operands[1]);
        spanInst.srcs[1] = resolve(inst.operands[0]);
        spanInst.srcs[1].neg = true;
        program_.instrs.push_back(spanInst);

        const bool scalarClamp = laneCount(mask) == 1;
        int invSpan = InvalidIRValue;
        if (!scalarClamp) {
            invSpan = newVReg();
            emitScalarUnitPerLane(VOp::Rcp, invSpan, spanMask,
                                  tempSrc(span), false);
        }

        const int delta = newVReg();
        VInstr deltaInst;
        deltaInst.op = VOp::Add;
        deltaInst.dst.index = delta;
        deltaInst.dst.writemask = mask;
        deltaInst.srcs[0] = resolve(inst.operands[2]);
        deltaInst.srcs[1] = resolve(inst.operands[0]);
        deltaInst.srcs[1].neg = true;
        program_.instrs.push_back(deltaInst);

        VInstr clamp;
        clamp.op = scalarClamp ? VOp::DivR : VOp::Mul;
        clamp.dst.index = t;
        clamp.dst.writemask = mask;
        clamp.srcs[0] = tempSrc(delta);
        clamp.srcs[1] = tempSrc(scalarClamp ? span : invSpan);
        if (spanWidth == 1)
            clamp.srcs[1].swizzle = {0, 0, 0, 0};
        clamp.sat = true;
        program_.instrs.push_back(clamp);

        emitSmoothStepPolynomial(result, t, mask);
    }

    void lowerDistance(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) {
            program_.diagnostics.push_back(
                "nv40-general: distance requires two operands");
            program_.loweringFailed = true;
            return;
        }

        const int operandWidth = std::max(valueWidthOf(inst.operands[0]),
                                          valueWidthOf(inst.operands[1]));
        if (profile_ == GeneralProfile::Vertex) {
            const int result = define(inst.result);
            const VSrc a = resolve(inst.operands[0]);
            VSrc negB = resolve(inst.operands[1]);
            negB.neg = !negB.neg;
            if (operandWidth == 1) {
                const int diff = newVReg();
                VInstr delta;
                delta.op = VOp::Add;
                delta.dst.index = diff;
                delta.dst.writemask = 0x1;
                delta.srcs[0] = a;
                delta.srcs[1] = negB;
                program_.instrs.push_back(delta);

                VInstr absValue;
                absValue.op = VOp::Mov;
                absValue.dst.index = result;
                absValue.dst.writemask = componentMask(inst.resultType);
                absValue.srcs[0] = tempSrc(diff);
                absValue.srcs[0].abs = true;
                absValue.srcs[0].swizzle = {0, 0, 0, 0};
                program_.instrs.push_back(absValue);
                return;
            }

            const int width = dotReductionWidth(operandWidth);
            const int mask = componentMaskForWidth(width);
            const int diff = newVReg();
            VInstr delta;
            delta.op = VOp::Add;
            delta.dst.index = diff;
            delta.dst.writemask = mask;
            delta.srcs[0] = a;
            delta.srcs[1] = negB;
            program_.instrs.push_back(delta);

            const int lenSq = newVReg();
            if (width == 2) {
                emitVertexDot2(tempSrc(diff), tempSrc(diff), lenSq);
            } else {
                VInstr dp;
                dp.op = width == 4 ? VOp::Dp4 : VOp::Dp3;
                dp.dst.index = lenSq;
                dp.dst.writemask = 0x1;
                dp.srcs[0] = tempSrc(diff);
                dp.srcs[1] = tempSrc(diff);
                program_.instrs.push_back(dp);
            }

            const int rsqTemp = newVReg();
            VInstr rsq;
            rsq.op = VOp::Rsq;
            rsq.dst.index = rsqTemp;
            rsq.dst.writemask = 0x1;
            rsq.srcs[0] = tempSrc(lenSq);
            rsq.srcs[0].swizzle = {0, 0, 0, 0};
            program_.instrs.push_back(rsq);

            const int root = newVReg();
            VInstr rcp;
            rcp.op = VOp::Rcp;
            rcp.dst.index = root;
            rcp.dst.writemask = 0x1;
            rcp.srcs[0] = tempSrc(rsqTemp);
            rcp.srcs[0].swizzle = {0, 0, 0, 0};
            program_.instrs.push_back(rcp);

            VInstr broadcast;
            broadcast.op = VOp::Mov;
            broadcast.dst.index = result;
            broadcast.dst.writemask = componentMask(inst.resultType);
            broadcast.srcs[0] = tempSrc(root);
            broadcast.srcs[0].swizzle = {0, 0, 0, 0};
            program_.instrs.push_back(broadcast);
            return;
        }

        if (profile_ != GeneralProfile::Fragment) {
            program_.diagnostics.push_back(
                "nv40-general: only FP/VP distance lowering is supported");
            program_.loweringFailed = true;
            return;
        }
        if (operandWidth == 1) {
            const int result = define(inst.result);
            VInstr delta;
            delta.op = VOp::Add;
            delta.dst.index = result;
            delta.dst.writemask = componentMask(inst.resultType);
            delta.srcs[0] = resolve(inst.operands[0]);
            delta.srcs[1] = resolve(inst.operands[1]);
            delta.srcs[1].neg = true;
            program_.instrs.push_back(delta);

            VInstr absValue;
            absValue.op = VOp::Mov;
            absValue.dst.index = result;
            absValue.dst.writemask = componentMask(inst.resultType);
            absValue.srcs[0] = tempSrc(result);
            absValue.srcs[0].abs = true;
            program_.instrs.push_back(absValue);
            return;
        }

        const int width = dotReductionWidth(operandWidth);
        const int mask = componentMaskForWidth(width);
        const int result = define(inst.result);
        VInstr loadB;
        loadB.op = VOp::Mov;
        loadB.dst.index = result;
        loadB.dst.writemask = mask;
        loadB.srcs[0] = resolve(inst.operands[1]);
        program_.instrs.push_back(loadB);

        VInstr delta;
        delta.op = VOp::Add;
        delta.dst.index = result;
        delta.dst.writemask = mask;
        delta.srcs[0] = resolve(inst.operands[0]);
        delta.srcs[0].neg = true;
        delta.srcs[1] = tempSrc(result);
        delta.stubFenceBefore = true;
        program_.instrs.push_back(delta);

        VInstr dp;
        dp.op = dotReductionOp(width);
        dp.dst.index = result;
        dp.dst.writemask = 0x1;
        dp.srcs[0] = tempSrc(result);
        dp.srcs[1] = tempSrc(result);
        program_.instrs.push_back(dp);

        VInstr sqrt;
        sqrt.op = VOp::DivSqrt;
        sqrt.dst.index = result;
        sqrt.dst.writemask = 0x1;
        sqrt.srcs[0] = tempSrc(result);
        sqrt.srcs[0].abs = true;
        sqrt.srcs[1] = tempSrc(result);
        program_.instrs.push_back(sqrt);

        const int broadcast = newVReg();
        VInstr mov;
        mov.op = VOp::Mov;
        mov.dst.index = broadcast;
        mov.dst.writemask = componentMask(inst.resultType);
        mov.srcs[0] = tempSrc(result);
        mov.srcs[0].swizzle = {0, 0, 0, 0};
        program_.instrs.push_back(mov);
        program_.valueToVReg[inst.result] = broadcast;
    }

    void lowerReflect(const IRInstruction& inst)
    {
        if (profile_ == GeneralProfile::Vertex) {
            if (inst.operands.size() != 2 || inst.result == InvalidIRValue ||
                inst.resultType.componentCount() != 3) {
                program_.diagnostics.push_back(
                    "nv40-general: VP reflect requires float3; refusing");
                program_.loweringFailed = true;
                return;
            }

            // The VP measurement uses DP3, MUL by N, MUL by -2, ADD I.
            // VP has no FP destination scale: keep the factor explicit and
            // leave source modifiers and selector legalization intact.
            const VSrc incident = resolve(inst.operands[0]);
            const VSrc normal = resolve(inst.operands[1]);
            const int dotReg = newVReg();
            VInstr dot;
            dot.op = VOp::Dp3;
            dot.dst.index = dotReg;
            dot.dst.writemask = 0x1;
            dot.srcs[0] = incident;
            dot.srcs[1] = normal;
            program_.instrs.push_back(dot);

            const int projection = newVReg();
            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = projection;
            mul.dst.writemask = 0x7;
            mul.srcs[0] = tempSrc(dotReg);
            mul.srcs[0].swizzle = {0, 0, 0, 0};
            mul.srcs[1] = normal;
            program_.instrs.push_back(mul);

            const int scaled = newVReg();
            VInstr scale;
            scale.op = VOp::Mul;
            scale.dst.index = scaled;
            scale.dst.writemask = 0x7;
            scale.srcs[0] = tempSrc(projection);
            scale.srcs[0].neg = true;
            scale.srcs[1] = floatLit(2.0f);
            program_.instrs.push_back(scale);

            VInstr add;
            add.op = VOp::Add;
            add.dst.index = define(inst.result);
            add.dst.writemask = 0x7;
            add.srcs[0] = incident;
            add.srcs[1] = tempSrc(scaled);
            program_.instrs.push_back(add);
            return;
        }
        if (profile_ != GeneralProfile::Fragment ||
            inst.operands.size() < 2 || inst.result == InvalidIRValue) {
            program_.diagnostics.push_back(
                "nv40-general: only FP reflect lowering is supported");
            return;
        }

        const int width = dotReductionWidth(inst.resultType.componentCount());
        const int mask = componentMaskForWidth(width);
        const int result = define(inst.result);
        const int nReg = newVReg();
        VInstr loadN;
        loadN.op = VOp::Mov;
        loadN.dst.index = nReg;
        loadN.dst.preferredPhys = 0;
        loadN.dst.writemask = mask;
        loadN.srcs[0] = resolve(inst.operands[1]);
        program_.instrs.push_back(loadN);

        const int iReg = newVReg();
        VInstr loadI;
        loadI.op = VOp::Mov;
        loadI.dst.index = iReg;
        loadI.dst.preferredPhys = 1;
        loadI.dst.writemask = mask;
        loadI.srcs[0] = resolve(inst.operands[0]);
        program_.instrs.push_back(loadI);

        const int dotReg = newVReg();
        VInstr dot;
        dot.op = dotReductionOp(width);
        dot.dst.index = dotReg;
        dot.dst.writemask = 0x1;
        dot.srcs[0] = tempSrc(nReg);
        dot.srcs[1] = tempSrc(iReg);
        dot.fpScale = NVFX_FP_OP_DST_SCALE_2X;
        program_.instrs.push_back(dot);

        VInstr mad;
        mad.op = VOp::Mad;
        mad.dst.index = result;
        mad.dst.writemask = mask;
        mad.srcs[0] = tempSrc(nReg);
        mad.srcs[0].neg = true;
        mad.srcs[1] = tempSrc(dotReg);
        mad.srcs[1].swizzle = {0, 0, 0, 0};
        mad.srcs[2] = tempSrc(iReg);
        mad.stubFenceBrBefore = true;
        program_.instrs.push_back(mad);
    }

    void lowerFaceForward(const IRInstruction& inst)
    {
        const int width = inst.resultType.componentCount();
        if (inst.operands.size() != 3 || inst.result == InvalidIRValue ||
            width < 1 || width > 4) {
            program_.diagnostics.push_back(
                "nv40-general: faceforward requires width 1..4; refusing");
            program_.loweringFailed = true;
            return;
        }

        const VSrc normal = resolve(inst.operands[0]);
        const int mask = componentMaskForWidth(width);
        if (profile_ == GeneralProfile::Vertex) {
            // faceforward(N, I, Ng) = (dot(I, Ng) < 0) ? N : -N.
            // Use atomic VOp::SelPred so CC update/test stays grouped through
            // scheduling and allocation; zero dot selects -N.
            VSrc incident = resolve(inst.operands[1]);
            VSrc nref = resolve(inst.operands[2]);
            const int dotReg = newVReg();
            if (width == 1) {
                VInstr mul;
                mul.op = VOp::Mul;
                mul.dst.index = dotReg;
                mul.dst.writemask = 0x1;
                mul.srcs[0] = incident;
                mul.srcs[1] = nref;
                program_.instrs.push_back(mul);
            } else if (width == 2) {
                emitVertexDot2(incident, nref, dotReg);
            } else {
                if (width == 3) {
                    composeDp3Swizzle(incident);
                    composeDp3Swizzle(nref);
                }
                VInstr dp;
                dp.op = width == 4 ? VOp::Dp4 : VOp::Dp3;
                dp.dst.index = dotReg;
                dp.dst.writemask = 0x1;
                dp.srcs[0] = incident;
                dp.srcs[1] = nref;
                program_.instrs.push_back(dp);
            }

            const int isNeg = newVReg();
            VInstr cmp;
            cmp.op = VOp::Slt;
            cmp.dst.index = isNeg;
            cmp.dst.writemask = 0x1;
            cmp.srcs[0] = tempSrc(dotReg);
            cmp.srcs[0].swizzle = {0, 0, 0, 0};
            cmp.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(cmp);

            VSrc negNormal = normal;
            negNormal.neg = !negNormal.neg;
            VInstr sel;
            sel.op = VOp::SelPred;
            sel.dst.index = define(inst.result);
            sel.dst.writemask = mask;
            sel.selPerLane = false;
            sel.srcs[0] = tempSrc(isNeg);
            sel.srcs[0].swizzle = {0, 0, 0, 0};
            sel.srcs[1] = normal;
            sel.srcs[2] = negNormal;
            program_.instrs.push_back(sel);
            return;
        }

        if (profile_ != GeneralProfile::Fragment) {
            program_.diagnostics.push_back(
                "nv40-general: faceforward requires an FP or VP value of width 1..4; refusing");
            program_.loweringFailed = true;
            return;
        }

        const int selected = newVReg();
        // Measured shape: default -N; width-specific dot(I, Ng) to CC.x;
        // commit N only under LT.x. In particular, a zero dot keeps -N.
        VInstr initial;
        initial.op = VOp::Mov;
        initial.dst.index = selected;
        initial.dst.writemask = mask;
        initial.srcs[0] = normal;
        // Toggle: if N already means -x, the default -N must mean +x.
        initial.srcs[0].neg = !initial.srcs[0].neg;
        program_.instrs.push_back(initial);

        VInstr dot;
        dot.op = width == 1 ? VOp::Mul : dotReductionOp(width);
        dot.dst.none = true;
        dot.dst.writemask = 0x1;
        dot.srcs[0] = resolve(inst.operands[1]);
        dot.srcs[1] = resolve(inst.operands[2]);
        dot.ccUpdate = true;
        program_.instrs.push_back(dot);

        VInstr commit;
        commit.op = VOp::Mov;
        commit.dst.index = selected;
        commit.dst.writemask = mask;
        commit.srcs[0] = normal;
        commit.predicate = NVFX_COND_LT;
        commit.predicateSwizzle = {0, 0, 0, 0};
        program_.instrs.push_back(commit);

        // Keep the conditional multiwriter private. The generic output-store
        // fold may redirect the final producer; redirecting only the LT write
        // would leave the default arm outside the output register.
        VInstr result;
        result.op = VOp::Mov;
        result.dst.index = define(inst.result);
        result.dst.writemask = mask;
        result.srcs[0] = tempSrc(selected);
        program_.instrs.push_back(result);
    }

    void lowerVertexRefract(const IRInstruction& inst)
    {
        const int width = inst.resultType.componentCount();
        if (inst.operands.size() != 3 || inst.result == InvalidIRValue ||
            width < 1 || width > 4) {
            program_.diagnostics.push_back(
                "nv40-general: VP refract requires width 1..4; refusing");
            program_.loweringFailed = true;
            return;
        }
        const VSrc incident = resolve(inst.operands[0]);
        const VSrc normal = resolve(inst.operands[1]);
        const VSrc eta = resolve(inst.operands[2]);
        VSrc negativeIncident = incident;
        negativeIncident.neg = !negativeIncident.neg;
        const int t = newVReg();
        auto lane = [&](uint8_t component) {
            VSrc value = tempSrc(t);
            value.swizzle = {component, component, component, component};
            return value;
        };

        // Match the established compiler's d = dot(N, -I), preserving selected source lanes.
        if (width == 1) {
            VInstr prod;
            prod.op = VOp::Mul;
            prod.dst.index = t;
            prod.dst.writemask = 0x1;
            prod.srcs[0] = normal;
            prod.srcs[1] = negativeIncident;
            program_.instrs.push_back(prod);
        } else if (width == 2) {
            emitVertexDot2(normal, negativeIncident, t);
        } else {
            VInstr dot;
            dot.op = width == 4 ? VOp::Dp4 : VOp::Dp3;
            dot.dst.index = t;
            dot.dst.writemask = 0x1;
            dot.srcs[0] = normal;
            dot.srcs[1] = negativeIncident;
            program_.instrs.push_back(dot);
        }

        VInstr complement;
        complement.op = VOp::Mad;
        complement.dst.index = t;
        complement.dst.writemask = 0x4;
        complement.srcs[0] = lane(0);
        complement.srcs[0].neg = true;
        complement.srcs[1] = lane(0);
        complement.srcs[2] = floatLit(1.0f);
        program_.instrs.push_back(complement);

        VInstr etaSquared;
        etaSquared.op = VOp::Mul;
        etaSquared.dst.index = t;
        etaSquared.dst.writemask = 0x2;
        // resolve() already broadcasts eta's selected scalar lane.
        etaSquared.srcs[0] = eta;
        etaSquared.srcs[1] = eta;
        program_.instrs.push_back(etaSquared);

        VInstr q;
        q.op = VOp::Mul;
        q.dst.index = t;
        q.dst.writemask = 0x2;
        q.srcs[0] = lane(1);
        q.srcs[1] = lane(2);
        program_.instrs.push_back(q);

        VInstr k;
        k.op = VOp::Add;
        k.dst.index = t;
        k.dst.writemask = 0x4;
        k.srcs[0] = floatLit(1.0f);
        k.srcs[1] = lane(1);
        k.srcs[1].neg = true;
        program_.instrs.push_back(k);

        VInstr root;
        root.op = VOp::Rsq;
        root.dst.index = t;
        root.dst.writemask = 0x4;
        root.srcs[0] = lane(2);
        root.srcs[0].abs = true;
        program_.instrs.push_back(root);
        root.op = VOp::Rcp;
        root.srcs[0] = lane(2);
        program_.instrs.push_back(root);

        VInstr coefficient;
        coefficient.op = VOp::Mad;
        coefficient.dst.index = t;
        coefficient.dst.writemask = 0x4;
        coefficient.srcs[0] = lane(0);
        coefficient.srcs[1] = eta;
        coefficient.srcs[2] = lane(2);
        coefficient.srcs[2].neg = true;
        program_.instrs.push_back(coefficient);

        const int result = define(inst.result);
        const int mask = componentMaskForWidth(width);
        VInstr projection;
        projection.op = VOp::Mul;
        projection.dst.index = result;
        projection.dst.writemask = mask;
        projection.srcs[0] = lane(2);
        projection.srcs[1] = normal;
        program_.instrs.push_back(projection);

        VInstr combine;
        combine.op = VOp::Mad;
        combine.dst.index = result;
        combine.dst.writemask = mask;
        combine.srcs[0] = eta;
        combine.srcs[1] = incident;
        combine.srcs[2] = tempSrc(result);
        program_.instrs.push_back(combine);

        // The established compiler keeps only k > 0, including equality in the zero arm.
        VInstr guard;
        guard.op = VOp::Sgt;
        guard.dst.index = t;
        guard.dst.writemask = 0x1;
        guard.srcs[0] = lane(1);
        guard.srcs[0].neg = true;
        guard.srcs[1] = floatLit(-1.0f);
        program_.instrs.push_back(guard);

        VInstr select;
        select.op = VOp::Mul;
        select.dst.index = result;
        select.dst.writemask = mask;
        select.srcs[0] = tempSrc(result);
        select.srcs[1] = lane(0);
        program_.instrs.push_back(select);
    }

    // refract(I, N, eta):
    //   d = dot(N, I);  k = 1 - eta^2 * (1 - d^2)
    //   q = eta^2 * (1 - d^2)
    //   result = (q < 1) ? eta*I - (eta*d + sqrt(|k|)) * N : 0
    // The established compiler uses strict SGT(-q,-1), zeroing the exact boundary.
    //
    // The zero arm is resolved with the ARITHMETIC select - deliberately,
    // as the control-flow note's provably-finite opt-in: sqrt is taken of
    // |k| (abs modifier), so the "untaken" arm's value is finite for every
    // input and 0*finite cannot contaminate the blend the way 0*NaN would.
    // That is the whole reason the |k| is there.
    void lowerRefract(const IRInstruction& inst)
    {
        if (profile_ == GeneralProfile::Vertex) {
            lowerVertexRefract(inst);
            return;
        }
        if (profile_ != GeneralProfile::Fragment ||
            inst.operands.size() < 3 || inst.result == InvalidIRValue) {
            program_.diagnostics.push_back(
                "nv40-general: only FP refract lowering is supported; refusing");
            program_.loweringFailed = true;
            return;
        }
        const int width = inst.resultType.componentCount();
        if (width < 1 || width > 4) {
            program_.diagnostics.push_back(
                "nv40-general: FP refract requires width 1..4; refusing");
            program_.loweringFailed = true;
            return;
        }
        const int mask = componentMaskForWidth(width);

        const VSrc I   = resolve(inst.operands[0]);
        const VSrc N   = resolve(inst.operands[1]);
        const VSrc eta = resolve(inst.operands[2]);
        // resolve already broadcasts the selected scalar lane and retains
        // its modifiers. Forcing xxxx here reads a.x for an eta such as a.w.
        const bool constantEta = eta.kind == VSrcKind::Literal;

        // t.x = d = dot(N, I); t.y = 1 - d^2; t.z = eta^2; t.w = k
        const int t = newVReg();
        VInstr dot;
        dot.op = width == 1 ? VOp::Mul : dotReductionOp(width);
        dot.dst.index = t;
        dot.dst.writemask = 0x1;
        dot.srcs[0] = N;
        dot.srcs[1] = I;
        program_.instrs.push_back(dot);

        VInstr oneMinusD2;
        oneMinusD2.op = VOp::Mad;
        oneMinusD2.dst.index = t;
        oneMinusD2.dst.writemask = 0x2;
        oneMinusD2.srcs[0] = tempSrc(t);
        oneMinusD2.srcs[0].swizzle = {0, 0, 0, 0};
        oneMinusD2.srcs[0].neg = true;
        oneMinusD2.srcs[1] = tempSrc(t);
        oneMinusD2.srcs[1].swizzle = {0, 0, 0, 0};
        oneMinusD2.srcs[2] = floatLit(1.0f);
        program_.instrs.push_back(oneMinusD2);

        VInstr eta2;
        eta2.op = VOp::Mul;
        eta2.dst.index = t;
        eta2.dst.writemask = 0x4;
        eta2.srcs[0] = eta;
        eta2.srcs[1] = eta;
        program_.instrs.push_back(eta2);

        VInstr k;
        k.op = VOp::Mad;
        k.dst.index = t;
        k.dst.writemask = 0x8;
        k.srcs[0] = tempSrc(t);
        k.srcs[0].swizzle = {2, 2, 2, 2};
        k.srcs[0].neg = true;
        k.srcs[1] = tempSrc(t);
        k.srcs[1].swizzle = {1, 1, 1, 1};
        k.srcs[2] = floatLit(1.0f);
        program_.instrs.push_back(k);

        // Retain the existing fused k calculation for the root. For runtime
        // eta the established compiler tests the separately rounded q, not rounded 1-k.
        // Constant eta instead uses SGT(k,0) and needs no extra product.
        if (!constantEta) {
            // eta^2 is dead after k, so its lane can now hold q.
            VInstr q;
            q.op = VOp::Mul;
            q.dst.index = t;
            q.dst.writemask = 0x4;
            q.srcs[0] = tempSrc(t);
            q.srcs[0].swizzle = {2, 2, 2, 2};
            q.srcs[1] = tempSrc(t);
            q.srcs[1].swizzle = {1, 1, 1, 1};
            program_.instrs.push_back(q);
        }

        // s.y = sqrt(|k|); s.z = eta*d + sqrt(|k|). Refract uses
        // abs on BOTH root operands: k may be negative before the TIR
        // selection below. A single root avoids composing RSQ/RCP errors.
        // Constant-eta output-scale folding is a separate transformation.
        const int s = newVReg();
        VInstr sq;
        sq.op = VOp::DivSqrt;
        sq.dst.index = s;
        sq.dst.writemask = 0x2;
        sq.srcs[0] = tempSrc(t);
        sq.srcs[0].swizzle = {3, 3, 3, 3};
        sq.srcs[0].abs = true;
        sq.srcs[1] = sq.srcs[0];
        program_.instrs.push_back(sq);

        VInstr coef;
        coef.op = VOp::Mad;
        coef.dst.index = s;
        coef.dst.writemask = 0x4;
        coef.srcs[0] = eta;
        coef.srcs[1] = tempSrc(t);
        coef.srcs[1].swizzle = {0, 0, 0, 0};
        coef.srcs[2] = tempSrc(s);
        coef.srcs[2].swizzle = {1, 1, 1, 1};
        program_.instrs.push_back(coef);

        // r = eta*I - coef*N   (finite for all inputs)
        const int result = define(inst.result);
        VInstr etaI;
        etaI.op = VOp::Mul;
        etaI.dst.index = result;
        etaI.dst.writemask = mask;
        etaI.srcs[0] = I;
        etaI.srcs[1] = eta;
        program_.instrs.push_back(etaI);

        VInstr subN;
        subN.op = VOp::Mad;
        subN.dst.index = result;
        subN.dst.writemask = mask;
        subN.srcs[0] = N;
        subN.srcs[0].neg = true;
        subN.srcs[1] = tempSrc(s);
        subN.srcs[1].swizzle = {2, 2, 2, 2};
        subN.srcs[2] = tempSrc(result);
        program_.instrs.push_back(subN);

        // c = (k > 0) for constant eta, (-q > -1) otherwise; result = r*c.
        // Both measured reference forms zero the exact boundary, unlike k<0.
        VInstr cmp;
        cmp.op = VOp::Sgt;
        cmp.dst.index = s;
        cmp.dst.writemask = 0x8;
        cmp.srcs[0] = tempSrc(t);
        cmp.srcs[0].swizzle = constantEta ? std::array<uint8_t, 4>{3, 3, 3, 3}
                                        : std::array<uint8_t, 4>{2, 2, 2, 2};
        cmp.srcs[0].neg = !constantEta;
        cmp.srcs[1] = floatLit(constantEta ? 0.0f : -1.0f);
        program_.instrs.push_back(cmp);

        VInstr blend;
        blend.op = VOp::Mul;
        blend.dst.index = result;
        blend.dst.writemask = mask;
        blend.srcs[0] = tempSrc(result);
        blend.srcs[1] = tempSrc(s);
        blend.srcs[1].swizzle = {3, 3, 3, 3};
        program_.instrs.push_back(blend);
    }

    // TXD's derivatives come from a temp or from the instruction's one
    // constant block: the established compiler copies a varying first, also
    // when the coordinate reads the same one.  Two derivatives of one varying
    // share the copy, two literals share the block.
    void stageDerivatives(VInstr& vi)
    {
        const auto constant = [](const VSrc& s) {
            return s.kind == VSrcKind::Uniform || s.kind == VSrcKind::Literal;
        };
        const auto sameBlock = [](const VSrc& a, const VSrc& b) {
            if (a.kind != b.kind) return false;
            return a.kind == VSrcKind::Uniform
                ? a.index == b.index
                : std::memcmp(a.literal.data(), b.literal.data(), sizeof(a.literal)) == 0;
        };
        VSrc& dx = vi.srcs[1];
        VSrc& dy = vi.srcs[2];
        if (dx.kind == VSrcKind::Literal && dy.kind == VSrcKind::Literal) {
            std::array<float, 4> block{};
            for (int lane = 0; lane < 2; ++lane) {
                block[lane] = dx.literal[dx.swizzle[lane]];
                block[2 + lane] = dy.literal[dy.swizzle[lane]];
            }
            dx.literal = dy.literal = block;
            dx.literalLanes = dy.literalLanes = 4;
            dx.swizzle = {0, 1, 1, 1};
            dy.swizzle = {2, 3, 3, 3};
        }
        const bool coordConstant = constant(vi.srcs[0]);
        const auto staged = [&](const VSrc& s, const VSrc* held) {
            return s.kind == VSrcKind::Input ||
                   (constant(s) && ((coordConstant && !sameBlock(s, vi.srcs[0])) ||
                                    (held && constant(*held) && !sameBlock(s, *held))));
        };
        const auto copy = [&](std::initializer_list<VSrc*> readers) {
            VInstr mov;
            mov.op = VOp::Mov;
            mov.dst.index = newVReg();
            mov.dst.writemask = 0;
            mov.srcs[0] = **readers.begin();
            mov.srcs[0].neg = mov.srcs[0].abs = false;
            mov.srcs[0].swizzle = {0, 1, 2, 3};
            for (VSrc* reader : readers) {
                mov.dst.writemask |= (1 << reader->swizzle[0]) | (1 << reader->swizzle[1]);
                VSrc temp = tempSrc(mov.dst.index);
                temp.swizzle = reader->swizzle;
                for (int lane = 2; lane < 4; ++lane) temp.swizzle[lane] = temp.swizzle[1];
                temp.neg = reader->neg;
                temp.abs = reader->abs;
                *reader = temp;
            }
            program_.instrs.push_back(mov);
        };
        const bool both = dx.kind == dy.kind &&
            (dx.kind == VSrcKind::Input ? dx.index == dy.index
                                        : constant(dx) && sameBlock(dx, dy));
        if (both && staged(dx, nullptr)) {
            copy({&dx, &dy});
            return;
        }
        if (staged(dx, nullptr)) copy({&dx});
        if (staged(dy, &dx)) copy({&dy});
    }

    // TXP (projective-texture-fetch) is TEX with the coordinate's last lane as the
    // divisor: the established compiler reads the coordinate exactly as TEX does (the
    // varying with its swizzle, or the producing temp), writes the consumed
    // lanes, and converts at the store for a half output.  One opcode, same
    // body; every place that special-cases Tex treats Txp the same way.
    void lowerTex(const IRInstruction& inst, VOp op = VOp::Tex)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        if (profile_ == GeneralProfile::Vertex) {
            lowerVpFetch(inst, op);
            return;
        }
        VInstr vi;
        vi.op = op;
        vi.dst.index = define(inst.result);
        vi.dst.writemask = op == VOp::Txp
            ? consumedLanes(inst.result, componentMask(inst.resultType))
            : componentMask(inst.resultType);
        if (profile_ == GeneralProfile::Fragment &&
            (inst.resultType.elementType == IRType::Float16 ||
             inst.resultType.baseType == IRType::Float16)) {
            vi.dst.fp16 = true;
            vi.fpPrecisionOverride = 0;
            program_.vregToFp16[vi.dst.index] = true;
        }
        vi.srcs[0] = resolve(inst.operands[1]);
        if (op == VOp::TexGrad &&
            (inst.operands.size() != 4 || operandWidth(inst.operands[1]) != 2 ||
             operandWidth(inst.operands[2]) != 2 || operandWidth(inst.operands[3]) != 2 ||
             (samplerType_[inst.operands[0]] != IRType::Sampler2D &&
              samplerType_[inst.operands[0]] != IRType::SamplerGeneric))) {
            program_.diagnostics.push_back(
                "nv40-general: a fetch with derivatives needs a sampler2D and float2 "
                "operands; refusing");
            program_.loweringFailed = true;
            return;
        }
        if (op == VOp::TexGrad) {
            vi.srcs[1] = resolve(inst.operands[2]);
            vi.srcs[2] = resolve(inst.operands[3]);
            for (const VSrc& src : vi.srcs)
                if (src.kind == VSrcKind::None)
                    return;   // resolve() has refused
            stageDerivatives(vi);
        }
        if (op == VOp::TexBias || op == VOp::TexLod) {
            // The second source is the bias or the LOD, read from its x lane:
            // the established compiler passes the coordinate again swizzled
            // .w (TXLR R0, f[TEX0], f[TEX0].w).  Without it the instruction
            // reads R0.x.  Measured with every sampler type and a float4 or
            // a repeated scalar coordinate.  For a swizzled varying or a
            // scalar the established compiler reads the w of the register
            // itself; here it is the w of the coordinate as written.
            const int coordWidth = operandWidth(inst.operands[1]);
            const IRType st = samplerType_[inst.operands[0]];
            const bool supportedSampler =
                st == IRType::Sampler1D || st == IRType::Sampler2D || st == IRType::SamplerGeneric ||
                st == IRType::Sampler3D || st == IRType::SamplerCube ||
                st == IRType::SamplerRect;
            if ((coordWidth != 4 && coordWidth != 1) || !supportedSampler) {
                program_.diagnostics.push_back(
                    std::string("nv40-general: fragment ") +
                    (op == VOp::TexBias ? "bias" : "lod") +
                    " fetch needs a float4 coordinate; refusing");
                program_.loweringFailed = true;
                return;
            }
            if (vi.srcs[0].kind == VSrcKind::None)
                return;   // resolve() has refused
            vi.srcs[1] = vi.srcs[0];
            for (int lane = 0; lane < 4; ++lane)
                vi.srcs[1].swizzle[lane] = vi.srcs[0].swizzle[3];
        }
        if (op == VOp::Txp && operandWidth(inst.operands[1]) == 3) {
            if (samplerType_[inst.operands[0]] == IRType::Sampler1D) {
                // Measured on the established compiler: 1D projective fetch
                // with a float3 coordinate reads .xyyz (x coord, y depth ref,
                // z divisor in w).
                const uint8_t x = vi.srcs[0].swizzle[0];
                const uint8_t y = vi.srcs[0].swizzle[1];
                const uint8_t z = vi.srcs[0].swizzle[2];
                vi.srcs[0].swizzle[0] = x;
                vi.srcs[0].swizzle[1] = y;
                vi.srcs[0].swizzle[2] = y;
                vi.srcs[0].swizzle[3] = z;
            } else {
                // TXP divides by source W.  A float3 coordinate in a temp or a
                // constant has no w of its own (the temp's w is unwritten, the
                // literal block pads it with zero), so the established compiler reads it
                // as .xyzz - the divisor is the logical z (review,
                // build/review-txp-probes).  A varying's resolve() already
                // arrives with its last lane smeared; this makes every width-3
                // source read the same way.
                vi.srcs[0].swizzle[3] = vi.srcs[0].swizzle[2];
            }
        }
        const auto unitIt = samplerUnit_.find(inst.operands[0]);
        if (unitIt == samplerUnit_.end()) {
            // Defaulting to 0 here is what made every sampler read the first
            // texture: the old code could not tell "unit 0" from "no idea".
            program_.diagnostics.push_back(
                "nv40-general: tex fetch whose sampler operand %" +
                std::to_string(inst.operands[0]) +
                " does not name a known sampler; refusing rather than "
                "defaulting to texture unit 0");
            program_.loweringFailed = true;
            return;
        }
        vi.texUnit = unitIt->second;
        if (vi.texUnit < 0 || vi.texUnit >= 16) {
            program_.diagnostics.push_back(
                "nv40-general: surviving fetch has no valid texture unit; refusing");
            program_.loweringFailed = true;
            return;
        }
        if (samplerType_[inst.operands[0]] == IRType::Sampler1D &&
            valueWidthOf(inst.operands[1]) > 1 && op != VOp::TexBias && op != VOp::TexLod &&
            !(op == VOp::Txp && valueWidthOf(inst.operands[1]) == 3)) {
            // tex1D's two logical coordinates occupy hardware xx and yy:
            // the established compiler emits xxyy, including for float3/4 overloads.
            // Compose with the resolved source (e.g. wz becomes wwzz),
            // preserving both the coordinate and the depth reference.
            const int x = vi.srcs[0].swizzle[0];
            const int y = vi.srcs[0].swizzle[1];
            vi.srcs[0].swizzle[0] = x;
            vi.srcs[0].swizzle[1] = x;
            vi.srcs[0].swizzle[2] = y;
            vi.srcs[0].swizzle[3] = y;
        }
        // A float or half fetch is prec=0 (the established compiler emits
        // `TEXR H0` for a half-typed fetch: fp16 destination, fp32 fetch),
        // while a fixed-typed fetch (x1..x4tex*) carries prec=2 (FX12).
        // Pinned as an explicit override so the half-temporary pass leaves
        // the fetch precision alone.
        if (profile_ == GeneralProfile::Fragment)
            vi.fpPrecisionOverride = inst.texFixedResult
                ? NVFX_FP_PRECISION_FX12 : NVFX_FP_PRECISION_FP32;
        program_.instrs.push_back(vi);
    }

    // A float4 construction is left to lowerVpFetch only where every lane
    // TXL reads can be named from the operands: its one consumer is the
    // coordinate of a vertex tex2Dbias / tex2Dlod, and the operand widths
    // are known and fill the four lanes.  Anything else lowers as usual and
    // the fetch reads the built register in place.
    bool deferVpLodCoordConstruct(const IRInstruction& inst)
    {
        if (profile_ != GeneralProfile::Vertex || inst.result == InvalidIRValue ||
            inst.resultType.componentCount() != 4 || inst.operands.empty() ||
            inst.operands.size() > 4)
            return false;
        const auto uses = useCount_.find(inst.result);
        if (uses == useCount_.end() || uses->second != 1)
            return false;
        bool feedsLodFetch = false;
        for (const auto& block : entry_.blocks) {
            if (!block) continue;
            for (const auto& use : block->instructions) {
                if (use && (use->op == IROp::TexSampleBias ||
                            use->op == IROp::TexSampleLod) &&
                    use->operands.size() >= 2 &&
                    use->operands[0] != inst.result &&
                    use->operands[1] == inst.result)
                    feedsLodFetch = true;
            }
        }
        if (!feedsLodFetch)
            return false;
        int total = 0;
        for (IRValueID operand : inst.operands) {
            const int w = valueWidthOf(operand);
            if (w < 1 || w > 4)
                return false;
            total += w;
        }
        if (total != 4)
            return false;
        vpLodCoordConstructs_.insert(inst.result);
        return true;
    }

    // VERTEX TEXTURE FETCH.  The vertex unit has one fetch, TXL, which
    // reads the coordinate AND an explicit LOD from ONE source register.
    // Measured on the established compiler (sce_vp_rsx) for every shape below:
    //
    //   sampler      coordinate lanes   LOD lane   TXL source swizzle
    //   1D           x                  y          xxxy
    //   2D, RECT     xy                 z          xyxz
    //   CUBE         xyz                w          xyzw
    //
    // A plain fetch (tex1D, tex2D, texRECT, texCUBE) samples LOD 0: the
    // coordinate is copied into a temp - or used in place when it already
    // is one, written by its own producer and read by nothing else - SFL
    // zeroes the LOD lane, and TXL reads the temp.  SFL's operands are
    // read by nothing; the established compiler names the INPUT or CONST register
    // the coordinate came from with .xxxx (x even for a .zw coordinate),
    // and the temp itself otherwise, and the bytes show it.
    //
    // tex2Dbias and tex2Dlod are the same instruction: the coordinate's
    // fourth lane IS the LOD, there is no vertex bias.  A float4 held in
    // one register is read in place as .xyxw.  A float4 the program
    // constructs for the fetch is packed instead - x and y into a temp's
    // xy, the LOD into its z, whatever the constructor put in z dropped -
    // and read .xyxz, the shape the established compiler emits for both.
    //
    // Refused by name: tex2Dproj (the established compiler divides by the
    // coordinate's x, not its w, a result we will not reproduce), tex3D
    // (the established compiler has no vertex overload), and the unmeasured
    // shadow-compare coordinates (tex2D float3, tex1D float2).
    void lowerVpFetch(const IRInstruction& inst, VOp op)
    {
        const auto refuse = [&](const std::string& why) {
            program_.diagnostics.push_back("nv40-general-vp: " + why + "; refusing");
            program_.loweringFailed = true;
        };
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue) return;
        if (op == VOp::Txp) {
            const auto stIt = samplerType_.find(inst.operands[0]);
            const IRType st = stIt == samplerType_.end() ? IRType::Sampler2D : stIt->second;
            refuse(std::string("vertex texture fetch ") +
                   (st == IRType::Sampler1D ? "tex1Dproj" : st == IRType::Sampler3D ? "tex3Dproj" :
                    st == IRType::SamplerCube ? "texCUBEproj" : st == IRType::SamplerRect ? "texRECTproj" : "tex2Dproj") +
                   " is not supported");
            return;
        }
        const IRValueID sampler = inst.operands[0];
        const IRValueID coord = inst.operands[1];
        const auto unitIt = samplerUnit_.find(sampler);
        if (unitIt == samplerUnit_.end()) {
            refuse("tex fetch whose sampler operand %" + std::to_string(sampler) +
                   " does not name a known sampler");
            return;
        }
        if (unitIt->second < 0 || unitIt->second > 3) {
            refuse("surviving vertex fetch has no valid texture unit");
            return;
        }
        int lanes = 0;
        std::array<uint8_t, 4> shape = {0, 1, 0, 2};
        switch (samplerType_[sampler]) {
        case IRType::Sampler1D:
            lanes = 1;
            shape = {0, 0, 0, 1};
            break;
        // Semantic conversion restricts generic resources to measured 2D
        // fetches; retain their declared generic type for reflection.
        case IRType::SamplerGeneric:
        case IRType::Sampler2D:
        case IRType::SamplerRect:
            lanes = 2;
            shape = {0, 1, 0, 2};
            break;
        case IRType::SamplerCube:
            lanes = 3;
            shape = {0, 1, 2, 3};
            break;
        case IRType::Sampler3D:
            refuse("vertex texture fetch from a sampler3D (tex3D) is not supported");
            return;
        default:
            refuse("vertex texture fetch from an unsupported sampler type");
            return;
        }
        const bool explicitLod = op == VOp::TexBias || op == VOp::Txl;
        const int coordWidth = valueWidthOf(coord);
        if (!explicitLod && coordWidth > lanes) {
            refuse("vertex texture fetch with a shadow-compare coordinate (" +
                   std::to_string(coordWidth) + " lanes for a " +
                   std::to_string(lanes) + "-lane sampler) is not supported");
            return;
        }
        if (explicitLod && lanes != 2) {
            refuse(std::string("vertex texture fetch with a bias or LOD from a ") +
                   (lanes == 1 ? "sampler1D" : "samplerCUBE") + " is not supported");
            return;
        }
        if (coordWidth != (explicitLod ? 4 : lanes)) {
            refuse("vertex texture fetch coordinate has " +
                   std::to_string(coordWidth) + " lanes where " +
                   std::to_string(explicitLod ? 4 : lanes) + " are expected");
            return;
        }

        VInstr txl;
        txl.op = VOp::Txl;
        txl.texUnit = unitIt->second;
        if (!explicitLod) {
            const VSrc c = resolve(coord);
            if (c.kind == VSrcKind::None)
                return;   // resolve() has refused
            const auto regIt = program_.valueToVReg.find(coord);
            const auto usesIt = useCount_.find(coord);
            bool inPlace = c.kind == VSrcKind::Temp && !c.neg && !c.abs &&
                           regIt != program_.valueToVReg.end() &&
                           c.index == regIt->second &&
                           usesIt != useCount_.end() && usesIt->second == 1;
            for (int j = 0; inPlace && j < lanes; ++j)
                inPlace = c.swizzle[j] == j;
            const int temp = inPlace ? c.index : newVReg();
            if (!inPlace) {
                VInstr mov;
                mov.op = VOp::Mov;
                mov.dst.index = temp;
                mov.dst.writemask = (1 << lanes) - 1;
                mov.srcs[0] = c;
                for (int j = lanes; j < 4; ++j)
                    mov.srcs[0].swizzle[j] = c.swizzle[0];
                program_.instrs.push_back(mov);
            }
            VSrc named = tempSrc(temp);
            if (c.kind == VSrcKind::Input ||
                (c.kind == VSrcKind::Uniform && !c.relative)) {
                named = c;
                named.neg = false;
                named.abs = false;
            }
            named.swizzle = {0, 0, 0, 0};
            VInstr sfl;
            sfl.op = VOp::Sfl;
            sfl.dst.index = temp;
            sfl.dst.writemask = 1 << lanes;
            sfl.srcs[0] = named;
            sfl.srcs[1] = named;
            program_.instrs.push_back(sfl);
            txl.srcs[0] = tempSrc(temp);
            txl.srcs[0].swizzle = shape;
        } else if (vpLodCoordConstructs_.count(coord)) {
            const IRInstruction* def = definitionOf(coord);
            if (!def) {
                refuse("vertex texture fetch coordinate construction vanished");
                return;
            }
            // Which operand, and which of its components, fills each lane.
            std::array<std::pair<IRValueID, int>, 4> lane{};
            int off = 0;
            for (IRValueID operand : def->operands) {
                const int w = valueWidthOf(operand);
                for (int j = 0; j < w && off < 4; ++j)
                    lane[static_cast<size_t>(off++)] = {operand, j};
            }
            const auto laneSrc = [&](size_t l) {
                VSrc s = resolve(lane[l].first);
                const uint8_t pick = s.swizzle[static_cast<size_t>(lane[l].second)];
                s.swizzle = {pick, pick, pick, pick};
                return s;
            };
            const int temp = newVReg();
            if (lane[0].first == lane[1].first) {
                VInstr mov;
                mov.op = VOp::Mov;
                mov.dst.index = temp;
                mov.dst.writemask = 0x3;
                mov.srcs[0] = resolve(lane[0].first);
                const std::array<uint8_t, 4> sw = mov.srcs[0].swizzle;
                const uint8_t x = sw[static_cast<size_t>(lane[0].second)];
                const uint8_t y = sw[static_cast<size_t>(lane[1].second)];
                mov.srcs[0].swizzle = {x, y, x, x};
                program_.instrs.push_back(mov);
            } else {
                for (size_t l = 0; l < 2; ++l) {
                    VInstr mov;
                    mov.op = VOp::Mov;
                    mov.dst.index = temp;
                    mov.dst.writemask = 1 << l;
                    mov.srcs[0] = laneSrc(l);
                    program_.instrs.push_back(mov);
                }
            }
            VInstr lod;
            lod.op = VOp::Mov;
            lod.dst.index = temp;
            lod.dst.writemask = 0x4;
            lod.srcs[0] = laneSrc(3);
            program_.instrs.push_back(lod);
            txl.srcs[0] = tempSrc(temp);
            txl.srcs[0].swizzle = shape;
        } else {
            VSrc c = resolve(coord);
            if (c.kind == VSrcKind::None)
                return;   // resolve() has refused
            const std::array<uint8_t, 4> sw = c.swizzle;
            c.swizzle = {sw[0], sw[1], sw[0], sw[3]};
            txl.srcs[0] = c;
        }
        txl.dst.index = define(inst.result);
        // The consumed lanes only, as the established compiler writes them (.yw for a
        // fetch read as .wy).
        txl.dst.writemask = consumedLanes(inst.result, componentMask(inst.resultType));
        program_.instrs.push_back(txl);
    }

    void lowerLit(const IRInstruction& inst)
    {
        if (inst.operands.size() < 3 || inst.result == InvalidIRValue) return;

        if (profile_ == GeneralProfile::Fragment) {
            int dstReg = define(inst.result);
            VSrc ndotl = resolve(inst.operands[0]);

            if (isLiteralZero(inst.operands[2])) {
                // Zero-exponent fast path: 3 instructions, never reads p.y (ndoth) to avoid NaN
                VInstr mov;
                mov.op = VOp::Mov;
                mov.dst.index = dstReg;
                mov.dst.writemask = 0x1; // x
                mov.srcs[0] = ndotl;
                program_.instrs.push_back(mov);

                VInstr maxInst;
                maxInst.op = VOp::Max;
                maxInst.dst.index = dstReg;
                maxInst.dst.writemask = 0x2; // y
                VSrc s0;
                s0.kind = VSrcKind::Temp;
                s0.index = dstReg;
                s0.swizzle = {0, 0, 0, 0}; // xxxx
                maxInst.srcs[0] = s0;
                maxInst.srcs[1] = floatLit(0.0f);
                program_.instrs.push_back(maxInst);

                VInstr litInst;
                litInst.op = VOp::Lit;
                litInst.dst.index = dstReg;
                litInst.dst.writemask = componentMask(inst.resultType);
                VSrc litSrc;
                litSrc.kind = VSrcKind::Temp;
                litSrc.index = dstReg;
                litSrc.swizzle = {0, 1, 2, 2}; // xyzz
                litInst.srcs[0] = litSrc;
                program_.instrs.push_back(litInst);
                return;
            }

            // General path: 6 instructions ending in LITEX2 (opcode 0x3C)
            int tempReg = newVReg();
            VSrc ndoth = resolve(inst.operands[1]);
            VSrc m = resolve(inst.operands[2]);

            // 1. MOV dst.x, ndotl
            VInstr mov;
            mov.op = VOp::Mov;
            mov.dst.index = dstReg;
            mov.dst.writemask = 0x1; // x
            mov.srcs[0] = ndotl;
            program_.instrs.push_back(mov);

            // 2. MAX dst.y, ndotl, 0.0
            VInstr maxL;
            maxL.op = VOp::Max;
            maxL.dst.index = dstReg;
            maxL.dst.writemask = 0x2; // y
            maxL.srcs[0] = ndotl;
            maxL.srcs[0].swizzle = {ndotl.swizzle[0], ndotl.swizzle[0], ndotl.swizzle[0], ndotl.swizzle[0]};
            maxL.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(maxL);

            // 3. MAX temp.x, ndoth, 0.0
            VInstr maxH;
            maxH.op = VOp::Max;
            maxH.dst.index = tempReg;
            maxH.dst.writemask = 0x1; // x
            maxH.srcs[0] = ndoth;
            maxH.srcs[0].swizzle = {ndoth.swizzle[0], ndoth.swizzle[0], ndoth.swizzle[0], ndoth.swizzle[0]};
            maxH.srcs[1] = floatLit(0.0f);
            program_.instrs.push_back(maxH);

            // 4. LG2 temp.y, temp.x
            VInstr lg2;
            lg2.op = VOp::Lg2;
            lg2.dst.index = tempReg;
            lg2.dst.writemask = 0x2; // y
            VSrc tempX;
            tempX.kind = VSrcKind::Temp;
            tempX.index = tempReg;
            tempX.swizzle = {0, 0, 0, 0};
            lg2.srcs[0] = tempX;
            program_.instrs.push_back(lg2);

            // 5. MUL dst.z, m, temp.y
            VInstr mul;
            mul.op = VOp::Mul;
            mul.dst.index = dstReg;
            mul.dst.writemask = 0x4; // z
            mul.srcs[0] = m;
            mul.srcs[0].swizzle = {m.swizzle[0], m.swizzle[0], m.swizzle[0], m.swizzle[0]};
            VSrc tempY;
            tempY.kind = VSrcKind::Temp;
            tempY.index = tempReg;
            tempY.swizzle = {1, 1, 1, 1}; // yyyy
            mul.srcs[1] = tempY;
            program_.instrs.push_back(mul);

            // 6. LITEX2 dst, dst.xyzz
            VInstr litInst;
            litInst.op = VOp::Lit;
            litInst.dst.index = dstReg;
            litInst.dst.writemask = componentMask(inst.resultType);
            VSrc litSrc;
            litSrc.kind = VSrcKind::Temp;
            litSrc.index = dstReg;
            litSrc.swizzle = {0, 1, 2, 2}; // xyzz
            litInst.srcs[0] = litSrc;
            program_.instrs.push_back(litInst);
            return;
        }

        if (profile_ == GeneralProfile::Vertex) {
            int dstReg = define(inst.result);
            int tempReg = newVReg();
            VSrc ndotl = resolve(inst.operands[0]);
            VSrc ndoth = resolve(inst.operands[1]);
            VSrc m = resolve(inst.operands[2]);

            // Pack into tempReg: x=ndotl, y=ndoth, w=m
            VInstr movX;
            movX.op = VOp::Mov;
            movX.dst.index = tempReg;
            movX.dst.writemask = 0x1;
            movX.srcs[0] = ndotl;
            program_.instrs.push_back(movX);

            VInstr movY;
            movY.op = VOp::Mov;
            movY.dst.index = tempReg;
            movY.dst.writemask = 0x2;
            movY.srcs[0] = ndoth;
            program_.instrs.push_back(movY);

            VInstr movW;
            movW.op = VOp::Mov;
            movW.dst.index = tempReg;
            movW.dst.writemask = 0x8;
            movW.srcs[0] = m;
            program_.instrs.push_back(movW);

            VInstr litInst;
            litInst.op = VOp::Lit;
            litInst.dst.index = dstReg;
            litInst.dst.writemask = componentMask(inst.resultType);
            VSrc litSrc;
            litSrc.kind = VSrcKind::Temp;
            litSrc.index = tempReg;
            litSrc.swizzle = {0, 1, 2, 3};
            litInst.srcs[0] = litSrc;
            program_.instrs.push_back(litInst);
            return;
        }
    }

    bool isLiteralZero(IRValueID id) const
    {
        const IRValue* value = entry_.getValue(id);
        auto* constant = dynamic_cast<const IRConstant*>(value);
        if (!constant) return false;
        if (std::holds_alternative<float>(constant->value))
            return std::get<float>(constant->value) == 0.0f;
        if (std::holds_alternative<int32_t>(constant->value))
            return std::get<int32_t>(constant->value) == 0;
        if (std::holds_alternative<uint32_t>(constant->value))
            return std::get<uint32_t>(constant->value) == 0u;
        if (std::holds_alternative<bool>(constant->value))
            return !std::get<bool>(constant->value);
        return false;
    }

    void lowerCmpLE(const IRInstruction& inst)
    {
        if (inst.operands.size() < 2 || inst.result == InvalidIRValue)
            return;
        // Materialize the comparison, including x <= 0. Select consumes
        // this boolean through the same allocation-safe pseudo-op in both
        // stages; a raw-source shortcut discarded component swizzles.
        lowerBinary(inst, VOp::Sle);
    }

    // CF-1b: select(c, a, b) as a predicated write when the arms are
    // not provably finite.  Emitted as ONE SelPred pseudo-VInstr
    // (cond, thenVal, elseVal) that the FP emitter expands to
    //     MOV  dst, b            ; the default commits first
    //     MOVC CC.x, cond        ; OUT_NONE + COND_WRITE_ENABLE
    //     MOV  dst(NE.x), a      ; commits only where cond != 0
    // — the established compiler's shape for guarded idioms (measured:
    // SGTRC RC.x then RCPR R0.x(NE.x); ours sets CC with a separate
    // MOV rather than folding it into the comparison, a known
    // instruction-count divergence to revisit when branch shaders
    // become byte-comparable). Keep the condition-code write and use
    // inside one pseudo-op until after scheduling and allocation. VP
    // currently supports scalar conditions only. A vector condition as wide as the
    // result selects per lane - the established compiler's shape for a vector ?:
    // (measured: SGTRC HC.xyz, then a MOV gated on NE.xyz) - so CC is
    // written through the result's mask and each lane tests its own CC
    // lane.  Returns false for shapes it does not cover — the caller
    // refuses loudly.
    bool lowerSelectPredicated(const IRInstruction& inst)
    {
        if (inst.operands.size() < 3)
            return false;
        const int condWidth = valueWidthOf(inst.operands[0]);
        const bool perLane = condWidth > 1;
        if (perLane && condWidth != inst.resultType.componentCount())
            return false;
        VInstr sel;
        sel.op = VOp::SelPred;
        sel.selPerLane = perLane;
        sel.dst.index = define(inst.result);
        sel.dst.writemask = componentMask(inst.resultType);
        sel.srcs[0] = resolve(inst.operands[0]);
        if (!perLane) {
            // CC is written through writemask x; make every lane of
            // the source read the condition lane so the encoding does
            // not depend on where the producer left it.
            const uint8_t c = sel.srcs[0].swizzle[0];
            sel.srcs[0].swizzle = {c, c, c, c};
        }
        sel.srcs[1] = resolve(inst.operands[1]);
        sel.srcs[2] = resolve(inst.operands[2]);
        program_.instrs.push_back(sel);
        return true;
    }

    bool lowerSelectGeneral(const IRInstruction& inst)
    {
        if (inst.operands.size() < 3)
            return false;
        // Operands: (cond, a, b) = cond ? a : b.
        const int mask = componentMask(inst.resultType);
        // A SCALAR condition selecting vector arms is legal and common;
        // the comparison wrote only .x of its register, so reading the
        // condition with an identity swizzle would pull three
        // uninitialized lanes into the blend (found in review by a
        // scalar-cond/vec4-arms probe).  Broadcast width-1 conditions,
        // keep identity when the widths match, refuse anything else.
        const int condWidth = valueWidthOf(inst.operands[0]);
        const int resultWidth = inst.resultType.componentCount();
        if (condWidth != 1 && condWidth != resultWidth)
            return false;
        const int d = newVReg();
        VInstr sub;
        sub.op = VOp::Add;
        sub.dst.index = d;
        sub.dst.writemask = mask;
        sub.srcs[0] = resolve(inst.operands[1]);
        sub.srcs[1] = resolve(inst.operands[2]);
        sub.srcs[1].neg = !sub.srcs[1].neg;
        program_.instrs.push_back(sub);

        VInstr mad;
        mad.op = VOp::Mad;
        mad.dst.index = define(inst.result);
        mad.dst.writemask = mask;
        mad.srcs[0] = resolve(inst.operands[0]);
        if (condWidth == 1) {
            const uint8_t c = mad.srcs[0].swizzle[0];
            mad.srcs[0].swizzle = {c, c, c, c};
        }
        mad.srcs[1] = tempSrc(d);
        mad.srcs[2] = resolve(inst.operands[2]);
        program_.instrs.push_back(mad);
        return true;
    }

    void lowerSelect(const IRInstruction& inst)
    {
        if (inst.operands.size() < 3 || inst.result == InvalidIRValue)
            return;
        // A select must preserve the chosen arm exactly. Arithmetic blends
        // fail for non-finite untaken arms and for finite cancellation (1
        // versus 2^30). Keep default write, CC update, and conditional write
        // inside one pseudo-op until scheduling/allocation have completed.
        // This also preserves source swizzles for the old x <= 0 / zero-arm
        // case, whose separate MOVs forced all source lanes to x.
        if (lowerSelectPredicated(inst))
            return;
        program_.diagnostics.push_back(
            "nv40-general: select shape not covered by predicated lowering; refusing");
        program_.loweringFailed = true;
    }

    // In the half bank COLOR0 occupies H0, the low half of R0,
    // so EVERY writer of it is stamped HERE, while the allocator can
    // still act on it - the two folds below carry "this value is the
    // colour" in an outputPin and emit no dst.output instruction at all,
    // so the post-allocation stamp this replaces reached neither of them
    // and left the lane-by-lane fold writing fp32 into R0 with
    // outputFromH0 clear (half-output-staging).
    //
    // Marking the vreg as well as the destination is what makes a reader
    // of the colour resolve to an H source; allocatePhysicalTemps copies
    // vregToFp16 onto every temp source it rewrites.
    // A HALF-TYPED VALUE IS COMPUTED IN HALF - the precision follows the
    // VALUE's type, not the output's declaration.  Both halves of that are
    // measured on the established compiler (2026-09-07, C:/cgdev/h0/hp):
    //
    //   float4 a = p * 1.003; return (half4)a;   MUL R0 prec=0, then H0
    //   half4  a = p * (half)1.003; return a;    MOV H0 prec=1, MUL H0 prec=1
    //   half4  a = p * (half)1.003; return (float4)a;
    //                                            MOV H0 prec=1, MUL R0 prec=1
    //
    // The third row is the one that settles it: the destination is a FLOAT
    // register and the multiply is still prec=1, so the precision cannot be
    // read off the destination bank.  It is the type of the value being
    // computed.  This is why markHalfColourDest above forces FLOAT32 on a
    // non-MOV writer of a half COLOUR - there the values are float and only
    // the output is half (the review's 15-shape matrix) - and why that rule does
    // not contradict this one.
    //
    // EXACT SCOPE, applied centrally after each IR instruction lowers.  It
    // stamps the instructions appended by THIS lowering that write the
    // vreg of the instruction's own RESULT, and only those that are still
    // eligible: an appended write whose lowering already set a precision is
    // left alone, and a vreg an earlier writer owns takes that writer's
    // format instead.  Intermediate vregs the expansion creates are not
    // reached, and a result typed anything but Float16 - Float32, Bool, a
    // matrix - is not reached either.
    //
    // SO THE GATE IS THE IR RESULT'S TYPE, WHICH IS NARROWER THAN "WHAT THE
    // ESTABLISHED COMPILER COMPUTES IN HALF".  The dullMetalFp sample is 213 pixels off
    // because the established compiler keeps a NORMALIZE at prec=1, and normalize's
    // result is Float32-typed in our IR whatever its inputs are - so it
    // fails the Float16 test above and this rule never reaches it.  That
    // shader is NOT fixed here (review).  A rule that would reach it
    // has to key on the OPERAND types rather than the result's, and does
    // not exist yet.
    void markHalfComputation(const IRInstruction& inst, size_t firstNew)
    {
        if (profile_ != GeneralProfile::Fragment) return;
        if (inst.result == InvalidIRValue) return;
        if (inst.resultType.isMatrix()) return;
        if (inst.resultType.elementType != IRType::Float16) return;
        const auto it = program_.valueToVReg.find(inst.result);
        if (it == program_.valueToVReg.end()) return;
        const int vreg = it->second;
        // THE BANK IS THE COLOUR'S DECISION, THE PRECISION IS THE VALUE'S.
        // The container has ONE outputFromH0 flag, and it is derived from
        // the colour's writers, so a half temp that ends up pinned to the
        // colour must not move the flag: mrt-output's compose-float writes
        // a half COLOR0 beside a float COLOR1 and the established compiler keeps every
        // output in the float bank, flag 0 (measured, fragment-output-liveness /
        // reference_h0_output).  So H registers are handed out only when
        // the colour already uses the half bank; when it does not, the
        // value is still COMPUTED in half - which is the correctness
        // question - in a float register.  The established compiler does exactly that
        // where the two disagree: `half4 a = p * (half)1.003; return
        // (float4)a;` is MUL R0 at prec=1.
        // THE OVERRIDE IS SET EVEN WHERE THE BANK ALREADY IMPLIES IT.  The
        // emitter reads `if (dst.fp16) precision = FLOAT16;` before applying
        // an override, so an H destination would be half without one - but
        // then the precision would depend on a bank that a later pass may
        // move (an output pin can put a value in R), and a silent drop to
        // fp32 is exactly the defect this commit exists to remove.  The
        // override says what was MEANT; the bank says where it lives.
        //
        // The cost is measured and it is not correctness: the review's VecInsert
        // coalescer refuses to merge a preceding writer that carries an
        // explicit override or an fp16 destination, so a half insert chain
        // does not compact - `half4 a = p; a.xy = p.zw; a.zw = p.xy;` is
        // five instructions where its float twin is one and the established compiler
        // is one.  Dropping the override does NOT recover it (the fp16
        // destination refuses the merge on its own, measured), so the
        // relaxation belongs in the coalescer - merge when the two writers
        // agree on bank AND precision - rather than here (export-fold-precision).
        // A REGISTER THIS LOWERING DID NOT CREATE IS SHARED, and its format
        // belongs to the writers already in it, not to this instruction -
        // specifically to the LAST earlier writer, which is what the scan
        // below records and what the appended writes then match.  (An
        // earlier draft of this comment said "whoever wrote it first",
        // which is not what the loop does and would be the wrong rule: the
        // appended write has to agree with the view the register is
        // currently in.)  VecConstruct aliases its base
        // vreg, so `half4(cross(p.xyz, p.zyx), p.w)` writes xyz as FLOAT
        // data through the shared register and only the w MOV is new here;
        // stamping the vreg fp16 on the strength of that one instruction
        // reinterprets the xyz lanes as half - a wrong value, not a
        // formatting difference (review of this commit, with the
        // normalize twin behaving the same way).  Walking only the new
        // instructions is not enough on its own: vregToFp16 is per-REGISTER
        // metadata, so it has to be left alone whenever an earlier writer
        // owns the register.
        bool shared = false;
        bool sharedFp16 = false;
        int sharedPrecision = -1;
        for (size_t i = 0; i < firstNew; ++i) {
            const VInstr& prev = program_.instrs[i];
            if (prev.dst.none || prev.dst.output || prev.dst.address) continue;
            if (prev.dst.index != vreg) continue;
            shared = true;
            sharedFp16 = prev.dst.fp16;
            sharedPrecision = prev.fpPrecisionOverride;
        }
        if (shared) {
            // INHERIT the register's existing bank rather than skipping the
            // instruction entirely.  Skipping left an appended write at
            // dst.fp16=false on a register whose earlier writers used H, so
            // a half insert chain wrote half data through an R view and the
            // conversion at the end read it as float - the inverse of the
            // defect above, and just as wrong (review, second round).  The
            // value's type decided nothing here: the REGISTER decides, and
            // the appended write has to agree with what is already in it.
            for (size_t i = firstNew; i < program_.instrs.size(); ++i) {
                VInstr& vi = program_.instrs[i];
                if (vi.dst.none || vi.dst.output || vi.dst.address) continue;
                if (vi.dst.index != vreg) continue;
                if (vi.fpPrecisionOverride >= 0) continue;
                // The format is taken from the MOST RECENT earlier writer,
                // bank and precision together.  That is an ALIAS-PRESERVATION
                // rule for this lowering, not a claim that a register may
                // only ever hold one arithmetic precision - the two are
                // independent ISA fields (review).  Taking the bank while
                // still deciding the precision from the value's type put
                // prec=1 lanes beside prec=0 lanes in the same register and
                // turned mrt-output's compose-float red, so the pair travels
                // together here.
                vi.dst.fp16 = sharedFp16;
                if (sharedPrecision >= 0)
                    vi.fpPrecisionOverride = sharedPrecision;
            }
            return;
        }

        bool wrote = false;
        for (size_t i = firstNew; i < program_.instrs.size(); ++i) {
            VInstr& vi = program_.instrs[i];
            if (vi.dst.none || vi.dst.output || vi.dst.address) continue;
            if (vi.dst.index != vreg) continue;
            // A LOWERING THAT SET ITS OWN PRECISION OWNS THE INSTRUCTION'S
            // FORMAT, bank included.  The pack/unpack family is the case
            // that proves it: unpack_2half RETURNS half2, so the type rule
            // above would stamp UP2H fp16, and the established compiler emits UP2H at
            // prec=0 into an R register whatever its result feeds -
            // measured on the merged tree, where UP2H came out prec=1
            // against the established compiler's 0 on fp_pack_roundtrip_f and
            // fp_pack_family_f (a reviewer raised it from the source; pack-unpack-intrinsics
            // + this card).  These instructions read and write RAW BITS;
            // their format is the ISA's, not the value's.
            if (vi.fpPrecisionOverride >= 0) continue;
            if (halfColourBank_)
                vi.dst.fp16 = true;
            vi.fpPrecisionOverride = FLOAT16;
            wrote = true;
        }
        if (wrote && halfColourBank_)
            program_.vregToFp16[vreg] = true;
    }

    void markHalfColourDest(VInstr& vi, int outIndex)
    {
        if (profile_ != GeneralProfile::Fragment || outIndex == 1 ||
            outIndex < 0 || outIndex > 4) return;
        const int colourIndex = outIndex == 0 ? 0 : outIndex - 1;
        if (!fragmentColourOutputIsHalf(entry_, colourIndex)) return;
        // THE REGISTER BANK AND THE ARITHMETIC PRECISION ARE TWO DIFFERENT
        // FIELDS, and only the first of them follows from the output being
        // half.  Measured on the established compiler's own containers: word0 bit 7
        // selects the H bank and bits 22..23 are the precision, and
        //
        //   TEXR H0, f[TEX0], TEX0      (post_copyfp.cg)
        //
        // writes the half colour register with the fetch at precision 0.
        // Only the MOVs into the colour are half - MOVH - because a move
        // into an H register IS a half move.  Forcing FLOAT16 onto every
        // writer computed the value itself in half: `a = p * 1.003` became
        // a half multiply where the established compiler keeps a full one and only
        // the destination changes (the review's 15-shape precision matrix).
        //
        // The choice has to be EXPLICIT in both directions, not just
        // omitted for the non-MOV case: the emitter defaults
        // insn.precision to FLOAT16 for any fp16 destination and only then
        // applies an override, so leaving the override at -1 on a TEX or a
        // multiply still emits it half.  Setting FLOAT32 here is what
        // actually keeps the arithmetic full (review).  An override the
        // lowering set for its own reasons is left alone.
        if (vi.fpPrecisionOverride < 0)
            vi.fpPrecisionOverride = vi.op == VOp::Mov ? FLOAT16 : FLOAT32;
        if (!halfColourBank_) return;
        vi.dst.fp16 = true;
        if (!vi.dst.output && vi.dst.index >= 0)
            program_.vregToFp16[vi.dst.index] = true;
    }

    void lowerStoreOutput(const IRInstruction& inst)
    {
        if (inst.operands.empty()) return;
        const std::string sem = toUpper(inst.semanticName);
        const IRValueID value = inst.operands[0];
        MatrixValue matVal;
        const bool isMatrixOut = inst.resultType.isMatrix() || matrixRows(value, matVal);
        if (isMatrixOut) {
            if (profile_ != GeneralProfile::Vertex) {
                program_.diagnostics.push_back(
                    "nv40-general: fragment matrix output is not supported; refusing");
                program_.loweringFailed = true;
                return;
            }
            if (!matrixRows(value, matVal)) {
                program_.diagnostics.push_back(
                    "nv40-general: vertex matrix output has no row sources; refusing");
                program_.loweringFailed = true;
                return;
            }
            const int rows = matVal.rows;
            const int cols = matVal.cols;
            if (rows < 1 || rows > 4 || cols < 1 || cols > 4 ||
                static_cast<int>(matVal.rowSrcs.size()) < rows) {
                program_.diagnostics.push_back(
                    "nv40-general: unsupported vertex matrix output shape; refusing");
                program_.loweringFailed = true;
                return;
            }
            int limit = 0;
            if (sem == "TEXCOORD" || sem == "TEX")
                limit = 10;
            else if (sem == "COLOR" || sem == "COL" || sem == "BCOL")
                limit = 2;
            else {
                program_.diagnostics.push_back(
                    "C5121: vertex matrix output semantic '" + inst.semanticName +
                    "' does not support consecutive row bindings; refusing");
                program_.loweringFailed = true;
                return;
            }
            if (inst.semanticIndex < 0 || inst.semanticIndex + rows > limit) {
                program_.diagnostics.push_back(
                    "C5102: vertex matrix output semantic '" + inst.semanticName +
                    "' exceeds its resource range (" +
                    std::to_string(inst.semanticIndex + rows - 1) + " >= " +
                    std::to_string(limit) + "); refusing");
                program_.loweringFailed = true;
                return;
            }
            const int rowMask = (1 << cols) - 1;
            for (int r = 0; r < rows; ++r) {
                const int rowOutIndex = vertexOutputIndex(sem, inst.semanticIndex + r);
                if (rowOutIndex < 0) {
                    program_.diagnostics.push_back(
                        "nv40-general: unsupported output semantic " +
                        inst.semanticName + " for matrix row " + std::to_string(r));
                    program_.loweringFailed = true;
                    return;
                }
                VInstr vi;
                vi.op = VOp::Mov;
                vi.dst.output = true;
                vi.dst.index = rowOutIndex;
                vi.dst.writemask = rowMask;
                vi.srcs[0] = matVal.rowSrcs[static_cast<size_t>(r)];
                program_.instrs.push_back(vi);
            }
            return;
        }
        const int outIndex = profile_ == GeneralProfile::Vertex
            ? vertexOutputIndex(sem, inst.semanticIndex)
            : fragmentOutputIndex(sem, inst.semanticIndex);
        if (outIndex < 0) {
            program_.diagnostics.push_back(
                "nv40-general: unsupported output semantic " +
                inst.semanticName);
            program_.loweringFailed = true;
            return;
        }
        const bool isClipOutput =
            profile_ == GeneralProfile::Vertex &&
            isVertexClipOutput(sem, inst.semanticIndex);
        const bool isFogOutput = profile_ == GeneralProfile::Vertex &&
            (sem == "FOG" || sem == "FOGC");
        if (profile_ == GeneralProfile::Vertex &&
            (isClipOutput || sem == "PSIZE")) {
            // A scalar producer computes in its logical x lane. Moving its
            // destination to CLP's y/z/w would change its operand lanes too;
            // use an explicit scalar export instead of the producer folds.
            if (valueWidthOf(value) != 1) {
                program_.diagnostics.push_back(
                    "nv40-general: unsupported output semantic " + sem +
                    " with a non-scalar value; refusing");
                program_.loweringFailed = true;
                return;
            }
            VInstr store;
            store.op = VOp::Mov;
            store.dst.output = true;
            store.dst.index = outIndex;
            store.dst.writemask = isClipOutput ? 1 << (1 + inst.semanticIndex % 3) : 1;
            store.dst.userClipOutput = isClipOutput;
            store.dst.userClipIndex = inst.semanticIndex;
            store.srcs[0] = resolve(value);
            // Scalar CLP/PSIZE values compute in their logical x lane.
            const uint8_t lane = store.srcs[0].swizzle[0];
            store.srcs[0].swizzle = {lane, lane, lane, lane};
            if (sem == "PSIZE") {
                // Reference point size has a .125 lower bound (also for
                // negative/zero constants); it has no 1.0 upper clamp.
                if (store.srcs[0].kind == VSrcKind::Literal) {
                    store.srcs[0] = floatLit(std::max(store.srcs[0].literal[lane], 0.125f));
                } else {
                    store.op = VOp::Max;
                    store.srcs[1] = floatLit(0.125f);
                }
            }
            program_.instrs.push_back(store);
            return;
        }
        const bool dumpOrder = std::getenv("RSX_DUMP_ORDER") != nullptr;
        if (dumpOrder) {
            const VSrc dbg = resolve(value);
            std::fprintf(stderr,
                         "store sem=%s outIdx=%d value=%u kind=%d idx=%d phys=%d fp16=%d mask=%x\n",
                         inst.semanticName.c_str(),
                         outIndex,
                         static_cast<unsigned>(value),
                         static_cast<int>(dbg.kind),
                         dbg.index,
                         dbg.phys,
                         dbg.fp16 ? 1 : 0,
                         dbg.kind == VSrcKind::None ? 0 : dbg.swizzle[0]);
        }
        const int outMask = storeOutputMask(inst, value);
        const auto regIt = program_.valueToVReg.find(value);
        unsigned outputValueUses = useCount_[value];
        if (entry_.isEntryPoint) {
            for (const auto& block : entry_.blocks)
                for (const auto& instruction : block->instructions)
                    if (instruction->op == IROp::Return)
                        for (IRValueID operand : instruction->operands)
                            if (operand == value) --outputValueUses;
        }
        // A half texture export in the full MRT bank needs an explicit
        // conversion MOV. TEX keeps full arithmetic precision, and this
        // bank provides no half storage to round its sampled lanes. Keep
        // the whole conversion even when other writes compose the value.
        const bool halfTextureConversion =
            profile_ == GeneralProfile::Fragment && !halfColourBank_ &&
            outIndex != 1 && outIndex >= 0 &&
            fragmentColourOutputIsHalf(entry_, outIndex == 0 ? 0 : outIndex - 1) &&
            regIt != program_.valueToVReg.end() &&
            std::any_of(program_.instrs.begin(), program_.instrs.end(),
                [&](const VInstr& vi) {
                    return !vi.dst.none && !vi.dst.output &&
                           vi.dst.index == regIt->second &&
                           (vi.op == VOp::Tex || vi.op == VOp::Txp || vi.op == VOp::TexBias ||
                            vi.op == VOp::TexLod || vi.op == VOp::TexGrad);
                });
        if (profile_ == GeneralProfile::Vertex && !isFogOutput &&
            regIt != program_.valueToVReg.end()) {
            int producerDefs = 0;
            int producerMask = 0;
            bool disjointProducerMasks = true;
            // TXL writes a temp in every reference program; a fetch is
            // never retargeted to an output register.
            bool fetchProducer = false;
            for (const VInstr& vi : program_.instrs) {
                if (!vi.dst.output && vi.dst.index == regIt->second) {
                    ++producerDefs;
                    if (producerMask & vi.dst.writemask)
                        disjointProducerMasks = false;
                    producerMask |= vi.dst.writemask;
                    fetchProducer |= vi.op == VOp::Txl;
                }
            }
            if (producerDefs > 1 && disjointProducerMasks && !fetchProducer &&
                useCount_[value] == 1) {
                for (VInstr& vi : program_.instrs) {
                    if (!vi.dst.output && vi.dst.index == regIt->second) {
                        vi.dst.output = true;
                        vi.dst.index = outIndex;
                        vi.dst.phys = -1;
                        vi.dst.userClipOutput = isClipOutput;
                        vi.dst.userClipIndex = inst.semanticIndex;
                    }
                }
                return;
            }
        }
        // DOES THE COLOUR OWN THIS VALUE?
        //
        // The two folds below pin the value's PRODUCERS to the output slot
        // and, for a half colour, stamp them fp16 - which changes the
        // precision of the value itself, not just of the colour written
        // from it.  That is only sound while the colour is the value's
        // only consumer.  Where it is not, the other reader silently gets
        // a half-rounded value:
        //
        //   void main(float4 p : TEXCOORD0, out half4 c : COLOR,
        //             out float d : DEPTH)
        //   { float4 v = p; v.w = p.z; c = v; d = v.x; }
        //
        // stamped the composition into H0 and then exported depth from
        // H0.x.  The established compiler keeps the value in fp32 - MOVR R1.xyz;
        // MOVH H0, R1.xyzz; MOVR R1.z, R1.x - converting AT the colour
        // store and reading depth at full precision.  Found in
        // review; the guard fixtures all passed, because every one of them
        // had a colour that owned its value.
        //
        // A shared value therefore skips these folds and falls through to
        // the explicit store below, which is stamped instead of the
        // producers and so converts exactly where the established compiler does.
        // Nothing changes for a float colour: the condition is only
        // consulted when the colour is half.
        const bool colourOwnsValue = nonTermUseCount_[value] <= 1;
        if (profile_ == GeneralProfile::Fragment && outIndex == 0 &&
            !halfTextureConversion &&
            (!fragmentColourOutputIsHalf(entry_, 0) || colourOwnsValue) &&
            regIt != program_.valueToVReg.end() &&
            !program_.instrs.empty()) {
            VInstr& producer = program_.instrs.back();
            const int producerDefs = static_cast<int>(std::count_if(
                program_.instrs.begin(), program_.instrs.end(),
                [&](const VInstr& vi) {
                    return !vi.dst.output && vi.dst.index == regIt->second;
                }));
            // A SCALAR that fills a vector colour is not composed lane by
            // lane, however often its one lane is written: step() writes it
            // as half and again as full, atan() once for each sign.  The
            // folds below would leave the other lanes unwritten.  A last
            // plain MOV writes all lanes itself, anything else takes the
            // explicit store at the end.
            const bool widensScalar = valueWidthOf(value) == 1 && laneCount(outMask) > 1;
            if (widensScalar && !producer.dst.output && producer.op == VOp::Mov &&
                producer.dst.index == regIt->second && producerDefs > 1 &&
                producer.predicate == 0 && !producer.ccUpdate && outputValueUses == 1) {
                broadcastScalar(producer.srcs[0]);
                markHalfColourDest(producer, outIndex);
                producer.dst.output = true;
                producer.dst.index = outIndex;
                producer.dst.phys = -1;
                producer.dst.writemask = outMask;
                return;
            }
            if (!widensScalar && !producer.dst.output &&
                producer.op == VOp::Mov &&
                producer.dst.index == regIt->second &&
                producer.dst.writemask != outMask &&
                producerDefs > 1) {
                // OUTPUT PIN, not a preference (fragment-output-liveness fallout).  This
                // branch composes the colour lane by lane into a temp and
                // returns WITHOUT emitting any dst.output instruction, so
                // "this value is the colour" is carried by the pin alone.
                // The allocator is otherwise free to yield a pin whose
                // register is occupied - which is right for the precision
                // pins, and silently wrong here: the colour gets composed
                // in R1, nothing ever writes R0, and the framebuffer reads
                // whatever else landed there.  Measured on
                // hello-ppu-cellgcm-discard-blend once the register
                // numbering came low enough for texA to reach R0.
                for (VInstr& vi : program_.instrs) {
                    if (!vi.dst.output && vi.dst.index == regIt->second) {
                        vi.dst.preferredPhys = 0;
                        vi.dst.outputPin = true;
                        markHalfColourDest(vi, outIndex);
                    }
                }
                return;
            }
            if (!widensScalar && !producer.dst.output &&
                producer.op != VOp::Mov &&
                producer.dst.index == regIt->second &&
                producer.dst.writemask != outMask &&
                producerDefs > 1 &&
                producer.preservePartialOutputMask) {
                // Same contract as the branch above.  This one DOES mark
                // the last producer as an output store, but the earlier
                // lane writes are pinned temps that start before it, so
                // the slot is occupied from the FIRST of them - which is
                // what allocatePhysicalTemps has to reserve.
                for (VInstr& vi : program_.instrs) {
                    if (!vi.dst.output && vi.dst.index == regIt->second) {
                        vi.dst.preferredPhys = 0;
                        vi.dst.outputPin = true;
                        markHalfColourDest(vi, outIndex);
                    }
                }
                producer.dst.output = true;
                producer.dst.index = outIndex;
                producer.dst.phys = -1;
                producer.dst.userClipOutput = isClipOutput;
                producer.dst.userClipIndex = inst.semanticIndex;
                return;
            }
        }
        if (regIt != program_.valueToVReg.end() &&
            !halfTextureConversion &&
            // A scalar depth producer computes in x.  Merely changing its
            // destination mask to z can also change which source lanes it
            // reads; keep the explicit scalar-to-depth export below.
            !(profile_ == GeneralProfile::Fragment && outIndex == 1) &&
            !program_.instrs.empty()) {
            VInstr& producer = program_.instrs.back();
            // SelPred is excluded from the store fold: on FP the
            // output IS R0, so folding would hand the expansion an
            // output-aliased destination the allocator cannot steer
            // sources away from (it assigns their registers long
            // before this fold runs), recreating the early-read alias
            // through the output file.  The explicit MOV costs one
            // instruction and keeps SelPred's destination a real
            // temp, where the allocator's alias exception holds.
            // (Found by the expansion's alias guard: four corpus
            // shaders folded a SelPred to the output and shipped a
            // TEMP(-1) destination encode at 9e7e84d.)
            // A partial final writer of a composed vector cannot stand in
            // for the whole value either: widening just that writer drops
            // earlier lanes and broadcasts its scalar source over them.
            const bool partialMultiwriter = producer.dst.writemask != outMask &&
                std::count_if(program_.instrs.begin(), program_.instrs.end(),
                    [&](const VInstr& vi) {
                        return !vi.dst.none && !vi.dst.output &&
                               vi.dst.index == regIt->second;
                    }) > 1;
            // A vertex fetch keeps its temp destination: the established compiler
            // stores TXL's result with a separate MOV, even when the fetch
            // is the whole output.
            if (!producer.dst.output && producer.dst.index == regIt->second &&
                producer.op != VOp::SelPred && producer.op != VOp::Txl &&
                !partialMultiwriter &&
                (useCount_[value] == 1 ||
                 // A compacted insert MOV needs no extra export for the
                 // entry Return, which reads the already-exported value.
                 (producer.op == VOp::Mov && producer.preservePartialOutputMask &&
                  outputValueUses == 1) ||
                 // Nor does a vertex entry's returned value: the Return
                 // lowers to nothing, so the store is its only reader
                 // (measured: `return a + b * 3` ends MAD o[HPOS]).
                 (profile_ == GeneralProfile::Vertex && outputValueUses == 1))) {
                if (profile_ == GeneralProfile::Fragment &&
                    isScalarUnitOp(producer.op) && valueWidthOf(value) == 1)
                    producer.scalarSourceDemandMask = 0x1;
                markHalfColourDest(producer, outIndex);
                producer.dst.output = true;
                producer.dst.index = outIndex;
                producer.dst.phys = -1;
                producer.dst.writemask = producer.preservePartialOutputMask
                    ? producer.dst.writemask & outMask : outMask;
                producer.dst.userClipOutput = isClipOutput;
                producer.dst.userClipIndex = inst.semanticIndex;
                return;
            }
        }
        // VP: a value whose ONE producer is earlier in the program (a
        // struct member stored at the return) is computed straight into
        // the output, as the established compiler does, instead of a temp and a MOV.
        // Only when nothing has read the temp, no other value names it,
        // and the store is the value's only reader.
        if (profile_ == GeneralProfile::Vertex && !isFogOutput &&
            regIt != program_.valueToVReg.end() && outputValueUses == 1) {
            const int reg = regIt->second;
            int defs = 0, reads = 0;
            VInstr* def = nullptr;
            for (VInstr& vi : program_.instrs) {
                for (const VSrc& src : vi.srcs)
                    if (src.kind == VSrcKind::Temp && src.index == reg) ++reads;
                if (!vi.dst.none && !vi.dst.output && !vi.dst.address && vi.dst.index == reg) {
                    ++defs;
                    def = &vi;
                }
            }
            bool aliased = false;
            for (const auto& [other, otherReg] : program_.valueToVReg)
                if (otherReg == reg && other != value) aliased = true;
            if (defs == 1 && reads == 0 && !aliased && def->op != VOp::Txl &&
                def->op != VOp::SelPred && def->predicate == 0 && !def->ccUpdate &&
                (def->dst.writemask & outMask) == outMask) {
                def->dst.output = true;
                def->dst.index = outIndex;
                def->dst.phys = -1;
                def->dst.writemask = outMask;
                def->dst.userClipOutput = isClipOutput;
                def->dst.userClipIndex = inst.semanticIndex;
                return;
            }
        }
        VInstr vi;
        vi.op = VOp::Mov;
        vi.dst.output = true;
        vi.dst.index = outIndex;
        vi.dst.writemask = outMask;
        markHalfColourDest(vi, outIndex);
        vi.dst.userClipOutput = isClipOutput;
        vi.dst.userClipIndex = inst.semanticIndex;
        vi.srcs[0] = resolve(value);
        if (profile_ == GeneralProfile::Fragment && outIndex == 1) {
            const uint8_t lane = vi.srcs[0].swizzle[0];
            vi.srcs[0].swizzle = {lane, lane, lane, lane};
            program_.instrs.push_back(vi);
            return;
        }
        int sourceWidth = -1;
        for (const auto& p : entry_.parameters) {
            if (p.valueId == value) {
                sourceWidth = p.type.componentCount();
                break;
            }
        }
        if (sourceWidth < 0) {
            const IRValue* irValue = entry_.getValue(value);
            if (irValue)
                sourceWidth = irValue->type.componentCount();
        }
        if (sourceWidth < 0) {
            // The width of the value being STORED, from the central
            // per-instruction record.  The old fallback used the
            // StoreOutput instruction's own resultType, which describes
            // nothing - a store has no result - so an instruction result
            // with no IRValue entry measured as width 1 and took the
            // scalar-broadcast branch below.  That is how `m[0]` came out
            // as `MOV o[n], c[256].x`, the row's x lane four times
            // (uniform-matrix-row-index).
            sourceWidth = valueWidthOf(value);
            if (sourceWidth <= 0)
                sourceWidth = inst.resultType.componentCount();
        }
        // COMPOSE with the lanes resolve() already selected; do not
        // overwrite them.  Writing {0,1,..} here discards the source's own
        // swizzle, so `return p.z` and `o = p.z` read p.x - four programs
        // that must differ compiled to identical bytes, and the same for
        // `o = p.zw` and `o = p.yzw` against their .xy/.xyz spellings.  The
        // established compiler composes: `o = p.zw` reads .zw, `o = p.yzw` reads .yzw.
        // The depth branch a few lines above has always replicated
        // swizzle[0] rather than forcing lane 0; this is that rule applied
        // to the colour output, and it is the same idiom lowerSelect*
        // already use for a scalar condition (output-store-swizzle).
        //
        // Only the WRITTEN lanes are corrected here.  What the established compiler
        // puts in the lanes outMask does not write is not a single rule -
        // measured, `o = p.zw` gives .zwzz and `o = p.yzw` gives .yzww -
        // and those bytes cannot change a rendered pixel, so they stay a
        // named byte-parity gap rather than a guess.
        const auto sel = vi.srcs[0].swizzle;
        if (sourceWidth == 2 && outMask == 0x3) {
            vi.srcs[0].swizzle = {sel[0], sel[1], sel[0], sel[0]};
        } else if (sourceWidth == 3 && outMask == 0x7) {
            vi.srcs[0].swizzle = {sel[0], sel[1], sel[2], sel[0]};
        } else if (sourceWidth == 1 && outMask == 0xf) {
            vi.srcs[0].swizzle = {sel[0], sel[0], sel[0], sel[0]};
        }
        program_.instrs.push_back(vi);
    }

    int storeOutputMask(const IRInstruction& inst, IRValueID value) const
    {
        const std::string sem = toUpper(inst.semanticName);
        // Fragment depth is exported through R1.z even though the source
        // language declares a scalar.  Keep this shared with merged returns.
        if (profile_ == GeneralProfile::Fragment &&
            fragmentOutputIndex(sem, inst.semanticIndex) == 1)
            return 0x4;
        // FOG keeps the ordinary producer fold, but only owns x: its
        // physical y/z/w lanes carry CLP0..2, even for a vector FOG value.
        if (profile_ == GeneralProfile::Vertex && (sem == "FOG" || sem == "FOGC"))
            return 0x1;
        for (const auto& p : entry_.parameters) {
            if (p.storage != StorageQualifier::Out &&
                p.storage != StorageQualifier::InOut)
                continue;
            if (toUpper(p.semanticName) == sem &&
                p.semanticIndex == inst.semanticIndex)
                return componentMask(p.type);
        }

        // A value RETURNED from the entry has no out parameter to be
        // measured against, so the loop above finds nothing and the
        // fallback below measures the VALUE.  For `float4 main() : COLOR
        // { return 1.0; }` that value is a scalar, which masked the colour
        // write to lane x and left y/z/w holding whatever the register
        // had - exit 0, container written, no diagnostic (fragment-output-precision).
        // The destination's width is the entry's DECLARED return type; the
        // out-parameter spelling of the same assignment already broadcasts
        // because its declared parameter is what the loop above reads.
        // Struct returns are not vectors, so they keep the old path.
        if (entry_.returnType.isVector())
            return componentMask(entry_.returnType);

        const IRValue* irValue = entry_.getValue(value);
        return componentMask(irValue ? irValue->type : inst.resultType);
    }

    // Ops whose operands need legalising: more than one source, so they
    // can address two distinct input registers (illegal - one input
    // selector) or carry two inline const blocks (illegal - one block per
    // instruction).  The COMPARISONS were missing from this list, which
    // left both defects live on every comparison the general path emits:
    // `a < b` on two varyings compared b with itself, and a comparison of
    // a uniform against a literal appended two const blocks after one
    // instruction, so the second was decoded as an instruction
    // (fragment-operand-selector-limits).  Everything not listed here is unary and cannot
    // reach either rule.
    static bool isArithmeticOp(VOp op)
    {
        switch (op) {
        case VOp::Add:
        case VOp::Mul:
        case VOp::Mad:
        case VOp::Dp2:
        case VOp::Dp3:
        case VOp::Dp4:
        case VOp::Min:
        case VOp::Max:
        case VOp::DivR:
        case VOp::Slt:
        case VOp::Sgt:
        case VOp::Sle:
        case VOp::Sge:
        case VOp::Seq:
        case VOp::Sne:
            return true;
        default:
            return false;
        }
    }

    bool isPreclampedFragmentColor(const VSrc& src) const
    {
        return profile_ == GeneralProfile::Fragment &&
               src.kind == VSrcKind::Input &&
               (src.index == NVFX_FP_OP_INPUT_SRC_COL0 ||
                src.index == NVFX_FP_OP_INPUT_SRC_COL1);
    }

    bool isHalfPrecisionFragmentInput(const VSrc& src) const
    {
        return isPreclampedFragmentColor(src);
    }

    // A kill carries the instruction that computes its guard inline, so
    // every rule about operands applies to THAT op, not to VOp::Kil.
    static VOp effectiveOp(const VInstr& vi)
    {
        return vi.op == VOp::Kil ? vi.killFused : vi.op;
    }

    // The INPUT lanes a source reads: the instruction's required result
    // lanes pushed through the source swizzle (a DP reads all its lanes).
    static int inputLanesRead(const VInstr& vi, size_t srcIndex)
    {
        const int req = requiredSourceMask(vi, srcIndex);
        int lanes = 0;
        for (int i = 0; i < 4; ++i)
            if (req & (1 << i))
                lanes |= 1 << (vi.srcs[srcIndex].swizzle[i] & 3);
        return lanes ? lanes : 0xf;
    }

    static int requiredSourceMask(const VInstr& vi, size_t srcIndex)
    {
        switch (effectiveOp(vi)) {
        case VOp::Dp2: return 0x3;
        case VOp::Dp3: return 0x7;
        case VOp::Nrm: return 0x7;
        case VOp::Dp4: return 0xf;
        case VOp::Dph: return srcIndex == 0 ? 0x7 : 0xf;
        case VOp::DivR:
        case VOp::DivSqrt:
            return srcIndex == 0 ? vi.dst.writemask : 0x1;
        case VOp::Rcp:
        case VOp::Rsq:
        case VOp::Sin:
        case VOp::Cos:
        case VOp::Lg2:
        case VOp::Ex2:
            return 0x1;
        case VOp::Lit:
            return 0xf;
        // The coordinate, then the bias or LOD, or the two derivatives.
        case VOp::TexBias:
        case VOp::TexLod:
            return srcIndex == 0 ? 0xf : 0x1;
        case VOp::TexGrad:
            return 0x3;
        default:       return vi.dst.writemask;
        }
    }

    bool isLiteralOne(IRValueID id) const
    {
        const IRValue* value = entry_.getValue(id);
        auto* constant = dynamic_cast<const IRConstant*>(value);
        if (!constant) return false;
        if (std::holds_alternative<float>(constant->value))
            return std::get<float>(constant->value) == 1.0f;
        if (std::holds_alternative<int32_t>(constant->value))
            return std::get<int32_t>(constant->value) == 1;
        if (std::holds_alternative<uint32_t>(constant->value))
            return std::get<uint32_t>(constant->value) == 1u;
        return false;
    }

    bool literalFloatOf(IRValueID id, float& out) const
    {
        const IRValue* value = entry_.getValue(id);
        auto* constant = dynamic_cast<const IRConstant*>(value);
        if (!constant) return false;
        if (std::holds_alternative<float>(constant->value))
            out = std::get<float>(constant->value);
        else if (std::holds_alternative<int32_t>(constant->value))
            out = static_cast<float>(std::get<int32_t>(constant->value));
        else if (std::holds_alternative<uint32_t>(constant->value))
            out = static_cast<float>(std::get<uint32_t>(constant->value));
        else
            return false;
        return true;
    }

    int valueComponentMask(IRValueID id) const
    {
        const IRValue* value = entry_.getValue(id);
        if (value)
            return componentMask(value->type);
        const auto it = valueWidth_.find(id);
        if (it != valueWidth_.end())
            return (1 << it->second) - 1;
        return componentMask(IRTypeInfo::Float4());
    }

    // Width of a value in components, 0 when genuinely unknown.
    int valueWidthOf(IRValueID id) const
    {
        const IRValue* value = entry_.getValue(id);
        if (value)
            return value->type.componentCount();
        const auto it = valueWidth_.find(id);
        if (it != valueWidth_.end())
            return it->second;
        if (const IRInstruction* def = definitionOf(id))
            return def->resultType.componentCount();
        return 0;
    }

    static int componentMaskForWidth(int width)
    {
        if (width >= 4) return 0xf;
        if (width <= 0) return 0x7;
        return (1 << width) - 1;
    }

    static int dotReductionWidth(int width)
    {
        if (width >= 4) return 4;
        if (width == 2) return 2;
        return 3;
    }

    static VOp dotReductionOp(int width)
    {
        return width >= 4 ? VOp::Dp4 : width == 2 ? VOp::Dp2 : VOp::Dp3;
    }

    // The VP DP3 read shape: the three lanes the operand names, then its first
    // lane again (the established compiler reads dot(p.xyz, n.zyx) as
    // IN0.xyzx, R0.zyxz and dot(p.xyz, n.www) as R0.wwww).  There is no helper
    // that sets a fixed xyz here: length, normalize and dot each lost a
    // selection to one.  Idempotent by construction - it runs in appendPreload
    // and again in the final VP DP3 block, and the cache-reuse path relies on
    // that final block alone to shape a reused temp's read.
    static void composeDp3Swizzle(VSrc& src)
    {
        if (src.kind == VSrcKind::None) return;
        const auto s = src.swizzle;
        src.swizzle = {s[0], s[1], s[2], s[0]};
    }

    // VP: a temp-to-temp MOV whose destination is written by nothing else
    // is read through its source (`MOV R4.x, -R1.y; MOV R0.y, R4.x` is
    // `MOV R0.y, -R1.y`), and the copy is dropped.  Every reader is after
    // the copy with no loop node between, the source is not rewritten
    // before a reader, and each reader's lanes fall inside the copy's
    // mask.  An input or constant source is propagated only where the
    // reader keeps one input register and one constant.  An abs copy folds
    // too: the established compiler reads |c[n]| in place (lerp's MUL r0, r0, |c[465]|),
    // which also keeps a later MAD to its one-constant rule.
    void propagateVertexCopies()
    {
        if (profile_ != GeneralProfile::Vertex) return;
        auto& code = program_.instrs;
        const auto writesTemp = [](const VInstr& vi, int reg) {
            return !vi.dst.none && !vi.dst.output && !vi.dst.address && vi.dst.index == reg;
        };
        const auto barrier = [](const VInstr& vi) {
            return isRegionBoundary(vi.op);
        };
        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t i = 0; i < code.size() && !changed; ++i) {
                const VInstr& mov = code[i];
                if (mov.op != VOp::Mov || mov.dst.none || mov.dst.output || mov.dst.address ||
                    mov.sat || mov.ccUpdate || mov.predicate != 0)
                    continue;
                const VSrc s = mov.srcs[0];
                const int d = mov.dst.index;
                const bool temp = s.kind == VSrcKind::Temp;
                if (s.kind == VSrcKind::None || s.relative || (temp && s.index == d))
                    continue;
                bool ok = true;
                std::vector<std::pair<size_t, size_t>> uses;
                for (size_t k = 0; k < code.size() && ok; ++k) {
                    if (k != i && writesTemp(code[k], d)) ok = false;
                    for (size_t n = 0; n < code[k].srcs.size(); ++n) {
                        const VSrc& r = code[k].srcs[n];
                        if (r.kind != VSrcKind::Temp || r.index != d) continue;
                        if (k <= i) { ok = false; break; }
                        int lanes = 0;
                        const int req = requiredSourceMask(code[k], n);
                        for (int l = 0; l < 4; ++l)
                            if (req & (1 << l)) lanes |= 1 << r.swizzle[l];
                        if ((lanes & mov.dst.writemask) != lanes) { ok = false; break; }
                        uses.push_back({k, n});
                    }
                }
                if (!ok || uses.empty()) continue;
                for (const auto& [k, n] : uses)
                    for (size_t m = i + 1; m < k && ok; ++m)
                        if (barrier(code[m]) || (temp && writesTemp(code[m], s.index))) ok = false;
                // An input or constant source must leave every reader with at
                // most one input register and one constant, or legalization
                // would stage it back through a MOV.
                if (ok && !temp)
                    for (const auto& [k, n] : uses) {
                        std::set<int> inputs;
                        int constants = 0;
                        for (size_t q = 0; q < code[k].srcs.size(); ++q) {
                            const VSrc& r = (q == n) ? s : code[k].srcs[q];
                            if (q != n && r.kind == VSrcKind::Temp && r.index == d) { ok = false; break; }
                            if (r.kind == VSrcKind::Input) inputs.insert(r.index);
                            if (r.kind == VSrcKind::Uniform || r.kind == VSrcKind::Literal) ++constants;
                        }
                        if (inputs.size() > 1 || constants > 1) ok = false;
                    }
                if (!ok) continue;
                for (const auto& [k, n] : uses) {
                    VSrc& r = code[k].srcs[n];
                    const auto swz = r.swizzle;
                    const bool neg = r.abs ? r.neg : (r.neg != s.neg);
                    const bool abs = r.abs || s.abs;
                    r = s;
                    for (int l = 0; l < 4; ++l) r.swizzle[l] = s.swizzle[swz[l]];
                    r.neg = neg;
                    r.abs = abs;
                }
                code.erase(code.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
            }
        }
    }

    // A MOV that only exists to carry no state of its own: no saturate,
    // condition code, predicate, scale, precision override or stub flag,
    // and no register pin.
    static bool plainFragmentMov(const VInstr& vi)
    {
        return vi.op == VOp::Mov && !vi.sat && !vi.ccUpdate && vi.predicate == 0 &&
               vi.fpScale == 0 && vi.fpPrecisionOverride == -1 &&
               !vi.preservePartialOutputMask && vi.scalarSourceDemandMask == 0 &&
               !vi.stubCoIssuePartner && !vi.stubFenceBefore && !vi.stubFenceBrBefore;
    }

    // FP readers that take a modified source as freely as a MOV does:
    // arithmetic, comparisons and the scalar unit.  Texture fetches, kills,
    // pack/unpack, selects and loop nodes keep the copy.
    static bool fragmentModifierReader(VOp op)
    {
        switch (op) {
        case VOp::Mov: case VOp::Add: case VOp::Mul: case VOp::Mad:
        case VOp::Dp2: case VOp::Dp3: case VOp::Dp4: case VOp::Min: case VOp::Max:
        case VOp::Rcp: case VOp::Rsq: case VOp::Sin: case VOp::Cos:
        case VOp::Lg2: case VOp::Ex2: case VOp::Frc: case VOp::Flr:
        case VOp::Sge: case VOp::Slt: case VOp::Sgt: case VOp::Sle:
        case VOp::Seq: case VOp::Sne:
        // The established compiler reads |r0| and -f[TEX0] as a fetch's coordinate.
        case VOp::Tex: case VOp::Txp:
            return true;
        default:
            return false;
        }
    }

    static bool fragmentFetch(VOp op)
    {
        return op == VOp::Tex || op == VOp::Txp || op == VOp::TexGrad;
    }

    // FP: abs() and negation are source modifiers.  `MOV R2.x, |R1.x|;
    // MUL R0, R3, R2.xxxx` is `MUL R0, R3, |R1.xxxx|` (the established compiler reads
    // |r0.w| in the consumer), and the copy is dropped.  Only a temp copied
    // to a temp of the same precision, written by nothing else, every reader
    // after it with no loop node between, the source not rewritten before a
    // reader, and each reader's lanes inside the copy's mask.  The hardware
    // applies negate after abs: a reader's own abs absorbs the copy's
    // modifiers, otherwise the negations combine.
    void foldFragmentModifierCopies()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        auto& code = program_.instrs;
        const auto writesTemp = [](const VInstr& vi, int reg) {
            return !vi.dst.none && !vi.dst.output && !vi.dst.address && vi.dst.index == reg;
        };
        const auto barrier = [](const VInstr& vi) {
            return isRegionBoundary(vi.op) ||
                   vi.op == VOp::Kil;
        };
        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t i = 0; i < code.size() && !changed; ++i) {
                const VInstr& mov = code[i];
                if (!plainFragmentMov(mov) || mov.dst.none || mov.dst.output ||
                    mov.dst.outputPin || mov.dst.preferredPhys >= 0)
                    continue;
                const VSrc s = mov.srcs[0];
                const int d = mov.dst.index;
                const bool input = s.kind == VSrcKind::Input;
                const bool literal = s.kind == VSrcKind::Literal;
                // A temp copy is read through its source with or without a
                // modifier; an input copy only when it carries one (a plain
                // input copy is the staging legalizeInputOperands builds); a
                // literal copy by its one arithmetic reader, below.
                if ((s.kind != VSrcKind::Temp && !input && !literal) || s.relative ||
                    (s.kind == VSrcKind::Temp && s.index == d) ||
                    (input && !s.abs && !s.neg))
                    continue;
                // Same precision on both sides: the source's writers decide it
                // (an input register and an inline constant are binary32; an
                // H copy of a literal rounds it, so that copy stays).
                const bool fixedSource = input || literal;
                bool ok = true, sourceWritten = fixedSource;
                if (fixedSource && mov.dst.fp16) ok = false;
                for (size_t k = 0; k < i && ok && !fixedSource; ++k)
                    if (writesTemp(code[k], s.index)) {
                        sourceWritten = true;
                        if (code[k].dst.fp16 != mov.dst.fp16) ok = false;
                    }
                if (!ok || !sourceWritten) continue;
                // A fetch reads the coordinate value this copy defines: the
                // copy's lanes are a prefix (x, xy, xyz, xyzw) and the fetch
                // names them in place.  Lanes past the value's width are not
                // consumed, so they need not be written.
                const int wm = mov.dst.writemask;
                const bool prefixMask = wm == 0x1 || wm == 0x3 || wm == 0x7 || wm == 0xf;
                std::vector<std::pair<size_t, size_t>> uses;
                for (size_t k = 0; k < code.size() && ok; ++k) {
                    if (k != i && writesTemp(code[k], d)) ok = false;
                    for (size_t n = 0; n < code[k].srcs.size() && ok; ++n) {
                        const VSrc& r = code[k].srcs[n];
                        if (r.kind != VSrcKind::Temp || r.index != d) continue;
                        if (k <= i || !fragmentModifierReader(code[k].op)) { ok = false; break; }
                        if (fragmentFetch(code[k].op)) {
                            bool inPlace = n == 0 && prefixMask;
                            for (int l = 0; l < 4 && inPlace; ++l)
                                if ((wm & (1 << l)) && r.swizzle[l] != l) inPlace = false;
                            if (!inPlace) ok = false;
                            else uses.push_back({k, n});
                            continue;
                        }
                        int lanes = 0;
                        const int req = requiredSourceMask(code[k], n);
                        for (int l = 0; l < 4; ++l)
                            if (req & (1 << l)) lanes |= 1 << r.swizzle[l];
                        if ((lanes & wm) != lanes) ok = false;
                        else uses.push_back({k, n});
                    }
                }
                // A literal joins its single reader as that reader's one
                // inline constant: each inline constant takes an instruction
                // slot of its own, so a shared literal keeps its copy.
                if (ok && literal) {
                    if (uses.size() != 1 || fragmentFetch(code[uses[0].first].op)) ok = false;
                    else
                        for (size_t q = 0; q < code[uses[0].first].srcs.size() && ok; ++q) {
                            const VSrc& o = code[uses[0].first].srcs[q];
                            if (q == uses[0].second) continue;
                            if (o.kind == VSrcKind::Literal || o.kind == VSrcKind::Uniform ||
                                (o.kind == VSrcKind::Temp && o.index == d))
                                ok = false;
                        }
                }
                // One input register per instruction: an input source may
                // only join a reader whose other sources name no other input.
                for (size_t u = 0; u < uses.size() && ok && input; ++u) {
                    const VInstr& reader = code[uses[u].first];
                    for (size_t q = 0; q < reader.srcs.size(); ++q) {
                        const VSrc& o = reader.srcs[q];
                        if (q == uses[u].second) continue;
                        if (o.kind == VSrcKind::Temp && o.index == d) { ok = false; break; }
                        if (o.kind == VSrcKind::Input && o.index != s.index) { ok = false; break; }
                    }
                }
                if (!ok || uses.empty()) continue;
                for (const auto& [k, n] : uses)
                    for (size_t m = i + 1; m < k && ok; ++m)
                        if (barrier(code[m]) || (!fixedSource && writesTemp(code[m], s.index))) ok = false;
                if (!ok) continue;
                for (const auto& [k, n] : uses) {
                    VSrc& r = code[k].srcs[n];
                    const auto swz = r.swizzle;
                    const bool abs = r.abs || s.abs;
                    const bool neg = r.abs ? r.neg : (r.neg != s.neg);
                    r = s;
                    for (int l = 0; l < 4; ++l) r.swizzle[l] = s.swizzle[swz[l]];
                    r.abs = abs;
                    r.neg = neg;
                }
                code.erase(code.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
            }
        }
    }

    // FP: a product of one arithmetic result with a power-of-two literal is
    // that result's output scale.  `MUL R1, a, b; MUL R0, R1, {2}` is
    // `MUL_x2 R0, a, b` (measured on the established compiler: x2 / x4 / x8 / /4 fold
    // into MUL, ADD, MAD and DP3; a factor of 3, a fetch, a saturated
    // producer and a result with another reader do not).  The producer is
    // the temp's one writer, the temp's one reader is the multiply, and
    // nothing in between touches the multiply's destination; the multiply's
    // saturate moves to the producer (scale is applied before saturation).
    // The two have one precision: h * h * 2 is one MULH_x2 as well.
    static float scaleFactorOf(int code)
    {
        switch (code) {
        case NVFX_FP_OP_DST_SCALE_2X: return 2.0f;
        case NVFX_FP_OP_DST_SCALE_4X: return 4.0f;
        case NVFX_FP_OP_DST_SCALE_8X: return 8.0f;
        case NVFX_FP_OP_DST_SCALE_INV_2X: return 0.5f;
        case NVFX_FP_OP_DST_SCALE_INV_4X: return 0.25f;
        case NVFX_FP_OP_DST_SCALE_INV_8X: return 0.125f;
        default: return 1.0f;
        }
    }
    static std::optional<int> scaleCodeFor(float factor)
    {
        if (factor == 1.0f) return NVFX_FP_OP_DST_SCALE_1X;
        if (factor == 2.0f) return NVFX_FP_OP_DST_SCALE_2X;
        if (factor == 4.0f) return NVFX_FP_OP_DST_SCALE_4X;
        if (factor == 8.0f) return NVFX_FP_OP_DST_SCALE_8X;
        if (factor == 0.5f) return NVFX_FP_OP_DST_SCALE_INV_2X;
        if (factor == 0.25f) return NVFX_FP_OP_DST_SCALE_INV_4X;
        if (factor == 0.125f) return NVFX_FP_OP_DST_SCALE_INV_8X;
        return std::nullopt;
    }

    void foldFragmentOutputScale()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        auto& code = program_.instrs;
        const auto sameDst = [](const VDst& a, const VDst& b) {
            return !a.none && !b.none && a.output == b.output && a.address == b.address &&
                   a.index == b.index;
        };
        for (size_t mi = 0; mi < code.size(); ++mi) {
            VInstr& m = code[mi];
            if (m.op != VOp::Mul || m.predicate != 0 || m.ccUpdate || m.fpScale != 0 ||
                (m.fpPrecisionOverride != -1 && m.fpPrecisionOverride != NVFX_FP_PRECISION_FP16) ||
                m.dst.none || m.dst.address)
                continue;
            for (int n = 0; n < 2; ++n) {
                const VSrc& t = m.srcs[static_cast<size_t>(n)];
                const VSrc& k = m.srcs[static_cast<size_t>(1 - n)];
                if (t.kind != VSrcKind::Temp || t.abs || t.neg || t.relative ||
                    k.kind != VSrcKind::Literal || k.abs || k.neg)
                    continue;
                // The literal reads one value on every lane the multiply uses.
                std::optional<float> v;
                bool uniformLit = true;
                for (int l = 0; l < 4; ++l) {
                    if (!(m.dst.writemask & (1 << l))) continue;
                    const float x = k.literal[k.swizzle[l] & 3];
                    if (!v) v = x;
                    else if (*v != x) uniformLit = false;
                }
                if (!uniformLit || !v) continue;
                size_t pi = code.size();
                bool ok = true;
                for (size_t j = 0; j < code.size() && ok; ++j) {
                    const VInstr& w = code[j];
                    if (!w.dst.none && !w.dst.output && !w.dst.address && w.dst.index == t.index) {
                        if (pi != code.size() || j >= mi) ok = false;
                        else pi = j;
                    }
                    for (size_t q = 0; q < w.srcs.size() && ok; ++q)
                        if (w.srcs[q].kind == VSrcKind::Temp && w.srcs[q].index == t.index &&
                            !(j == mi && q == static_cast<size_t>(n)))
                            ok = false;
                }
                if (!ok || pi == code.size()) continue;
                VInstr& p = code[pi];
                // Measured producers only: the dot products fill any lanes, and
                // ADD / MUL / MAD are componentwise.
                const bool bcast = p.op == VOp::Dp2 || p.op == VOp::Dp3 || p.op == VOp::Dp4;
                const bool arith = bcast || p.op == VOp::Add || p.op == VOp::Mul || p.op == VOp::Mad;
                // A producer that is itself a multiply by one literal value
                // takes the factor into that literal, any factor, rounded
                // once to binary32: the established compiler emits (a * 3) * 5 as
                // a * 15 and (a * 0.1) * 0.1 as a * 0.010000001 (measured).
                int litSrc = -1;
                float litVal = 0.0f;
                if (p.op == VOp::Mul)
                    for (int s = 0; s < 2 && litSrc < 0; ++s) {
                        const VSrc& c = p.srcs[static_cast<size_t>(s)];
                        const VSrc& o = p.srcs[static_cast<size_t>(1 - s)];
                        if (c.kind != VSrcKind::Literal || c.abs || c.neg || o.kind == VSrcKind::Literal)
                            continue;
                        std::optional<float> cv;
                        bool same = true;
                        for (int l = 0; l < 4; ++l) {
                            if (!(p.dst.writemask & (1 << l))) continue;
                            const float x = c.literal[c.swizzle[l] & 3];
                            if (!cv) cv = x;
                            else if (*cv != x) same = false;
                        }
                        if (same && cv && std::isfinite(*cv * *v)) { litSrc = s; litVal = *cv; }
                    }
                // Otherwise the factor must be a scale; an already scaled
                // producer takes the product of the two factors when that is
                // still a scale: (t * 2) * 2 is x4.
                const std::optional<int> scale = litSrc >= 0
                    ? std::optional<int>(p.fpScale)
                    : scaleCodeFor(scaleFactorOf(p.fpScale) * *v);
                if (!arith || !scale || p.sat || p.predicate != 0 || p.ccUpdate ||
                    p.fpPrecisionOverride != m.fpPrecisionOverride || p.dst.fp16 != m.dst.fp16 ||
                    p.dst.outputPin || p.dst.preferredPhys >= 0 || p.preservePartialOutputMask ||
                    p.scalarSourceDemandMask != 0)
                    continue;
                for (int l = 0; l < 4 && ok; ++l)
                    if ((m.dst.writemask & (1 << l)) && !(p.dst.writemask & (1 << t.swizzle[l])))
                        ok = false;
                // Nothing between reads or writes the multiply's destination
                // (the producer now writes it earlier), and no loop or kill.
                for (size_t j = pi + 1; j < mi && ok; ++j) {
                    const VInstr& w = code[j];
                    if (isRegionBoundary(w.op) ||
                        w.op == VOp::Kil || sameDst(w.dst, m.dst))
                        ok = false;
                    if (!m.dst.output)
                        for (const VSrc& s : w.srcs)
                            if (s.kind == VSrcKind::Temp && s.index == m.dst.index) ok = false;
                }
                if (!ok) continue;
                if (litSrc >= 0) {
                    VSrc& c = p.srcs[static_cast<size_t>(litSrc)];
                    const float folded = static_cast<float>(
                        static_cast<double>(litVal) * static_cast<double>(*v));
                    for (int l = 0; l < 4; ++l) {
                        c.literal[l] = folded;
                        c.swizzle[l] = static_cast<uint8_t>(l);
                    }
                    // A product of exactly 1 is the other operand: the
                    // established compiler emits (c / 0.01) * 0.01 as a MOV of c.
                    if (folded == 1.0f && p.fpScale == 0) {
                        p.op = VOp::Mov;
                        p.srcs[0] = p.srcs[static_cast<size_t>(1 - litSrc)];
                        p.srcs[1] = VSrc{};
                    }
                }
                if (!bcast)
                    for (VSrc& s : p.srcs) {
                        if (s.kind == VSrcKind::None) continue;
                        const auto old = s.swizzle;
                        for (int l = 0; l < 4; ++l) s.swizzle[l] = old[t.swizzle[l]];
                    }
                p.fpScale = *scale;
                p.sat = m.sat;
                p.dst = m.dst;
                code.erase(code.begin() + static_cast<std::ptrdiff_t>(mi));
                --mi;
                break;
            }
        }
    }

    // A write no later instruction reads, lane by lane, is dropped:
    // `float2(1.0 / size).y` leaves no RCP of size.x in the established
    // compiler's output, and `c = tex; c.rgb = v; c.a = 1;` no copy of tex
    // into c.  One backward pass over straight-line code (a program with a
    // loop is left alone): a lane is live from a read back to the
    // unpredicated write that covers it.  Only plain arithmetic is removed -
    // no condition-register update, no output, no preferred register, no fence
    // or co-issue marker - and a fragment lane-wise instruction is narrowed
    // to the lanes that are read.  Every other instruction keeps its writes and reads all four
    // swizzled lanes of each temp source, so its inputs stay live.
    void dropDeadTempWrites()
    {
        auto& code = program_.instrs;
        for (const VInstr& vi : code)
            if (isRegionBoundary(vi.op))
                return;
        // Fragment programs only: every changed fragment program is judged
        // by value, and no such screen covers vertex programs yet.
        const bool fragment = profile_ == GeneralProfile::Fragment;
        if (!fragment) return;
        const auto laneWise = [](VOp op) {
            switch (op) {
            case VOp::Mov: case VOp::Add: case VOp::Mul: case VOp::Mad:
            case VOp::Min: case VOp::Max: case VOp::Frc: case VOp::Flr:
            case VOp::Sge: case VOp::Slt: case VOp::Sgt: case VOp::Sle:
            case VOp::Seq: case VOp::Sne:
                return true;
            default:
                return false;
            }
        };
        const auto removable = [&](VOp op) {
            switch (op) {
            case VOp::Dp2: case VOp::Dp3: case VOp::Dp4: case VOp::Rcp:
            case VOp::Rsq: case VOp::Sin: case VOp::Cos: case VOp::Lg2:
            case VOp::Ex2: case VOp::DivR: case VOp::DivSqrt:
            // one lane of a float-to-int and a select: the condition-register
            // use is their own
            case VOp::Ftoi: case VOp::SelPred:
                return true;
            default:
                return laneWise(op);
            }
        };
        // Registers whose final value leaves the program (an output pin or
        // a preferred slot) are live at the end in every lane.
        std::unordered_map<int, int> live;
        for (const VInstr& vi : code)
            if (!vi.dst.none && !vi.dst.output && !vi.dst.address &&
                (vi.dst.outputPin || vi.dst.preferredPhys >= 0))
                live[vi.dst.index] = 0xf;
        std::vector<bool> drop(code.size(), false);
        for (size_t k = code.size(); k-- > 0;) {
            VInstr& vi = code[k];
            const bool tempDst = !vi.dst.none && !vi.dst.output && !vi.dst.address;
            const bool unfenced = tempDst && removable(vi.op) && !vi.ccUpdate &&
                               (fragment || !vi.dst.fp16) &&
                               // a write to the colour's own register that a later
                               // write covers is as dead as any other (fragment)
                               ((fragment && vi.dst.outputPin) ||
                                (!vi.dst.outputPin && vi.dst.preferredPhys < 0)) &&
                               vi.scalarSourceDemandMask == 0 &&
                               !vi.stubCoIssuePartner;
            // A fence in front of an instruction is there for that
            // instruction's own read, so it goes with a dead one; a fenced
            // instruction that stays is left exactly as it is.
            const bool plain = unfenced && !vi.stubFenceBefore && !vi.stubFenceBrBefore;
            int wanted = 0xf;
            if (tempDst) {
                const auto it = live.find(vi.dst.index);
                wanted = (it == live.end() ? 0 : it->second) & vi.dst.writemask;
                if (unfenced && wanted == 0) {
                    drop[k] = true;
                    continue;
                }
                if (plain && fragment && laneWise(vi.op) && wanted != vi.dst.writemask)
                    vi.dst.writemask = static_cast<uint8_t>(wanted);
                if (plain && vi.predicate == 0 && it != live.end())
                    it->second &= ~vi.dst.writemask;
            }
            for (const VSrc& s : vi.srcs) {
                if (s.kind != VSrcKind::Temp) continue;
                int read = 0;
                for (int l = 0; l < 4; ++l)
                    if (!plain || !laneWise(vi.op) || (wanted & (1 << l)))
                        read |= 1 << (s.swizzle[l] & 3);
                live[s.index] |= read;
            }
        }
        size_t out = 0;
        for (size_t k = 0; k < code.size(); ++k)
            if (!drop[k]) code[out++] = std::move(code[k]);
        code.resize(out);
    }

    // FP: `MUL R1.xyz, a, b; MOV o0, R1.xyzz` is `MUL o0, a.xyzz, b.xyzz`
    // when R1 has that one writer and that one reader and the MUL comes right
    // before the store: the established compiler writes the colour from the
    // instruction that computes it.  A half result keeps its precision, the
    // copy of it changed nothing.  A
    // componentwise producer has its source swizzles moved with the store's
    // lanes; a broadcast producer fills any lanes as it is.
    void writeFragmentOutputsDirectly()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        auto& code = program_.instrs;
        for (size_t mi = 1; mi < code.size(); ++mi) {
            VInstr& m = code[mi];
            if (!m.dst.output) continue;
            // A store that is more than a plain MOV in one of two ways still
            // lets a fetch write the colour in place: the lane-insert mark
            // (`c = tex2D(..); c.rgb = c.rgb;`), which is carried over, and a
            // half stamp on a store into the half colour (`half4 c =
            // h4tex2D(..)`), which the half register already applies.  The
            // established compiler emits one TEX for both.
            const bool plain = plainFragmentMov(m);
            const bool fetchStore =
                m.op == VOp::Mov && !m.sat && !m.ccUpdate && m.predicate == 0 &&
                m.fpScale == 0 && m.scalarSourceDemandMask == 0 &&
                !m.stubCoIssuePartner && !m.stubFenceBefore && !m.stubFenceBrBefore &&
                (m.fpPrecisionOverride == -1 ||
                 (m.fpPrecisionOverride == NVFX_FP_PRECISION_FP16 && m.dst.fp16));
            if (!plain && !fetchStore) continue;
            const VSrc t = m.srcs[0];
            if (t.kind != VSrcKind::Temp || t.relative || t.abs || t.neg) continue;
            VInstr& p = code[mi - 1];
            if (!plain && !fragmentFetch(p.op)) continue;
            // Every fragment fetch carries an explicit fp32 precision override
            // (its encoding, not its destination's), so that one is kept.
            const bool fetch = fragmentFetch(p.op);
            if (p.dst.none || p.dst.output || p.dst.address || p.dst.index != t.index ||
                p.dst.outputPin || p.dst.preferredPhys >= 0 || p.dst.fp16 != m.dst.fp16 ||
                p.predicate != 0 || p.ccUpdate || p.preservePartialOutputMask ||
                p.scalarSourceDemandMask != 0 ||
                (p.fpPrecisionOverride != -1 && p.fpPrecisionOverride != NVFX_FP_PRECISION_FP16 && !fetch))
                continue;
            const bool bcast = broadcastOp(p.op) || p.op == VOp::Sin || p.op == VOp::Cos;
            // A fetch cannot move its result lanes: it writes the colour only
            // when the store reads it in place (TEX R0 for `return tex2D(..)`;
            // `.zyxw` keeps the MOV, as in the established compiler).
            if (fetch) {
                bool inPlace = true;
                for (int l = 0; l < 4 && inPlace; ++l)
                    if ((m.dst.writemask & (1 << l)) && t.swizzle[l] != l) inPlace = false;
                if (!inPlace) continue;
            } else if (!bcast && !componentwiseOp(p.op)) {
                continue;
            }
            bool ok = true;
            for (int l = 0; l < 4 && ok; ++l)
                if ((m.dst.writemask & (1 << l)) && !(p.dst.writemask & (1 << t.swizzle[l])))
                    ok = false;
            // One writer and one reader of the temp, and the producer does
            // not read its own result.
            for (size_t k = 0; k < code.size() && ok; ++k) {
                if (k != mi - 1 && !code[k].dst.none && !code[k].dst.output &&
                    !code[k].dst.address && code[k].dst.index == t.index)
                    ok = false;
                for (size_t n = 0; n < code[k].srcs.size() && ok; ++n)
                    if (code[k].srcs[n].kind == VSrcKind::Temp &&
                        code[k].srcs[n].index == t.index && k != mi)
                        ok = false;
            }
            if (!ok) continue;
            if (!bcast && !fetch)
                for (VSrc& src : p.srcs) {
                    if (src.kind == VSrcKind::None) continue;
                    const auto old = src.swizzle;
                    for (int l = 0; l < 4; ++l)
                        src.swizzle[l] = old[t.swizzle[l]];
                }
            const bool sat = p.sat;
            p.dst = m.dst;
            p.sat = sat;
            p.preservePartialOutputMask = m.preservePartialOutputMask;
            code.erase(code.begin() + static_cast<std::ptrdiff_t>(mi));
            --mi;
        }
    }

    // FP: `ADD R2.x, a, b; MOV R1.z, R2.x` is `ADD R1.z, a, b` when R2 has
    // that one writer and that one reader: the instruction that computes a
    // value writes the lanes it is copied to (the established compiler
    // emits `c.r += 0.1` as one ADD on the colour's register).  The
    // producer keeps its precision and carries no predicate, condition
    // code or pin, and nothing between them reads or
    // writes the copied lanes, so writing them earlier changes no read.  A
    // componentwise producer has its source swizzles moved with the lanes;
    // a broadcast producer fills any lanes as it is.
    void writeFragmentLaneCopiesDirectly()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        auto& code = program_.instrs;
        const auto tempDst = [](const VDst& d) { return !d.none && !d.output && !d.address; };
        // A copy this pass may fold: a MOV with no state of its own.  A half
        // stamp on a copy into a half register is the one stamp allowed, and
        // only a fetch may then be the producer (it keeps its own encoding).
        const auto laneCopy = [&](const VInstr& m) {
            return m.op == VOp::Mov && !m.sat && !m.ccUpdate && m.predicate == 0 &&
                   m.fpScale == 0 && m.scalarSourceDemandMask == 0 &&
                   !m.stubCoIssuePartner && !m.stubFenceBefore && !m.stubFenceBrBefore &&
                   tempDst(m.dst) &&
                   (m.fpPrecisionOverride == -1 ||
                    (m.fpPrecisionOverride == NVFX_FP_PRECISION_FP16 && m.dst.fp16));
        };
        for (size_t mi = 1; mi < code.size(); ++mi) {
            const VInstr m = code[mi];
            if (!laneCopy(m)) continue;
            const VSrc t = m.srcs[0];
            if (t.kind != VSrcKind::Temp || t.relative || t.abs || t.neg || t.index == m.dst.index)
                continue;
            // The temp has one writer, before the copy.  Its readers are this
            // copy and, at most, more copies like it into other lanes of the
            // same register (`float4(d, d, d, 0)` copies one scalar three
            // times): the producer then writes all of those lanes.
            size_t pi = code.size();
            bool ok = true;
            std::vector<size_t> group;
            uint8_t unionMask = 0;
            for (size_t k = 0; k < code.size() && ok; ++k) {
                if (tempDst(code[k].dst) && code[k].dst.index == t.index) {
                    if (pi != code.size() || k >= mi) ok = false;
                    else pi = k;
                }
                for (size_t n = 0; n < code[k].srcs.size() && ok; ++n) {
                    const VSrc& r = code[k].srcs[n];
                    if (r.kind != VSrcKind::Temp || r.index != t.index) continue;
                    const VInstr& g = code[k];
                    if (n != 0 || k < mi || !laneCopy(g) || r.relative || r.abs || r.neg ||
                        g.dst.index != m.dst.index || g.dst.fp16 != m.dst.fp16 ||
                        g.dst.outputPin != m.dst.outputPin ||
                        g.dst.preferredPhys != m.dst.preferredPhys ||
                        g.fpPrecisionOverride != m.fpPrecisionOverride ||
                        g.preservePartialOutputMask != m.preservePartialOutputMask ||
                        (g.dst.writemask & unionMask)) {
                        ok = false;
                        break;
                    }
                    group.push_back(k);
                    unionMask |= g.dst.writemask;
                }
            }
            if (!ok || pi == code.size() || group.empty() || group.front() != mi) continue;
            VInstr& p = code[pi];
            const bool fetch = fragmentFetch(p.op);
            const bool bcast = broadcastOp(p.op);
            if ((!bcast && !fetch && !componentwiseOp(p.op)) || p.predicate != 0 || p.ccUpdate ||
                p.dst.outputPin || p.dst.preferredPhys >= 0 || p.dst.fp16 != m.dst.fp16 ||
                (p.fpPrecisionOverride != -1 && p.fpPrecisionOverride != NVFX_FP_PRECISION_FP16 && !fetch) ||
                p.preservePartialOutputMask ||
                p.scalarSourceDemandMask != 0 || p.stubCoIssuePartner)
                continue;
            if (m.fpPrecisionOverride != -1 && m.fpPrecisionOverride != p.fpPrecisionOverride && !fetch) continue;
            // The lane each written lane takes from the producer's result.
            std::array<uint8_t, 4> lanes = t.swizzle;
            for (size_t g : group)
                for (int l = 0; l < 4; ++l)
                    if (code[g].dst.writemask & (1 << l)) lanes[static_cast<size_t>(l)] = code[g].srcs[0].swizzle[l];
            for (int l = 0; l < 4 && ok; ++l)
                if (unionMask & (1 << l)) {
                    if (!(p.dst.writemask & (1 << lanes[static_cast<size_t>(l)]))) ok = false;
                    // A fetch cannot move its result lanes.
                    if (fetch && lanes[static_cast<size_t>(l)] != l) ok = false;
                }
            const size_t last = group.back();
            for (size_t k = pi + 1; k < last && ok; ++k) {
                if (std::find(group.begin(), group.end(), k) != group.end()) continue;
                const VInstr& w = code[k];
                if (isRegionBoundary(w.op) ||
                    w.op == VOp::Kil)
                    ok = false;
                if (tempDst(w.dst) && w.dst.index == m.dst.index &&
                    (w.dst.writemask & unionMask))
                    ok = false;
                for (size_t n = 0; n < w.srcs.size() && ok; ++n) {
                    const VSrc& r = w.srcs[n];
                    if (r.kind != VSrcKind::Temp || r.index != m.dst.index) continue;
                    // A select reads its operands after its own first write,
                    // and a fetch or a scalar unit may read past its mask:
                    // any read of the register in between keeps the copy.
                    ok = false;
                }
            }
            if (!ok) continue;
            if (!bcast && !fetch)
                for (VSrc& src : p.srcs) {
                    if (src.kind == VSrcKind::None) continue;
                    const auto old = src.swizzle;
                    for (int l = 0; l < 4; ++l) src.swizzle[l] = old[lanes[static_cast<size_t>(l)]];
                }
            const bool sat = p.sat;
            p.dst = m.dst;
            p.dst.writemask = unionMask;
            p.sat = sat;
            p.preservePartialOutputMask = m.preservePartialOutputMask;
            for (size_t g = group.size(); g-- > 0;)
                code.erase(code.begin() + static_cast<std::ptrdiff_t>(group[g]));
            --mi;
        }
    }

    // VP: a lane copy out of a temp with one producer (`RCP R2.x, c;
    // MOV R1.z, R2.xxxx`) has the producer write the copy's lanes itself
    // (`RCP R1.z, c`), as the established compiler builds a vector: other readers of
    // the temp read those lanes instead.  A broadcast producer (scalar unit,
    // dot product) fills any lanes; a componentwise one has its source
    // swizzles moved with the lanes.  The copy's lanes have no other writer
    // and nothing reads them before the copy; no loop node lies between the
    // producer and any reader.
    static bool broadcastOp(VOp op)
    {
        return op == VOp::Rcp || op == VOp::Rsq || op == VOp::Ex2 || op == VOp::Lg2 ||
               op == VOp::Dp2 || op == VOp::Dp3 || op == VOp::Dp4;
    }
    static bool componentwiseOp(VOp op)
    {
        return op == VOp::Mov || op == VOp::Add || op == VOp::Mul || op == VOp::Mad ||
               op == VOp::Min || op == VOp::Max || op == VOp::Sge || op == VOp::Slt ||
               op == VOp::Sgt || op == VOp::Sle || op == VOp::Seq || op == VOp::Sne ||
               op == VOp::Frc || op == VOp::Flr || op == VOp::Ssg;
    }
    // `RCP R0.x, c; ...; MOV R0.z, R0.xxxx` is `RCP R0.xz, c`: the copy's
    // lanes join the producer of the lanes it reads, when that producer is
    // their only writer, the copied lanes have no other writer, and nothing
    // reads the copied lanes or crosses a loop node in between.
    bool widenSameRegisterCopy(size_t mi)
    {
        auto& code = program_.instrs;
        const VInstr m = code[mi];
        const int D = m.dst.index, mask = m.dst.writemask;
        int read = 0;
        for (int l = 0; l < 4; ++l)
            if (mask & (1 << l)) read |= 1 << m.srcs[0].swizzle[l];
        if (read & mask) return false;
        size_t pi = code.size();
        for (size_t k = 0; k < code.size(); ++k) {
            const VInstr& vi = code[k];
            if (vi.dst.none || vi.dst.output || vi.dst.address || vi.dst.index != D) continue;
            if (k != mi && (vi.dst.writemask & mask)) return false;
            if (vi.dst.writemask & read) {
                if (pi != code.size() || k > mi) return false;
                if ((vi.dst.writemask & read) != read) return false;
                pi = k;
            }
        }
        if (pi >= mi) return false;
        VInstr& p = code[pi];
        if (p.predicate != 0 || p.ccUpdate) return false;
        const bool bcast = broadcastOp(p.op);
        if (!bcast && !componentwiseOp(p.op)) return false;
        for (size_t k = pi + 1; k < mi; ++k) {
            const VInstr& vi = code[k];
            if (isRegionBoundary(vi.op) ||
                vi.op == VOp::Kil)
                return false;
            for (size_t n = 0; n < vi.srcs.size(); ++n) {
                const VSrc& r = vi.srcs[n];
                if (r.kind != VSrcKind::Temp || r.index != D) continue;
                const int req = requiredSourceMask(vi, n);
                for (int l = 0; l < 4; ++l)
                    if ((req & (1 << l)) && (mask & (1 << r.swizzle[l]))) return false;
            }
        }
        // A producer reading its own register would see the widened lanes.
        for (const VSrc& src : p.srcs)
            if (src.kind == VSrcKind::Temp && src.index == D) return false;
        if (!bcast)
            for (VSrc& src : p.srcs) {
                if (src.kind == VSrcKind::None) continue;
                for (int l = 0; l < 4; ++l)
                    if (mask & (1 << l)) src.swizzle[l] = src.swizzle[m.srcs[0].swizzle[l]];
            }
        p.dst.writemask |= mask;
        code.erase(code.begin() + static_cast<std::ptrdiff_t>(mi));
        return true;
    }

    void packVertexLaneCopies()
    {
        if (profile_ != GeneralProfile::Vertex) return;
        auto& code = program_.instrs;
        const auto tempDst = [](const VDst& d) {
            return !d.none && !d.output && !d.address;
        };
        const auto barrier = [](const VInstr& vi) {
            return isRegionBoundary(vi.op) ||
                   vi.op == VOp::Kil;
        };
        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t mi = 0; mi < code.size() && !changed; ++mi) {
                const VInstr m = code[mi];
                if (m.op != VOp::Mov || !tempDst(m.dst) || m.sat || m.ccUpdate || m.predicate != 0)
                    continue;
                const VSrc& s = m.srcs[0];
                if (s.kind != VSrcKind::Temp || s.neg || s.abs || s.relative) continue;
                if (s.index == m.dst.index) {
                    if (widenSameRegisterCopy(mi)) changed = true;
                    continue;
                }
                const int T = s.index, D = m.dst.index, mask = m.dst.writemask;
                size_t pi = code.size();
                int writersT = 0;
                bool otherWriterD = false;
                for (size_t k = 0; k < code.size(); ++k) {
                    if (!tempDst(code[k].dst)) continue;
                    if (code[k].dst.index == T) { ++writersT; pi = k; }
                    if (k != mi && code[k].dst.index == D && (code[k].dst.writemask & mask))
                        otherWriterD = true;
                }
                if (writersT != 1 || pi >= mi || otherWriterD) continue;
                const VInstr& p = code[pi];
                if (p.predicate != 0 || p.ccUpdate) continue;
                const bool bcast = broadcastOp(p.op);
                if (!bcast && !componentwiseOp(p.op)) continue;
                // Which T lane each D lane takes; every one must be computed.
                std::array<int, 4> from = {-1, -1, -1, -1};
                bool lanesOk = true;
                for (int l = 0; l < 4; ++l) {
                    if (!(mask & (1 << l))) continue;
                    from[l] = s.swizzle[l];
                    if (!bcast && !(p.dst.writemask & (1 << from[l]))) lanesOk = false;
                }
                if (!lanesOk) continue;
                // Other readers of T: each lane they need must be in D.
                std::vector<std::pair<size_t, size_t>> readers;
                bool ok = true;
                size_t last = mi;
                for (size_t k = 0; k < code.size() && ok; ++k) {
                    if (k == mi) continue;
                    for (size_t n = 0; n < code[k].srcs.size(); ++n) {
                        const VSrc& r = code[k].srcs[n];
                        if (r.kind != VSrcKind::Temp || r.index != T) continue;
                        if (k < pi) { ok = false; break; }
                        const int req = requiredSourceMask(code[k], n);
                        for (int l = 0; l < 4 && ok; ++l) {
                            if (!(req & (1 << l))) continue;
                            bool found = false;
                            for (int d = 0; d < 4; ++d)
                                if (from[d] >= 0 && (bcast || from[d] == r.swizzle[l])) found = true;
                            if (!found) ok = false;
                        }
                        readers.push_back({k, n});
                        last = std::max(last, k);
                    }
                }
                if (!ok) continue;
                for (size_t k = pi + 1; k <= last && ok; ++k) {
                    if (barrier(code[k])) ok = false;
                    if (k < mi)
                        for (size_t n = 0; n < code[k].srcs.size(); ++n) {
                            const VSrc& r = code[k].srcs[n];
                            if (r.kind != VSrcKind::Temp || r.index != D) continue;
                            const int req = requiredSourceMask(code[k], n);
                            for (int l = 0; l < 4; ++l)
                                if ((req & (1 << l)) && (mask & (1 << r.swizzle[l]))) ok = false;
                        }
                }
                if (!ok) continue;
                VInstr& np = code[pi];
                if (!bcast)
                    for (VSrc& src : np.srcs) {
                        if (src.kind == VSrcKind::None) continue;
                        const auto old = src.swizzle;
                        for (int l = 0; l < 4; ++l)
                            if (from[l] >= 0) src.swizzle[l] = old[from[l]];
                    }
                np.dst.index = D;
                np.dst.writemask = mask;
                for (const auto& [k, n] : readers) {
                    VSrc& r = code[k].srcs[n];
                    const auto old = r.swizzle;
                    for (int l = 0; l < 4; ++l) {
                        for (int d = 0; d < 4; ++d)
                            if (from[d] >= 0 && (bcast || from[d] == old[l])) { r.swizzle[l] = d; break; }
                    }
                    r.index = D;
                }
                code.erase(code.begin() + static_cast<std::ptrdiff_t>(mi));
                changed = true;
            }
        }
    }

    // Fragment: the two literals of an instruction share its one constant block.
    static bool mergeLiterals(VInstr& vi)
    {
        std::vector<VSrc*> lits;
        for (VSrc& s : vi.srcs)
            if (s.kind == VSrcKind::Literal) lits.push_back(&s);
        if (lits.size() != 2) return false;
        // The established compiler stores -2.5 in the block, not 2.5
        // under a negate: modifiers go into the values.
        for (VSrc* l : lits) {
            for (float& v : l->literal) {
                if (l->abs) v = std::fabs(v);
                if (l->neg) v = -v;
            }
            l->abs = false;
            l->neg = false;
        }
        std::vector<float> vals;
        const auto slot = [&](float v) -> int {
            for (size_t q = 0; q < vals.size(); ++q)
                if (std::memcmp(&vals[q], &v, sizeof v) == 0) return static_cast<int>(q);
            vals.push_back(v);
            return static_cast<int>(vals.size()) - 1;
        };
        std::array<std::array<int, 4>, 2> sw{};
        for (int n = 0; n < 2; ++n)
            for (int l = 0; l < 4; ++l)
                sw[n][l] = (vi.dst.writemask & (1 << l)) ? slot(lits[n]->literal[lits[n]->swizzle[l] & 3]) : -1;
        if (vals.size() > 4) return false;
        std::array<float, 4> block = {0.0f, 0.0f, 0.0f, 0.0f};
        for (size_t q = 0; q < vals.size(); ++q) block[q] = vals[q];
        for (int n = 0; n < 2; ++n) {
            int first = 0;
            for (int l = 0; l < 4; ++l) if (sw[n][l] >= 0) { first = sw[n][l]; break; }
            lits[n]->literal = block;
            for (int l = 0; l < 4; ++l)
                lits[n]->swizzle[l] = static_cast<uint8_t>(sw[n][l] >= 0 ? sw[n][l] : first);
        }
        return true;
    }

    // VP: a single-use product feeding an add is one MAD (measured: the
    // established compiler computes `a + b*2 + c*3 + ...` as MUL, ADD, then a MAD per
    // term; we emitted a MUL per term and an ADD per term).  Only when the
    // MAD reads at most one input register and one constant, as the
    // established compiler does: `b*2 + a` on two inputs stays MUL + ADD rather than
    // staging an input through a MOV.  The product is not moved across a
    // control-flow node, an address write it reads through, or a rewrite of
    // a temp it reads.  The VP MAD rounds the product before the add, so
    // the value is the MUL + ADD value.
    //
    // FP (measured 2026-10-13): the fragment reference fuses too - `a * 1.5
    // - 2.5` is one MADR with both literals in the instruction's one const
    // block ({1.5, -2.5}.x / .y).  A fragment MAD may read one input register
    // and one constant block: one uniform or literal operand, or two literal
    // operands whose values fit one block (merged here).  The product is not
    // saturated or scaled and has the precision of the add, so the MAD rounds
    // it before the add exactly as the MUL did.  Two halves fuse in the
    // established compiler as well: `h * 0.1 + 0.3` is one MADH.
    void fuseVertexMulAdd()
    {
        const bool fragment = profile_ == GeneralProfile::Fragment;
        if (profile_ != GeneralProfile::Vertex && !fragment) return;
        auto& code = program_.instrs;
        const auto barrier = [](const VInstr& vi) {
            return isRegionBoundary(vi.op) ||
                   vi.op == VOp::Kil;
        };
        // Those that tryFuseAddWithMul made.
        if (fragment)
            for (VInstr& vi : code)
                if (vi.op == VOp::Mad) mergeLiterals(vi);
        // The add at i, whose operand k is a product that nothing else writes, as
        // one MAD.  j is where the product is made.
        const auto fuse = [&](size_t i, int k, size_t& j, VInstr& mad) {
            const VInstr& add = code[i];
            const VSrc& p = add.srcs[k];
            const int mask = add.dst.writemask;
            bool identity = true;
            for (int l = 0; l < 4; ++l)
                if ((mask & (1 << l)) && p.swizzle[l] != l) identity = false;
            // Fragment: the add may read the product through a swizzle
            // (`c.y = a - k * b` adds a product computed in lane x
            // into lane y).  MUL is componentwise, so the MAD reads
            // the product's operands through the same swizzle.
            if (!identity && !fragment) return false;
            j = i;
            while (j-- > 0)
                if (!code[j].dst.none && !code[j].dst.output && !code[j].dst.address &&
                    code[j].dst.index == p.index)
                    break;
            if (j >= i) return false;
            const VInstr& mul = code[j];
            int productLanes = 0;
            for (int l = 0; l < 4; ++l)
                if (mask & (1 << l)) productLanes |= 1 << (p.swizzle[l] & 3);
            if (mul.op != VOp::Mul || mul.sat || mul.predicate != 0 || mul.ccUpdate ||
                (mul.dst.writemask & productLanes) != productLanes)
                return false;
            if (fragment && (mul.fpScale != 0 ||
                             mul.fpPrecisionOverride != add.fpPrecisionOverride || add.predicate != 0 ||
                             add.ccUpdate || mul.dst.fp16 != add.dst.fp16 ||
                             mul.scalarSourceDemandMask != 0))
                return false;
            for (size_t m = j + 1; m < i; ++m) {
                const VInstr& mid = code[m];
                if (barrier(mid)) return false;
                for (const VSrc& s : mul.srcs) {
                    if (s.kind == VSrcKind::Temp && !mid.dst.none && !mid.dst.output &&
                        !mid.dst.address && mid.dst.index == s.index)
                        return false;
                    if (s.relative && mid.dst.address) return false;
                }
            }
            const VSrc& other = add.srcs[1 - k];
            std::set<int> inputs;
            int constants = 0;
            for (const VSrc* s : {&mul.srcs[0], &mul.srcs[1], &other}) {
                if (s->kind == VSrcKind::Input) inputs.insert(s->index);
                if (s->kind == VSrcKind::Uniform || s->kind == VSrcKind::Literal) ++constants;
            }
            if (inputs.size() > 1) return false;
            mad = add;
            mad.op = VOp::Mad;
            mad.srcs[0] = mul.srcs[0];
            mad.srcs[1] = mul.srcs[1];
            mad.srcs[2] = other;
            if (!identity) {
                int firstLane = 0;
                while (!(mask & (1 << firstLane))) ++firstLane;
                for (int n = 0; n < 2; ++n) {
                    const auto from = mul.srcs[n].swizzle;
                    for (int l = 0; l < 4; ++l) {
                        const int lane = (mask & (1 << l)) ? l : firstLane;
                        mad.srcs[n].swizzle[l] = from[p.swizzle[lane] & 3];
                    }
                }
            }
            if (p.neg) mad.srcs[0].neg = !mad.srcs[0].neg;
            // Fragment only: two literals share the one block.
            return constants <= 1 || (fragment && constants == 2 && mergeLiterals(mad));
        };
        bool changed = true;
        while (changed) {
            changed = false;
            std::unordered_map<int, int> reads, writes;
            std::unordered_map<int, size_t> firstRead;
            for (size_t i = 0; i < code.size(); ++i) {
                const VInstr& vi = code[i];
                for (const VSrc& s : vi.srcs)
                    if (s.kind == VSrcKind::Temp) {
                        ++reads[s.index];
                        firstRead.emplace(s.index, i);
                    }
                if (!vi.dst.none && !vi.dst.output && !vi.dst.address) ++writes[vi.dst.index];
            }
            for (size_t i = 0; i < code.size() && !changed; ++i) {
                if (code[i].op != VOp::Add) continue;
                for (int k = 0; k < 2 && !changed; ++k) {
                    const VSrc p = code[i].srcs[k];
                    if (p.kind != VSrcKind::Temp || p.abs || writes[p.index] != 1) continue;
                    size_t j = 0;
                    VInstr mad;
                    if (reads[p.index] == 1) {
                        if (!fuse(i, k, j, mad)) continue;
                        code[i] = mad;
                        code.erase(code.begin() + static_cast<std::ptrdiff_t>(j));
                        changed = true;
                        continue;
                    }
                    // All its reads are looked at once, from the first.
                    if (!fragment || firstRead[p.index] != i || (productSplit_ && !splitProducts_) ||
                        !fuse(i, k, j, mad))
                        continue;
                    // A product of a constant that several adds read: v * c is
                    // not kept for them if each can compute it itself.
                    const auto constant = [](const VSrc& s) {
                        return s.kind == VSrcKind::Uniform || s.kind == VSrcKind::Literal;
                    };
                    if (!constant(code[j].srcs[0]) && !constant(code[j].srcs[1])) continue;
                    // The MAD of a half does not round the product.
                    if (code[j].dst.fp16 || code[j].fpPrecisionOverride >= 0) continue;
                    std::vector<std::pair<size_t, VInstr>> fused{{i, mad}};
                    for (size_t m = i + 1; m < code.size(); ++m) {
                        size_t from = 0;
                        const bool first = code[m].srcs[0].kind == VSrcKind::Temp && code[m].srcs[0].index == p.index;
                        const bool second = code[m].srcs[1].kind == VSrcKind::Temp && code[m].srcs[1].index == p.index;
                        if (code[m].op == VOp::Add && first != second && !code[m].srcs[first ? 0 : 1].abs &&
                            fuse(m, first ? 0 : 1, from, mad) && from == j)
                            fused.emplace_back(m, mad);
                    }
                    if (static_cast<int>(fused.size()) != reads[p.index]) continue;
                    productSplit_ = true;
                    if (!splitProducts_) continue;
                    for (const auto& [at, whole] : fused) code[at] = whole;
                    code.erase(code.begin() + static_cast<std::ptrdiff_t>(j));
                    changed = true;
                }
            }
        }
    }

    // A MAD reads an input through a copy.  One copy for all MADs that read the
    // input between two loop or kill instructions, in front of the first.
    void shareMadInputs()
    {
        auto& code = program_.instrs;
        const auto barrier = [](const VInstr& vi) {
            return vi.op == VOp::LoopBegin || vi.op == VOp::Brk || vi.op == VOp::LoopEnd || vi.op == VOp::Kil;
        };
        struct Copy { size_t at = 0; int mask = 0, mads = 0, reg = -1; };
        for (size_t begin = 0; begin < code.size(); ++begin) {
            size_t end = begin;
            std::map<int, Copy> copies;
            const auto each = [&](auto&& what) {
                for (size_t i = begin; i < end; ++i)
                    if (effectiveOp(code[i]) == VOp::Mad)
                        for (size_t k = 0; k < code[i].srcs.size(); ++k) {
                            const VSrc& s = code[i].srcs[k];
                            if (s.kind == VSrcKind::Input && !s.relative && !isHalfPrecisionFragmentInput(s))
                                what(i, k);
                        }
            };
            while (end < code.size() && !barrier(code[end])) ++end;
            each([&](size_t i, size_t k) {
                Copy& c = copies[code[i].srcs[k].index];
                if (c.mads++ == 0) c.at = i;
                c.mask |= inputLanesRead(code[i], k);
            });
            std::multimap<size_t, VInstr> movs;
            for (auto& [input, c] : copies) {
                if (c.mads < 2) continue;
                VInstr mov;
                mov.op = VOp::Mov;
                mov.dst.index = c.reg = newVReg();
                mov.dst.writemask = c.mask;
                program_.vregToFp16[c.reg] = false;
                mov.srcs[0].kind = VSrcKind::Input;
                mov.srcs[0].index = input;
                mov.srcs[0].swizzle = {0, 1, 2, 3};
                movs.emplace(c.at, mov);
            }
            each([&](size_t i, size_t k) {
                VSrc& s = code[i].srcs[k];
                const Copy& c = copies[s.index];
                if (c.reg < 0) return;
                VSrc t = tempSrc(c.reg);
                t.swizzle = s.swizzle;
                t.neg = s.neg;
                t.abs = s.abs;
                s = t;
            });
            for (auto it = movs.rbegin(); it != movs.rend(); ++it)
                code.insert(code.begin() + static_cast<std::ptrdiff_t>(it->first), it->second);
            begin = end + movs.size();
        }
    }

    void legalizeInputOperands()
    {
        std::vector<VInstr> shaped;
        shaped.reserve(program_.instrs.size());
        // Vertex: input register -> (staged vreg, lanes it carries).
        std::unordered_map<int, std::pair<int, int>> vpStagedInputs;
        std::set<size_t> keepPreloadSwizzle;
        // Vertex: the UNION of lanes every non-direct read of an input
        // needs, so the one copy per input carries them all (the established compiler
        // packs n.xxxx and n.wwww into one MOV R0.xy).
        std::unordered_map<int, int> vpNeedLanes;
        if (profile_ == GeneralProfile::Vertex) {
            for (const VInstr& vi : program_.instrs) {
                if (!isArithmeticOp(effectiveOp(vi))) continue;
                int first = -1;
                for (size_t i = 0; i < vi.srcs.size(); ++i) {
                    const VSrc& src = vi.srcs[i];
                    if (src.kind != VSrcKind::Input) continue;
                    if (first < 0) { first = src.index; continue; }
                    if (src.index == first) continue;
                    vpNeedLanes[src.index] |= inputLanesRead(vi, i);
                }
            }
        }

        for (VInstr vi : program_.instrs) {
            const VOp effOp = effectiveOp(vi);
            // Check before a scalar preload replaces the original swizzle
            // with an identity temp source. Materialization must not hide
            // an invalid lane demand from the final emission check.
            if (profile_ == GeneralProfile::Fragment && scalarSourceLaneConflict(vi)) {
                program_.diagnostics.push_back(scalarSourceDiagnostic(vi));
                program_.loweringFailed = true;
                return;
            }
            if (!isArithmeticOp(effOp)) {
                shaped.push_back(vi);
                continue;
            }

            std::vector<int> inputs;
            std::vector<size_t> inlineConstPositions;
            for (size_t srcIndex = 0; srcIndex < vi.srcs.size(); ++srcIndex) {
                const VSrc& src = vi.srcs[srcIndex];
                if (src.kind == VSrcKind::Input &&
                    std::find(inputs.begin(), inputs.end(), src.index) == inputs.end())
                    inputs.push_back(src.index);
                if (src.kind == VSrcKind::Uniform ||
                    src.kind == VSrcKind::Literal)
                    inlineConstPositions.push_back(srcIndex);
            }
            // An NV40 FRAGMENT instruction carries ONE input-source
            // selector, so two operands of register type INPUT read the
            // SAME varying whatever the emitter meant: `a - b` on two
            // varyings emitted as one ADD is `b - b`, silently, and the
            // container's input mask still names both (distinct-varying-sources).
            // Preload whenever an instruction addresses more than one
            // distinct input register - the established compiler does the same, and
            // it is the fragment counterpart of the vertex rule that an
            // instruction addressing two distinct input registers is
            // illegal.
            const bool forceFpInputPreload =
                profile_ == GeneralProfile::Fragment && !inputs.empty() &&
                (effOp == VOp::Mad || inputs.size() > 1);
            // A VERTEX instruction has one input field too.  The established compiler
            // keeps the FIRST operand's input direct and stages every other
            // distinct input through a temp - one MOV per input, reused by
            // later consumers (vp-input-selector-limits, C:/cgdev/vp2in-probe: p*n is
            // MOV R0 <- IN2; MUL o7 <- IN0, R0; n*p stages the position).
            const bool forceVpInputPreload =
                profile_ == GeneralProfile::Vertex && inputs.size() > 1;
            // Fragment: constant sources that read the same block (one uniform, or
            // literals already merged into one 4-value block) are one block,
            // not a conflict: a fused MAD reads {1.5, -2.5}.x and .y.
            size_t distinctConstBlocks = 0;
            for (size_t q = 0; q < inlineConstPositions.size(); ++q) {
                const VSrc& c = vi.srcs[inlineConstPositions[q]];
                bool seen = false;
                for (size_t r = 0; r < q && !seen; ++r) {
                    const VSrc& d = vi.srcs[inlineConstPositions[r]];
                    if (c.kind == VSrcKind::Uniform && d.kind == VSrcKind::Uniform)
                        seen = c.index == d.index;
                    else if (c.kind == VSrcKind::Literal && d.kind == VSrcKind::Literal)
                        seen = std::memcmp(c.literal.data(), d.literal.data(), sizeof(c.literal)) == 0;
                }
                if (!seen) ++distinctConstBlocks;
            }
            // Vertex: the established compiler stages the second read even of one same
            // constant (MOV r0, c[A0.x + 464]; MAD ..., r0, c[A0.x + 464]),
            // so a vertex program counts positions as before.
            const bool needsInlineConstPreload = profile_ == GeneralProfile::Vertex
                ? inlineConstPositions.size() > 1 : distinctConstBlocks > 1;
            if (!forceFpInputPreload && !forceVpInputPreload && !needsInlineConstPreload) {
                shaped.push_back(vi);
                continue;
            }

            std::set<int> directInputs;
            if (profile_ == GeneralProfile::Vertex && !inputs.empty())
                directInputs.insert(inputs.front());
            // FP: an instruction writing a TEMP keeps its first operand's
            // input direct and stages the others (measured: `t = a * b` then
            // used is MOV R0, f[TEX1]; MUL R0, f[TEX0], R0).  One writing the
            // colour stages every input (MOV R0, f[TEX0]; MOV R1, f[TEX1];
            // MUL o0, R0, R1).  MAD keeps its own preload rules.
            if (profile_ == GeneralProfile::Fragment && effOp != VOp::Mad &&
                inputs.size() > 1 && !vi.dst.output && !vi.dst.outputPin &&
                !vi.dst.none)
                directInputs.insert(inputs.front());
            keepPreloadSwizzle.clear();

            struct PendingPreload
            {
                size_t srcIndex = 0;
                VInstr mov;
            };
            std::vector<PendingPreload> fullPreloads;
            std::vector<PendingPreload> halfPreloads;
            std::unordered_map<int, size_t> fpMadPreloads;
            int directFpColor = -1;

            for (size_t srcIndex = 0; srcIndex < vi.srcs.size(); ++srcIndex) {
                VSrc& src = vi.srcs[srcIndex];
                if (src.kind != VSrcKind::Input)
                    continue;
                if (directInputs.find(src.index) != directInputs.end())
                    continue;
                if (profile_ == GeneralProfile::Fragment &&
                    effOp == VOp::Mad &&
                    isHalfPrecisionFragmentInput(src) &&
                    (directFpColor < 0 || directFpColor == src.index)) {
                    // Keep one preclamped color input direct, never two:
                    // the instruction shares a single input selector.
                    // A second color must use the half preload path below
                    // (distinct-varying-sources), otherwise COL0 | COL1 selects FOGC.
                    directFpColor = src.index;
                    continue;
                }
                if (profile_ == GeneralProfile::Vertex) {
                    // The staged copy carries the INPUT'S lanes with the
                    // identity swizzle and the consumer keeps its own swizzle
                    // on the temp (the established compiler's shape: MOV R0.xy <- IN2;
                    // MUL o7 <- IN0.wzyx, R0.yyxx), so one copy per input
                    // serves every later consumer whose lanes it holds -
                    // the list is straight-line here, so it dominates.
                    const int need = inputLanesRead(vi, srcIndex);
                    const auto cached = vpStagedInputs.find(src.index);
                    if (cached != vpStagedInputs.end() &&
                        (cached->second.second & need) == need) {
                        const bool neg = src.neg, abs = src.abs;
                        const auto swz = src.swizzle;
                        src = tempSrc(cached->second.first);
                        src.swizzle = swz;
                        src.neg = neg;
                        src.abs = abs;
                        continue;
                    }
                    VInstr mov;
                    mov.op = VOp::Mov;
                    mov.dst.index = newVReg();
                    mov.dst.writemask = vpNeedLanes.count(src.index)
                        ? (vpNeedLanes[src.index] | need) : need;
                    mov.srcs[0] = src;
                    mov.srcs[0].swizzle = {0, 1, 2, 3};
                    mov.srcs[0].neg = false;
                    mov.srcs[0].abs = false;
                    keepPreloadSwizzle.insert(srcIndex);
                    fullPreloads.push_back(PendingPreload{srcIndex, mov});
                    continue;
                }

                if (profile_ == GeneralProfile::Fragment && effOp == VOp::Mad &&
                    !src.relative && !isHalfPrecisionFragmentInput(src)) {
                    const int need = inputLanesRead(vi, srcIndex);
                    const auto cached = fpMadPreloads.find(src.index);
                    if (cached != fpMadPreloads.end()) {
                        PendingPreload& pending = fullPreloads[cached->second];
                        pending.mov.dst.writemask |= need;
                        const auto swizzle = src.swizzle;
                        const bool neg = src.neg, abs = src.abs;
                        src = tempSrc(pending.mov.dst.index);
                        src.swizzle = swizzle;
                        src.neg = neg;
                        src.abs = abs;
                        continue;
                    }
                    const int input = src.index;
                    const auto sameInput = [input](const VSrc& other) {
                        return other.kind == VSrcKind::Input && !other.relative &&
                               other.index == input;
                    };
                    if (std::count_if(vi.srcs.begin(), vi.srcs.end(), sameInput) > 1) {
                        // One identity copy serves multiple swizzles of the
                        // SAME attribute. Never merge different input indices:
                        // fragment instructions carry just one input selector.
                        VInstr mov;
                        mov.op = VOp::Mov;
                        mov.dst.index = newVReg();
                        mov.dst.writemask = need;
                        program_.vregToFp16[mov.dst.index] = false;
                        mov.srcs[0] = src;
                        mov.srcs[0].swizzle = {0, 1, 2, 3};
                        mov.srcs[0].neg = false;
                        mov.srcs[0].abs = false;
                        fpMadPreloads[input] = fullPreloads.size();
                        keepPreloadSwizzle.insert(srcIndex);
                        fullPreloads.push_back(PendingPreload{srcIndex, mov});
                        continue;
                    }
                }

                VInstr mov;
                mov.op = VOp::Mov;
                mov.dst.index = newVReg();
                mov.dst.writemask = requiredSourceMask(vi, srcIndex);
                mov.dst.fp16 = profile_ == GeneralProfile::Fragment &&
                                isHalfPrecisionFragmentInput(src);
                program_.vregToFp16[mov.dst.index] = mov.dst.fp16;
                mov.srcs[0] = src;
                if (effOp == VOp::Dp3 && profile_ != GeneralProfile::Fragment)
                    composeDp3Swizzle(mov.srcs[0]);
                if (effOp == VOp::Dp3 && profile_ == GeneralProfile::Fragment &&
                    srcIndex == 1) {
                    mov.dst.writemask = 0xb; // the established compiler uses Rn.xyw for FP DP3 rhs.
                    // The lanes the operand names, not xyz: dot(u.xyz, t.yzw)
                    // was dot(u.xyz, t.xyz) (fp-dot-input-swizzle).
                    const auto named = mov.srcs[0].swizzle;
                    mov.srcs[0].swizzle = {named[0], named[1], named[2], named[2]};
                }
                mov.srcs[0].neg = false;
                mov.srcs[0].abs = false;

                PendingPreload pending{srcIndex, mov};
                if (mov.dst.fp16)
                    halfPreloads.push_back(pending);
                else
                    fullPreloads.push_back(pending);
            }

            const int fullCount = static_cast<int>(fullPreloads.size());
            if (profile_ == GeneralProfile::Fragment &&
                halfPreloads.size() == 1 && fullCount > 0) {
                halfPreloads[0].mov.dst.preferredPhys = fullCount == 1 ? 0 : 2;
                int nextFullPhys = 0;
                for (PendingPreload& pending : fullPreloads) {
                    if (nextFullPhys == (halfPreloads[0].mov.dst.preferredPhys >> 1))
                        ++nextFullPhys;
                    pending.mov.dst.preferredPhys = nextFullPhys++;
                }
            }

            auto appendPreload = [&](PendingPreload& pending) {
                shaped.push_back(pending.mov);
                if (profile_ == GeneralProfile::Vertex &&
                    pending.mov.srcs[0].kind == VSrcKind::Input)
                    vpStagedInputs[pending.mov.srcs[0].index] =
                        {pending.mov.dst.index, pending.mov.dst.writemask};

                VSrc& src = vi.srcs[pending.srcIndex];
                const bool neg = src.neg;
                const bool abs = src.abs;
                const auto keptSwizzle = src.swizzle;
                src = tempSrc(pending.mov.dst.index);
                if (profile_ == GeneralProfile::Fragment &&
                    fpScalarSourceIndex(effOp) == static_cast<int>(pending.srcIndex))
                    // A scalar preload writes x, then reads identity. The
                    // established compiler DIVR fixture instead writes w and reads wwww;
                    // both demand just the component the hardware selects.
                    vi.scalarSourceDemandMask = 0x1;
                if (keepPreloadSwizzle.count(pending.srcIndex))
                    src.swizzle = keptSwizzle;
                src.fp16 = pending.mov.dst.fp16;
                if (effOp == VOp::Dp3 && profile_ != GeneralProfile::Fragment)
                    composeDp3Swizzle(src);
                if (effOp == VOp::Dp3 && profile_ == GeneralProfile::Fragment &&
                    pending.srcIndex == 1)
                    src.swizzle = {0, 1, 3, 2};
                src.neg = neg;
                src.abs = abs;
            };

            if (profile_ == GeneralProfile::Fragment && !halfPreloads.empty()) {
                for (PendingPreload& pending : fullPreloads)
                    appendPreload(pending);
                for (PendingPreload& pending : halfPreloads)
                    appendPreload(pending);
            } else {
                std::vector<PendingPreload> ordered;
                ordered.reserve(fullPreloads.size() + halfPreloads.size());
                ordered.insert(ordered.end(), fullPreloads.begin(), fullPreloads.end());
                ordered.insert(ordered.end(), halfPreloads.begin(), halfPreloads.end());
                std::sort(ordered.begin(), ordered.end(),
                          [](const PendingPreload& a, const PendingPreload& b) {
                              return a.srcIndex < b.srcIndex;
                          });
                for (PendingPreload& pending : ordered)
                    appendPreload(pending);
            }

            int keepInlinePosition = -1;
            for (size_t pos : inlineConstPositions) {
                if (vi.srcs[pos].kind == VSrcKind::Literal)
                    keepInlinePosition = static_cast<int>(pos);
            }
            if (keepInlinePosition < 0 && !inlineConstPositions.empty())
                keepInlinePosition = static_cast<int>(inlineConstPositions.front());

            for (size_t srcIndex = 0; srcIndex < vi.srcs.size(); ++srcIndex) {
                VSrc& src = vi.srcs[srcIndex];
                if (src.kind != VSrcKind::Uniform &&
                    src.kind != VSrcKind::Literal)
                    continue;
                if (static_cast<int>(srcIndex) == keepInlinePosition || !needsInlineConstPreload)
                    continue;

                VInstr mov;
                mov.op = VOp::Mov;
                mov.dst.index = newVReg();
                mov.dst.writemask = requiredSourceMask(vi, srcIndex);
                mov.srcs[0] = src;
                shaped.push_back(mov);

                src = tempSrc(mov.dst.index);
                if (profile_ == GeneralProfile::Fragment &&
                    fpScalarSourceIndex(effOp) == static_cast<int>(srcIndex))
                    vi.scalarSourceDemandMask = 0x1;
            }

            if (vi.op == VOp::Dp3 && profile_ != GeneralProfile::Fragment) {
                composeDp3Swizzle(vi.srcs[0]);
                composeDp3Swizzle(vi.srcs[1]);
            }

            shaped.push_back(vi);
        }

        program_.instrs = std::move(shaped);
    }

    // VP: a MOV the allocator coalesced onto its own source register
    // (`MOV R1.x, R1.xxxx`) copies every lane it writes onto itself, so it
    // is dropped (measured: 2xbrz carried three, the established compiler none).
    //
    // FP: the same copy, left mostly by lerp's `MOV a` when `a` already sits
    // in the result register (measured: 230 of the 9194 instructions of the
    // fragment bucket).  It is dropped only as a full-precision R-to-R copy:
    // an H register, a precision or scale stamp, or a fence makes the MOV
    // more than a copy.  When the MOV made its lanes the colour, the
    // instructions that wrote them before do that now.
    void dropSelfMoves()
    {
        const bool fragment = profile_ == GeneralProfile::Fragment;
        auto& code = program_.instrs;
        // With IF blocks the copy into an output stays: the write it would hand
        // the mark of the output to can stand in one arm only.
        const bool blocks = ifBlocksFormed_ != 0;
        const auto selfMove = [fragment, blocks](const VInstr& vi) {
            if (blocks && vi.dst.outputPin) return false;
            if (vi.op != VOp::Mov || vi.dst.none || vi.dst.output || vi.dst.address ||
                vi.sat || vi.ccUpdate || vi.predicate != 0 || vi.stubCoIssuePartner ||
                vi.stubFenceBefore || vi.stubFenceBrBefore)
                return false;
            const VSrc& s = vi.srcs[0];
            if (s.kind != VSrcKind::Temp || s.neg || s.abs || s.relative ||
                vi.dst.phys < 0 || s.phys != vi.dst.phys)
                return false;
            if (fragment && (vi.dst.fp16 || s.fp16 || vi.fpScale != 0 ||
                             vi.fpPrecisionOverride > NVFX_FP_PRECISION_FP32))
                return false;
            for (int l = 0; l < 4; ++l)
                if ((vi.dst.writemask & (1 << l)) && s.swizzle[l] != l) return false;
            return true;
        };
        for (size_t i = 0; fragment && i < code.size(); ++i) {
            if (!code[i].dst.outputPin || !selfMove(code[i])) continue;
            int lanes = code[i].dst.writemask;
            for (size_t k = i; k-- > 0 && lanes != 0;) {
                VInstr& w = code[k];
                if (w.dst.none || w.dst.output || w.dst.address || w.dst.fp16 ||
                    w.dst.phys != code[i].dst.phys || (w.dst.writemask & lanes) == 0)
                    continue;
                w.dst.outputPin = true;
                w.dst.preferredPhys = code[i].dst.preferredPhys;
                if (w.predicate == 0) lanes &= ~w.dst.writemask;
            }
        }
        code.erase(std::remove_if(code.begin(), code.end(), selfMove), code.end());
    }

    // FP: two adjacent MOVs that write different lanes of one register from
    // one source, alike in everything but the write mask and the swizzle,
    // are one MOV (`MOV R0.x, R1.x; MOV R0.y, R1.x` is `MOV R0.xy, R1.x`).
    // A vector built lane by lane left these (measured: 547 such pairs over
    // the two shader sets, 12 in the established compiler's output).  When
    // the source is the destination register itself, the second MOV must not
    // read a lane the first one writes.
    void mergeFragmentLaneMoves()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        const auto plainMov = [](const VInstr& vi) {
            return vi.op == VOp::Mov && !vi.dst.none && !vi.dst.address && !vi.ccUpdate &&
                   !vi.stubCoIssuePartner && vi.scalarSourceDemandMask == 0 &&
                   (vi.dst.output || vi.dst.phys >= 0);
        };
        const auto sameButSwizzle = [](const VSrc& a, const VSrc& b) {
            return a.kind == b.kind && (a.kind == VSrcKind::Temp || a.index == b.index) &&
                   a.phys == b.phys &&
                   a.fp16 == b.fp16 && a.embeddedUniform == b.embeddedUniform &&
                   // bit for bit: +0 and -0 compare equal as floats, and the merged
                   // MOV keeps the first literal block
                   std::memcmp(a.literal.data(), b.literal.data(), sizeof(float) * 4) == 0 &&
                   a.literalLanes == b.literalLanes &&
                   a.neg == b.neg && a.abs == b.abs && a.relative == b.relative &&
                   a.addrReg == b.addrReg && a.addrLane == b.addrLane;
        };
        auto& code = program_.instrs;
        const auto oneWriter = [&](size_t at, const VInstr& a, const VInstr& b) {
            int read = 0;
            for (const VInstr* copy : {&a, &b})
                for (int l = 0; l < 4; ++l)
                    if (copy->dst.writemask & (1 << l)) read |= 1 << copy->srcs[0].swizzle[l];
            while (at-- > 0) {
                if (ifBlocksFormed_ != 0 && isRegionBoundary(code[at].op)) return false;
                const VDst& d = code[at].dst;
                if (!d.none && !d.address && !d.output && d.fp16 == b.srcs[0].fp16 &&
                    d.phys == b.srcs[0].phys && (d.writemask & read))
                    return (d.writemask & read) == read;
            }
            return false;
        };
        for (size_t i = 0; i + 1 < code.size();) {
            VInstr& a = code[i];
            const VInstr& b = code[i + 1];
            bool merge = plainMov(a) && plainMov(b) &&
                !b.stubFenceBefore && !b.stubFenceBrBefore &&
                a.dst.output == b.dst.output && a.dst.fp16 == b.dst.fp16 &&
                (a.dst.output ? a.dst.index == b.dst.index : a.dst.phys == b.dst.phys) &&
                (a.dst.writemask & b.dst.writemask) == 0 &&
                a.sat == b.sat && a.predicate == b.predicate &&
                a.predicateSwizzle == b.predicateSwizzle && a.disablePc == b.disablePc &&
                a.fpScale == b.fpScale && a.fpPrecisionOverride == b.fpPrecisionOverride &&
                a.preservePartialOutputMask == b.preservePartialOutputMask &&
                sameButSwizzle(a.srcs[0], b.srcs[0]);
            if (merge && b.srcs[0].kind == VSrcKind::Temp) {
                const VSrc& s = b.srcs[0];
                const int dstReg = !a.dst.output ? a.dst.phys : a.dst.fp16 ? a.dst.index * 2 : a.dst.index;
                // H(2n) and H(2n+1) are the halves of R(n).  A copy between the
                // two kinds is joined when they do not share a register and one
                // instruction wrote what is read.  Two instructions can each
                // write to the target, and then no copy is left.
                if (s.fp16 != a.dst.fp16)
                    merge = (s.fp16 ? s.phys >> 1 : s.phys) != (a.dst.fp16 ? dstReg >> 1 : dstReg) &&
                            oneWriter(i, a, b);
                else if (s.phys == dstReg)
                    for (int l = 0; l < 4; ++l)
                        if ((b.dst.writemask & (1 << l)) &&
                            (a.dst.writemask & (1 << s.swizzle[l])))
                            merge = false;
            }
            if (!merge) { ++i; continue; }
            for (int l = 0; l < 4; ++l)
                if (b.dst.writemask & (1 << l)) a.srcs[0].swizzle[l] = b.srcs[0].swizzle[l];
            a.dst.writemask |= b.dst.writemask;
            if (b.dst.outputPin) {           // the colour stays marked as such
                a.dst.outputPin = true;
                a.dst.preferredPhys = b.dst.preferredPhys;
            }
            code.erase(code.begin() + static_cast<std::ptrdiff_t>(i) + 1);
        }
    }

    // VP: `mul(M, float4(p, 1.0))` built the float4 in a register (a MOV for
    // p, a MOV for the 1.0) and took four DP4s of it.  A dot product with a
    // vector whose w is 1 is the homogeneous dot product, a.xyz . b.xyz + b.w,
    // which is one DPH per row and needs no 1.0 (measured: the established
    // compiler emits `DPH R0.w, v[0].xyzx, c[259]`; 811 DPH over the vertex
    // programs of the measured set, none here).
    //
    // For a temp whose lane w is written once, by a MOV of the literal 1, and
    // whose every reader of lane w is a DP4 after that MOV reading the temp
    // unswizzled: each DP4 becomes a DPH with the temp first, and the MOV of
    // the 1.0 goes.  When that leaves the temp as a plain copy of p read by
    // those DPHs alone, they read p itself and the copy goes too.
    void foldVertexHomogeneousDots()
    {
        if (profile_ != GeneralProfile::Vertex) return;
        auto& code = program_.instrs;
        for (const VInstr& vi : code)
            if (isRegionBoundary(vi.op)) return;
        const auto writesTemp = [](const VInstr& vi, int reg) {
            return !vi.dst.none && !vi.dst.output && !vi.dst.address && vi.dst.index == reg;
        };
        for (size_t wi = 0; wi < code.size(); ++wi) {
            const VInstr one = code[wi];
            if (one.op != VOp::Mov || one.dst.none || one.dst.output || one.dst.address ||
                one.dst.writemask != 0x8 || one.sat || one.ccUpdate || one.predicate != 0)
                continue;
            const VSrc& lit = one.srcs[0];
            if (lit.kind != VSrcKind::Literal || lit.neg || lit.literal[lit.swizzle[3] & 3] != 1.0f)
                continue;
            const int T = one.dst.index;
            bool ok = true;
            std::vector<std::pair<size_t, size_t>> dots;      // (instruction, operand) reading T.w
            for (size_t k = 0; k < code.size() && ok; ++k) {
                const VInstr& vi = code[k];
                if (k != wi && writesTemp(vi, T) && (vi.dst.writemask & 0x8)) ok = false;
                int operandsOfT = 0;
                for (size_t n = 0; n < vi.srcs.size() && ok; ++n) {
                    const VSrc& r = vi.srcs[n];
                    if (r.kind != VSrcKind::Temp || r.index != T) continue;
                    ++operandsOfT;
                    if (!(inputLanesRead(vi, n) & 0x8)) continue;
                    // A negated or absolute read is not homogeneous: dot(-h, row)
                    // is -(p . row.xyz) - row.w, and a DPH of -h would add +row.w.
                    const bool plain = r.swizzle == std::array<uint8_t, 4>{0, 1, 2, 3} &&
                                       !r.abs && !r.neg;
                    if (vi.op != VOp::Dp4 || k < wi || n > 1 || !plain || vi.predicate != 0)
                        ok = false;
                    else
                        dots.push_back({k, n});
                }
                if (vi.op == VOp::Dp4 && operandsOfT > 1) ok = false;
            }
            if (!ok || dots.empty()) continue;
            for (const auto& [k, n] : dots) {
                VInstr& dp = code[k];
                dp.op = VOp::Dph;
                if (n == 1) std::swap(dp.srcs[0], dp.srcs[1]);
                dp.srcs[0].swizzle = {0, 1, 2, 0};
            }
            code.erase(code.begin() + static_cast<std::ptrdiff_t>(wi));

            // The temp may now be a plain copy the DPHs can read through.
            size_t ci = code.size();
            int writers = 0;
            for (size_t k = 0; k < code.size(); ++k)
                if (writesTemp(code[k], T)) { ++writers; ci = k; }
            if (writers == 1) {
                const VInstr copy = code[ci];
                const VSrc x = copy.srcs[0];
                bool through = copy.op == VOp::Mov && (copy.dst.writemask & 0x7) == 0x7 &&
                    !copy.sat && !copy.ccUpdate && copy.predicate == 0 && !x.relative &&
                    (x.kind == VSrcKind::Input || x.kind == VSrcKind::Temp) &&
                    !(x.kind == VSrcKind::Temp && x.index == T);
                std::vector<size_t> readers;
                for (size_t k = 0; k < code.size() && through; ++k)
                    for (size_t n = 0; n < code[k].srcs.size(); ++n) {
                        const VSrc& r = code[k].srcs[n];
                        if (r.kind != VSrcKind::Temp || r.index != T) continue;
                        // one input register per instruction: the row must not be one
                        if (code[k].op != VOp::Dph || n != 0 || k < ci || r.neg || r.abs ||
                            (x.kind == VSrcKind::Input && code[k].srcs[1].kind == VSrcKind::Input))
                            through = false;
                        else
                            readers.push_back(k);
                    }
                if (through && x.kind == VSrcKind::Temp)
                    for (size_t k = ci + 1; k < code.size() && through; ++k)
                        if (writesTemp(code[k], x.index) &&
                            std::any_of(readers.begin(), readers.end(), [&](size_t r) { return r > k; }))
                            through = false;
                if (through && !readers.empty()) {
                    for (size_t k : readers) {
                        VSrc& r = code[k].srcs[0];
                        const auto swz = r.swizzle;
                        r = x;
                        for (int l = 0; l < 4; ++l) r.swizzle[l] = x.swizzle[swz[l]];
                    }
                    code.erase(code.begin() + static_cast<std::ptrdiff_t>(ci));
                }
            }
            wi = static_cast<size_t>(-1);   // the list changed: start over
        }
    }

    // VP: a value computed into a temp and then copied whole to an output
    // (`DP4 R0.w ..; DP4 R0.z ..; ..; MOV o[HPOS], R0`) is computed into the
    // output (measured: the established compiler writes `DP4 o[HPOS].w, ..`;
    // 598 such copies over the vertex programs of the measured set against
    // its 176).  The temp must be read by that copy alone and written only
    // before it, by lane-wise or dot-product instructions that do not read
    // it; nothing else may write those output lanes in between.
    //
    // The copy may reorder or repeat lanes (`DP3 R0.x ..; MOV o[TEX1].z,
    // R0.xxxx` is `DP3 o[TEX1].z ..`): output lane l takes the temp lane the
    // copy's swizzle names, every such temp lane must be written, and each
    // writer then writes the output lanes fed from its lanes.  A lane-wise
    // writer reads, for output lane l, what it read for the temp lane; a dot
    // product gives every lane the same value and reads as before.  Several
    // writers of one lane stay in their order, so the last one still wins.
    void writeVertexOutputsDirectly()
    {
        if (profile_ != GeneralProfile::Vertex) return;
        auto& code = program_.instrs;
        for (const VInstr& vi : code)
            if (isRegionBoundary(vi.op)) return;
        for (size_t mi = 0; mi < code.size(); ++mi) {
            const VInstr mov = code[mi];
            const VSrc& s = mov.srcs[0];
            if (mov.op != VOp::Mov || !mov.dst.output || mov.dst.userClipOutput || mov.sat ||
                mov.ccUpdate || mov.predicate != 0 || s.kind != VSrcKind::Temp || s.neg || s.abs)
                continue;
            bool ok = true;
            // from[l]: the temp lane output lane l takes; needed: those lanes
            std::array<int, 4> from = {-1, -1, -1, -1};
            int needed = 0;
            for (int l = 0; l < 4; ++l)
                if (mov.dst.writemask & (1 << l)) {
                    from[l] = s.swizzle[l];
                    needed |= 1 << from[l];
                }
            const int T = s.index;
            std::vector<std::pair<size_t, int>> writers;     // (instruction, its new output mask)
            std::array<int, 4> writersOfLane = {0, 0, 0, 0};
            for (size_t k = 0; k < code.size() && ok; ++k) {
                const VInstr& vi = code[k];
                for (const VSrc& r : vi.srcs)
                    if (r.kind == VSrcKind::Temp && r.index == T && k != mi) ok = false;
                if (vi.dst.none || vi.dst.output || vi.dst.address || vi.dst.index != T) continue;
                const bool laneWise = componentwiseOp(vi.op) || vi.op == VOp::Dp3 ||
                                      vi.op == VOp::Dp4 || vi.op == VOp::Dph;
                if (k > mi || !laneWise || vi.sat || vi.ccUpdate || vi.predicate != 0)
                    ok = false;
                int outMask = 0;
                for (int l = 0; l < 4; ++l) {
                    if (vi.dst.writemask & (1 << l)) ++writersOfLane[l];
                    if (from[l] >= 0 && (vi.dst.writemask & (1 << from[l]))) outMask |= 1 << l;
                }
                // A writer none of whose lanes the copy takes would be left
                // writing a temp nobody reads: leave such a shape alone.
                if (outMask == 0) ok = false;
                writers.push_back({k, outMask});
            }
            for (int l = 0; l < 4; ++l)
                if ((needed & (1 << l)) && writersOfLane[l] == 0) ok = false;
            if (!ok || writers.empty()) continue;
            for (size_t k = writers.front().first; k < mi && ok; ++k)
                if (code[k].dst.output && !code[k].dst.none && code[k].dst.index == mov.dst.index &&
                    (code[k].dst.writemask & mov.dst.writemask))
                    ok = false;
            if (!ok) continue;
            for (const auto& [k, outMask] : writers) {
                VInstr& w = code[k];
                if (componentwiseOp(w.op))
                    for (VSrc& src : w.srcs) {
                        if (src.kind == VSrcKind::None) continue;
                        const auto old = src.swizzle;
                        for (int l = 0; l < 4; ++l)
                            if (outMask & (1 << l)) src.swizzle[l] = old[from[l]];
                    }
                w.dst = mov.dst;
                w.dst.writemask = outMask;
            }
            code.erase(code.begin() + static_cast<std::ptrdiff_t>(mi));
            --mi;
        }
    }

    // FP: every temp gets a whole register, also a scalar that uses one
    // lane of it.  A program that holds more values at a time than the
    // hardware has registers was refused for that alone (measured: a terrain
    // shader holding 58 values at its peak, 33 of them scalars).  When the
    // peak is over the budget, scalars are packed four to a register: each
    // one is given a lane of a shared register for exactly its lifetime, its
    // writers write that lane and its readers read it.
    //
    // By default only a program that could not be allocated otherwise is
    // touched, so no accepted program changes; -O4 packs every program, which
    // lowers the register count below what one register per value gives.  A
    // scalar is packed only when every writer is
    // an operation whose result lane does not matter (a componentwise
    // operation, a dot product, a select) and every reader takes it through
    // lane x of its swizzle.  In a hardware loop a value that reaches an
    // iteration from outside it, or from the iteration before, keeps its lane
    // for the whole loop.
    bool packScalarsAlways_ = false;
    bool joinLanes_ = false;
    size_t joinLaneDistance_ = 48;
    int joinedLanePairs_ = 0;
    std::map<std::string, int>* joinReasons_ = nullptr;
    bool keepLoweredOrder_ = false;
    bool orderForFewLive_ = false;
    bool keepReads_ = false;
    bool loweredOrderFewerLive_ = false;
    // FP: two instructions that do the same operation on one lane each
    // become one instruction on two lanes:
    //     MUL H1.x, H5.x, H7.x;  ...;  MUL H2.x, H5.w, H7.y
    // is  MUL H9.xy, H5.xwww, H7.xyyy
    // with the readers of H1.x and H2.x reading H9.x and H9.y.  The second
    // instruction moves up to the first, so nothing between them may write
    // what it reads or read what it writes, and no region border may lie
    // between them.  Each operand slot has to name one register for both
    // lanes (the same temporary, input or constant; a joined pair counts,
    // which lets a chain join from the top), with the same negate and
    // absolute value.  Operands are swapped only where the order cannot
    // change a value: never for MIN and MAX (a NaN on one side).  No copy is
    // ever added.  Runs on the virtual program, before scalar packing and
    // register allocation, where the lanes are still free.  With apply ==
    // false it only counts whether a first pair exists.
    int joinFragmentLaneOperations(bool apply, size_t distance)
    {
        if (profile_ != GeneralProfile::Fragment) return 0;
        return joinLaneOperations(program_.instrs, program_.vregToFp16, nextVReg_, apply, distance, joinReasons_);
    }

public:
    // The step itself, on a list of instructions alone, so that it can be
    // tried on lists made by hand (tests/fp_join_lanes_unit_test.cpp).
    static int joinLaneOperations(std::vector<VInstr>& code, std::unordered_map<int, bool>& vregToFp16,
                                  int& nextVReg, bool apply, size_t distance,
                                  std::map<std::string, int>* joinReasons_)
    {
        const auto tempDst = [](const VDst& d) { return !d.none && !d.output && !d.address; };
        const auto joinable = [](VOp op) {
            return op == VOp::Mov || op == VOp::Add || op == VOp::Mul || op == VOp::Mad ||
                   op == VOp::Min || op == VOp::Max || op == VOp::Sge || op == VOp::Slt ||
                   op == VOp::Sgt || op == VOp::Sle || op == VOp::Seq || op == VOp::Sne;
        };
        struct Info { int writes = 0; int mask = 0; bool movable = true; };
        std::unordered_map<int, Info> info;
        for (const VInstr& vi : code) {
            for (size_t n = 0; n < vi.srcs.size(); ++n) {
                const VSrc& s = vi.srcs[n];
                if (s.kind != VSrcKind::Temp) continue;
                Info& r = info[s.index];
                if (vi.op == VOp::Kil) r.movable = false;
                const int req = requiredSourceMask(vi, n);
                for (int l = 0; l < 4; ++l)
                    if ((req & (1 << l)) && s.swizzle[l] != 0) r.movable = false;
            }
            if (!tempDst(vi.dst)) continue;
            Info& w = info[vi.dst.index];
            ++w.writes;
            w.mask |= vi.dst.writemask;
        }
        const auto candidate = [&](const VInstr& vi) {
            if (!joinable(vi.op) || !tempDst(vi.dst) || vi.dst.writemask != 0x1) return false;
            if (vi.dst.preferredPhys >= 0 || vi.dst.outputPin || vi.ccUpdate || vi.predicate != 0 ||
                vi.selPerLane || vi.selCcPreset || vi.stubCoIssuePartner || vi.stubFenceBefore ||
                vi.stubFenceBrBefore || vi.scalarSourceDemandMask != 0 || vi.preservePartialOutputMask ||
                vi.branch != 0 || vi.arms >= 0)
                return false;
            for (const VSrc& s : vi.srcs)
                if (s.kind != VSrcKind::None && s.relative) return false;
            const auto it = info.find(vi.dst.index);
            return it != info.end() && it->second.writes == 1 && it->second.mask == 0x1 && it->second.movable;
        };
        const auto oneRegister = [](const VSrc& a, const VSrc& b) {
            if (a.kind != b.kind || a.neg != b.neg || a.abs != b.abs || a.fp16 != b.fp16) return false;
            if (a.kind == VSrcKind::None) return true;
            if (a.kind == VSrcKind::Literal)
                return a.literal == b.literal && a.literalLanes == b.literalLanes && a.swizzle[0] == b.swizzle[0];
            return a.index == b.index && a.embeddedUniform == b.embeddedUniform;
        };
        const auto sameShape = [](const VInstr& a, const VInstr& b) {
            return a.op == b.op && a.dst.fp16 == b.dst.fp16 && a.sat == b.sat && a.fpScale == b.fpScale &&
                   a.fpPrecisionOverride == b.fpPrecisionOverride && a.disablePc == b.disablePc;
        };
        // For the report only: why an instruction that writes one lane found
        // no partner, judged at the nearest later instruction of its kind.
        const auto oneLane = [&](const VInstr& vi) {
            return joinable(vi.op) && tempDst(vi.dst) && vi.dst.writemask == 0x1;
        };
        const auto notCandidate = [&](const VInstr& vi) -> const char* {
            const auto it = info.find(vi.dst.index);
            if (it != info.end() && it->second.writes > 1)
                return it->second.mask == 0x1 ? "several writes of lane x only" : "several writes, other lanes too";
            if (it != info.end() && !it->second.movable) return "a reader takes another lane, or a kill reads it";
            return "pinned, conditional or marked";
        };
        const auto note = [&](const char* why) { if (joinReasons_) ++(*joinReasons_)[why]; };
        int joined = 0;
        for (size_t i = 0; i < code.size(); ++i) {
            if (!candidate(code[i])) {
                if (joinReasons_ && oneLane(code[i])) note(notCandidate(code[i]));
                // Writes of one lane other than x are no candidates at all so
                // far; the report counts them, or it would name a small part
                // of what stays alone.
                const int m = code[i].dst.writemask;
                if (joinReasons_ && joinable(code[i].op) && tempDst(code[i].dst) && (m == 2 || m == 4 || m == 8)) {
                    const auto it = info.find(code[i].dst.index);
                    note(it != info.end() && it->second.writes == 1 ? "the only write of its register, to lane y, z or w"
                                                                    : "lane y, z or w of a register filled lane by lane");
                }
                continue;
            }
            const char* refused = "no instruction of its kind within the distance";
            bool judged = false;
            const auto refuse = [&](const char* why) { if (!judged) { refused = why; judged = true; } };
            bool didJoin = false;
            for (size_t j = i + 1; j < code.size() && j - i <= distance; ++j) {
                if (isRegionBoundary(code[j].op)) { refuse("a region border comes first"); break; }
                if (joinReasons_ && !judged && oneLane(code[j]) && code[j].op == code[i].op) {
                    if (!candidate(code[j])) refuse(notCandidate(code[j]));
                    else if (!sameShape(code[i], code[j])) refuse("other bank, saturate, scale or precision");
                }
                if (!candidate(code[j]) || !sameShape(code[i], code[j])) continue;
                VInstr b = code[j];
                const bool direct = oneRegister(code[i].srcs[0], b.srcs[0]) && oneRegister(code[i].srcs[1], b.srcs[1]);
                const bool swappable = b.op == VOp::Mul || b.op == VOp::Add || b.op == VOp::Mad ||
                                       b.op == VOp::Seq || b.op == VOp::Sne;
                if (!direct) {
                    if (!swappable) { refuse("operands in different registers"); continue; }
                    std::swap(b.srcs[0], b.srcs[1]);
                    if (!oneRegister(code[i].srcs[0], b.srcs[0]) || !oneRegister(code[i].srcs[1], b.srcs[1])) {
                        refuse("operands in different registers");
                        continue;
                    }
                }
                if (!oneRegister(code[i].srcs[2], b.srcs[2])) { refuse("operands in different registers"); continue; }
                bool free = true;
                for (const VSrc& s : b.srcs)
                    if (s.kind == VSrcKind::Temp && s.index == code[i].dst.index) free = false;
                for (size_t k = i + 1; k < j && free; ++k) {
                    const VInstr& between = code[k];
                    if (tempDst(between.dst))
                        for (const VSrc& s : b.srcs)
                            if (s.kind == VSrcKind::Temp && s.index == between.dst.index) free = false;
                    for (const VSrc& s : between.srcs)
                        if (s.kind == VSrcKind::Temp && s.index == b.dst.index) free = false;
                }
                if (!free) { refuse("the second depends on the first or on something between them"); continue; }
                didJoin = true;
                ++joined;
                if (!apply) return joined;
                const int first = code[i].dst.index, second = b.dst.index;
                const int both = nextVReg++;
                vregToFp16[both] = code[i].dst.fp16;
                VInstr& a = code[i];
                for (size_t n = 0; n < a.srcs.size(); ++n) {
                    if (a.srcs[n].kind == VSrcKind::None) continue;
                    const uint8_t la = a.srcs[n].swizzle[0], lb = b.srcs[n].swizzle[0];
                    a.srcs[n].swizzle = {la, lb, lb, lb};
                }
                a.dst.index = both;
                a.dst.writemask = 0x3;
                code.erase(code.begin() + static_cast<std::ptrdiff_t>(j));
                for (VInstr& vi : code)
                    for (VSrc& s : vi.srcs) {
                        if (s.kind != VSrcKind::Temp || (s.index != first && s.index != second)) continue;
                        if (s.index == second)
                            for (uint8_t& lane : s.swizzle)
                                if (lane == 0) lane = 1;
                        s.index = both;
                    }
                info[both] = Info{1, 0x3, false};
                break;
            }
            if (!didJoin) note(refused);
        }
        return joined;
    }

private:
    void packFragmentScalarsWhenOverBudget()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        auto& code = program_.instrs;
        const size_t none = std::numeric_limits<size_t>::max();
        struct Info {
            int mask = 0;
            size_t first = std::numeric_limits<size_t>::max();
            size_t last = 0;
            bool packable = true;
        };
        std::unordered_map<int, Info> info;
        // A select writes its result before it reads its condition and its
        // taken value, so those may not sit in the result's register at all
        // (the emitter refuses that): such pairs get different registers.
        std::unordered_map<int, std::set<int>> apart;
        const auto tempDst = [](const VDst& d) { return !d.none && !d.output && !d.address; };
        const auto lanePlain = [](VOp op) {
            return componentwiseOp(op) || op == VOp::SelPred;
        };
        for (size_t i = 0; i < code.size(); ++i) {
            const VInstr& vi = code[i];
            for (size_t n = 0; n < vi.srcs.size(); ++n) {
                const VSrc& s = vi.srcs[n];
                if (s.kind != VSrcKind::Temp) continue;
                Info& r = info[s.index];
                r.last = std::max(r.last, i);
                if (s.fp16 || vi.op == VOp::Kil) r.packable = false;
                const int req = requiredSourceMask(vi, n);
                for (int l = 0; l < 4; ++l)
                    if ((req & (1 << l)) && s.swizzle[l] != 0) r.packable = false;
            }
            if (!tempDst(vi.dst)) continue;
            if (vi.op == VOp::SelPred)
                for (int n = 0; n < 2; ++n)
                    if (vi.srcs[n].kind == VSrcKind::Temp && vi.srcs[n].index != vi.dst.index) {
                        apart[vi.dst.index].insert(vi.srcs[n].index);
                        apart[vi.srcs[n].index].insert(vi.dst.index);
                    }
            Info& w = info[vi.dst.index];
            w.mask |= vi.dst.writemask;
            if (w.first == none) w.first = i;
            w.last = std::max(w.last, i);
            const bool laneFree = lanePlain(vi.op) || vi.op == VOp::Dp2 || vi.op == VOp::Dp3 ||
                                  vi.op == VOp::Dp4;
            if (!laneFree || vi.dst.fp16 || vi.dst.preferredPhys >= 0 || vi.dst.outputPin ||
                vi.ccUpdate || vi.predicate != 0 || vi.selPerLane || vi.stubCoIssuePartner ||
                vi.stubFenceBefore || vi.stubFenceBrBefore || vi.scalarSourceDemandMask != 0 ||
                vi.preservePartialOutputMask)
                w.packable = false;
        }
        // A hardware loop runs its body again: a value written before the
        // loop and read inside it is read by the next iteration too, so it
        // lives to the end of the loop (the allocator's own rule).  A value
        // written inside the loop is written again before each read.
        {
            std::vector<size_t> open;
            for (size_t i = 0; i < code.size(); ++i) {
                if (code[i].op == VOp::LoopBegin) { open.push_back(i); continue; }
                if (code[i].op != VOp::LoopEnd || open.empty()) continue;
                const size_t begin = open.back();
                open.pop_back();
                for (size_t k = begin + 1; k < i; ++k)
                    for (const VSrc& s : code[k].srcs) {
                        if (s.kind != VSrcKind::Temp) continue;
                        Info& r = info[s.index];
                        if (r.first == none) continue;
                        // read before its write inside the loop: the value
                        // comes round from the previous iteration
                        if (r.first > k) r.first = begin;
                        if (r.first <= begin) r.last = std::max(r.last, i);
                    }
            }
            if (!open.empty()) return;      // an unclosed loop: leave the program alone
        }
        int peak = 0;
        {
            std::vector<int> begins(code.size() + 1, 0), ends(code.size() + 1, 0);
            for (const auto& [vreg, r] : info) {
                if (r.first == none) continue;
                ++begins[r.first];
                ++ends[std::max(r.first, r.last)];
            }
            int live = 0;
            for (size_t i = 0; i < code.size(); ++i) {
                live += begins[i];
                peak = std::max(peak, live);
                live -= ends[i];
            }
        }
        // 48 registers: the highest usable fragment temp index is 47.
        if (peak <= 48 && !packScalarsAlways_) return;

        std::vector<int> scalars;
        for (const auto& [vreg, r] : info) {
            if (r.first == none || !r.packable || r.mask != 0x1) continue;
            const auto half = program_.vregToFp16.find(vreg);
            if (half != program_.vregToFp16.end() && half->second) continue;
            scalars.push_back(vreg);
        }
        std::sort(scalars.begin(), scalars.end(), [&](int a, int b) {
            const Info& x = info[a];
            const Info& y = info[b];
            return x.first != y.first ? x.first < y.first : a < b;
        });
        // A lane is free for a scalar defined strictly after its occupant's
        // last read: a select writes its result before it reads its
        // condition, so the two may not share an instruction.
        struct Shared { int vreg; std::array<size_t, 4> busyUntil; std::array<bool, 4> used; };
        std::vector<Shared> shared;
        std::unordered_map<int, std::pair<int, int>> placed;   // scalar -> (register, lane)
        for (int vreg : scalars) {
            const Info& r = info[vreg];
            bool done = false;
            const auto keepApart = apart.find(vreg);
            for (Shared& sh : shared) {
                bool clash = false;
                if (keepApart != apart.end())
                    for (int other : keepApart->second) {
                        const auto at = placed.find(other);
                        if (at != placed.end() && at->second.first == sh.vreg) clash = true;
                    }
                if (clash) continue;
                for (int l = 0; l < 4 && !done; ++l) {
                    if (sh.used[l] && sh.busyUntil[l] >= r.first) continue;
                    sh.used[l] = true;
                    sh.busyUntil[l] = std::max(r.first, r.last);
                    placed[vreg] = {sh.vreg, l};
                    done = true;
                }
                if (done) break;
            }
            if (done) continue;
            Shared sh{newVReg(), {0, 0, 0, 0}, {false, false, false, false}};
            sh.used[0] = true;
            sh.busyUntil[0] = std::max(r.first, r.last);
            placed[vreg] = {sh.vreg, 0};
            shared.push_back(sh);
        }
        for (VInstr& vi : code) {
            const auto dstPlace = tempDst(vi.dst) ? placed.find(vi.dst.index) : placed.end();
            // The writer writes lane x, so each operand is read through
            // swizzle lane x alone: say so in every lane, and the result
            // lane can move without touching the operands again.
            if (dstPlace != placed.end() && lanePlain(vi.op))
                for (size_t n = vi.op == VOp::SelPred ? 1 : 0; n < vi.srcs.size(); ++n) {
                    VSrc& s = vi.srcs[n];
                    if (s.kind == VSrcKind::None) continue;
                    const uint8_t lane = s.swizzle[0];
                    s.swizzle = {lane, lane, lane, lane};
                }
            for (VSrc& s : vi.srcs) {
                if (s.kind != VSrcKind::Temp) continue;
                const auto at = placed.find(s.index);
                if (at == placed.end()) continue;
                for (uint8_t& lane : s.swizzle)
                    if (lane == 0) lane = static_cast<uint8_t>(at->second.second);
                s.index = at->second.first;
            }
            if (dstPlace != placed.end()) {
                vi.dst.writemask = 1 << dstPlace->second.second;
                vi.dst.index = dstPlace->second.first;
            }
        }
    }

    // FP: selects that test one condition load the condition register once.
    // `MOVC RC.x, R3.x; MOV R10(NE.x), a; MOVC RC.x, R3.x; MOV R2(NE.x), b`
    // needs the second MOVC only if something wrote RC.x or R3.x in between.
    // The walk keeps, per condition-register lane, the register lane it was
    // loaded from; a select whose tested lanes are all loaded from the lanes
    // it would load drops its condition operand.  Any other writer of the
    // condition register and any loop marker forgets everything, and a write
    // to a register forgets the lanes loaded from it.  Runs after the
    // ordering pass (nothing moves a select afterwards) and before
    // fuseFragmentSelectConditions, which needs the condition to have a
    // single reader left.
    void shareFragmentSelectConditions()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        struct Loaded { int vreg = -1; uint8_t lane = 0; bool neg = false; bool abs = false; };
        std::array<Loaded, 4> rc;
        for (VInstr& vi : program_.instrs) {
            if (vi.op == VOp::SelPred && !vi.selCcPreset) {
                const VSrc c = vi.srcs[0];
                const int ccMask = vi.selPerLane ? (vi.dst.writemask & 0xf) : 0x1;
                const bool temp = c.kind == VSrcKind::Temp && !c.relative;
                bool held = temp && ccMask != 0;
                for (int l = 0; l < 4 && held; ++l)
                    if (ccMask & (1 << l))
                        held = rc[l].vreg == c.index && rc[l].lane == c.swizzle[l] &&
                               rc[l].neg == c.neg && rc[l].abs == c.abs;
                if (held) {
                    vi.srcs[0] = VSrc{};
                    vi.selCcPreset = true;
                } else {
                    for (int l = 0; l < 4; ++l)
                        if (ccMask & (1 << l)) {
                            rc[l] = Loaded{};
                            if (temp) rc[l] = Loaded{c.index, c.swizzle[l], c.neg, c.abs};
                        }
                }
            } else if (vi.ccUpdate || vi.op == VOp::SelPred || vi.op == VOp::Kil ||
                       vi.op == VOp::Ftoi || isRegionBoundary(vi.op)) {
                rc.fill(Loaded{});
            }
            if (!vi.dst.none && !vi.dst.output && !vi.dst.address)
                for (Loaded& r : rc)
                    if (r.vreg == vi.dst.index && (vi.dst.writemask & (1 << r.lane))) r = Loaded{};
        }
    }

    // FP: a select's condition is written to the condition register by the
    // instruction that computes it.  `SLT R4.x, a, b; MOVC RC.x, R4.x;
    // MOV R0(NE.x), v` is `SLTC RC.x, a, b; MOV R0(NE.x), v` (the
    // established compiler: MULXC RC.x, H3, H3.y before a predicated
    // fetch), which saves the MOV and the condition's register.  The
    // condition has that one writer and the select as its one reader, the
    // writer carries no saturate, scale, precision stamp or register pin
    // (so the value the MOV would have tested is the value it computes),
    // it writes exactly the lanes the select tests, and nothing between
    // the two reads or writes the condition register (or the writer can
    // move down to the select, below).  Runs after the ordering pass:
    // nothing else moves an instruction afterwards.
    void fuseFragmentSelectConditions()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        auto& code = program_.instrs;
        const auto tempDst = [](const VDst& d) { return !d.none && !d.output && !d.address; };
        const auto touchesCc = [](const VInstr& vi) {
            return vi.predicate != 0 || vi.ccUpdate || vi.op == VOp::Kil || vi.op == VOp::Ftoi ||
                   vi.op == VOp::SelPred || isRegionBoundary(vi.op);
        };
        for (size_t si = 0; si < code.size(); ++si) {
            VInstr& sel = code[si];
            if (sel.op != VOp::SelPred || sel.selCcPreset) continue;
            const VSrc c = sel.srcs[0];
            if (c.kind != VSrcKind::Temp || c.neg || c.abs || c.relative) continue;
            const int ccMask = sel.selPerLane ? (sel.dst.writemask & 0xf) : 0x1;
            bool ok = true;
            for (int l = 0; l < 4 && ok; ++l)
                if ((ccMask & (1 << l)) && c.swizzle[l] != l) ok = false;
            size_t pi = code.size();
            for (size_t k = 0; k < code.size() && ok; ++k) {
                if (tempDst(code[k].dst) && code[k].dst.index == c.index) {
                    if (pi != code.size() || k >= si) ok = false;
                    else pi = k;
                }
                for (size_t n = 0; n < code[k].srcs.size() && ok; ++n)
                    if (code[k].srcs[n].kind == VSrcKind::Temp && code[k].srcs[n].index == c.index &&
                        !(k == si && n == 0))
                        ok = false;
            }
            if (!ok || pi == code.size()) continue;
            VInstr& p = code[pi];
            if (!componentwiseOp(p.op) || p.predicate != 0 || p.ccUpdate || p.sat ||
                p.fpScale != 0 || p.fpPrecisionOverride != -1 || p.dst.fp16 ||
                p.dst.outputPin || p.dst.preferredPhys >= 0 || p.preservePartialOutputMask ||
                p.scalarSourceDemandMask != 0 || p.stubCoIssuePartner || p.stubFenceBefore ||
                p.stubFenceBrBefore || (p.dst.writemask & 0xf) != ccMask)
                continue;
            bool ccBetween = false;
            for (size_t k = pi + 1; k < si; ++k)
                if (touchesCc(code[k])) ccBetween = true;
            if (ccBetween) {
                // Something between the two uses the condition register.
                // The compare moves down to its select when that costs no
                // register and changes no value: no loop boundary lies
                // between, and each register it reads is not written in
                // between and is still read at or after the select (so its
                // live range does not grow).
                for (size_t k = pi + 1; k < si && ok; ++k) {
                    const VInstr& w = code[k];
                    if (isRegionBoundary(w.op))
                        ok = false;
                }
                for (size_t n = 0; n < p.srcs.size() && ok; ++n) {
                    const VSrc& r = p.srcs[n];
                    if (r.kind != VSrcKind::Temp) continue;
                    for (size_t k = pi + 1; k < si && ok; ++k)
                        if (tempDst(code[k].dst) && code[k].dst.index == r.index) ok = false;
                    bool readLater = false;
                    for (size_t k = si; k < code.size() && !readLater; ++k)
                        for (const VSrc& q : code[k].srcs)
                            if (q.kind == VSrcKind::Temp && q.index == r.index) readLater = true;
                    if (!readLater) ok = false;
                }
                if (!ok) continue;
                const VInstr moved = code[pi];
                code.erase(code.begin() + static_cast<std::ptrdiff_t>(pi));
                code.insert(code.begin() + static_cast<std::ptrdiff_t>(si - 1), moved);
                pi = si - 1;
            }
            VInstr& cmp = code[pi];
            VInstr& select = code[si];
            cmp.ccUpdate = true;
            cmp.dst = VDst{};
            cmp.dst.none = true;
            cmp.dst.writemask = ccMask;
            select.srcs[0] = VSrc{};
            select.selCcPreset = true;
        }
    }

    // FP: a value whose last act is to be copied, lane for lane, into a
    // register-pinned value (the colour, composed in R0) asks for that
    // register itself.  The allocator honours the request only while the
    // register is free for the value's whole life, and the copy is then a
    // self-move that dropSelfMoves removes: without the request the value
    // reached R0 only when the descending numbering happened to end there.
    void preferPinnedSlotForCopiedTemps()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        auto& code = program_.instrs;
        const auto tempDst = [](const VDst& d) { return !d.none && !d.output && !d.address; };
        for (const VInstr& m : code) {
            // The copies dropSelfMoves removes once both sides share a register.
            if (m.op != VOp::Mov || m.sat || m.ccUpdate || m.predicate != 0 ||
                m.stubCoIssuePartner || m.stubFenceBefore || m.stubFenceBrBefore ||
                m.fpScale != 0 || m.fpPrecisionOverride > NVFX_FP_PRECISION_FP32 ||
                !tempDst(m.dst) || !m.dst.outputPin || m.dst.preferredPhys < 0 || m.dst.fp16)
                continue;
            const VSrc& t = m.srcs[0];
            if (t.kind != VSrcKind::Temp || t.neg || t.abs || t.relative ||
                t.index == m.dst.index)
                continue;
            bool identity = true;
            for (int l = 0; l < 4 && identity; ++l)
                if ((m.dst.writemask & (1 << l)) && t.swizzle[l] != l) identity = false;
            if (!identity) continue;
            VInstr* first = nullptr;
            bool plain = true;
            for (VInstr& w : code) {
                if (!tempDst(w.dst) || w.dst.index != t.index) continue;
                if (w.dst.fp16 || w.dst.outputPin || w.dst.preferredPhys >= 0) plain = false;
                if (!first) first = &w;
            }
            if (first && plain) first->dst.preferredPhys = m.dst.preferredPhys;
        }
    }

    // A value has one register bank.  float4((half3)v, x) and `c.w = x;` on a
    // copy of a half value extend the half value's register in place, which
    // left xyz in H and w in R: two overlapping registers, and every read of
    // the vector lost one part.  Such a value moves to the full bank as a
    // whole, each write keeping its precision - to the half bank only where it
    // IS a colour that is declared half.
    void unifyRegisterBanks()
    {
        if (profile_ != GeneralProfile::Fragment) return;
        std::unordered_map<int, std::array<int, 4>> banks;   // per lane: 1 in R, 2 in H
        std::unordered_set<int> mixed, colour;
        const auto isTemp = [](const VDst& d) { return !d.none && !d.output && !d.address; };
        // Twice: the second round sees what a loop's end leaves for its start.
        for (int round = 0; round < 2; ++round)
            for (const VInstr& vi : program_.instrs) {
                if (!isTemp(vi.dst)) continue;
                std::array<int, 4>& lanes = banks[vi.dst.index];
                for (int lane = 0; lane < 4; ++lane) {
                    if (!(vi.dst.writemask & (1 << lane))) continue;
                    const int bank = vi.dst.fp16 ? 2 : 1;
                    lanes[lane] = vi.predicate != 0 ? lanes[lane] | bank : bank;
                }
                if ((lanes[0] | lanes[1] | lanes[2] | lanes[3]) == 3) mixed.insert(vi.dst.index);
                if (vi.dst.outputPin) colour.insert(vi.dst.index);
            }
        if (mixed.empty()) return;
        for (VInstr& vi : program_.instrs) {
            if (isTemp(vi.dst) && mixed.count(vi.dst.index)) {
                const bool half = halfColourBank_ && colour.count(vi.dst.index) != 0;
                if (vi.dst.fp16 != half && vi.fpPrecisionOverride < 0)
                    vi.fpPrecisionOverride = vi.dst.fp16 ? FLOAT16 : FLOAT32;
                vi.dst.fp16 = half;
                program_.vregToFp16[vi.dst.index] = half;
            }
            for (VSrc& src : vi.srcs)
                if (src.kind == VSrcKind::Temp && mixed.count(src.index))
                    src.fp16 = halfColourBank_ && colour.count(src.index) != 0;
        }
    }

    void allocatePhysicalTemps()
    {
        std::unordered_map<int, size_t> lastUse;
        std::unordered_map<int, size_t> firstDef;
        std::unordered_map<int, size_t> lastDef;
        std::set<int> defs;
        const bool dumpOrder = std::getenv("RSX_DUMP_ORDER") != nullptr;
        for (size_t i = 0; i < program_.instrs.size(); ++i) {
            const VInstr& vi = program_.instrs[i];
            if (!vi.dst.none && !vi.dst.output && !vi.dst.address) {
                defs.insert(vi.dst.index);
                if (!firstDef.count(vi.dst.index))
                    firstDef[vi.dst.index] = i;
                lastDef[vi.dst.index] = i;
            }
            for (const VSrc& src : vi.srcs) {
                if (src.kind == VSrcKind::Temp)
                    lastUse[src.index] = i;
            }
        }

        // FP-LOOP: a register written before a loop region and read inside it
        // (a carry, a loop invariant) is read again by the next iteration, so
        // it lives until the region ends; it is freed there.  A register
        // defined inside the region lives as usual - every iteration writes it
        // before reading it.
        std::unordered_map<size_t, std::vector<int>> regionEndFrees;
        {
            size_t begin = program_.instrs.size();
            for (size_t i = 0; i < program_.instrs.size(); ++i) {
                const VOp op = program_.instrs[i].op;
                if (op == VOp::LoopBegin) { begin = i; continue; }
                if (op != VOp::LoopEnd || begin == program_.instrs.size()) continue;
                std::set<int> extended;
                for (size_t k = begin + 1; k < i; ++k)
                    for (const VSrc& src : program_.instrs[k].srcs) {
                        if (src.kind != VSrcKind::Temp) continue;
                        const auto d = firstDef.find(src.index);
                        if (d == firstDef.end() || d->second > begin) continue;
                        if (lastUse[src.index] < i) { lastUse[src.index] = i; extended.insert(src.index); }
                    }
                regionEndFrees[i].assign(extended.begin(), extended.end());
                begin = program_.instrs.size();
            }
        }
        // A write after the last read still needs the register: packed scalars
        // share one, and the last of them can be a value nothing reads.  Its
        // write went into a register that already held another live value.
        for (const int v : defs) {
            const auto l = lastUse.find(v);
            if (l == lastUse.end()) {
                // Nothing reads it at all, but it is written more than once.
                if (firstDef[v] == lastDef[v]) continue;
                lastUse[v] = lastDef[v];
                regionEndFrees[lastDef[v]].push_back(v);
                continue;
            }
            if (l->second >= lastDef[v]) continue;
            for (auto& [end, frees] : regionEndFrees)
                frees.erase(std::remove(frees.begin(), frees.end(), v), frees.end());
            l->second = lastDef[v];
            regionEndFrees[l->second].push_back(v);
        }

        // PEAK LIVE COUNT - how many virtual temps are in flight at once.
        //
        // This is the number of registers the program actually needs, and
        // it is NOT the number of definitions: a 63-instruction program
        // that sums sixteen terms defines 62 values and holds 18 at a
        // time, because the loop below reuses a register the moment its
        // occupant is last read.  Counted here as interval overlap over
        // the FINAL instruction order, with a value defined and never read
        // living for exactly its own instruction.  Conservative on the
        // high side: the destination is counted before the sources that
        // die at the same instruction are released, so a destination that
        // reuses a dying source's register is counted twice.  Over-
        // counting costs a register number, under-counting would cost a
        // spill - and the spill bank below starts exactly where this range
        // ends, so even an under-count stays compact.
        int peakLiveTemps = 0;
        {
            const size_t n = program_.instrs.size();
            std::vector<int> defsAt(n + 1, 0), diesAt(n + 1, 0);
            for (int v : defs) {
                const auto d = firstDef.find(v);
                if (d == firstDef.end())
                    continue;
                const auto l = lastUse.find(v);
                const size_t end = (l == lastUse.end() || l->second < d->second)
                    ? d->second : l->second;
                ++defsAt[d->second];
                ++diesAt[end];
            }
            // A new value that takes the register of an operand read for
            // the last time by the same instruction (the reuse path below:
            // full-precision on both sides, or a select's half else operand
            // and half result; for a select only the else operand) holds no
            // register of its own at that point.
            std::vector<int> reuseAt(n + 1, 0);
            if (profile_ == GeneralProfile::Fragment) {
                std::unordered_map<int, bool> halfValue;
                for (size_t i = 0; i < n; ++i) {
                    const VInstr& vi = program_.instrs[i];
                    if (vi.dst.none || vi.dst.output || vi.dst.address) continue;
                    const auto d = firstDef.find(vi.dst.index);
                    if (d != firstDef.end() && d->second == i) halfValue[vi.dst.index] = vi.dst.fp16;
                }
                for (size_t i = 0; i < n; ++i) {
                    const VInstr& vi = program_.instrs[i];
                    if (vi.dst.none || vi.dst.output || vi.dst.address ||
                        (vi.dst.fp16 && vi.op != VOp::SelPred) ||
                        vi.dst.preferredPhys >= 0)
                        continue;
                    const auto d = firstDef.find(vi.dst.index);
                    if (d == firstDef.end() || d->second != i) continue;
                    for (size_t q = 0; q < vi.srcs.size(); ++q) {
                        const VSrc& src = vi.srcs[q];
                        if (src.kind != VSrcKind::Temp || src.index == vi.dst.index) continue;
                        if (vi.op == VOp::SelPred && q != 2) continue;
                        const auto sd = firstDef.find(src.index);
                        const auto sl = lastUse.find(src.index);
                        const auto sh = halfValue.find(src.index);
                        if (sd == firstDef.end() || sd->second >= i || sl == lastUse.end() ||
                            sl->second != i || sh == halfValue.end() || sh->second != vi.dst.fp16)
                            continue;
                        reuseAt[i] = 1;
                        break;
                    }
                }
            }
            int occ = 0;
            for (size_t i = 0; i < n; ++i) {
                occ += defsAt[i];
                if (occ - reuseAt[i] > peakLiveTemps)
                    peakLiveTemps = occ - reuseAt[i];
                occ -= diesAt[i];
            }
        }

        // FRAGMENT only: an output destination OCCUPIES the temp register
        // of the same index - the colour output is R0 - and it stays live
        // from its store to the END of the program, because that is when
        // the framebuffer reads it.  Temps were allocated with no
        // knowledge of that, so a temp whose live range crossed a store
        // could be given the store's register and clobber it.  Measured on
        // fp_discard_nested_f (output-temporary-reuse): `MOVR R0, f[TEX0]` then
        // `SLTR R0.x, ...` - the kill fired on exactly the right pixels
        // and every surviving one was painted with the comparison.
        //
        // Recorded as the EARLIEST store per output, because the register
        // is live from there on.  Nothing is reserved outright: a temp
        // whose last use precedes the store cannot conflict, which is why
        // the overwhelming case - a shader that stores its output last -
        // allocates exactly as before.
        std::unordered_map<int, size_t> outputStorePos;
        // A slot can be reserved for MORE THAN ONE value: an output stored
        // twice, or stored in two arms of a branch, produces a pinned vreg
        // per store.  Keeping only the last owner made the earlier one
        // reject its own reservation, which turned two shapes that compile
        // correctly on 6ece362 into named refusals - an output written,
        // read back and re-stored, and the three-store discard shape.
        // Found in review of the single-owner version, and
        // witnessed rather than argued.
        //
        // Exempting every owner is safe because it does not disable the
        // overlap check: two pinned values that are live at the same time
        // still collide on pinClobbersLive(), which asks whether the
        // register's current occupant is read after this instruction.
        // What the exemption removes is only the reservation's claim
        // against the values it exists to protect.
        std::unordered_map<int, std::set<int>> outputPinOwners;
        if (profile_ == GeneralProfile::Fragment) {
            for (size_t i = 0; i < program_.instrs.size(); ++i) {
                const VInstr& vi = program_.instrs[i];
                if (vi.dst.none || !vi.dst.output) continue;
                auto it = outputStorePos.find(vi.dst.index);
                if (it == outputStorePos.end())
                    outputStorePos[vi.dst.index] = i;
            }
            // An OUTPUT PIN occupies its slot from its FIRST write, and
            // lowerStoreOutput's lane-by-lane branches emit no store
            // instruction at all - so a guard built only from dst.output
            // instructions was inert on exactly the shape that needs it.
            // Recorded as the earliest, so a slot that has both a pinned
            // write and a later store is reserved from the pin.
            for (size_t i = 0; i < program_.instrs.size(); ++i) {
                const VInstr& vi = program_.instrs[i];
                if (vi.dst.none || vi.dst.output || !vi.dst.outputPin)
                    continue;
                const int slot = vi.dst.fp16 ? (vi.dst.preferredPhys >> 1)
                                             : vi.dst.preferredPhys;
                if (slot < 0)
                    continue;
                auto it = outputStorePos.find(slot);
                if (it == outputStorePos.end() || i < it->second)
                    outputStorePos[slot] = i;
                // WHO the slot is reserved FOR.  Without this the
                // reservation blocks the pinned value against itself: the
                // colour vreg asks for R0, the guard sees R0 reserved from
                // the colour's own first write, and the pin is rejected -
                // which moved fp_pow_computed_literal_f off R0 and split
                // its two composing writes across two registers, dropping
                // the alpha lane.  Caught by the byte-identity column of
                // the corpus sweep, not by any test.
                outputPinOwners[slot].insert(vi.dst.index);
            }
        }

        // Free entries are R slots, not raw encoded register numbers.  A
        // full destination uses the slot directly; an fp16 destination uses
        // the H register pair for that slot.  Keeping this in slot space is
        // what lets a dead full value's R5 slot become H10/H11 instead of
        // forcing the fp16 path into the spill bank.
        // Every fp16 allocation in this path uses an even H index (slot << 1,
        // including the only fp16 pins, H0 and H2).  No odd-H partner is
        // allocated independently, so freeing an fp16 value frees its whole
        // R slot.  Adding odd-H pins or subslot packing requires changing
        // this ownership model before reusing the whole slot.
        std::vector<int> freeList;
        int nextPhys = 0;
        // FP numbers DOWN from the top of the range it needs, so the range
        // has to be the peak live count and not the definition count.
        // Seeding it at defs.size() made the REPORTED register count -
        // which is the highest slot ever written, plus one - track the
        // number of definitions, so a program holding 18 values at a time
        // declared 62 registers and was refused by the fragment budget
        // below at 48.  The registers past the peak were never touched;
        // only their numbers were spent (fragment-output-liveness).
        //
        // Fragment fallback counter: the bank above the ordinary
        // descending range, used only when a candidate is rejected.  It
        // starts where the descending range ends, so the two never
        // collide and a rejection costs one number rather than a jump to
        // the top of the definition count.
        const int fpRegBase = std::max(1, peakLiveTemps);
        int fpSpill = static_cast<int>(defs.size());
        if (profile_ == GeneralProfile::Fragment) {
            fpSpill = fpRegBase;
            nextPhys = fpRegBase - 1;
        }
        if (dumpOrder) {
            std::fprintf(stderr,
                         "alloc-setup peakLiveTemps=%d fpRegBase=%d defs=%zu\n",
                         peakLiveTemps,
                         fpRegBase,
                         defs.size());
        }
        for (size_t i = 0; i < program_.instrs.size(); ++i) {
            VInstr& vi = program_.instrs[i];
            for (VSrc& src : vi.srcs) {
                if (src.kind == VSrcKind::Temp) {
                    const auto physIt = program_.vregToPhys.find(src.index);
                    if (physIt != program_.vregToPhys.end())
                        src.phys = physIt->second;
                    const auto fp16It = program_.vregToFp16.find(src.index);
                    src.fp16 = fp16It != program_.vregToFp16.end() && fp16It->second;
                }
            }
            // SelPred breaks the read-then-write assumption every other
            // VOp satisfies: it WRITES dst in its first expanded
            // instruction and READS srcs[0]/srcs[1] in later ones
            // (found in review of 9e7e84d as a live miscompile — the
            // condition's dying register was reused as dst, so CC was
            // set from the just-written else value and the then arm
            // never committed).  So for SelPred, dst must not share a
            // register with srcs[0] or srcs[1] on ANY assignment path;
            // srcs[2] is read by the same instruction that writes dst
            // and stays shareable.  H registers alias R slots in
            // pairs, so the comparison is on R slots.
            // A candidate register conflicts with a live output when the
            // temp's live range reaches the output's store: the output is
            // live from there to the end, so any overlap is a clobber.
            // H registers alias R slots in pairs, so the comparison is on
            // R slots, the same rule as aliasesEarlyRead.
            const auto clobbersLiveOutput = [&](int candidate, bool candFp16) {
                if (outputStorePos.empty())
                    return false;
                const auto lu = lastUse.find(vi.dst.index);
                const size_t deadAfter = lu == lastUse.end() ? i : lu->second;
                const int candSlot = candFp16 ? (candidate >> 1) : candidate;
                // STRICT: a temp whose last read IS the store commits
                // no clobber - the store reads it and writes the output in
                // the same instruction, which is the read-then-write the
                // allocator's own reuse path already relies on.  Only a
                // temp still live AFTER the store overlaps the output's
                // live range.
                for (const auto& kv : outputStorePos) {
                    if (kv.first != candSlot || kv.second > deadAfter)
                        continue;
                    if (kv.second == deadAfter) {
                        // SelPred is the one pseudo-op that is not
                        // read-then-write internally: it writes the
                        // default to dst first, then reads srcs[0]
                        // (condition) and srcs[1] (then value) while
                        // expanding the CC-set and gated commit.  When
                        // that SelPred is also the first output-pinned
                        // write to R0, an early-read source whose last
                        // use is the same pseudo-instruction cannot
                        // occupy R0.  Treat equality as overlap only
                        // for those early-read sources; ordinary stores
                        // keep the strict boundary above.
                        const VInstr& store = program_.instrs[kv.second];
                        const int storeSlot =
                            store.dst.fp16
                                ? (store.dst.preferredPhys >> 1)
                                : store.dst.preferredPhys;
                        const bool earlyReadBySelPred =
                            store.op == VOp::SelPred &&
                            store.dst.outputPin &&
                            store.dst.preferredPhys >= 0 &&
                            storeSlot == candSlot &&
                            ((store.srcs[0].kind == VSrcKind::Temp &&
                              store.srcs[0].index == vi.dst.index) ||
                             (store.srcs[1].kind == VSrcKind::Temp &&
                              store.srcs[1].index == vi.dst.index));
                        if (!earlyReadBySelPred)
                            continue;
                    }
                    // The value the slot is reserved FOR is not clobbering
                    // it by occupying it - that is the reservation working.
                    const auto owners = outputPinOwners.find(kv.first);
                    if (owners != outputPinOwners.end() &&
                        owners->second.count(vi.dst.index))
                        continue;
                    return true;
                }
                return false;
            };
            // THE RULE EVERY HAND-OUT OWES: a candidate register is free
            // only if no value currently assigned to it has a read still
            // ahead.  Only the pin path asked this (pinClobbersLive), and
            // only about the pinned register - the freeList head and the
            // fresh descending counter handed out registers without ever
            // checking whether something live was sitting in them.
            //
            // That was invisible while the bank was numbered from the
            // DEFINITION COUNT, because the counter never descended far
            // enough to reach a slot a pin had taken out of band.  Numbered
            // from the peak live count it does reach it, and the result is
            // two virtual registers in one slot with overlapping live
            // ranges: test_62 emitted a MUL whose two operands were
            // different values both reading R0, computing a*a where the
            // source says a*b.  Measured on test_58, test_62, test_63 and
            // test_83, always on R0 - the bottom of the descending bank.
            //
            // H registers alias R slots in pairs, so the comparison is on
            // R slots, the same rule as aliasesEarlyRead and
            // clobbersLiveOutput.
            const auto heldByLiveValue = [&](int candidate, bool candFp16) {
                const int candSlot = candFp16 ? (candidate >> 1) : candidate;
                for (const auto& kv : program_.vregToPhys) {
                    if (kv.first == vi.dst.index)
                        continue;
                    const bool occFp16 =
                        program_.vregToFp16.count(kv.first) &&
                        program_.vregToFp16[kv.first];
                    const int occSlot =
                        occFp16 ? (kv.second >> 1) : kv.second;
                    if (occSlot != candSlot)
                        continue;
                    const auto lu = lastUse.find(kv.first);
                    if (lu != lastUse.end() && lu->second > i)
                        return true;
                }
                return false;
            };
            const auto aliasesEarlyRead = [&](int candidate, bool candFp16) {
                if (vi.op != VOp::SelPred)
                    return false;
                const int candSlot = candFp16 ? (candidate >> 1) : candidate;
                for (int s = 0; s < 2; ++s) {
                    const VSrc& src = vi.srcs[s];
                    if (src.kind != VSrcKind::Temp)
                        continue;
                    const auto it = program_.vregToPhys.find(src.index);
                    if (it == program_.vregToPhys.end())
                        continue;
                    const bool sFp16 =
                        program_.vregToFp16.count(src.index) &&
                        program_.vregToFp16[src.index];
                    const int srcSlot = sFp16 ? (it->second >> 1) : it->second;
                    if (srcSlot == candSlot)
                        return true;
                }
                return false;
            };
            const bool dstHadPhysBefore =
                !vi.dst.none &&
                !vi.dst.output &&
                !vi.dst.address &&
                program_.vregToPhys.find(vi.dst.index) != program_.vregToPhys.end();
            if (!vi.dst.none &&
                !vi.dst.output &&
                !vi.dst.address &&
                !dstHadPhysBefore) {
                // A PIN IS A PREFERENCE, NOT A MANDATE.  It used to be
                // honoured unconditionally - overriding the free list and
                // the reuse path with no check that the register was free
                // - which is fine while at most one pinned value is live
                // at a time and silently wrong otherwise: two pinned
                // results share one register and a consumer reads the same
                // value twice.  lowerStep pins EVERY step() result to
                // phys 0, so `step(a,x) * step(x,b)` computed a*a
                // (live-physical-register-collision; measured as the wrong border columns of
                // test_62_v_address_register).
                //
                // 3aec606 made that REFUSE.  This yields instead: when the
                // pinned register's current occupant is still read after
                // this instruction, fall through to ordinary allocation.
                // The pin is then honoured whenever it can be, which is
                // every case that worked before, and skipped exactly where
                // it used to corrupt.
                //
                // WHY YIELDING IS SAFE FOR THE PRECISION SHAPING the pins
                // exist for: the shaping needs the fp16 destination and the
                // later full-precision read to ALIAS, and that is carried
                // by the vreg (same vreg, fp16 flag on the source), not by
                // the register NUMBER.  The ordinary fp16 path allocates
                // `nextPhys << 1`, which is an H register aliasing its R
                // slot exactly as H0 aliases R0 - so SGE-then-MOVX still
                // converts in place, one slot further along.  If that is
                // wrong for some pin the rig will say so: the prediction
                // on this commit is that the 13 live-clobber shaders which
                // do NOT change state are the evidence it holds.
                //
                // Liveness, not duplication: a pin over a DEAD value is
                // free.  Alias sets, not raw indices - H registers have
                // their own index space and alias R slots in pairs, same
                // rule as aliasesEarlyRead.
                const auto pinClobbersLive = [&]() {
                    const int pinSlot =
                        vi.dst.fp16 ? (vi.dst.preferredPhys >> 1)
                                    : vi.dst.preferredPhys;
                    for (const auto& kv : program_.vregToPhys) {
                        if (kv.first == vi.dst.index)
                            continue;
                        const bool occFp16 =
                            program_.vregToFp16.count(kv.first) &&
                            program_.vregToFp16[kv.first];
                        const int occSlot =
                            occFp16 ? (kv.second >> 1) : kv.second;
                        if (occSlot != pinSlot)
                            continue;
                        const auto lu = lastUse.find(kv.first);
                        if (lu != lastUse.end() && lu->second > i)
                            return true;
                    }
                    return false;
                };

                int phys;
                if (vi.dst.outputPin && vi.dst.preferredPhys >= 0 &&
                    (pinClobbersLive() ||
                     clobbersLiveOutput(vi.dst.preferredPhys, vi.dst.fp16))) {
                    // An output pin is the CONTRACT that this value is the
                    // colour, so yielding it does not cost an optimisation
                    // - it produces a program that computes the right
                    // colour into a register nothing reads.  The
                    // reservation above should make this unreachable; if
                    // it is ever reached the allocator has a defect, and a
                    // refusal names it rather than shipping a picture.
                    program_.diagnostics.push_back(
                        "nv40-general-fp: the colour output's register R" +
                        std::to_string(vi.dst.preferredPhys) +
                        " is held by a value that outlives the store; "
                        "refusing rather than composing the colour off-slot "
                        "(fragment-output-liveness)");
                    program_.loweringFailed = true;
                    return;
                }
                // A preference (not the colour's pin) yields to a select
                // operand read after the first write: the operand may die
                // at this select and still hold the preferred slot, and a
                // select written over it is refused further down.
                if (vi.dst.preferredPhys >= 0 && !pinClobbersLive() &&
                    !clobbersLiveOutput(vi.dst.preferredPhys, vi.dst.fp16) &&
                    (vi.dst.outputPin ||
                     !aliasesEarlyRead(vi.dst.preferredPhys, vi.dst.fp16))) {
                    phys = vi.dst.preferredPhys;
                } else {
                    auto reusableSrc = std::find_if(
                        vi.srcs.begin(), vi.srcs.end(),
                        [&](const VSrc& src) {
                            // SelPred may only reuse srcs[2] (the else
                            // value) — see aliasesEarlyRead above.
                            if (vi.op == VOp::SelPred &&
                                (&src - vi.srcs.data()) != 2)
                                return false;
                            // A select whose else value and result are both
                            // half registers takes the register over as well:
                            // its default write is then a self-copy, which
                            // emission leaves out.
                            return src.kind == VSrcKind::Temp &&
                                   src.fp16 == vi.dst.fp16 &&
                                   (!vi.dst.fp16 || vi.op == VOp::SelPred) &&
                                   lastUse[src.index] == i &&
                       program_.vregToPhys.find(src.index) != program_.vregToPhys.end();
                        });
                    if (reusableSrc != vi.srcs.end() &&
                        // The else source may also occupy a slot read by
                        // the condition or then arm after the first MOV.
                        // Dying at this VInstr does not make that slot safe.
                        !aliasesEarlyRead(
                            program_.vregToPhys[reusableSrc->index], vi.dst.fp16) &&
                        !clobbersLiveOutput(
                            program_.vregToPhys[reusableSrc->index],
                            vi.dst.fp16)) {
                        phys = program_.vregToPhys[reusableSrc->index];
                    } else {
                        bool tookFree = false;
                        for (auto it = freeList.rbegin(); it != freeList.rend(); ++it) {
                            const int slot = *it;
                            const int candidate = vi.dst.fp16 ? (slot << 1) : slot;
                            if (aliasesEarlyRead(candidate, vi.dst.fp16) ||
                                clobbersLiveOutput(candidate, vi.dst.fp16) ||
                                heldByLiveValue(candidate, vi.dst.fp16)) {
                                continue;
                            }
                            phys = candidate;
                            freeList.erase(std::next(it).base());
                            tookFree = true;
                            break;
                        }
                        if (tookFree) {
                            // Reuse keeps numbering compact.  The old path
                            // looked only at the free-list head, and fp16
                            // destinations could not use the list at all; any
                            // blocked head sent them to the spill bank, where
                            // H indices are twice their R slot and the
                            // declared registerCount doubled.
                        } else {
                            // FP H registers have their own index space but alias
                            // full R slots in pairs: H0/H1 -> R0, H2/H3 -> R1.
                            if (profile_ == GeneralProfile::Fragment) {
                                bool found = false;
                                while (nextPhys >= 0) {
                                    phys = vi.dst.fp16 ? (nextPhys << 1)
                                                       : nextPhys;
                                    --nextPhys;
                                    if (aliasesEarlyRead(phys, vi.dst.fp16) ||
                                        clobbersLiveOutput(phys, vi.dst.fp16) ||
                                        heldByLiveValue(phys, vi.dst.fp16)) {
                                        continue;
                                    }
                                    found = true;
                                    break;
                                }
                                if (!found) {
                                    for (int slot = 0;; ++slot) {
                                        phys = vi.dst.fp16 ? (slot << 1) : slot;
                                        if (aliasesEarlyRead(phys, vi.dst.fp16) ||
                                            clobbersLiveOutput(phys, vi.dst.fp16) ||
                                            heldByLiveValue(phys, vi.dst.fp16)) {
                                            continue;
                                        }
                                        if (slot >= fpSpill)
                                            fpSpill = slot + 1;
                                        break;
                                    }
                                }
                            } else {
                                do {
                                    phys = vi.dst.fp16 ? (nextPhys++ << 1)
                                                       : nextPhys++;
                                } while (aliasesEarlyRead(phys, vi.dst.fp16) ||
                                         clobbersLiveOutput(phys, vi.dst.fp16) ||
                                         heldByLiveValue(phys, vi.dst.fp16));
                            }
                            // Terminates: the finite live set always leaves a
                            // safe slot at or above the current pressure, and
                            // the search asks the same alias/live-output checks
                            // that protect the ordinary handout path.
                        }
                    }
                }
                program_.vregToPhys[vi.dst.index] = phys;
                // Lane-packing slice 1: every value currently owns its whole
                // R slot (fresh handout, free-list reuse, or an output pin all
                // land here).  0xF until the slot-sharing slice narrows it.
                program_.vregLaneMask[vi.dst.index] = 0xF;
            }
            if (!vi.dst.none && !vi.dst.output && !vi.dst.address) {
                auto physIt = program_.vregToPhys.find(vi.dst.index);
                if (dstHadPhysBefore && physIt != program_.vregToPhys.end()) {
                    const auto fp16It = program_.vregToFp16.find(vi.dst.index);
                    const bool oldFp16 =
                        fp16It != program_.vregToFp16.end() && fp16It->second;
                    if (oldFp16 != vi.dst.fp16) {
                        // The same virtual value can be first materialised in
                        // H space and then widened to a full R destination.
                        // H registers alias R slots in pairs (H10 -> R5);
                        // carrying the raw H index forward made that widening
                        // write R10 instead, doubling registerCount without
                        // adding a live value.
                        const int slot = oldFp16 ? (physIt->second >> 1)
                                                 : physIt->second;
                        physIt->second = vi.dst.fp16 ? (slot << 1) : slot;
                    }
                }
                vi.dst.phys = program_.vregToPhys[vi.dst.index];
                program_.vregToFp16[vi.dst.index] = vi.dst.fp16;
            }
            if (dumpOrder) {
                std::fprintf(stderr, "alloc[%zu] op=%d opName=%s dstOut=%d dstIdx=%d dstPhys=%d dstFp16=%d preferredPhys=%d outputPin=%d\n",
                             i,
                             static_cast<int>(vi.op),
                             vOpName(vi.op),
                             vi.dst.output ? 1 : 0,
                             vi.dst.index,
                             vi.dst.phys,
                             vi.dst.fp16 ? 1 : 0,
                             vi.dst.preferredPhys, vi.dst.outputPin ? 1 : 0);
                for (size_t s = 0; s < vi.srcs.size(); ++s) {
                    const VSrc& src = vi.srcs[s];
                    std::fprintf(stderr,
                                 "  src%zu kind=%d idx=%d phys=%d fp16=%d swz=%d%d%d%d neg=%d abs=%d\n",
                                 s,
                                 static_cast<int>(src.kind),
                                 src.index,
                                 src.phys,
                                 src.fp16 ? 1 : 0,
                                 src.swizzle[0], src.swizzle[1], src.swizzle[2], src.swizzle[3],
                                 src.neg ? 1 : 0,
                                 src.abs ? 1 : 0);
                }
            }
            for (const VSrc& src : vi.srcs) {
                if (src.kind == VSrcKind::Temp && lastUse[src.index] == i) {
                    if (src.phys < 0) continue;
                    // Match the encoding to src.fp16 as resolved before a
                    // destination promotion can rewrite vregToPhys.
                    const int freedPhys = src.phys;
                    const int freedSlot = src.fp16 ? (freedPhys >> 1) : freedPhys;
                    const int dstSlot = vi.dst.fp16 ? (vi.dst.phys >> 1) : vi.dst.phys;
                    if (vi.dst.none || vi.dst.output || dstSlot != freedSlot)
                        freeList.push_back(freedSlot);
                }
            }
            const auto ends = regionEndFrees.find(i);
            if (ends != regionEndFrees.end()) {
                for (int vreg : ends->second) {
                    const auto physIt = program_.vregToPhys.find(vreg);
                    if (physIt == program_.vregToPhys.end()) continue;
                    const bool fp16 = program_.vregToFp16.count(vreg) && program_.vregToFp16[vreg];
                    freeList.push_back(fp16 ? (physIt->second >> 1) : physIt->second);
                }
            }
        }
        // Lane-packing slice 1 invariant: until the slot-sharing slice lands,
        // every vreg owns its whole R slot.  Assert the map agrees so we don't
        // silently drift between the two tables in a later refactor.
#ifdef NDEBUG
        (void)program_.vregLaneMask;
#else
        for (const auto& [vreg, phys] : program_.vregToPhys)
        {
            const auto it = program_.vregLaneMask.find(vreg);
            if (it == program_.vregLaneMask.end())
            {
                std::fprintf(stderr,
                             "lane-packing: vreg %d in vregToPhys but not in vregLaneMask (phys=%d)\n",
                             vreg, phys);
                std::abort();
            }
            if (it->second != 0xF)
            {
                std::fprintf(stderr,
                             "lane-packing: vreg %d laneMask = 0x%X, expected 0xF (phys=%d)\n",
                             vreg, it->second, phys);
                std::abort();
            }
        }
#endif
    }
};

static struct nvfx_reg regFromSource(const VSrc& src)
{
    switch (src.kind) {
    case VSrcKind::Temp:
    {
        struct nvfx_reg r = nvfx_reg(NVFXSR_TEMP,
                                     src.phys >= 0 ? src.phys : src.index);
        r.is_fp16 = src.fp16 ? 1 : 0;
        return r;
    }
    case VSrcKind::Input:
        return nvfx_reg(NVFXSR_INPUT, src.index);
    case VSrcKind::Uniform:
        return nvfx_reg(NVFXSR_CONST, src.embeddedUniform ? 0 : src.index);
    case VSrcKind::Literal:
        return nvfx_reg(NVFXSR_CONST, src.index);
    case VSrcKind::None:
    default:
        return nvfx_reg(NVFXSR_NONE, 0);
    }
}

// An inline constant block holds the DISTINCT values the instruction reads,
// in first-appearance order, zero-filled; the source swizzle selects, so
// swizzle[lane] is the index of that lane's value.  `float4(1,1,1,1)` is a
// block of {1,0,0,0} read .xxxx, not {1,1,1,1} read .xyzw (literal-vector-dedup-swizzle).
//
// EQUALITY IS `==`, NOT THE BIT PATTERN, and the stored representative is
// whichever value appeared FIRST.  Both halves are measured, and the second
// one only because the first ordering alone would have suggested a rule that
// is not there: float4(0,-0,0,-0) packs {+0,...} and float4(-0,0,-0,0) packs
// {-0,...}, so -0 and +0 merge like any equal pair and the established compiler does
// NOT normalise the value it keeps.
//
// ONE RULE, NO EXCEPTION FOR NON-FINITE VALUES, and the reasoning is worth
// keeping because the first version of this function had one.  The
// established compiler's packing of a REPEATED non-finite is not characterised -
// float4(inf,1,inf,2) comes back painting (inf,1,2,2), float4(1,inf,inf,3)
// paints (1,1,3,3) with both infinities gone, and float4(inf,1,3,inf) paints
// 3.0e38 in every lane (nonfinite-literal-dedup).  That looked like a reason to leave
// repeated non-finites un-merged.  It is not: merging them by == packs
// {inf,1,2,0} read .xyxz, which PAINTS THE SOURCE exactly.  Whatever loses
// the established compiler's lane is a different effect, so a special case here would
// have protected nothing and cost a rule (review).  NaN needs no
// case either - NaN != NaN, so it never merges with itself.
static void packLiteralBlock(VSrc& src)
{
    if (src.kind != VSrcKind::Literal)
        return;
    // Read through the swizzle the source already carries: a literal that
    // arrives pre-swizzled (a broadcast, a lane extract) must pack the
    // values its LANES read, not the order they happen to sit in.
    std::array<float, 4> lanes{};
    for (int lane = 0; lane < 4; ++lane)
        lanes[lane] = src.literal[src.swizzle[lane] & 3];

    std::array<float, 4> packed = {0.0f, 0.0f, 0.0f, 0.0f};
    std::array<uint8_t, 4> swizzle{};
    unsigned distinct = 0;
    for (int lane = 0; lane < 4; ++lane) {
        unsigned slot = distinct;
        for (unsigned k = 0; k < distinct; ++k) {
            if (packed[k] == lanes[lane]) {   // ==, not the bit pattern
                slot = k;
                break;
            }
        }
        if (slot == distinct) {
            packed[distinct] = lanes[lane];
            ++distinct;                 // at most four lanes, so at most four
        }
        swizzle[lane] = static_cast<uint8_t>(slot);
    }
    src.literal = packed;
    src.swizzle = swizzle;
    src.literalLanes = static_cast<uint8_t>(distinct);
}

static struct nvfx_src nvfxSource(const VSrc& src)
{
    struct nvfx_reg r = regFromSource(src);
    struct nvfx_src s = nvfx_src(r);
    if (src.relative) {
        s.indirect = 1;
        s.indirect_reg = src.addrReg ? 1 : 0;
        s.indirect_swz = src.addrLane & 3;
    }
    s = nvfx_src_swz(s, src.swizzle[0], src.swizzle[1],
                     src.swizzle[2], src.swizzle[3]);
    if (src.neg)
        s = nvfx_src_neg(s);
    if (src.abs)
        s = nvfx_src_abs(s);
    return s;
}

static uint8_t fpOpcode(VOp op)
{
    switch (op) {
    case VOp::Mov: return NVFX_FP_OP_OPCODE_MOV;
    case VOp::Add: return NVFX_FP_OP_OPCODE_ADD;
    case VOp::Mul: return NVFX_FP_OP_OPCODE_MUL;
    case VOp::Mad: return NVFX_FP_OP_OPCODE_MAD;
    case VOp::Dp3: return NVFX_FP_OP_OPCODE_DP3;
    case VOp::Dp4: return NVFX_FP_OP_OPCODE_DP4;
    case VOp::Max: return NVFX_FP_OP_OPCODE_MAX;
    case VOp::Min: return NVFX_FP_OP_OPCODE_MIN;
    case VOp::Rcp: return NVFX_FP_OP_OPCODE_RCP;
    case VOp::Rsq: return NVFX_FP_OP_OPCODE_RSQ;
    case VOp::Sin: return NVFX_FP_OP_OPCODE_SIN;
    case VOp::Cos: return NVFX_FP_OP_OPCODE_COS;
    case VOp::Lg2: return NVFX_FP_OP_OPCODE_LG2;
    case VOp::Ex2: return NVFX_FP_OP_OPCODE_EX2;
    case VOp::Ddx: return NVFX_FP_OP_OPCODE_DDX;
    case VOp::Ddy: return NVFX_FP_OP_OPCODE_DDY;
    case VOp::Pk2h: return NVFX_FP_OP_OPCODE_PK2H;
    case VOp::Up2h: return NVFX_FP_OP_OPCODE_UP2H;
    case VOp::Pk4ub: return NVFX_FP_OP_OPCODE_PK4UB;
    case VOp::Up4ub: return NVFX_FP_OP_OPCODE_UP4UB;
    case VOp::Pk4b: return NVFX_FP_OP_OPCODE_PK4B;
    case VOp::Up4b: return NVFX_FP_OP_OPCODE_UP4B;
    case VOp::Pk2us: return NVFX_FP_OP_OPCODE_PK2US;
    case VOp::Up2us: return NVFX_FP_OP_OPCODE_UP2US;
    case VOp::DivR: return NVFX_FP_OP_OPCODE_DIV;
    case VOp::DivSqrt: return NVFX_FP_OP_OPCODE_DIVRSQ_NV40RSX;
    case VOp::Nrm: return NVFX_FP_OP_OPCODE_NRM;
    case VOp::Frc: return NVFX_FP_OP_OPCODE_FRC;
    case VOp::Flr: return NVFX_FP_OP_OPCODE_FLR;
    case VOp::Kil: return NVFX_FP_OP_OPCODE_KIL;
    case VOp::Dp2: return NVFX_FP_OP_OPCODE_DP2;
    case VOp::Sge: return NVFX_FP_OP_OPCODE_SGE;
    case VOp::Slt: return NVFX_FP_OP_OPCODE_SLT;
    case VOp::Sgt: return NVFX_FP_OP_OPCODE_SGT;
    case VOp::Sle: return NVFX_FP_OP_OPCODE_SLE;
    case VOp::Seq: return NVFX_FP_OP_OPCODE_SEQ;
    case VOp::Sne: return NVFX_FP_OP_OPCODE_SNE;
    case VOp::Tex: return NVFX_FP_OP_OPCODE_TEX;
    case VOp::Txp: return NVFX_FP_OP_OPCODE_TXP;
    case VOp::TexBias: return NVFX_FP_OP_OPCODE_TXB;
    case VOp::TexLod: return NVFX_FP_OP_OPCODE_TXL_NV40;
    case VOp::TexGrad: return NVFX_FP_OP_OPCODE_TXD;
    case VOp::Lit: return NVFX_FP_OP_OPCODE_LITEX2_NV40;
    case VOp::Arl: return NVFX_FP_OP_OPCODE_MOV;   // VP only; never reaches the FP emitter
    case VOp::Txl: return NVFX_FP_OP_OPCODE_MOV;   // VP only; never reaches the FP emitter
    case VOp::Sfl: return NVFX_FP_OP_OPCODE_MOV;   // VP only; never reaches the FP emitter
    case VOp::Ftoi: return NVFX_FP_OP_OPCODE_MOV;
    case VOp::LoopBegin:
    case VOp::Brk:
    case VOp::LoopEnd:
    case VOp::IfBegin:
    case VOp::IfElse:
    case VOp::IfEnd: return NVFX_FP_OP_OPCODE_MOV;   // emitted raw, never through here
    }
    return NVFX_FP_OP_OPCODE_MOV;
}

#define VP_OP(NAME) ((NVFX_VP_INST_SLOT_VEC << 7) | NVFX_VP_INST_VEC_OP_##NAME)
#define VP_SCA_OP(NAME) ((NVFX_VP_INST_SLOT_SCA << 7) | NVFX_VP_INST_SCA_OP_##NAME)

static const char* vOpName(VOp op)
{
    switch (op) {
    case VOp::Mov: return "Mov";
    case VOp::Add: return "Add";
    case VOp::Mul: return "Mul";
    case VOp::Mad: return "Mad";
    case VOp::Dp2: return "Dp2";
    case VOp::Dp3: return "Dp3";
    case VOp::Dp4: return "Dp4";
    case VOp::Dph: return "Dph";
    case VOp::Min: return "Min";
    case VOp::Max: return "Max";
    case VOp::Rcp: return "Rcp";
    case VOp::Rsq: return "Rsq";
    case VOp::Sin: return "Sin";
    case VOp::Cos: return "Cos";
    case VOp::Lg2: return "Lg2";
    case VOp::Ex2: return "Ex2";
    case VOp::Ddx: return "Ddx";
    case VOp::Ddy: return "Ddy";
    case VOp::Pk2h: return "Pk2h";
    case VOp::Up2h: return "Up2h";
    case VOp::Pk4ub: return "Pk4ub";
    case VOp::Up4ub: return "Up4ub";
    case VOp::Pk4b: return "Pk4b";
    case VOp::Up4b: return "Up4b";
    case VOp::Pk2us: return "Pk2us";
    case VOp::Up2us: return "Up2us";
    case VOp::DivR: return "DivR";
    case VOp::DivSqrt: return "DivSqrt";
    case VOp::Nrm: return "Nrm";
    case VOp::Frc: return "Frc";
    case VOp::Flr: return "Flr";
    case VOp::Ssg: return "Ssg";
    case VOp::Sge: return "Sge";
    case VOp::Slt: return "Slt";
    case VOp::Sgt: return "Sgt";
    case VOp::Sle: return "Sle";
    case VOp::Seq: return "Seq";
    case VOp::Sne: return "Sne";
    case VOp::Tex: return "Tex";
    case VOp::Txp: return "Txp";
    case VOp::TexBias: return "TexBias";
    case VOp::TexLod: return "TexLod";
    case VOp::TexGrad: return "TexGrad";
    case VOp::Txl: return "Txl";
    case VOp::Sfl: return "Sfl";
    case VOp::Lit: return "Lit";
    case VOp::Arl: return "Arl";
    case VOp::Ftoi: return "Ftoi";
    case VOp::SelPred: return "SelPred";
    case VOp::Kil: return "Kil";
    case VOp::LoopBegin: return "LoopBegin";
    case VOp::Brk: return "Brk";
    case VOp::LoopEnd: return "LoopEnd";
    case VOp::IfBegin: return "IfBegin";
    case VOp::IfElse: return "IfElse";
    case VOp::IfEnd: return "IfEnd";
    }
    return "unknown";
}

static bool tryVpOpcode(VOp op, uint8_t& opcode)
{
    switch (op) {
    case VOp::Mov: opcode = VP_OP(MOV); return true;
    case VOp::Add: opcode = VP_OP(ADD); return true;
    case VOp::Mul: opcode = VP_OP(MUL); return true;
    case VOp::Mad: opcode = VP_OP(MAD); return true;
    case VOp::Dp3: opcode = VP_OP(DP3); return true;
    case VOp::Dp4: opcode = VP_OP(DP4); return true;
    case VOp::Dph: opcode = VP_OP(DPH); return true;
    case VOp::Max: opcode = VP_OP(MAX); return true;
    case VOp::Min: opcode = VP_OP(MIN); return true;
    case VOp::Rcp: opcode = VP_SCA_OP(RCP); return true;
    case VOp::Rsq: opcode = VP_SCA_OP(RSQ); return true;
    case VOp::Sin: opcode = VP_SCA_OP(SIN); return true;
    case VOp::Cos: opcode = VP_SCA_OP(COS); return true;
    case VOp::Lg2: opcode = VP_SCA_OP(LG2); return true;
    case VOp::Ex2: opcode = VP_SCA_OP(EX2); return true;
    case VOp::Frc: opcode = VP_OP(FRC); return true;
    case VOp::Flr: opcode = VP_OP(FLR); return true;
    case VOp::Ssg: opcode = VP_OP(SSG); return true;
    case VOp::Sge: opcode = VP_OP(SGE); return true;
    case VOp::Slt: opcode = VP_OP(SLT); return true;
    case VOp::Sgt: opcode = VP_OP(SGT); return true;
    case VOp::Sle: opcode = VP_OP(SLE); return true;
    case VOp::Seq: opcode = VP_OP(SEQ); return true;
    case VOp::Sne: opcode = VP_OP(SNE); return true;
    case VOp::Lit: opcode = VP_SCA_OP(LIT); return true;
    case VOp::Arl: opcode = VP_OP(ARL); return true;
    case VOp::Sfl: opcode = VP_OP(SFL); return true;
    // The TXL opcode is NV40-only, so its macro carries the NV40 prefix.
    case VOp::Txl:
        opcode = (NVFX_VP_INST_SLOT_VEC << 7) | NV40_VP_INST_VEC_OP_TXL;
        return true;
    default: return false;
    }
}

static bool hasUnsupportedSource(const VInstr& vi, std::string& why)
{
    (void)vi;
    (void)why;
    return false;
}

static bool isVpScalarOp(VOp op)
{
    switch (op) {
    case VOp::Rcp:
    case VOp::Rsq:
    case VOp::Sin:
    case VOp::Cos:
    case VOp::Lg2:
    case VOp::Ex2:
    case VOp::Lit:
        return true;
    default:
        return false;
    }
}

static bool isVpVectorOp(VOp op)
{
    // ARL never pairs: the established compiler emits it alone, and a co-issued
    // half shares the constant address the relative reads depend on.
    // Neither does a vertex fetch: TXL and the SFL that zeroes its LOD lane
    // are never co-issued in any reference program (the one co-issued SFL
    // measured is tex2Dproj's, which this lowering refuses).
    return !isVpScalarOp(op) && op != VOp::Tex && op != VOp::Txp && op != VOp::TexBias &&
           op != VOp::TexLod && op != VOp::TexGrad && op != VOp::Arl && op != VOp::Txl && op != VOp::Sfl;
}

static bool sameTempRegister(const VSrc& src, const VDst& dst)
{
    return src.kind == VSrcKind::Temp && !dst.output &&
           src.phys >= 0 && dst.phys >= 0 && src.phys == dst.phys;
}

static bool sameDestinationRegister(const VDst& a, const VDst& b)
{
    if (a.output != b.output)
        return false;
    return a.output ? a.index == b.index
                    : a.phys >= 0 && b.phys >= 0 && a.phys == b.phys;
}

static int singleInputSourceIndex(const VInstr& instr)
{
    int seen = -1;
    for (const VSrc& src : instr.srcs) {
        if (src.kind != VSrcKind::Input)
            continue;
        if (seen >= 0 && seen != src.index)
            return -2;
        seen = src.index;
    }
    return seen;
}

static bool canCoissueVp(const VInstr& sca, const VInstr& vec)
{
    if (!isVpScalarOp(sca.op) || !isVpVectorOp(vec.op))
        return false;
    if (sca.srcs[1].kind != VSrcKind::None ||
        sca.srcs[2].kind != VSrcKind::None)
        return false;
    // The scalar partner owns hardware src2. ADD remaps virtual src1
    // into that slot in makeInsn; other vector ops keep their slot map.
    // emitCoIssued cannot preserve a vector operand in the shared field.
    const VSrc& vecSrc2 = vec.op == VOp::Add ? vec.srcs[1] : vec.srcs[2];
    if (vecSrc2.kind != VSrcKind::None)
        return false;
    const int scaInput = singleInputSourceIndex(sca);
    const int vecInput = singleInputSourceIndex(vec);
    if (scaInput == -2 || vecInput == -2)
        return false;
    if (scaInput >= 0 && vecInput >= 0 && scaInput != vecInput)
        return false;
    if (sameDestinationRegister(sca.dst, vec.dst))
        return false;
    // The scalar and vector units have separate temporary destinations,
    // but share one output index. Two different output writes cannot pair.
    if (sca.dst.output && vec.dst.output)
        return false;
    // Literal sources have already been assigned constant registers here.
    // Both halves share one constant address just as they share one input
    // address; pairing different constants ORs their indices together.
    int constant = -1;
    for (const VInstr* instr : { &sca, &vec }) {
        for (const VSrc& src : instr->srcs) {
            // A relative read owns the instruction's address fields
            // (INDEX_CONST, ADDR_SWZ); a partner cannot share them.
            if (src.relative)
                return false;
            if (src.kind != VSrcKind::Uniform)
                continue;
            if (constant >= 0 && constant != src.index)
                return false;
            constant = src.index;
        }
    }
    for (const VSrc& src : vec.srcs) {
        if (sameTempRegister(src, sca.dst))
            return false;
    }
    if (sameTempRegister(sca.srcs[0], vec.dst))
        return false;
    return true;
}

static bool floatBitsEqual(float a, float b)
{
    uint32_t pa = 0;
    uint32_t pb = 0;
    std::memcpy(&pa, &a, sizeof(pa));
    std::memcpy(&pb, &b, sizeof(pb));
    return pa == pb;
}

// Which pool slots hold packed SCALARS and which hold one whole vector
// literal.  The two are allocated differently and must not be matched
// against each other: appending a scalar into a vector's register, or
// broadcasting a scalar out of a lane of one, would both be shapes the
// established compiler does not produce.
struct VpLiteralAlloc
{
    std::vector<size_t> scalarSlots;
    std::vector<size_t> vectorSlots;
};

static VSrc assignVpLiteralSource(const VSrc& literal,
                                  VpAttributes& attrs,
                                  int& nextLiteralReg,
                                  VpLiteralAlloc& alloc)
{
    VSrc out = literal;
    out.kind = VSrcKind::Uniform;
    out.embeddedUniform = false;

    // A VECTOR literal gets a const register of its own, holding all of
    // its lanes, and keeps whatever swizzle the source already carried.
    // Measured against the established compiler: `out = float4(a,b,c,d)` is
    // `MOV o[n], c[467]` with C[467] declared float4, and two identical
    // vec4 literals SHARE one register.  Reading literal[0] and
    // broadcasting it - which is what this did for every literal - made
    // every such store paint one value four times (vp-literal-vector-pool).
    if (literal.literalLanes > 1) {
        const uint8_t lanes = literal.literalLanes;
        for (size_t idx : alloc.vectorSlots) {
            const auto& slot = attrs.literalPool[idx];
            if (slot.usedLanes != lanes) continue;
            bool same = true;
            for (uint32_t lane = 0; lane < slot.usedLanes; ++lane) {
                if (!floatBitsEqual(slot.values[lane], literal.literal[lane])) {
                    same = false;
                    break;
                }
            }
            if (same) {
                out.index = static_cast<int>(slot.constReg);
                return out;
            }
        }

        VpLiteralPoolSlot slot;
        slot.constReg = static_cast<uint32_t>(nextLiteralReg--);
        slot.usedLanes = lanes;
        for (uint32_t lane = 0; lane < lanes; ++lane)
            slot.values[lane] = literal.literal[lane];
        alloc.vectorSlots.push_back(attrs.literalPool.size());
        attrs.literalPool.push_back(slot);
        out.index = static_cast<int>(slot.constReg);
        return out;
    }

    const float value = literal.literal[0];
    for (size_t idx : alloc.scalarSlots) {
        const auto& slot = attrs.literalPool[idx];
        for (uint32_t lane = 0; lane < slot.usedLanes; ++lane) {
            if (floatBitsEqual(slot.values[lane], value)) {
                out.index = static_cast<int>(slot.constReg);
                out.swizzle = {static_cast<uint8_t>(lane),
                               static_cast<uint8_t>(lane),
                               static_cast<uint8_t>(lane),
                               static_cast<uint8_t>(lane)};
                return out;
            }
        }
    }

    if (!alloc.scalarSlots.empty()) {
        auto& slot = attrs.literalPool[alloc.scalarSlots.back()];
        if (slot.usedLanes < 4) {
            const uint32_t lane = slot.usedLanes++;
            slot.values[lane] = value;
            out.index = static_cast<int>(slot.constReg);
            out.swizzle = {static_cast<uint8_t>(lane),
                           static_cast<uint8_t>(lane),
                           static_cast<uint8_t>(lane),
                           static_cast<uint8_t>(lane)};
            return out;
        }
    }

    VpLiteralPoolSlot slot;
    slot.constReg = static_cast<uint32_t>(nextLiteralReg--);
    slot.usedLanes = 1;
    slot.values[0] = value;
    alloc.scalarSlots.push_back(attrs.literalPool.size());
    attrs.literalPool.push_back(slot);

    out.index = static_cast<int>(slot.constReg);
    out.swizzle = {0, 0, 0, 0};
    return out;
}

static void populateReferencedParams(const IRFunction& entry, FpAttributes& attrs)
{
    std::unordered_set<IRValueID> usedValueIds;
    for (const auto& blockPtr : entry.blocks) {
        if (!blockPtr) continue;
        for (const auto& instPtr : blockPtr->instructions) {
            if (!instPtr) continue;
            for (IRValueID id : instPtr->operands)
                usedValueIds.insert(id);
        }
    }

    for (size_t i = 0; i < entry.parameters.size(); ++i) {
        const auto& p = entry.parameters[i];
        // The record of an `inout` parameter is that of its input.
        const bool isOut = p.storage == StorageQualifier::Out;
        if (isOut || usedValueIds.count(p.valueId))
            attrs.referencedParamIndices.insert(static_cast<unsigned>(i));
    }
}

static void seedFpEmbeddedUniforms(const IRFunction& entry,
                                   const VirtualProgram& program,
                                   FpAttributes& attrs)
{
    // File-scope uniforms first in intent, appended after the parameters
    // below: recordFpUniformOffset matches on the slot index, so an entry
    // must exist for every slot a source can name or the offsets are
    // dropped and the container advertises a parameter nothing can patch.
    for (unsigned slot : program.fpGlobalUniformSlots)
        attrs.embeddedUniforms.push_back({slot, {}});
    // A parameter's slot is its index only until an array parameter
    // widens the numbering; an array parameter seeds one entry per
    // element (array_uniforms.h is the one rule for all three sites).
    const std::vector<unsigned> slotBases = rsx_cg::fpParameterSlotBases(entry);
    for (size_t i = 0; i < entry.parameters.size(); ++i) {
        const auto& p = entry.parameters[i];
        if (p.storage != StorageQualifier::Uniform)
            continue;
        if (isSamplerIRType(p.type.baseType))
            continue;
        // A MATRIX takes one slot per ROW, exactly as an array takes one
        // per element - fpUniformSlotCount says so and fpParameterSlotBases
        // and fpFirstGlobalSlot both already asked `isArray() ||
        // isMatrix()`.  This loop asked only `isArray()`, so it seeded ONE
        // entry for a `uniform float4x4 M` while the slot numbering had
        // reserved four: recordFpUniformOffset() then found no entry for
        // base+1.. and dropped those rows' relocation offsets on the floor.
        // The container declared M[1..3] with no offsets and isReferenced
        // 0, so the runtime - which patches a row by its record's offset -
        // could never write them, and the shader sampled M[0] over three
        // rows of permanent zero (review).
        const unsigned count = (p.type.isArray() || p.type.isMatrix())
            ? rsx_cg::fpUniformSlotCount(p.type) : 1u;
        for (unsigned k = 0; k < count; ++k)
            attrs.embeddedUniforms.push_back({slotBases[i] + k, {}});
    }
}

static void recordFpUniformOffset(FpAttributes& attrs,
                                  unsigned paramIndex,
                                  uint32_t ucodeByteOffset)
{
    for (auto& uniform : attrs.embeddedUniforms) {
        if (uniform.entryParamIndex == paramIndex) {
            uniform.ucodeByteOffsets.push_back(ucodeByteOffset);
            return;
        }
    }
}

static bool fpProducerNeedsFenctr(VOp op)
{
    switch (op) {
    case VOp::Tex:
    case VOp::Txp:
    case VOp::TexBias:
    case VOp::TexLod:
    case VOp::TexGrad:
    case VOp::Rcp:
    case VOp::Rsq:
    case VOp::Sin:
    case VOp::Cos:
    case VOp::Lg2:
    case VOp::Ex2:
    case VOp::DivR:
    case VOp::DivSqrt:
    case VOp::Lit:
        return true;
    default:
        return false;
    }
}

// True iff the entry can have no observable effect, read off the
// DECLARATION as well as the IR, not off the emitted code: it returns void,
// has no out or inout parameter, stores to no output and contains no
// discard.  The declaration half is not redundant.  An out-STRUCT
// parameter's member stores produce no StoreOutput today, and a missing
// return leaves no store either, so an IR-only test called both of those
// "no effect" and turned a program that should draw into a NOP.  An
// unwritten plain out param (which the established compiler also emits as the NOP
// program) is refused here rather than risk that.
static bool fpEntryHasNoEffect(const IRFunction& entry)
{
    if (entry.returnType.baseType != IRType::Void || !entry.returnOutputs.empty())
        return false;
    for (const auto& p : entry.parameters)
        if (p.storage == StorageQualifier::Out || p.storage == StorageQualifier::InOut)
            return false;
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& instPtr : block->instructions) {
            if (instPtr && (instPtr->op == IROp::StoreOutput ||
                            instPtr->op == IROp::Discard))
                return false;
        }
    }
    return true;
}

// Allocation owns whole R slots, including both H aliases. A permutation
// of those slots preserves every interference and format-transition edge.
// Try it only for an otherwise out-of-range allocation: existing accepted
// programs retain their exact instruction bytes and register numbers.
static void renumberFragmentTemps(VirtualProgram& program)
{
    std::set<int> used, half, fixed;
    bool needsRemap = false;
    const auto record = [&](int raw, bool fp16) {
        if (raw < 0) return;
        const int slot = fp16 ? raw >> 1 : raw;
        used.insert(slot);
        if (fp16) half.insert(slot);
        if (raw >= 48 || slot >= 47) needsRemap = true;
    };
    for (const VInstr& vi : program.instrs) {
        if (!vi.dst.none) {
            if (vi.dst.output) {
                // Output indices still name full slots at this point.
                fixed.insert(vi.dst.index);
                record(vi.dst.fp16 ? vi.dst.index * 2 : vi.dst.index, vi.dst.fp16);
            } else {
                record(vi.dst.phys, vi.dst.fp16);
            }
            if (vi.dst.outputPin && vi.dst.preferredPhys >= 0) {
                fixed.insert(vi.dst.fp16 ? vi.dst.preferredPhys >> 1 : vi.dst.preferredPhys);
                record(vi.dst.preferredPhys, vi.dst.fp16);
            }
        }
        for (const VSrc& src : vi.srcs)
            if (src.kind == VSrcKind::Temp) record(src.phys, src.fp16);
    }
    if (!needsRemap) return;
    // Include the final allocator cache, even when a value has no later
    // encoded use, so no stale physical index survives the permutation.
    for (const auto& kv : program.vregToPhys) {
        const auto h = program.vregToFp16.find(kv.first);
        record(kv.second, h != program.vregToFp16.end() && h->second);
    }
    const auto plan = planFpRegisterRemap(used, half, fixed);
    if (!plan) return; // Keep the original allocation and its named refusal.
    const auto remap = [&](int raw, bool fp16) {
        if (raw < 0) return raw;
        const int slot = plan->at(fp16 ? raw >> 1 : raw);
        return fp16 ? (slot << 1) | (raw & 1) : slot;
    };
    for (VInstr& vi : program.instrs) {
        if (!vi.dst.none && !vi.dst.output) vi.dst.phys = remap(vi.dst.phys, vi.dst.fp16);
        for (VSrc& src : vi.srcs)
            if (src.kind == VSrcKind::Temp) src.phys = remap(src.phys, src.fp16);
    }
    for (auto& kv : program.vregToPhys) {
        const auto h = program.vregToFp16.find(kv.first);
        kv.second = remap(kv.second, h != program.vregToFp16.end() && h->second);
    }
}

static UcodeOutput emitFragmentVirtual(VirtualProgram& program,
                                       const IRFunction& entry,
                                       FpAttributes* attrsOut)
{
    UcodeOutput out;
    FpAssembler asm_;
    FpAttributes attrs;
    renumberFragmentTemps(program);
    // COLOR1+ is refused, so an emitted output-1 write is a DEPTH export.
    attrs.depthReplace = std::any_of(program.instrs.begin(), program.instrs.end(),
        [](const VInstr& vi) {
            return !vi.dst.none && vi.dst.output && vi.dst.index == 1 &&
                   (vi.dst.writemask & 0x4);
        }) ? 1 : 0;
    // A DECLARED half colour output writes H0, not R0 (half-output-staging).  The
    // established compiler decides this from the OUTPUT PARAMETER'S TYPE and nothing
    // else - half arithmetic alone does not do it - and records it in the
    // container's outputFromH0, which the runtime reads to decide which
    // register the colour comes from - the bit values are the SDK's business
    // and have already moved once (half-colour-depth-control), so they are named in
    // cell/gcm/gcm_fp_control.h and nowhere in the compiler.
    //
    // The PRECISION is stamped during lowering now, in
    // GeneralBuilder::markHalfColourDest, not here.  This code used to
    // stamp it after allocation, and reached only `dst.output`
    // instructions - which two of lowerStoreOutput's three colour folds
    // never produce, because they carry the colour in an outputPin
    // instead.  On those the colour was composed in fp32 R0 and shipped
    // with outputFromH0 clear: `half4` and `float4` entry points compiled
    // to the same wrong container.  What stood here instead was a blanket
    // refusal of any program with a temp in R0, which refused 45 of the
    // platform ABI's fragment programs, among them the shape the
    // established compiler itself emits - `TEXR R0.xyz; MOVH H0.xyz, R0` on
    // CgTutorial/GCM/HDR/shaders/OneHalfFp.cg, where the temp's last read
    // IS the instruction that writes the colour.
    const bool halfColourOutput = fragmentColourOutputsUseHalfBank(entry);
    // A WRITER OF THE COLOUR, in either spelling: an ordinary store, or a
    // pinned temp from a fold that emits no dst.output instruction.
    const auto writesColour = [](const VInstr& vi) {
        if (vi.dst.none) return false;
        if (vi.dst.output) return vi.dst.index == 0;
        return vi.dst.outputPin && vi.dst.preferredPhys == 0;
    };
    if (halfColourOutput) {
        // H0 IS THE LOW HALF OF R0, so a full-width temp write to slot 0
        // AFTER the colour is first written destroys it.  Ordinary
        // liveness is what keeps them apart - allocatePhysicalTemps
        // reserves the slot from the colour's EARLIEST write through
        // outputStorePos, so a temp whose last use precedes that write may
        // share the register, which is exactly what the established compiler does.
        // This asks the narrower question the reservation is supposed to
        // have already answered, and names it if the answer is ever no.
        size_t firstColourWrite = program.instrs.size();
        for (size_t i = 0; i < program.instrs.size(); ++i) {
            if (writesColour(program.instrs[i])) { firstColourWrite = i; break; }
        }
        for (size_t i = firstColourWrite + 1; i < program.instrs.size(); ++i) {
            const VInstr& vi = program.instrs[i];
            if (vi.dst.none || vi.dst.output || writesColour(vi)) continue;
            if (vi.dst.phys < 0) continue;
            // Slot, not H index: H0 and H1 are the two halves of R0, so a
            // full temp in R0 and an fp16 temp in H0 both collide with the
            // colour.  This is deliberately conservative about ONE case -
            // an fp16 temp in H1, the HIGH half of R0, does NOT overlap an
            // H0 colour and would be refused here anyway.  It is
            // unreachable today because allocatePhysicalTemps hands out
            // only EVEN H indices (slot << 1) and owns the whole R slot
            // when it does, so no odd-H value exists to reach this.  If
            // sub-slot packing is ever added, this is one of the places
            // that has to learn the difference (review of 3618daf8).
            const int slot = vi.dst.fp16 ? (vi.dst.phys >> 1) : vi.dst.phys;
            if (slot != 0) continue;
            out.diagnostics.push_back(
                "nv40-general-fp: a declared half colour output holds the "
                "colour in H0, the low half of R0, and a temp writes that "
                "register after the colour is live; refusing rather than "
                "emitting a program whose colour is clobbered by its own "
                "scratch (half-output-staging)");
            return out;
        }
    }
    // Derived from what was EMITTED, like depthReplace above, so the flag
    // cannot disagree with the ucode it describes.
    // Both spellings of a colour writer count, not just `dst.output` ones:
    // the lane-by-lane fold emits none of those.  What decides is the LAST
    // write of each lane: step() compares into H0 and moves the result to R0,
    // both pinned to the colour, and the comparison's scratch write alone set
    // the flag, so the runtime read H0 - the bits of R0.xy - as the colour.
    const auto colourSlot = [](const VInstr& vi) {
        if (vi.dst.none || !(vi.dst.output ? vi.dst.index != 1 : vi.dst.outputPin)) return -1;
        return vi.dst.output ? vi.dst.index : vi.dst.preferredPhys;
    };
    const auto colourBanks = [&](int slot) {   // bit 0: a lane is left in R, bit 1: in H
        std::array<int, 4> lanes{};
        for (const VInstr& vi : program.instrs)
            if (colourSlot(vi) == slot)
                for (int lane = 0; lane < 4; ++lane)
                    if (vi.dst.writemask & (1 << lane)) lanes[lane] = vi.dst.fp16 ? 2 : 1;
        return lanes[0] | lanes[1] | lanes[2] | lanes[3];
    };
    std::set<int> colourSlots;
    for (const VInstr& vi : program.instrs)
        if (colourSlot(vi) >= 0) colourSlots.insert(colourSlot(vi));
    int banks = 0;
    for (const int slot : colourSlots) banks |= colourBanks(slot);
    if (banks == 3) {
        // `float4((half3)v, x)` leaves xyz in H0 and w in R0, which overlap:
        // no flag describes that.  Every write of the colour moves to the bank
        // the outputs are declared in, with its precision kept; the allocator
        // gave the colour the whole slot, so either bank of it is free.
        const bool toHalf = halfColourOutput;
        std::set<int> moved;
        for (VInstr& vi : program.instrs) {
            if (colourSlot(vi) < 0 || vi.dst.fp16 == toHalf) continue;
            if (vi.fpPrecisionOverride < 0) vi.fpPrecisionOverride = vi.dst.fp16 ? FLOAT16 : FLOAT32;
            if (!vi.dst.output) moved.insert(vi.dst.index);
            else vi.dst.fp16 = toHalf;
        }
        for (VInstr& vi : program.instrs) {
            if (!vi.dst.none && !vi.dst.output && moved.count(vi.dst.index) && vi.dst.fp16 != toHalf) {
                vi.dst.fp16 = toHalf;
                vi.dst.phys = toHalf ? vi.dst.phys << 1 : vi.dst.phys >> 1;
            }
            for (VSrc& src : vi.srcs)
                if (src.kind == VSrcKind::Temp && moved.count(src.index) && src.fp16 != toHalf) {
                    src.fp16 = toHalf;
                    src.phys = toHalf ? src.phys << 1 : src.phys >> 1;
                }
        }
        banks = toHalf ? 2 : 1;
    }
    attrs.outputFromH0 = banks == 2 ? 1 : 0;
    for (const int slot : colourSlots)
        attrs.outputRegisters.push_back({banks == 2 ? slot * 2 : slot, banks == 2, 0xF});
    if (attrs.depthReplace)
        attrs.outputRegisters.push_back({1, false, 0x4});
    // Allocation reserves full register slots, even for half exports.
    // Convert to half-register indices only once allocation is complete.
    for (VInstr& vi : program.instrs) {
        if (!vi.dst.none && vi.dst.output && vi.dst.fp16)
            vi.dst.index *= 2;
    }
    populateReferencedParams(entry, attrs);
    seedFpEmbeddedUniforms(entry, program, attrs);
    std::unordered_map<int, VOp> tempProducerOp;
    for (const VInstr& vi : program.instrs) {
        if (!vi.dst.none && !vi.dst.output)
            tempProducerOp[vi.dst.index] = vi.op;
    }

    const auto emitFenceForSources = [&](const std::array<VSrc, 3>& srcs) {
        const bool needsCtr = std::any_of(srcs.begin(), srcs.end(),
            [&](const VSrc& src) {
                if (src.kind != VSrcKind::Temp)
                    return false;
                const auto it = tempProducerOp.find(src.index);
                return it != tempProducerOp.end() &&
                       fpProducerNeedsFenctr(it->second);
            });
        if (needsCtr)
            asm_.emitFenctr();
        else
            asm_.emitFencbr();
    };

    std::vector<size_t> openLoops;
    size_t lastLoopTarget = 0;
    // IF {else, end}: both targets are the fence that stands there.
    struct OpenIf { size_t at; bool hasElse; };
    std::vector<OpenIf> openIfs;
    size_t lastIfFence = 0;
    for (const VInstr& vi : program.instrs) {
        // FP-LOOP slice 1 (measured encodings, fp-loop-encoding.md): LOOP is
        // op 0x03 with OUT_NONE, fp32, the identity condition swizzle and TR;
        // hw2 = IS_BRANCH | step << 19 | init << 10 | count << 2; hw3 = the
        // dword index of the first instruction after the body, patched at
        // the region end, after every literal block of the body is placed.
        if (vi.op == VOp::LoopBegin) {
            if (vi.loopCount < 1 || vi.loopCount > 255 || !openLoops.empty()) {
                out.diagnostics.push_back("nv40-general-fp: unsupported hardware loop shape; refusing");
                return out;
            }
            openLoops.push_back(asm_.emitRaw(
                0x43400000u, 0x1c9dc800u,
                0x80000000u | (1u << 19) | (0u << 10) | (static_cast<uint32_t>(vi.loopCount) << 2),
                0u));
            continue;
        }
        if (vi.op == VOp::LoopEnd) {
            if (openLoops.empty()) {
                out.diagnostics.push_back("nv40-general-fp: loop end without a loop; refusing");
                return out;
            }
            lastLoopTarget = asm_.wordCount();
            asm_.patchWord(openLoops.back() + 3, static_cast<uint32_t>(lastLoopTarget));
            openLoops.pop_back();
            continue;
        }
        if (vi.op == VOp::IfElse || vi.op == VOp::IfEnd) {
            if (openIfs.empty() || (vi.op == VOp::IfElse && openIfs.back().hasElse)) {
                out.diagnostics.push_back("nv40-general-fp: the end of a branch without its start; refusing");
                return out;
            }
            OpenIf& open = openIfs.back();
            const uint32_t target = static_cast<uint32_t>(asm_.wordCount());
            if (!open.hasElse) asm_.patchWord(open.at + 2, 0x80000000u | target);
            if (vi.op == VOp::IfElse) {
                open.hasElse = true;
            } else {
                asm_.patchWord(open.at + 3, target);
                openIfs.pop_back();
                lastIfFence = target;
            }
            asm_.emitFencbr();
            continue;
        }
        std::string why;
        if (scalarSourceLaneConflict(vi)) {
            out.diagnostics.push_back(scalarSourceDiagnostic(vi));
            return out;
        }
        if (hasUnsupportedSource(vi, why)) {
            out.diagnostics.push_back("nv40-general-fp: " + why);
            return out;
        }
        if (vi.op == VOp::Tex || vi.op == VOp::Txp || vi.op == VOp::TexBias ||
            vi.op == VOp::TexLod || vi.op == VOp::TexGrad)
            attrs.partialTexType &= ~(3u << (vi.texUnit * 2));
        for (const VSrc& src : vi.srcs) {
            if (src.kind == VSrcKind::Input) {
                attrs.attributeInputMask |= fpAttrMaskBitForInputSrc(src.index);
                if (src.index >= NVFX_FP_OP_INPUT_SRC_TC(0) &&
                    src.index <= NVFX_FP_OP_INPUT_SRC_TC(9)) {
                    const uint16_t bit =
                        uint16_t{1} << (src.index - NVFX_FP_OP_INPUT_SRC_TC(0));
                    // texCoordsInputMask only: texCoords2D is derived
                    // once below, from the DECLARED widths.  This used to
                    // clear on `op != Tex && !scalarYRead`, which is a rule
                    // about consumed lanes and gets the common case
                    // backwards - a float4 TEXCOORD read only as .xy by an
                    // ordinary tex2D must still clear.
                    attrs.texCoordsInputMask |= bit;
                }
            }
        }
        if (vi.op == VOp::Kil) {
            // CF-2: two hardware instructions from one node.  First the
            // guard's producer, retargeted to the condition register -
            // OUT_NONE with the 0x3F sentinel index, so it writes the CC
            // and no general register - then the KIL testing lane x.
            //
            // The KIL's own destination is that same register 63, which
            // is why a kill can never be mistaken for a write to the
            // colour output: the rig's `outw` decode reads the
            // destination field of the same word and sees 63, not 0.
            struct nvfx_reg ccDst = nvfx_reg(NVFXSR_NONE, 0x3F);
            // One local copy the encoding and the block append below both
            // read, so a literal cannot be packed one way and selected
            // another (packLiteralBlock).
            std::array<VSrc, 3> killSrcs = vi.srcs;
            for (VSrc& src : killSrcs)
                packLiteralBlock(src);
            struct nvfx_insn set = nvfx_insn(
                vi.sat, 0, -1, -1, ccDst, NVFX_FP_MASK_X,
                nvfxSource(killSrcs[0]),
                nvfxSource(killSrcs[1]),
                nvfxSource(killSrcs[2]));
            set.cc_update = 1;
            if (vi.fpPrecisionOverride >= 0)
                set.precision = static_cast<uint8_t>(vi.fpPrecisionOverride);
            asm_.emit(set, fpOpcode(vi.killFused));
            for (const VSrc& src : killSrcs) {
                if (src.kind != VSrcKind::Uniform &&
                    src.kind != VSrcKind::Literal)
                    continue;
                const uint32_t offset = asm_.currentByteSize();
                if (src.kind == VSrcKind::Uniform) {
                    recordFpUniformOffset(
                        attrs, static_cast<unsigned>(src.index), offset);
                    static const float zeros[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    asm_.appendConstBlock(zeros);
                } else {
                    asm_.appendConstBlock(src.literal.data());
                }
            }
            const VSrc noneSrc{};
            struct nvfx_insn kil = nvfx_insn(
                0, 0, -1, -1, ccDst,
                NVFX_FP_MASK_X | NVFX_FP_MASK_Y,
                nvfxSource(noneSrc), nvfxSource(noneSrc), nvfxSource(noneSrc));
            kil.precision = 0;
            // A negated guard flips the TEST, and leaves the comparison
            // alone - the established compiler emits SGT with EQ for `!(a > b)`,
            // never SLE with NE.  The two differ on NaN and on the
            // container, and the container is what the fence reads.
            kil.cc_cond = vi.killTestEq ? NVFX_COND_EQ : NVFX_COND_NE;
            kil.cc_swz[0] = kil.cc_swz[1] = kil.cc_swz[2] = kil.cc_swz[3] = 0;
            asm_.emit(kil, NVFX_FP_OP_OPCODE_KIL);
            // One $kill_NNNN container parameter per discard STATEMENT.
            attrs.pixelKillCount += 1;
            continue;
        }
        if (vi.op == VOp::Brk || vi.op == VOp::IfBegin) {
            // Kil's shape: the guard's producer (or a MOV of the guard)
            // writes the condition register, then BRK tests lane x - EQ where
            // the loop condition failed (killTestEq), NE where it holds.
            struct nvfx_reg ccDst = nvfx_reg(NVFXSR_NONE, 0x3F);
            std::array<VSrc, 3> brkSrcs = vi.srcs;
            for (VSrc& src : brkSrcs)
                packLiteralBlock(src);
            struct nvfx_insn set = nvfx_insn(
                0, 0, -1, -1, ccDst, NVFX_FP_MASK_X,
                nvfxSource(brkSrcs[0]), nvfxSource(brkSrcs[1]), nvfxSource(brkSrcs[2]));
            set.cc_update = 1;
            asm_.emit(set, fpOpcode(vi.killFused));
            bool blockAppended = false;
            for (const VSrc& src : brkSrcs) {
                if (src.kind != VSrcKind::Uniform && src.kind != VSrcKind::Literal)
                    continue;
                if (blockAppended) {
                    out.diagnostics.push_back(
                        "nv40-general-fp: a loop exit test reads two inline constants; refusing");
                    return out;
                }
                const uint32_t offset = asm_.currentByteSize();
                if (src.kind == VSrcKind::Uniform) {
                    recordFpUniformOffset(attrs, static_cast<unsigned>(src.index), offset);
                    static const float zeros[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    asm_.appendConstBlock(zeros);
                } else {
                    asm_.appendConstBlock(src.literal.data());
                }
                blockAppended = true;
            }
            const uint32_t cond = vi.killTestEq ? NVFX_COND_EQ : NVFX_COND_NE;
            if (vi.op == VOp::IfBegin) {
                openIfs.push_back({asm_.emitRaw(0x42400000u, cond << 18, 0x80000000u, 0u), false});
                asm_.emitFencbr();
                continue;
            }
            asm_.emitRaw(0x40400000u, cond << 18, 0x80000000u, 0u);
            continue;
        }
        if (vi.op == VOp::Ftoi) {
            const int ftoiReg = vi.dst.output ? vi.dst.index : vi.dst.phys;
            const bool ftoiWide = (vi.dst.writemask & (vi.dst.writemask - 1)) != 0;
            if (ftoiReg < 0) {
                out.diagnostics.push_back(
                    "nv40-general: FloatToInt destination has no "
                    "physical register; refusing");
                return out;
            }

            auto appendConstFor = [&](const VSrc& src) {
                if (src.kind == VSrcKind::Uniform) {
                    const uint32_t offset = asm_.currentByteSize();
                    recordFpUniformOffset(
                        attrs, static_cast<unsigned>(src.index), offset);
                    static const float zeros[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    asm_.appendConstBlock(zeros);
                } else if (src.kind == VSrcKind::Literal) {
                    asm_.appendConstBlock(src.literal.data());
                }
            };

            struct nvfx_reg dst = nvfx_reg(NVFXSR_TEMP, ftoiReg);
            dst.is_fp16 = vi.dst.fp16 ? 1 : 0;
            struct nvfx_reg ccDst = nvfx_reg(NVFXSR_NONE, 0x3F);
            const VSrc none{};

            // Packed ONCE, here, and read by every encode and every block
            // append below - absSrc is derived from it, so the two
            // instructions this lowering emits agree on the block and on
            // the swizzle that selects from it (packLiteralBlock).
            VSrc ftoiSrc = vi.srcs[0];
            packLiteralBlock(ftoiSrc);

            struct nvfx_insn movc = nvfx_insn(
                0, 0, -1, -1, ccDst, ftoiWide ? vi.dst.writemask : NVFX_FP_MASK_X,
                nvfxSource(ftoiSrc), nvfxSource(none),
                nvfxSource(none));
            movc.cc_update = 1;
            asm_.emit(movc, NVFX_FP_OP_OPCODE_MOV);
            appendConstFor(ftoiSrc);

            VSrc absSrc = ftoiSrc;
            absSrc.abs = true;
            absSrc.neg = false;
            struct nvfx_insn flr = nvfx_insn(
                0, 0, -1, -1, dst, vi.dst.writemask,
                nvfxSource(absSrc), nvfxSource(none), nvfxSource(none));
            asm_.emit(flr, NVFX_FP_OP_OPCODE_FLR);
            appendConstFor(absSrc);

            VSrc self = tempSrc(vi.dst.index);
            self.phys = ftoiReg;
            self.fp16 = vi.dst.fp16;
            int lane = 0;
            while (lane < 3 && !(vi.dst.writemask & (1 << lane)))
                ++lane;
            self.swizzle = {static_cast<uint8_t>(lane),
                            static_cast<uint8_t>(lane),
                            static_cast<uint8_t>(lane),
                            static_cast<uint8_t>(lane)};
            if (ftoiWide) self.swizzle = {0, 1, 2, 3};
            self.neg = true;
            struct nvfx_insn restore = nvfx_insn(
                0, 0, -1, -1, dst, vi.dst.writemask,
                nvfxSource(self), nvfxSource(none), nvfxSource(none));
            restore.cc_test = 1;
            restore.cc_cond = NVFX_COND_LT;
            restore.cc_swz[0] = restore.cc_swz[1] =
                restore.cc_swz[2] = restore.cc_swz[3] = 0;
            if (ftoiWide)
                for (int k = 0; k < 4; ++k) restore.cc_swz[k] = k;
            asm_.emit(restore, NVFX_FP_OP_OPCODE_MOV);

            continue;
        }
        if (vi.op == VOp::SelPred) {
            // CF-1b: expand the atomic predicated-select node into its
            // three hardware instructions (see the VOp comment).  Each
            // instruction carries only its own source, so each
            // literal/uniform const block is appended right after the
            // instruction that references it — the same layout the
            // single-instruction path below produces.
            //
            // Alias guard (found in review of 9e7e84d, live miscompile):
            // SelPred WRITES dst in its first instruction and READS
            // srcs[0]/srcs[1] in later ones, breaking the read-then-
            // write assumption every allocator path relies on.  If the
            // allocator ever hands dst a register shared with the
            // condition or the then-value (H registers alias R slots
            // in pairs, so compare R slots), the expansion would
            // silently compute "else everywhere" — refuse instead.
            // srcs[2] is read by the same instruction that writes dst
            // and may share.
            {
                // Diagnose the final physical operands used by emission,
                // independently of the order in which they were allocated.
                const auto registerName = [](int phys, bool fp16) {
                    if (phys < 0) return std::string("unassigned");
                    return std::string(fp16 ? "H" : "R") +
                           std::to_string(phys) +
                           (fp16 ? " (R" + std::to_string(phys >> 1) + ")" : "");
                };
                const std::string context =
                    "nv40-general: SelPred alloc[" +
                    std::to_string(&vi - program.instrs.data()) + "] dst v" +
                    std::to_string(vi.dst.index) + " " +
                    registerName(vi.dst.phys, vi.dst.fp16);
                const std::string refusal =
                    "; refusing (select-predication-record-boundary; invariant select-source-liveness)";
                if (vi.dst.phys < 0) {
                    out.diagnostics.push_back(context + refusal);
                    return out;
                }
                const int dstSlot =
                    vi.dst.fp16 ? (vi.dst.phys >> 1) : vi.dst.phys;
                for (int s = 0; s < 2; ++s) {
                    const VSrc& src = vi.srcs[s];
                    if (src.kind != VSrcKind::Temp)
                        continue;
                    // A Temp source with no physical register would
                    // make regFromSource encode src.index as a
                    // register number - refuse rather than compare
                    // garbage (review strengthening on 1eb3c21).
                    if (src.phys < 0) {
                        out.diagnostics.push_back(
                            context + ", early-read src" + std::to_string(s) +
                            " v" + std::to_string(src.index) + " unassigned" + refusal);
                        return out;
                    }
                    const int srcSlot =
                        src.fp16 ? (src.phys >> 1) : src.phys;
                    if (srcSlot == dstSlot) {
                        out.diagnostics.push_back(
                            context + " aliases early-read src" +
                            std::to_string(s) + " v" + std::to_string(src.index) +
                            " " + registerName(src.phys, src.fp16) + refusal);
                        return out;
                    }
                }
            }
            struct nvfx_reg selDst = nvfx_reg(NVFXSR_TEMP, vi.dst.phys);
            selDst.is_fp16 = vi.dst.fp16 ? 1 : 0;
            // OUT_NONE with the 0x3F sentinel index: writes the
            // condition register only (the default path's CC-set shape).
            struct nvfx_reg ccDst = nvfx_reg(NVFXSR_NONE, 0x3F);
            const VSrc noneSrc{};
            // `s` BY VALUE, and packed on entry: this lambda both encodes
            // the operand and appends its block, so they have to be the
            // same packing (packLiteralBlock).
            const auto emitOne = [&](const struct nvfx_reg& d, int mask,
                                     VSrc s, bool ccSet,
                                     bool ccGated) {
                packLiteralBlock(s);
                struct nvfx_insn insn = nvfx_insn(
                    ccSet ? 0 : vi.sat, 0, -1, -1,
                    const_cast<struct nvfx_reg&>(d), mask,
                    nvfxSource(s), nvfxSource(noneSrc), nvfxSource(noneSrc));
                if (ccSet)
                    insn.cc_update = 1;
                if (ccGated) {
                    // Commit only where cond != 0.  A scalar condition
                    // was written to CC.x and every lane reads it; a
                    // per-lane condition was written lane by lane and
                    // each lane tests its own.
                    insn.cc_test = 1;
                    insn.cc_cond = NVFX_FP_OP_COND_NE;
                    for (int l = 0; l < 4; ++l)
                        insn.cc_swz[l] = static_cast<uint8_t>(vi.selPerLane ? l : 0);
                }
                asm_.emit(insn, NVFX_FP_OP_OPCODE_MOV);
                if (s.kind == VSrcKind::Uniform) {
                    const uint32_t offset = asm_.currentByteSize();
                    recordFpUniformOffset(
                        attrs, static_cast<unsigned>(s.index), offset);
                    static const float zeros[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    asm_.appendConstBlock(zeros);
                } else if (s.kind == VSrcKind::Literal) {
                    asm_.appendConstBlock(s.literal.data());
                }
            };
            // The default write is `MOV dst, else`.  Where the allocator put
            // the else value in dst's own register it copies every written
            // lane onto itself, and it is left out.  Both sides have the same
            // precision (a half value rewritten to its own half register is
            // unchanged), and a saturating select keeps the MOV.
            bool elseInPlace = false;
            {
                const VSrc& e = vi.srcs[2];
                elseInPlace = e.kind == VSrcKind::Temp && e.phys == vi.dst.phys &&
                              e.fp16 == vi.dst.fp16 && !e.neg && !e.abs && !vi.sat;
                for (int l = 0; l < 4 && elseInPlace; ++l)
                    if ((vi.dst.writemask & (1 << l)) && e.swizzle[l] != l) elseInPlace = false;
            }
            if (!elseInPlace)
                emitOne(selDst, vi.dst.writemask, vi.srcs[2], false, false);
            if (!vi.selCcPreset)
                emitOne(ccDst, vi.selPerLane ? vi.dst.writemask : 0x1,
                        vi.srcs[0], true, false);
            emitOne(selDst, vi.dst.writemask, vi.srcs[1], false, true);
            continue;
        }
        struct nvfx_reg dst = vi.dst.none
            ? nvfx_reg(NVFXSR_NONE, 0x3F)
            : vi.dst.output
            ? nvfx_reg(NVFXSR_OUTPUT, vi.dst.index)
            : nvfx_reg(NVFXSR_TEMP, vi.dst.phys);
        dst.is_fp16 = vi.dst.fp16 ? 1 : 0;
        std::array<VSrc, 3> srcs = vi.srcs;
        // Match the established compiler's inline-constant canonicalization:
        // MOV keeps const at operand 0, ADD/MUL prefer operand 1, and
        // MAD keeps the addend at operand 2.  Fence selection depends on
        // the producer class of the live temp sources, so keep these together.
        if (vi.op == VOp::Add &&
            srcs[1].kind == VSrcKind::Uniform && srcs[1].neg)
            std::swap(srcs[0], srcs[1]);
        if (vi.op == VOp::Add &&
            srcs[0].kind == VSrcKind::Temp && srcs[0].fp16 &&
            srcs[1].kind != VSrcKind::None && !srcs[1].fp16)
            std::swap(srcs[0], srcs[1]);
        if (vi.op == VOp::Mul &&
            srcs[0].kind == VSrcKind::Uniform &&
            srcs[1].kind == VSrcKind::Temp)
            std::swap(srcs[0], srcs[1]);
        // AFTER the operand swaps and BEFORE anything reads a source: the
        // packed block and the swizzle that selects from it are one fact,
        // and `srcs` is the local copy both the encoding below and the
        // const-block append at the end of this loop read.  Putting this
        // inside nvfxSource() would be the obvious wrong place - that
        // returns the encoded operand and cannot touch the block appended
        // after it, so the two would drift apart.
        for (VSrc& src : srcs)
            packLiteralBlock(src);
        // Two literal operands of one instruction share its one block when
        // their values fit four slots (a fused MAD's {1.5, -2.5}.x / .y, as
        // the established compiler packs it): repack them jointly, first operand's
        // values first.  More than four stays as it is and is refused below.
        {
            std::vector<VSrc*> lits;
            for (VSrc& src : srcs)
                if (src.kind == VSrcKind::Literal) lits.push_back(&src);
            if (lits.size() > 1) {
                std::array<float, 4> packed = {0.0f, 0.0f, 0.0f, 0.0f};
                unsigned distinct = 0;
                bool fits = true;
                std::vector<std::array<uint8_t, 4>> sw(lits.size());
                for (size_t n = 0; n < lits.size() && fits; ++n)
                    for (int lane = 0; lane < 4 && fits; ++lane) {
                        const float v = lits[n]->literal[lits[n]->swizzle[lane] & 3];
                        unsigned slot = distinct;
                        for (unsigned k = 0; k < distinct; ++k)
                            if (packed[k] == v) { slot = k; break; }
                        if (slot == distinct) {
                            if (distinct == 4) { fits = false; break; }
                            packed[distinct++] = v;
                        }
                        sw[n][lane] = static_cast<uint8_t>(slot);
                    }
                if (fits)
                    for (size_t n = 0; n < lits.size(); ++n) {
                        lits[n]->literal = packed;
                        lits[n]->swizzle = sw[n];
                        lits[n]->literalLanes = static_cast<uint8_t>(distinct);
                    }
            }
        }
        auto isInlineConst = [](const VSrc& src) {
            return src.kind == VSrcKind::Uniform ||
                   src.kind == VSrcKind::Literal;
        };
        // Locked const-FENC rule: direct MOV-to-output folds an inline const
        // into the prologue fence carrier (RE-confirmed).  The fence type is
        // chosen from the producer class of the live temp sources.
        if (vi.op == VOp::Mov && vi.dst.output &&
            std::any_of(srcs.begin(), srcs.end(), isInlineConst))
            emitFenceForSources(srcs);
        // No fence before a MAD that reads an inline constant: the
        // established compiler fences 7 of 3303 such MADs across the community and SDK
        // corpus (and two identical shapes, one fenced and one not), so it
        // is not a hazard rule; ours fenced every one after the first.
        if (vi.stubFenceBefore)
            asm_.emitFenctr();
        if (vi.stubFenceBrBefore)
            asm_.emitFencbr();
        struct nvfx_insn insn = nvfx_insn(
            vi.sat, 0, vi.texUnit, 0,
            dst,
            vi.dst.writemask,
            nvfxSource(srcs[0]),
            nvfxSource(srcs[1]),
            nvfxSource(srcs[2]));
        if (vi.dst.fp16 || (vi.op == VOp::Mov && srcs[0].fp16))
            insn.precision = FLOAT16;
        if (vi.fpPrecisionOverride >= 0)
            insn.precision = static_cast<uint8_t>(vi.fpPrecisionOverride);
        if (vi.fpScale)
            insn.scale = vi.fpScale;
        if (vi.disablePc)
            insn.disable_pc = 1;
        if (vi.ccUpdate)
            insn.cc_update = 1;
        if (vi.predicate) {
            insn.cc_test = 1;
            insn.cc_cond = vi.predicate;
            for (int lane = 0; lane < 4; ++lane)
                insn.cc_swz[lane] = vi.predicateSwizzle[lane];
        }
        asm_.emit(insn, fpOpcode(vi.op));
        // NRM carries two more bits in its second source word (measured on
        // every NRM the established compiler emits: 0x0029c800 where an
        // unused source word is 0x0001c800).
        if (vi.op == VOp::Nrm) {
            const size_t w2 = asm_.wordCount() - 2;
            asm_.patchWord(w2, asm_.word(w2) | 0x00280000u);
        }
        // ONE inline constant block per instruction: every CONST-kind source
        // of an NV40 fragment instruction reads the same 16 bytes that
        // follow it.  Appending a block per source put a SECOND block after
        // an instruction whose two slots read the same uniform with
        // different modifiers (DIVSQR |u.y|, u.y - sqrt of a uniform, and
        // pow(u, 0.5) after constant-exponent-pow): the hardware decoded that block as
        // the next instruction, and the container's relocation list sent
        // the runtime's uniform patch into it (found in review, offsets
        // {32, 16} for one DIVSQR).  Two DIFFERENT constants in one
        // instruction cannot be encoded at all, so that is a named refusal
        // rather than a silently corrupt program.
        bool blockAppended = false;
        bool blockIsUniform = false;
        int blockUniform = -1;
        std::array<float, 4> blockLiteral = {0.0f, 0.0f, 0.0f, 0.0f};
        for (const VSrc& src : srcs) {
            if (src.kind != VSrcKind::Uniform &&
                src.kind != VSrcKind::Literal)
                continue;
            if (blockAppended) {
                const bool sameBlock = src.kind == VSrcKind::Uniform
                    ? (blockIsUniform && blockUniform == src.index)
                    : (!blockIsUniform && blockLiteral == src.literal);
                if (sameBlock)
                    continue;
                out.diagnostics.push_back(
                    "nv40-general-fp: an instruction reads two different inline "
                    "constants and a fragment instruction carries one block; refusing");
                out.ok = false;
                return out;
            }
            const uint32_t offset = asm_.currentByteSize();
            if (src.kind == VSrcKind::Uniform) {
                recordFpUniformOffset(attrs, static_cast<unsigned>(src.index), offset);
                static const float zeros[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                asm_.appendConstBlock(zeros);
                blockIsUniform = true;
                blockUniform = src.index;
            } else {
                asm_.appendConstBlock(src.literal.data());
                blockLiteral = src.literal;
            }
            blockAppended = true;
        }
    }
    // A program with NO EFFECT - it writes no output and kills no
    // fragment - is legal, and the established compiler emits exactly one all-zero
    // NOP carrying PROGRAM_END (SDK fnop.cg: 'void main() {}').  Its
    // parameters are still recorded, unreferenced.  Anything else that
    // reaches here empty lost its code somewhere and stays refused.
    if (!openLoops.empty() || (lastLoopTarget != 0 && lastLoopTarget >= asm_.wordCount())) {
        out.diagnostics.push_back(
            "nv40-general-fp: a hardware loop is not followed by an instruction; refusing");
        return out;
    }
    if (!openIfs.empty() || (lastIfFence != 0 && lastIfFence + 4 >= asm_.wordCount())) {
        out.diagnostics.push_back("nv40-general-fp: a branch is not followed by an instruction; refusing");
        return out;
    }
    const bool noEffectProgram = asm_.empty() && fpEntryHasNoEffect(entry);
    if (noEffectProgram)
        asm_.emitNop();
    if (asm_.sourceRefused()) {
        out.diagnostics.push_back(
            "nv40-general-fp: a source operand has a register type the "
            "encoder does not model; refusing");
        out.ok = false;
        return out;
    }
    if (asm_.empty()) {
        out.diagnostics.push_back("nv40-general-fp: no instructions emitted");
        return out;
    }
    // texCoords2D, derived once from the declared widths and the final
    // read mask - the same rule and the same reason as the fragment
    // default path:
    //
    //   bit n is CLEARED iff TEXCOORDn is READ and DECLARED wider than float2
    //
    attrs.texCoords2D = 0xFFFFu;
    for (const auto& kv : program.texcoordDeclaredWidth) {
        const int n = kv.first;
        if (n < 0 || n > 15) continue;
        if (!((attrs.texCoordsInputMask >> n) & 1u)) continue;
        if (kv.second > 2)
            attrs.texCoords2D &= static_cast<uint16_t>(~(uint16_t{1} << n));
    }

    // A file-scope uniform declared with an initialiser carries that value
    // as its COMPILED DEFAULT: write it into every const block the
    // parameter lists, which are exactly the blocks a runtime patch of that
    // name overwrites.  Done here, over the recorded offsets, for the same
    // reason the default path does it there - the value belongs to the
    // parameter, not to any one instruction that reads it.
    for (const auto& eu : attrs.embeddedUniforms) {
        const auto it = program.fpUniformDefaults.find(eu.entryParamIndex);
        if (it == program.fpUniformDefaults.end())
            continue;
        for (uint32_t off : eu.ucodeByteOffsets)
            asm_.setUniformConstBlock(off, it->second.first.data(),
                static_cast<unsigned>(it->second.first.size()));
    }

    asm_.markEnd();
    if (program.loweringFailed) {
        out.diagnostics.push_back(
            "nv40-general: refusing to emit - the program did not lower completely");
        out.ok = false;
        return out;
    }
    auto tempSlot = [](int raw, bool fp16) {
        return fp16 ? (raw >> 1) : raw;
    };
    int maxEncodedTemp = -1;
    int maxTempSlot = -1;
    std::set<int> distinctTempSlots;
    auto recordTemp = [&](int raw, bool fp16) {
        if (raw < 0)
            return;
        maxEncodedTemp = std::max(maxEncodedTemp, raw);
        const int slot = tempSlot(raw, fp16);
        maxTempSlot = std::max(maxTempSlot, slot);
        distinctTempSlots.insert(slot);
    };
    for (const VInstr& vi : program.instrs) {
        if (!vi.dst.none && !vi.dst.output)
            recordTemp(vi.dst.phys, vi.dst.fp16);
        for (const VSrc& src : vi.srcs)
            if (src.kind == VSrcKind::Temp)
                recordTemp(src.phys, src.fp16);
    }
    // The container's registerCount names R slots, but fp16 H registers
    // still encode their raw H index in the six-bit temp field.  H64 and
    // above can therefore sit under the 48-slot R budget while still
    // producing a malformed program; test_79 and test_85 were measured
    // this way after the allocator sparsity fix.
    //
    // The bound is 48, not 64: the pixel judge of 2026-10-02 isolated two
    // candidate programs with their highest H index at H56 and H54
    // (libretro ddt-crosshd, ddt-cxscale; registerCount 30, so in range by
    // aliasing) - each painted nothing alone and poisoned the RSX, while
    // the established compiler-compiled programs of the same sources were clean, and
    // the established compiler never encoded above H42 across that whole set.
    // H48..H53 are unmeasured; refusing them too keeps the encoded index
    // under the same 48 the R-slot budget below uses.
    static constexpr int kFpEncodedTempRegisterLimit = 48;
    if (maxEncodedTemp >= kFpEncodedTempRegisterLimit) {
        out.diagnostics.push_back(
            "nv40-general-fp: program encodes temp register index " +
            std::to_string(maxEncodedTemp) +
            ", past the usable FP temp index limit of " +
            std::to_string(kFpEncodedTempRegisterLimit - 1) +
            "; declared R slots would be " +
            std::to_string(std::max(2, maxTempSlot + 1)) +
            ", distinct R slots " +
            std::to_string(distinctTempSlots.size()) +
            " - such a program paints nothing and poisons the RSX for every "
            "later draw; refusing");
        out.ok = false;
        return out;
    }
    // FRAGMENT TEMP-REGISTER BUDGET.  The encoded-temp guard above catches
    // malformed raw register numbers such as H64.  This second guard is the
    // R-slot budget: a program that allocates past the usable fragment
    // register file does not merely render wrong.  On RPCS3 it paints
    // nothing AND poisons the RSX state, so every later draw in the run
    // paints nothing either (fragment-output-liveness; the rig's poison canary was built
    // to catch it).  Refusing is the only safe answer while the allocator
    // can produce such a program.
    //
    // 48 is not proven and the comment should not pretend otherwise.  The
    // instruction ENCODING is not the bound - NV40_FP_OP_OUT_REG_MASK is
    // (63 << 1), six bits, so R0..R63 all encode.  48 is RPCS3's annotation
    // threshold plus an empty band in our corpus.  A synthetic family that
    // keeps N R slots live for N = 40..60 would turn this citation into a
    // measurement; until then it is a citation.
    static constexpr int kFpTempRegisterBudget = 48;
    // Every program the established compiler emits declares at least two R slots,
    // except the no-effect NOP program, which declares one.
    const int tempRegs = noEffectProgram ? 1 : std::max(2, asm_.numTempRegs());
    if (tempRegs >= kFpTempRegisterBudget) {
        out.diagnostics.push_back(
            "nv40-general-fp: program needs " + std::to_string(tempRegs) +
            " declared temp registers (distinct R slots " +
            std::to_string(distinctTempSlots.size()) +
            "), at or past the usable fragment budget of " +
            std::to_string(kFpTempRegisterBudget) +
            " - such a program paints nothing and poisons the RSX for every "
            "later draw; refusing (fragment-output-liveness)");
        out.ok = false;
        return out;
    }

    out.words = asm_.words();
    out.ok = true;
    attrs.registerCount = static_cast<uint8_t>(tempRegs);
    attrs.instructionCount = static_cast<uint32_t>(asm_.instructionCount());
    if (attrsOut)
        *attrsOut = attrs;
    return out;
}

static UcodeOutput emitVertexVirtual(VirtualProgram& program,
                                     VpAttributes* attrsOut)
{
    UcodeOutput out;
    // TEX9 is logical output 16 until encoding, when it uses register 6.
    // PSIZE and CLP3..5 already use that register. Do not silently combine
    // independently computed outputs in the same hardware lanes.
    bool tex9 = false, pointOrClip = false;
    for (const VInstr& vi : program.instrs) {
        if (!vi.dst.output) continue;
        tex9 |= vi.dst.index == NV40_VP_INST_DEST_TC(9);
        pointOrClip |= vi.dst.index == NV40_VP_INST_DEST_PSZ;
    }
    if (tex9 && pointOrClip) {
        out.diagnostics.push_back(
            "nv40-general-vp: TEXCOORD9 shares result register 6 with "
            "PSIZE/CLP3..5; simultaneous outputs are unsupported (vp-output-alias)");
        return out;
    }
    VpAssembler asm_;
    VpAttributes attrs;
    attrs.uniformStructLayouts = program.uniformStructLayouts;
    int nextLiteralReg = program.nextVpLiteralConst;
    VpLiteralAlloc literalAlloc;
    for (VInstr& vi : program.instrs) {
        for (VSrc& src : vi.srcs) {
            if (src.kind == VSrcKind::Literal)
                src = assignVpLiteralSource(src, attrs, nextLiteralReg,
                                            literalAlloc);
        }
    }
    // The pool grows DOWN from the last free uniform register and the
    // matrices grow UP from 256, so running past that watermark would
    // hand a literal a register a matrix row already owns - a silent
    // wrong value, not a compile error.  Nothing checked it while every
    // literal was a single packed lane; vector literals take a register
    // each, so it is now reachable and refused (vp-literal-vector-pool).
    // nextLiteralReg is the NEXT register to hand out, so the LOWEST one
    // actually allocated is nextLiteralReg + 1 - and the floor register
    // itself is legal.  Comparing the next pointer instead refused a
    // shader that exactly filled the last legal register (review
    // of the first version).
    const int lowestLiteralReg = nextLiteralReg + 1;
    if (lowestLiteralReg < program.vpConstFloor) {
        out.diagnostics.push_back(
            "nv40-vp: the literal pool reached c[" +
            std::to_string(lowestLiteralReg) + "], below c[" +
            std::to_string(program.vpConstFloor) +
            "] where the matrix uniforms start; refusing rather than "
            "emitting a literal that reads a matrix row (vp-literal-vector-pool)");
        return out;
    }

    auto makeInsn = [](const VInstr& vi) {
        const struct nvfx_reg dst = vi.dst.none
            ? nvfx_reg(NVFXSR_NONE, 0)
            : vi.dst.address
            ? nvfx_reg(NVFXSR_ADDRESS, vi.dst.index)
            : vi.dst.output
            ? nvfx_reg(NVFXSR_OUTPUT, vi.dst.index)
            : nvfx_reg(NVFXSR_TEMP, vi.dst.phys);
        const int dstMask = vpMaskFromComponentMask(vi.dst.writemask);
        std::array<VSrc, 3> srcs = vi.srcs;
        if (vi.op == VOp::Add)
            std::swap(srcs[1], srcs[2]);
        // A vertex fetch carries its texture unit; VpAssembler::emit places
        // it in the TXL word.  Nothing else reads the field.
        struct nvfx_insn insn = nvfx_insn(
            vi.sat, 0, vi.op == VOp::Txl ? vi.texUnit : 0, 0,
            const_cast<struct nvfx_reg&>(dst),
            dstMask,
            nvfxSource(srcs[0]),
            nvfxSource(srcs[1]),
            nvfxSource(srcs[2]));
        if (vi.ccUpdate)
            insn.cc_update = 1;
        if (vi.predicate) {
            insn.cc_test = 1;
            insn.cc_cond = vi.predicate;
            for (int lane = 0; lane < 4; ++lane)
                insn.cc_swz[lane] = vi.predicateSwizzle[lane];
        }
        return insn;
    };

    // VP-CF S3: a loop region becomes branches.  LoopBegin is the head
    // label; Brk writes the exit test into CC0.x (the fused comparison, or
    // a MOV of the guard) and branches to the exit where the loop condition
    // fails - the compare sits immediately before its BRA, so no other CC
    // write can reach the branch (VP2); LoopEnd branches back to the head and
    // the exit is the next instruction.  Targets are final instruction
    // indices: this runs after scheduling and allocation, and a marker is
    // never paired (VP5).
    struct LoopFrame { size_t head; std::vector<size_t> exits; };
    std::vector<LoopFrame> loops;
    std::vector<size_t> exitTargets;

    for (size_t i = 0; i < program.instrs.size(); ++i) {
        const VInstr& vi = program.instrs[i];
        std::string why;
        if (hasUnsupportedSource(vi, why)) {
            out.diagnostics.push_back("nv40-general-vp: " + why);
            return out;
        }
        if (vi.op == VOp::LoopBegin) {
            if (!loops.empty()) {
                out.diagnostics.push_back("nv40-general-vp: a nested loop is not lowered; refusing");
                return out;
            }
            loops.push_back({asm_.instructionCount(), {}});
            continue;
        }
        if (vi.op == VOp::Brk) {
            uint8_t testOpcode = 0;
            if (loops.empty() || !tryVpOpcode(vi.killFused, testOpcode)) {
                out.diagnostics.push_back("nv40-general-vp: a loop exit test outside a loop or with an unencodable compare; refusing");
                return out;
            }
            VInstr test;
            test.op = vi.killFused;
            test.dst.none = true;
            test.dst.writemask = 1;
            test.ccUpdate = true;
            test.srcs = vi.srcs;
            asm_.emit(makeInsn(test), testOpcode);
            loops.back().exits.push_back(
                asm_.emitBranch(vi.killTestEq ? NVFX_COND_EQ : NVFX_COND_NE, 0, 0));
            continue;
        }
        if (vi.op == VOp::LoopEnd) {
            if (loops.empty()) {
                out.diagnostics.push_back("nv40-general-vp: a loop end without a loop; refusing");
                return out;
            }
            const size_t back = asm_.emitBranch(NVFX_COND_TR, 0, 0);
            const size_t exit = asm_.instructionCount();
            bool ok = asm_.setBranchTarget(back, static_cast<uint32_t>(loops.back().head));
            for (size_t e : loops.back().exits)
                ok = ok && asm_.setBranchTarget(e, static_cast<uint32_t>(exit));
            if (!ok) {
                out.diagnostics.push_back("nv40-general-vp: a loop branch target does not fit the 9-bit field; refusing");
                return out;
            }
            exitTargets.push_back(exit);
            loops.pop_back();
            continue;
        }
        if (vi.op == VOp::SelPred) {
            // Keep the three writes atomic until after scheduling/allocation.
            // The allocator already reserves condition/true-arm sources until
            // after the default write, as for the fragment SelPred pseudo-op.
            // Output registers have their own namespace and no allocated
            // temporary index. Output assignment may fold a masked select
            // directly into an output, just as it folds an ordinary MOV.
            // A VECTOR condition (`genMode == float4(1,1,1,1) ? x : y`,
            // PSGL's fixed pipeline) selects per lane: measured on the
            // established compiler, SEQC writes all four CC lanes and the true arm is
            // written under (NE0) with an identity condition swizzle.
            if (vi.dst.none || vi.dst.address ||
                (!vi.dst.output && vi.dst.phys < 0)) {
                out.diagnostics.push_back("nv40-general-vp: invalid SelPred destination; refusing");
                return out;
            }
            for (int s = 0; s < 2; ++s) {
                const auto& src = vi.srcs[s];
                if (src.kind == VSrcKind::Temp &&
                    (src.phys < 0 || (!vi.dst.output && src.phys == vi.dst.phys))) {
                    out.diagnostics.push_back("nv40-general-vp: SelPred aliases an early-read source; refusing");
                    return out;
                }
            }
            VInstr mov;
            mov.op = VOp::Mov;
            mov.dst = vi.dst;
            mov.srcs[0] = vi.srcs[2];
            asm_.emit(makeInsn(mov), VP_OP(MOV));
            VInstr cc;
            cc.op = VOp::Mov;
            cc.dst.none = true;
            cc.dst.writemask = vi.selPerLane ? vi.dst.writemask : 1;
            cc.ccUpdate = true;
            cc.srcs[0] = vi.srcs[0];
            asm_.emit(makeInsn(cc), VP_OP(MOV));
            mov.srcs[0] = vi.srcs[1];
            mov.predicate = NVFX_COND_NE;
            if (vi.selPerLane)
                mov.predicateSwizzle = {0, 1, 2, 3};
            else
                mov.predicateSwizzle = {0, 0, 0, 0};
            asm_.emit(makeInsn(mov), VP_OP(MOV));
            continue;
        }
        if (vi.op == VOp::Tex || vi.op == VOp::Txp || vi.op == VOp::TexBias ||
            vi.op == VOp::TexLod || vi.op == VOp::TexGrad) {
            out.diagnostics.push_back("nv40-general-vp: texture fetch unsupported in VP");
            return out;
        }
        uint8_t opcode = 0;
        if (!tryVpOpcode(vi.op, opcode)) {
            out.diagnostics.push_back(
                std::string("nv40-general-vp: unsupported VP VOp ") +
                vOpName(vi.op));
            return out;
        }
        if (i + 1 < program.instrs.size()) {
            const VInstr& next = program.instrs[i + 1];
            uint8_t nextOpcode = 0;
            if (tryVpOpcode(next.op, nextOpcode) && canCoissueVp(vi, next)) {
                asm_.emitCoIssued(makeInsn(next), nextOpcode,
                                  makeInsn(vi), opcode);
                ++i;
                continue;
            }
        }
        asm_.emit(makeInsn(vi), opcode);
    }
    if (asm_.empty()) {
        out.diagnostics.push_back("nv40-general-vp: no instructions emitted");
        return out;
    }
    if (!loops.empty()) {
        out.diagnostics.push_back("nv40-general-vp: a loop without its end; refusing");
        return out;
    }
    // A loop exit must land on an instruction: the LAST bit may not sit on a
    // branch, and a target past the program is undefined.
    for (size_t exit : exitTargets)
        if (exit >= asm_.instructionCount()) {
            out.diagnostics.push_back("nv40-general-vp: a loop ends the program, leaving its exit no instruction; refusing");
            return out;
        }
    asm_.markLast();
    if (asm_.sourceRefused()) {
        out.diagnostics.push_back(
            "nv40-general-vp: a source operand has a register type the "
            "encoder does not model; refusing");
        out.ok = false;
        return out;
    }
    if (asm_.inputConflict()) {
        out.diagnostics.push_back(
            "nv40-general: a vertex instruction addresses two distinct "
            "input registers, which the hardware cannot encode; refusing "
            "(materialising one input into a temp is the fix, filed)");
        out.ok = false;
        return out;
    }
    if (program.loweringFailed) {
        out.diagnostics.push_back(
            "nv40-general: refusing to emit - the program did not lower completely");
        out.ok = false;
        return out;
    }
    // The vertex engine has 32 temporaries (R0-R31).  The temp field is 6
    // bits, so an allocation past R31 used to
    // encode silently - an invalid program, compiled "successfully" (found
    // compiling PSGL's fixed pipeline: R61).  Refuse instead, by resource.
    if (asm_.maxTempIndex() > 31) {
        out.diagnostics.push_back(
            "nv40-general-vp: the program needs " + std::to_string(asm_.maxTempIndex() + 1) +
            " temporary registers; the vertex engine has 32 (vp-register-budget); refusing");
        out.ok = false;
        return out;
    }
    // The vertex engine holds 544 instructions: measured, the established compiler
    // compiles 544 and refuses 545 ("C9999: too many instruction words
    // generated").  Nothing checked it - ours emitted a 1091-instruction
    // program with a success exit.  Refused by resource.
    if (asm_.instructionCount() > 544) {
        out.diagnostics.push_back(
            "nv40-general-vp: the program is " + std::to_string(asm_.instructionCount()) +
            " instructions; the vertex engine holds 544 (vp-instruction-budget); refusing");
        out.ok = false;
        return out;
    }
    out.words = asm_.words();
    out.ok = true;
    attrs.registerCount = static_cast<uint32_t>(std::max(1, asm_.numTempRegs()));
    attrs.attributeInputMask = asm_.inputMask();
    attrs.attributeOutputMask = asm_.outputMask();
    bool hasFogOutput = false;
    bool hasPointSizeOutput = false;
    bool hasClipFogSlot = false;
    bool hasClipPointSlot = false;
    for (const VInstr& vi : program.instrs) {
        if (!vi.dst.output)
            continue;
        if (vi.dst.userClipOutput) {
            const unsigned index = static_cast<unsigned>(vi.dst.userClipIndex);
            hasClipFogSlot |= index < 3;
            hasClipPointSlot |= index >= 3;
            attrs.attributeOutputMask |= (1u << (6 + index));
            attrs.userClipMask |= (2u << (4 * index));
        } else if (vi.dst.index == NV40_VP_INST_DEST_FOGC) {
            hasFogOutput = true;
        } else if (vi.dst.index == NV40_VP_INST_DEST_PSZ) {
            hasPointSizeOutput = true;
        }
    }
    if (hasClipFogSlot && !hasFogOutput)
        attrs.attributeOutputMask &= ~(1u << 4);
    if (hasClipPointSlot && !hasPointSizeOutput)
        attrs.attributeOutputMask &= ~(1u << 5);
    if (attrsOut)
        *attrsOut = attrs;
    return out;
}

static void appendBuilderDiagnostics(const VirtualProgram& program, UcodeOutput& out)
{
    // The builder knows the failed construct. Put that reason before the
    // emitter's generic refusal so one-line clients do not lose the cause.
    out.diagnostics.insert(out.diagnostics.begin(),
                           program.diagnostics.begin(),
                           program.diagnostics.end());
    if (!out.ok && out.diagnostics.empty())
        out.diagnostics.push_back("nv40-general: unsupported shader shape");
}

}  // namespace

UcodeOutput lowerFragmentProgramWithBlocks(const IRModule& module, const IRFunction& entry,
                                           const rsx_cg::CompileOptions& opts, FpAttributes* attrsOut, int* formed)
{
    // The orders of the program without blocks; the shortest estimated time is
    // kept, then the fewest registers.  New registers for the finished program
    // are taken by the rule of lowerFragmentProgramGeneral; the steps that take
    // instructions out of it do not know an IF yet.
    const char* setting = std::getenv("RSX_FP_REASSIGN");
    const bool reassign = opts.opt != rsx_cg::OptLevel::O0 && !(setting && setting[0] == '0');
    UcodeOutput best;
    const auto time = [](const FpAttributes& a) {
        return static_cast<uint64_t>(a.instructionCount) * fpRegisterTime(a.registerCount);
    };
    const auto attempt = [&](bool pack, bool keepLowered, bool fewLive, bool keepReads) {
        GeneralBuilder builder(GeneralProfile::Fragment, entry, module);
        builder.setPackScalarsAlways(pack);
        builder.setKeepLoweredOrder(keepLowered);
        builder.setOrderForFewLive(fewLive, keepReads);
        builder.setIfBlocks(opts.ifBlocks, opts.keepUnreadFetches);
        VirtualProgram program = builder.run();
        if (builder.ifBlocksFormed() == 0) return false;
        FpAttributes attrs;
        UcodeOutput out = emitFragmentVirtual(program, entry, &attrs);
        appendBuilderDiagnostics(program, out);
        if (out.ok && reassign)
            if (auto r = reassignFragmentRegisters(out.words, attrs);
                r && (setting || fpRegisterTime(attrs.registerCount) * 100 >= fpRegisterTime(r->registerCount) * 115)) {
                out.words = std::move(r->words);
                attrs.registerCount = static_cast<uint8_t>(r->registerCount);
            }
        const bool better = !out.ok ? !best.ok
                                    : !best.ok || time(attrs) < time(*attrsOut) ||
                                          (time(attrs) == time(*attrsOut) &&
                                           attrs.registerCount < attrsOut->registerCount);
        if (better) {
            best = std::move(out);
            *attrsOut = attrs;
            *formed = builder.ifBlocksFormed();
        }
        return true;
    };
    for (const bool keepLowered : {false, true})
        for (const bool pack : {false, true})
            if (!attempt(pack, keepLowered, false, false)) return UcodeOutput{};
    if (best.ok && fpRegisterTime(attrsOut->registerCount) > 1000)
        for (const bool pack : {true, false})
            attempt(pack, false, true, true);
    return best;
}

}  // namespace nv40::detail

namespace nv40
{

// The rule, and what was measured for it, is told in lowerFragmentProgramGeneral
// where copies are taken out.
bool fragmentWorthIt(const UcodeOutput& before, const FpAttributes& beforeAttrs,
                     const UcodeOutput& after, const FpAttributes& afterAttrs)
{
    constexpr uint64_t kCyclesPerRead = 8, kLeastGain = 4, kWiderGain = 10;
    const auto time = [](const FpAttributes& a) {
        return static_cast<uint64_t>(a.instructionCount) * static_cast<uint64_t>(fpRegisterTime(a.registerCount));
    };
    const uint64_t was = time(beforeAttrs), is = time(afterAttrs);
    const uint64_t reads = static_cast<uint64_t>(detail::fragmentTextureReads(after.words));
    const bool wider = detail::fragmentReadsOfSeveralRegisters(after.words) > detail::fragmentReadsOfSeveralRegisters(before.words);
    return is > reads * kCyclesPerRead * 1000 && is * 100 <= was * (100 - (wider ? kWiderGain : kLeastGain));
}

}  // namespace nv40

namespace nv40::detail
{

// splitProducts: v * c that only adds read becomes part of each of them; split
// tells whether there was one.
// What lowerFragmentProgramGeneral asks of joinFragmentLaneOperations in the
// builds below it, and whether any build found a pair to join.
struct JoinLanesRequest
{
    bool apply = false;
    size_t distance = 48;
    int found = 0;
    // The report (RSX_FP_JOIN_LANES=2): the first build that joins says why
    // the other single-lane instructions stayed alone.
    std::map<std::string, int>* reasons = nullptr;
    // The packing and order the program without joins was taken from (bit 0
    // packed, bit 1 lowered order), noted by every build; `only` asks for a
    // build of that one alone, -1 for all of them.
    int chosen = 0;
    int only = -1;
};
static thread_local JoinLanesRequest joinLanesRequest;

static UcodeOutput buildFragmentProgram(const IRModule& module,
                                        const IRFunction& entry,
                                        const rsx_cg::CompileOptions& opts,
                                        FpAttributes* attrsOut, bool splitProducts, bool shareInputs, bool& split)
{
    const auto buildOrder = [&](bool packAlways, bool keepLowered, FpAttributes* attrs,
                                bool* loweredFewerLive, bool fewLive = false, bool keepReads = false) {
        GeneralBuilder builder(GeneralProfile::Fragment, entry, module);
        builder.setPackScalarsAlways(packAlways);
        builder.setKeepLoweredOrder(keepLowered);
        builder.setOrderForFewLive(fewLive, keepReads);
        builder.setSplitProducts(splitProducts, shareInputs);
        builder.setJoinLanes(joinLanesRequest.apply, joinLanesRequest.distance);
        if (joinLanesRequest.apply) builder.setJoinLaneReasons(joinLanesRequest.reasons);
        VirtualProgram program = builder.run();
        if (joinLanesRequest.apply) joinLanesRequest.reasons = nullptr;
        joinLanesRequest.found = std::max(joinLanesRequest.found, builder.joinedLanePairs());
        split = split || builder.productSplit();
        if (loweredFewerLive)
            *loweredFewerLive = builder.loweredOrderFewerLive();
        UcodeOutput out = emitFragmentVirtual(program, entry, attrs);
        appendBuilderDiagnostics(program, out);
        return out;
    };
    struct Candidate {
        UcodeOutput out;
        FpAttributes attrs;
    };
    const auto make = [&](bool packAlways, bool keepLowered, bool* loweredFewerLive) {
        Candidate c;
        c.out = buildOrder(packAlways, keepLowered, &c.attrs, loweredFewerLive);
        return c;
    };
    // Fewer registers, then fewer instructions.
    const auto betterRank = [](const Candidate& b, const Candidate& a) {
        return b.attrs.registerCount < a.attrs.registerCount ||
               (b.attrs.registerCount == a.attrs.registerCount &&
                b.attrs.instructionCount < a.attrs.instructionCount);
    };
    // The last step: new registers for the values of the finished program.
    // It is also tried on the candidates that lost: one of them may come out
    // faster by the estimate below, even with a few more instructions.  Its
    // result is taken only by the rule below (savesTime); otherwise the chosen
    // program stays as it is.  Fewer registers alone are no reason: which
    // register a value lies in decides which instructions share a cycle, and
    // the same instructions in new registers took up to 11.4 percent longer on
    // the PS3.
    // For the tests: RSX_FP_REASSIGN=0 leaves the step out, 1 takes its result
    // for any lower count, from gives the program that result started from.
    //
    // The time of a program against its declared registers, measured on the
    // PS3 for 2 to 48 of them: 384 registers hold floor(384 / count) groups
    // of pixels, and the program takes its own cycles or 21.64 times those
    // divided by the groups, whichever is more.  So this formula only
    // counts registers above 17; what fewer of them cost in small programs is
    // not settled.  A result is taken when the program before it takes at least
    // 15 percent longer by this formula alone.  In thousandths:
    const auto registerTime = [](int registers) {
        return std::max(1000, 21640 / (384 / std::max(registers, 2)));
    };
    // A result may come from a candidate with more instructions than the chosen
    // one: then the instructions count too.
    const auto programTime = [registerTime](uint32_t instructions, int registers) {
        return static_cast<uint64_t>(instructions) * static_cast<uint64_t>(registerTime(registers));
    };
    const auto savesTime = [](uint64_t before, uint64_t after) {
        return before * 100 >= after * 115;
    };
    // The lambdas that the end of a build uses hold what they need by value:
    // the end with the moves runs later, for the build that won
    // (FpMovePending), when this function has returned.
    // `moveMade`: with `move`, a write moved; without it and with `ask`, one
    // would move (asked until the first).
    const auto dropCopies = [keep = opts.keepUnreadFetches](Candidate& c, int steps, bool move, bool ask, bool& moveMade) {
        bool made = false, would = false;
        const auto r = removeFragmentCopies(c.out.words, c.attrs, keep, steps, move, &made,
                                            ask && !move && !moveMade ? &would : nullptr);
        moveMade = moveMade || made || would;
        if (!r) return;
        for (FpEmbeddedUniform& u : c.attrs.embeddedUniforms) {
            std::vector<uint32_t> offsets;
            for (uint32_t at : u.ucodeByteOffsets)
                for (const auto& [was, now] : r->constantAt)
                    if (was == at) offsets.push_back(now);
            u.ucodeByteOffsets = std::move(offsets);
        }
        c.out.words = r->words;
        c.attrs.registerCount = static_cast<uint8_t>(r->registerCount);
        c.attrs.instructionCount -= static_cast<uint32_t>(r->removed);
    };
    Candidate fewLive;
    // The time after the register step, had it left the small whole numbers in
    // full registers.
    uint64_t timeInFull = 0;
    const char* setting = std::getenv("RSX_FP_REASSIGN");
    // byTime: candidates without copies differ in length, so the instructions
    // count too.  Otherwise the registers alone decide, and no candidate that is
    // longer than the chosen one is looked at.
    const auto registerStep = [level = opts.opt, setting, programTime, savesTime](
                                  Candidate& chosen, const std::vector<Candidate*>& others, bool byTime,
                                  uint64_t* inFullOut) {
        Candidate* c = &chosen;
        if (chosen.out.ok && level != rsx_cg::OptLevel::O0 && !(setting && setting[0] == '0')) {
            std::optional<FpReassigned> best;
            uint32_t length = chosen.attrs.instructionCount;
            const auto attempt = [&](Candidate* from) {
                if (!from->out.ok || (!byTime && from->attrs.instructionCount > chosen.attrs.instructionCount))
                    return;
                FpAttributes limit = from->attrs;
                limit.registerCount = chosen.attrs.registerCount;
                auto r = reassignFragmentRegisters(from->out.words, limit);
                if (!r) return;
                if (best) {
                    const uint64_t now = byTime ? programTime(length, best->registerCount) : 0;
                    const uint64_t other = byTime ? programTime(from->attrs.instructionCount, r->registerCount) : 0;
                    if (other > now || (other == now && (r->registerCount > best->registerCount ||
                                                         (r->registerCount == best->registerCount &&
                                                          from->attrs.instructionCount >= length))))
                        return;
                }
                best = std::move(r);
                length = from->attrs.instructionCount;
                c = from;
            };
            attempt(&chosen);
            for (Candidate* other : others)
                if (other != &chosen) attempt(other);
            if (best && !setting &&
                !savesTime(programTime(byTime ? chosen.attrs.instructionCount : 1, chosen.attrs.registerCount),
                           programTime(byTime ? length : 1, best->registerCount))) {
                best.reset();
                c = &chosen;
            }
            if (best && !byTime && inFullOut) {
                const uint64_t was = programTime(chosen.attrs.instructionCount, chosen.attrs.registerCount);
                const uint64_t inFull = programTime(length, best->countInFull);
                *inFullOut = savesTime(was, inFull) ? inFull : was;
            }
            if (best && !(setting && setting[0] == 'f')) {
                c->out.words = std::move(best->words);
                c->attrs.registerCount = static_cast<uint8_t>(best->registerCount);
            }
        }
        return c;
    };
    // Copies between registers are taken out as well: the program gets shorter
    // and needs no further register.  Above 17 registers it can matter which
    // comes first: a value that took over the register of its copy has less
    // choice in the register step.  There both are built and the one with the
    // shorter estimated time is kept.
    //
    // A shorter program is not always a faster one.  On the PS3 programs with
    // many texture reads for little work took up to 10.4 percent longer with
    // a large texture when a copy was gone, with the reads at the same
    // distances as before; the cause is not known.  All of them had at most 7
    // cycles for each read.  Others were up to 1.3 percent slower after a gain
    // of less than 4 percent.  So the program stays as it was unless the
    // new one has more than kCyclesPerRead for each read and is shorter by at
    // least kLeastGain percent.  It needs kWiderGain percent when more of its
    // instructions read several registers: five test programs are like that,
    // four were 9 to 18 percent faster and one, with a gain of 9 percent on
    // paper, was 1.6 percent slower.  Why is not known either.
    // For the tests: RSX_FP_COPIES=0 keeps the copies, any other value leaves
    // out this last rule.
    const auto worthIt = [](const Candidate& before, const Candidate& after) {
        return nv40::fragmentWorthIt(before.out, before.attrs, after.out, after.attrs);
    };
    const auto orderStep = [&](Candidate* c) -> Candidate* {
        // A program that still has more than 17 registers is also built in an
        // order that keeps few values live (orderForFewLive).  It may be longer:
        // taken is what the registers save against what the instructions add,
        // both by the formula above, when the program before takes at least
        // `limit` percent longer.  First with the reads of one texture in their
        // order: a filter reads neighbouring points one after the other, and with
        // those mixed up three of 105 programs took 5 to 7 percent longer on the
        // PS3 with a large uncompressed texture without mipmaps, although they had
        // fewer registers.  Any order of the reads is taken only when it is at
        // least 15 percent better than that; none of the three was.  With these
        // two rules no program of 106 was slower.
        // For the tests: RSX_FP_FEW_LIVE=0 leaves this out, another number is
        // the limit; any RSX_FP_REASSIGN leaves it out too, since that looks at
        // the register step alone.
        const char* few = std::getenv("RSX_FP_FEW_LIVE");
        if (c->out.ok && opts.opt != rsx_cg::OptLevel::O0 && registerTime(c->attrs.registerCount) > 1000 &&
            !setting && !(few && few[0] == '0')) {
            const int limit = few ? std::atoi(few) : 5;
            const auto time = [&](const Candidate& k) {
                return static_cast<uint64_t>(k.attrs.instructionCount) *
                       static_cast<uint64_t>(registerTime(k.attrs.registerCount));
            };
            // The register step can have done part of this already by moving
            // small whole numbers to half registers.  The limit counts from the
            // program without that, so that the better of the two is not
            // refused for the little that is left.
            const uint64_t timeNow = time(*c), timeBefore = std::max(timeNow, timeInFull);
            uint64_t timeKept = timeNow;      // another order of the reads has to beat this by far
            for (const int variant : {0, 1, 2, 3}) {
                const bool pack = (variant & 1) == 0, keepReads = variant < 2;
                Candidate other;
                other.out = buildOrder(pack, false, &other.attrs, nullptr, true, keepReads);
                if (!other.out.ok) continue;
                if (auto moved = reassignFragmentRegisters(other.out.words, other.attrs)) {
                    other.out.words = std::move(moved->words);
                    other.attrs.registerCount = static_cast<uint8_t>(moved->registerCount);
                }
                if (std::getenv("RSX_DUMP_ORDER") != nullptr)
                    std::fprintf(stderr, "candidate few-live %s%s: registers=%d instructions=%d against %d, %d\n",
                                 pack ? "packed" : "plain", keepReads ? "" : ", any order of reads",
                                 static_cast<int>(other.attrs.registerCount),
                                 static_cast<int>(other.attrs.instructionCount),
                                 static_cast<int>(c->attrs.registerCount),
                                 static_cast<int>(c->attrs.instructionCount));
                const uint64_t after = time(other);
                if (after * static_cast<uint64_t>(100 + limit) <= timeBefore * 100 && after <= timeNow &&
                    (keepReads || after * 115 <= timeKept * 100) &&
                    (c != &fewLive || after < time(*c) ||
                     (after == time(*c) && betterRank(other, *c)))) {
                    fewLive = std::move(other);
                    c = &fewLive;
                    if (keepReads) timeKept = after;
                }
            }
        }
        return c;
    };
    const auto finish = [&](Candidate& chosen, std::initializer_list<Candidate*> others) {
        const char* copies = std::getenv("RSX_FP_COPIES");
        std::vector<Candidate> second;       // the same programs, to be built without copies
        if (chosen.out.ok && opts.opt != rsx_cg::OptLevel::O0 && !setting && !(copies && copies[0] == '0')) {
            second.push_back(chosen);
            for (Candidate* other : others)
                if (other != &chosen && other->out.ok) second.push_back(*other);
        }
        Candidate* c = orderStep(registerStep(chosen, std::vector<Candidate*>(others), false, &timeInFull));
        // First with every step.  The shortest program can miss the rule above
        // when one with fewer steps meets it: 8 instructions with one read stay
        // as they were, 9 do not.  Then the one with fewer steps is taken, with
        // the copies alone as the last choice.
        // It reads no setting itself: the end with the moves runs after this
        // function has returned, with the settings this build read.
        constexpr int kZeroLoadRegisters = 12;      // see the loads of 0 below
        const char* zeros = std::getenv("RSX_FP_ZERO_LOADS");
        const auto ending = [registerStep, dropCopies, registerTime, programTime, worthIt, level = opts.opt,
                             anyCopies = copies != nullptr, zeroLoads = !setting,
                             zeroLimit = zeros ? std::atoi(zeros) : kZeroLoadRegisters](
                                const Candidate& start, const std::vector<Candidate>& second, bool move, bool ask,
                                bool& moveMade) {
        Candidate now = start;
        for (const int steps : {kFpAllSteps, kFpCopySteps, kFpPlainCopies}) {
            if (second.empty()) break;
            std::vector<Candidate> built = second;
            const bool many = registerTime(built.front().attrs.registerCount) > 1000;
            std::vector<Candidate*> rest;
            for (Candidate& k : built) {
                dropCopies(k, steps, move, ask, moveMade);
                if (&k != &built.front()) rest.push_back(&k);
            }
            Candidate* without = registerStep(built.front(), rest, true, nullptr);
            Candidate dropped;
            if (many) {
                dropped = now;
                dropCopies(dropped, steps, move, ask, moveMade);
                if (programTime(dropped.attrs.instructionCount, dropped.attrs.registerCount) <
                    programTime(without->attrs.instructionCount, without->attrs.registerCount))
                    without = &dropped;
            }
            if (anyCopies || worthIt(now, *without)) {
                Candidate taken = std::move(*without);
                now = std::move(taken);
                break;
            }
        }
        // Last: loads of 0 into parts that nothing wrote before.  Only in a
        // program with at most kZeroLoadRegisters registers: of 72 test programs
        // on the PS3, the 47 with up to 12 registers took 1.9 percent less time in
        // the mean, the 25 with more 0.3 percent, and 8 of those 25 were slower
        // with at least one kind of texture, by up to 1.3 percent.
        // For the tests: RSX_FP_ZERO_LOADS=0 keeps the loads, another number is
        // the limit; any RSX_FP_REASSIGN keeps them too, since that looks at the
        // register step alone.
        if (now.out.ok && level != rsx_cg::OptLevel::O0 && zeroLoads && now.attrs.registerCount <= zeroLimit) {
            if (const auto r = removeFragmentZeroLoads(now.out.words, now.attrs)) {
                for (FpEmbeddedUniform& u : now.attrs.embeddedUniforms) {
                    std::vector<uint32_t> offsets;
                    for (uint32_t at : u.ucodeByteOffsets)
                        for (const auto& [was, now] : r->constantAt)
                            if (was == at) offsets.push_back(now);
                    u.ucodeByteOffsets = std::move(offsets);
                }
                now.out.words = r->words;
                now.attrs.instructionCount -= static_cast<uint32_t>(r->removed);
            }
        }
        return now;
        };
        // The copy step may move a later write to a free lane so that two
        // copies join, and then the operations that read them.  The lane is
        // then missing for the joins of later rounds, and other counts can
        // turn a choice between whole builds: of two builds of one program
        // that were 891 and 849 instructions long without the moves and 877
        // and 830 with them, the rule for a program without copies
        // (fragmentWorthIt) took the second without the moves and the first
        // with them, since fewer instructions of the first read several
        // registers.  So the program is finished with the moves and, when one
        // was made, without them, and it goes back in the form without moves;
        // the moved form goes with it when it is shorter and needs no more
        // registers (UcodeOutput::moved).  Whoever chooses between whole
        // builds chooses by the forms without moves and takes the moved form
        // of the build that won.
        // Only that build is ever read in its moved form, and a program is
        // built several times.  So the end runs without the moves here and
        // asks whether a write would move.  If one would, the program carries
        // what the end started from (UcodeOutput::movePending), and the end
        // with the moves runs once, for the build that won
        // (moveFragmentProgramLanes).
        // For the tests: RSX_FP_JOIN_MOVE=0 leaves the moves out.
        const char* moveSetting = std::getenv("RSX_FP_JOIN_MOVE");
        bool wouldMove = false;
        Candidate last = ending(*c, second, false, !(moveSetting && moveSetting[0] == '0'), wouldMove);
        if (wouldMove) {
            const bool report = std::getenv("RSX_FP_JOIN_MOVE_REPORT") != nullptr;
            FpMovePending pending;
            pending.build = [ending, start = *c, second, report, plainOk = last.out.ok,
                             plainInstructions = last.attrs.instructionCount,
                             plainRegisters = last.attrs.registerCount]() -> std::shared_ptr<const FpMovedProgram> {
                bool moveMade = false;
                Candidate moved = ending(start, second, true, false, moveMade);
                const bool shorter = moveMade && moved.out.ok && plainOk && moved.attrs.instructionCount < plainInstructions &&
                                     moved.attrs.registerCount <= plainRegisters;
                if (report)
                    std::fprintf(stderr, "join-move: %s: %u instructions in %d registers with the moves, %u in %d without\n",
                                 !moveMade ? "asked for, and no write moved" : shorter ? "kept" : "dropped",
                                 moved.attrs.instructionCount, static_cast<int>(moved.attrs.registerCount),
                                 plainInstructions, static_cast<int>(plainRegisters));
                if (!shorter) return nullptr;
                return std::make_shared<FpMovedProgram>(FpMovedProgram{std::move(moved.out), std::move(moved.attrs)});
            };
            last.out.movePending = std::make_shared<FpMovePending>(std::move(pending));
        }
        if (attrsOut) *attrsOut = last.attrs;
        return std::move(last.out);
    };

    // `c` is no worse than `bound` on either count (an unemitted bound
    // admits any emitted candidate).
    const auto withinBound = [](const Candidate& c, const Candidate& bound) {
        return !bound.out.ok ||
               (c.attrs.registerCount <= bound.attrs.registerCount &&
                c.attrs.instructionCount <= bound.attrs.instructionCount);
    };
    // The emitted candidate with the fewest registers, then the fewest
    // instructions, among those within every bound; null when none is.
    const auto pick = [&](std::vector<Candidate*> pool,
                          std::initializer_list<const Candidate*> bounds) {
        Candidate* best = nullptr;
        for (Candidate* c : pool) {
            if (!c->out.ok)
                continue;
            bool ok = true;
            for (const Candidate* b : bounds)
                ok = ok && withinBound(*c, *b);
            if (ok && (!best || betterRank(*c, *best)))
                best = c;
        }
        return best;
    };

    // The latency schedule can keep more values live than the order the
    // program was lowered in (applyOrderingPass).  When the lowered order
    // keeps no more live, the program is also built in it, and the build
    // with fewer registers is kept (fewer instructions on a tie): a fragment
    // program's register count limits how many fragments the hardware keeps
    // in flight, so a register is worth more than the instruction or two the
    // schedule can save.
    if (joinLanesRequest.apply && joinLanesRequest.only >= 0 && opts.opt != rsx_cg::OptLevel::O0) {
        Candidate one = make((joinLanesRequest.only & 1) != 0, (joinLanesRequest.only & 2) != 0, nullptr);
        return finish(one, {});
    }
    bool plainLoweredFewer = false;
    Candidate plainSched = make(false, false, &plainLoweredFewer);
    Candidate plainLowered;
    if (plainLoweredFewer)
        plainLowered = make(false, true, nullptr);
    Candidate* plainBest = &plainSched;
    if (Candidate* c = pick({&plainLowered}, {});
        plainLoweredFewer && c && (!plainSched.out.ok || betterRank(*c, plainSched)))
        plainBest = c;
    // The program is also built with every scalar packed into lanes, in
    // either order.  Packing lowers the register count of most programs; a
    // copy that is dropped when two values share a register survives when
    // they sit in different lanes, so some packed programs are an
    // instruction or two longer.  Measured on the console (the same sources
    // built all four ways, GPU time for full-surface draws): the build with
    // fewer registers was the faster one in every such trade, e.g. 145
    // instructions in 18 registers ran 9% faster than 136 in 23, and 118
    // instructions took 58% of the time in 12 registers that they took in
    // 26.  So every level keeps the build with the fewest registers, then
    // the fewest instructions.  The count is of instructions, not ucode
    // words: a build with two more instructions and two fewer inline
    // constant blocks has the same number of words and is longer.
    // -O0 keeps the unpacked build: the way to turn the optional packing
    // off (a program over the register budget is packed at every level).
    if (opts.opt == rsx_cg::OptLevel::O0)
        return finish(*plainBest, {});
    bool packedLoweredFewer = false;
    Candidate packedSched = make(true, false, &packedLoweredFewer);
    Candidate packedLowered;
    if (packedLoweredFewer)
        packedLowered = make(true, true, nullptr);
    std::vector<Candidate*> all{plainBest, &packedSched};
    if (packedLoweredFewer)
        all.push_back(&packedLowered);
    if (std::getenv("RSX_DUMP_ORDER") != nullptr) {
        const auto show = [](const char* name, const Candidate& c) {
            std::fprintf(stderr, "candidate %s: ok=%d registers=%d instructions=%d\n", name,
                         c.out.ok ? 1 : 0, static_cast<int>(c.attrs.registerCount),
                         static_cast<int>(c.attrs.instructionCount));
            if (!c.out.ok && !c.out.diagnostics.empty())
                std::fprintf(stderr, "  %s\n", c.out.diagnostics.back().c_str());
        };
        show("plain-scheduled", plainSched);
        show("plain-lowered", plainLowered);
        show("packed-scheduled", packedSched);
        show("packed-lowered", packedLowered);
    }
    Candidate* best = pick(all, {});
    if (!best)
        best = plainBest;
    joinLanesRequest.chosen = (best == &packedSched || best == &packedLowered ? 1 : 0) |
                              (best == &plainLowered || best == &packedLowered ? 2 : 0);
    return finish(*best, {&plainSched, &plainLowered, &packedSched, &packedLowered});
}

// uv + d * k and uv - d * k kept d * k in a register from the first to the last
// of them.  Each can be one MAD instead, with nothing kept, but a MAD needs a
// copy of an input and has its own constant.  So the program is built both ways
// (the MADs with a copy each or with one for all) and the second is taken only
// when it needs no more instructions and registers, and fewer of one of them.
// With fewer registers alone it must not be larger either; with fewer
// instructions it may be, by the constants.
// For the tests: RSX_FP_SPLIT_PRODUCTS=0 leaves the trial out.
UcodeOutput lowerFragmentProgramGeneral(const IRModule& module,
                                        const IRFunction& entry,
                                        const rsx_cg::CompileOptions& opts,
                                        FpAttributes* attrsOut)
{
    FpAttributes attrs;
    bool split = false;
    bool splitChosen = false, shareChosen = false;
    joinLanesRequest = JoinLanesRequest{};
    const auto started = std::chrono::steady_clock::now();
    const auto seconds = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    };
    UcodeOutput out = buildFragmentProgram(module, entry, opts, &attrs, false, false, split);
    int orderChosen = joinLanesRequest.chosen;
    const char* setting = std::getenv("RSX_FP_SPLIT_PRODUCTS");
    if (split && out.ok && opts.opt != rsx_cg::OptLevel::O0 && !(setting && setting[0] == '0')) {
        const uint32_t instructions = attrs.instructionCount;
        const int registers = attrs.registerCount;
        const size_t words = out.words.size();
        for (const bool shareInputs : {false, true}) {
            FpAttributes other;
            UcodeOutput trial = buildFragmentProgram(module, entry, opts, &other, true, shareInputs, split);
            if (trial.ok && other.instructionCount <= instructions && other.registerCount <= registers &&
                (trial.words.size() <= words || other.instructionCount < instructions) &&
                (other.instructionCount < attrs.instructionCount ||
                 (other.instructionCount == attrs.instructionCount && other.registerCount < attrs.registerCount))) {
                out = std::move(trial);
                attrs = std::move(other);
                splitChosen = true;
                shareChosen = shareInputs;
                orderChosen = joinLanesRequest.chosen;
            }
        }
    }
    // Equal operations on single lanes joined into one instruction: not built
    // here.  A caller may build one source several times and keep one build,
    // chosen by the forms without joins, so the joined form is built for that
    // one alone (joinFragmentProgramLanes).  What its trial needs goes with
    // the program when a pair exists.
    const char* joinSetting = std::getenv("RSX_FP_JOIN_LANES");
    if (out.ok && opts.opt != rsx_cg::OptLevel::O0 && !(joinSetting && joinSetting[0] == '0') &&
        joinLanesRequest.found > 0) {
        FpJoinPending pending;
        pending.splitProducts = splitChosen;
        pending.shareInputs = shareChosen;
        pending.order = orderChosen;
        pending.seconds = seconds();
        out.joinPending = std::make_shared<FpJoinPending>(pending);
    }
    joinLanesRequest = JoinLanesRequest{};
    if (attrsOut) *attrsOut = std::move(attrs);
    return out;
}

// Equal operations on single lanes joined into one instruction: the program
// is built again with the pairs joined, and that form is kept only when it is
// shorter and needs no more registers.  Joining moves the second result up,
// which can cost a register; then pairs that lie close together are tried
// alone.  RSX_FP_JOIN_LANES=0 turns the step off, =2 reports.
// A trial, not decided: =3 reports and builds the joined program only in
// the packing and order the program without joins was taken from.
// For listings only: =4 reports and takes the joined program whatever its
// counts, so that one that is thrown away can be looked at.
void joinFragmentProgramLanes(const IRModule& module, const IRFunction& entry,
                              const rsx_cg::CompileOptions& opts, UcodeOutput& out,
                              const FpAttributes& attrs)
{
    const std::shared_ptr<const FpJoinPending> pending = std::move(out.joinPending);
    out.joinPending.reset();
    const char* joinSetting = std::getenv("RSX_FP_JOIN_LANES");
    if (!pending || out.joined || !out.ok || opts.opt == rsx_cg::OptLevel::O0 || (joinSetting && joinSetting[0] == '0'))
        return;
    const bool force = joinSetting && joinSetting[0] == '4';
    const bool report = joinSetting && (joinSetting[0] == '2' || joinSetting[0] == '3' || force);
    const int only = joinSetting && joinSetting[0] == '3' ? pending->order : -1;
    std::map<std::string, int> reasons;
    for (const size_t distance : {size_t{48}, size_t{8}}) {
        joinLanesRequest = JoinLanesRequest{};
        joinLanesRequest.apply = true;
        joinLanesRequest.distance = distance;
        joinLanesRequest.only = only;
        joinLanesRequest.reasons = report && distance == 48 ? &reasons : nullptr;
        FpAttributes other;
        bool ignored = false;
        const auto started = std::chrono::steady_clock::now();
        UcodeOutput trial = buildFragmentProgram(module, entry, opts, &other, pending->splitProducts,
                                                 pending->shareInputs, ignored);
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        const bool better = trial.ok && other.registerCount <= attrs.registerCount &&
                            other.instructionCount < attrs.instructionCount;
        const bool taken = better || (force && trial.ok);
        if (report) {
            std::fprintf(stderr, "join-lanes: distance %zu, %s: %u instructions in %d registers, without %u in %d\n",
                         distance, !trial.ok ? "failed" : better ? "taken" : taken ? "taken for the listing" : "thrown away",
                         other.instructionCount, other.registerCount, attrs.instructionCount,
                         attrs.registerCount);
            // Every trial is one whole build of the program; the lowering
            // without joins may hold several (split products).
            std::fprintf(stderr, "join-lanes-time: distance %zu: %.3f s for this build, %.3f s for the lowering without joins\n",
                         distance, took, pending->seconds);
        }
        if (report && distance == 48) {
            std::fprintf(stderr, "join-lanes: %d pairs joined in the first build; %.3f s before, %.3f s for this build\n",
                         joinLanesRequest.found, pending->seconds, took);
            for (const auto& [why, count] : reasons)
                std::fprintf(stderr, "join-lanes-alone: %d %s\n", count, why.c_str());
        }
        if (!taken) continue;
        // Both forms go on: the form without joins stays what `out` is.
        out.joined = std::make_shared<FpJoinedProgram>(FpJoinedProgram{std::move(trial), std::move(other)});
        break;
    }
    joinLanesRequest = JoinLanesRequest{};
}

UcodeOutput lowerVertexProgramGeneral(const IRModule& module,
                                      const IRFunction& entry,
                                      const rsx_cg::CompileOptions&,
                                      VpAttributes* attrsOut)
{
    const auto bindings = rsx_cg::resolveVpExplicitUniformBindings(entry, module);
    if (!bindings.diagnostics.empty()) {
        UcodeOutput out;
        out.diagnostics = bindings.diagnostics;
        return out;
    }
    GeneralBuilder builder(GeneralProfile::Vertex, entry, module);
    VirtualProgram program = builder.run();
    UcodeOutput out = emitVertexVirtual(program, attrsOut);
    if (out.ok && attrsOut) attrsOut->resolvedExplicitBindings = true;
    appendBuilderDiagnostics(program, out);
    return out;
}

}  // namespace nv40::detail
