/*
 * .vpo (CgBinaryProgram + CgBinaryVertexProgram) emitter.
 *
 * Layout mirrors cg_container_fp.cpp; see that file for the section
 * map and alignment rules.  Only the differences are noted here:
 *
 *   - Subtype `CgBinaryVertexProgram` (cgBinary.h): 6 u32 fields,
 *     24 bytes content.  Padded to 16-byte alignment before ucode.
 *   - VP semantic→resource mapping (CGresource enum):
 *
 *     VP input semantics map to vertex attributes (ATTR0..15):
 *       POSITION    → CG_ATTR0  = 0x841   (NVIDIA's auto-bind table)
 *       BLENDWEIGHT → CG_ATTR1  = 0x842
 *       NORMAL      → CG_ATTR2  = 0x843
 *       COLOR       → CG_ATTR3  = 0x844
 *       COLOR1      → CG_ATTR4  = 0x845
 *       TEXCOORDn   → CG_ATTR(8+n) = 0x848+n
 *
 *     VP output semantics use the post-rasteriser output bank:
 *       POSITION  / HPOS      → CG_HPOS    = 0x8c3
 *       COLOR     / COL0      → CG_COL0    = 0x8c5
 *       COLOR1    / COL1      → CG_COL1    = 0x8c6
 *       TEXCOORDn / TEXn      → CG_TEX0+n  = 0x883+n  (note: VP's
 *                                                       TEX0 vs FP's
 *                                                       TEXCOORD0)
 *       CLP0                 → CG_CLP0    = 0x906
 *
 *     Uniforms land in the const bank (C[0..511]):
 *       float4x4   → CG_C = 0x882, resIndex = first row's c[N]
 *       float4     → CG_C = 0x882, resIndex = scalar's c[N]
 *       sampler*   → CG_TEXUNIT0 + unit = 0x800+n, never a c[] slot
 *                    (general lowering; see samplerRecord below)
 *
 *   - Matrix uniforms expand: one "parent" CgBinaryParameter with
 *     type=CG_FLOAT4x4 + N child rows with type=CG_FLOAT4 sharing
 *     the same paramno.
 *
 * Bails out when entry parameters look struct-flattened (single
 * `void` param + ldattr/stout in the IR) — the established compiler
 * names struct fields as `<param>.<field>` and `<func>.<field>`,
 * which our front-end doesn't yet preserve.  The diff harness falls
 * back to ucode-only diff for those shaders.
 */

#include "cg_container_vp.h"
#include "nv40/nv40_emit.h"
#include "array_uniforms.h"
#include "implicit_attribute.h"
#include "compact_parameter_tree.h"
#include "fp_sampler_bindings.h"
#include "uniform_bindings.h"

#include "ir.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_map>

namespace cg_container
{

namespace
{

constexpr uint32_t kProfileVpRsx           = 0x00001b5bu;
constexpr uint32_t kBinaryFormatRevision   = 6u;
constexpr uint32_t kCgIn                   = 0x00001001u;
constexpr uint32_t kCgOut                  = 0x00001002u;
constexpr uint32_t kCgVarying              = 0x00001005u;
constexpr uint32_t kCgUniform              = 0x00001006u;
// Literal-pool param marker (the established compiler emits this for `internal-constant-N`):
//   - var field = 0x1007 (a third class beside Varying/Uniform)
//   - paramno   = 0xFFFFFFFE (~kInvalidIndex - 1, meaning "synthesised
//                              by the compiler, not a user parameter")
//   - defaultValue field of the param entry points at a 16-byte
//     float[4] block embedded between the user-visible strings and
//     the param's own name string.
constexpr uint32_t kCgInternalConst        = 0x00001007u;
constexpr uint32_t kInvalidIndex           = 0xFFFFFFFFu;
constexpr uint32_t kLiteralPoolParamno     = 0xFFFFFFFEu;

// CGresource codes (from cg_bindlocations.h).
constexpr uint32_t kCgAttr0       = 2113u;  // 0x0841 — VP POSITION input
constexpr uint32_t kCgNoAttribute = 3256u;  // 0x0cb8 — an unread implicit input
constexpr uint32_t kCgAttr3       = 2116u;  // 0x0844 — VP COLOR input
constexpr uint32_t kCgAttr8       = 2121u;  // 0x0848 — VP TEXCOORD0 input
constexpr uint32_t kCgConst       = 2178u;  // 0x0882 — uniform const-bank slot
constexpr uint32_t kCgTex0        = 2179u;  // 0x0883 — VP TEX/TEXCOORD output
constexpr uint32_t kCgHpos        = 2243u;  // 0x08c3 — VP POSITION output
constexpr uint32_t kCgCol0        = 2245u;  // 0x08c5 — VP COL0 output
constexpr uint32_t kCgClp0        = 2310u;  // 0x0906 — VP CLP0 output
constexpr uint32_t kCgPsiz        = 2309u;
constexpr uint32_t kCgFogCoord    = 3156u;
constexpr uint32_t kCgTexUnit0    = 2048u;  // 0x0800 — sampler on TEXUNIT0

// CGtype values (from cg_datatypes.h, base = 1024).
constexpr uint32_t kCgFloat       = 1045u;
constexpr uint32_t kCgFloat2      = 1046u;
constexpr uint32_t kCgFloat3      = 1047u;
constexpr uint32_t kCgFloat4      = 1048u;
constexpr uint32_t kCgFloat1x1    = 1049u;  // first of the contiguous
                                            // float-matrix block
constexpr uint32_t kCgFloat4x4    = 1064u;
// Vector types of width 1 (`float1`, declared as separate enumerants
// from CG_FLOAT scalar later in cg_datatypes.h).  The established compiler
// uses CG_FLOAT1 (not CG_FLOAT) for single-lane literal-pool slots.
constexpr uint32_t kCgFloat1      = 1091u;

std::string toUpper(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::toupper(c); });
    return s;
}

inline uint32_t align16(uint32_t v) { return (v + 15u) & ~15u; }

void put32(std::vector<uint8_t>& out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>(v >> 16));
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}

void put16(std::vector<uint8_t>& out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}

void putString(std::vector<uint8_t>& out, const std::string& s)
{
    out.insert(out.end(), s.begin(), s.end());
    out.push_back('\0');
}

void padTo(std::vector<uint8_t>& out, size_t alignment)
{
    while (out.size() % alignment) out.push_back(0);
}

// CGtype for a matrix of the given shape.  The established compiler's own datatype
// table (sdk/include/Cg/NV/cg_datatypes.h) lists the float matrices in a
// contiguous block ordered rows-major-then-cols, starting at CG_FLOAT1x1,
// so the code is kCgFloat1x1 + (rows-1)*4 + (cols-1).  Measured against
// the established compiler on six shapes rather than derived from the table alone:
//   2x2 -> 1054   3x3 -> 1059   3x4 -> 1060   4x3 -> 1063   4x4 -> 1064
//   2x4 -> 1056
// Before this, only 4x4 was mapped and every other shape fell through to
// 0, so a `uniform float3x3` parent record carried NO TYPE at all
// (matrix-default-reflection).
uint32_t cgMatrixType(int rows, int cols)
{
    if (rows < 1 || rows > 4 || cols < 1 || cols > 4) return 0;
    return kCgFloat1x1 + static_cast<uint32_t>((rows - 1) * 4 + (cols - 1));
}

// A matrix ROW is recorded as the float vector of the COLUMN width, not
// always FLOAT4: the established compiler gives 1047 (CG_FLOAT3) for a 3x3's rows and
// 1048 for a 4x4's.  Five sites here hard-coded kCgFloat4 (matrix-default-reflection).
uint32_t cgMatrixRowType(int cols)
{
    if (cols < 1 || cols > 4) return kCgFloat4;
    if (cols == 1) return kCgFloat1;
    return kCgFloat + static_cast<uint32_t>(cols - 1);
}

// A file-scope uniform's compiled default, as a slice of the value
// ir_builder evaluated onto IRGlobal (ir.h:501-502).  `first`/`count` pick a
// matrix ROW out of the row-major flattening; a scalar or vector passes
// first=0 and its component count.  Returns empty when the global has no
// initialiser, which is what keeps an uninitialised uniform's block absent.
//
// This exists as a helper because the same assignment is needed at FOUR
// sites - the plain file-scope loop and the STRUCT-FLATTENED one, each with a
// scalar/vector and a matrix branch.  uniform-default-records A2 wrote it at one of them
// and the struct-flattened path silently dropped every default until a
// review probe found it.  One helper, four call sites, no drift.
std::vector<float> uniformDefaultSlice(const std::vector<float>& fv,
                                       const std::vector<int64_t>& iv,
                                       size_t first, size_t count)
{
    if (!fv.empty())
    {
        if (fv.size() < first + count) return {};
        return std::vector<float>(
            fv.begin() + static_cast<std::ptrdiff_t>(first),
            fv.begin() + static_cast<std::ptrdiff_t>(first + count));
    }
    if (!iv.empty())
    {
        if (iv.size() < first + count) return {};
        std::vector<float> out;
        out.reserve(count);
        for (size_t k = first; k < first + count; ++k)
            out.push_back(static_cast<float>(iv[k]));
        return out;
    }
    return {};
}

// Same slice for a file-scope uniform and for a uniform ENTRY PARAMETER -
// IRGlobal and IRParameter carry the evaluated default in identically named
// fields, and both had to be routed through here.  A1 first wrote the entry
// case into cg_container_fp.cpp only, and the VERTEX side silently dropped
// every entry default until review caught it (two reviewers, independently).
std::vector<float> uniformDefaultSlice(const IRGlobal& g, size_t first, size_t count)
{
    return uniformDefaultSlice(g.initialValue, g.initialIntValues, first, count);
}
std::vector<float> uniformDefaultSlice(const IRParameter& p, size_t first, size_t count)
{
    return uniformDefaultSlice(p.initialValue, p.initialIntValues, first, count);
}

uint32_t cgTypeForIRType(const IRTypeInfo& t)
{
    if (t.isMatrix())
    {
        const uint32_t m = cgMatrixType(t.matrixRows, t.matrixCols);
        if (m) return m;
    }
    switch (t.baseType)
    {
    case IRType::Float32: return kCgFloat;
    // A `half` scalar is recorded as FLOAT by the established compiler (measured on
    // the fragment side: 1045 for `half`, 1048 for `half4` elements).
    case IRType::Float16: return kCgFloat;
    // An int, uint or bool SCALAR is recorded as FLOAT too (measured on
    // the vertex side, dynamic-uniform-array-index: `int a : TEXCOORD1` -> 1045, and
    // int2/int3/int4 -> 1046/1047/1048 like their float twins, which the
    // vector cases below already produce); this returned 0 for the scalar
    // and the record carried no type.
    case IRType::Bool:
    case IRType::Int32:
    case IRType::UInt32:  return kCgFloat;
    case IRType::Vec2:    return kCgFloat2;
    case IRType::Vec3:    return kCgFloat3;
    case IRType::Vec4:    return kCgFloat4;
    default:              return 0;
    }
}

// CGtype of a sampler declaration, as the established compiler records a vertex
// sampler: 0x429 sampler1D, 0x42a sampler2D, 0x42c samplerRECT, 0x42d
// samplerCUBE (measured).  sampler3D has no vertex fetch and is refused by
// the lowering before a container is written; its code is the table's.
uint32_t cgSamplerType(IRType t)
{
    switch (t)
    {
    case IRType::SamplerGeneric: return 1066u; // native generic declaration reflection
    case IRType::Sampler1D:   return 1065u;
    case IRType::Sampler2D:   return 1066u;
    case IRType::Sampler3D:   return 1067u;
    case IRType::SamplerRect: return 1068u;
    case IRType::SamplerCube: return 1069u;
    default:                  return 0u;
    }
}

// VP input semantic → CGresource.  POSITION and COLOR get fixed
// vertex-attribute slots per NVIDIA's auto-bind table.
uint32_t vpInputResource(const std::string& semUpper, int semIndex)
{
    // One table with the implicit-attribute pass (implicit_attribute.h).
    const int attr = rsx_cg::vpInputAttrIndex(semUpper, semIndex);
    if (attr >= 0) return kCgAttr0 + static_cast<uint32_t>(attr);
    const bool indexed = semUpper == "COLOR" || semUpper == "COL" || semUpper == "TEXCOORD" ||
                         semUpper == "TEX" || semUpper == "ATTR";
    return indexed ? kCgNoAttribute : 0u;   // past the last slot (measured)
}

// CG_TEXCOORD0..7 — VP output binding code emitted when the source
// uses the `TEXCOORD<N>` spelling (3220+N).  Distinct from CG_TEX0
// (2179+N), which the established compiler picks when the source spells
// the semantic as `TEX<N>`.  We honour the source spelling so the
// container is byte-exact against the established compiler.
constexpr uint32_t kCgTexCoord0 = 3220u;  // 0x0c94

// VP output semantic → CGresource.  `rawSpelling` carries the user's
// original lexeme (e.g. "TEXCOORD0" vs "TEX0") so we can pick between
// CG_TEXCOORD<N> (0x0c94) and CG_TEX<N> (0x0883) per the established compiler
// compiler's encoding table.  `semUpper` is the digit-stripped form.
uint32_t vpOutputResource(const std::string& semUpper, int semIndex,
                          const std::string& rawSpelling = std::string{})
{
    if (semUpper == "POSITION" || semUpper == "HPOS")
        return kCgHpos;
    if (semUpper == "COLOR" || semUpper == "COL")
        return kCgCol0 + (semIndex == 1 ? 1 : 0);
    // Back-face colours: measured, the established compiler records BCOL0 as 0x8c7.
    if (semUpper == "BCOL" && (semIndex == 0 || semIndex == 1))
        return kCgCol0 + 2 + (semIndex == 1 ? 1 : 0);
    if (semUpper == "TEXCOORD" || semUpper == "TEX")
    {
        // Source spelling decides the bank: "TEXCOORD<N>" → CG_TEXCOORD0,
        // "TEX<N>" → CG_TEX0.  Default to CG_TEX0 if the spelling is
        // ambiguous (e.g. the IR didn't carry a raw name through).
        const bool wroteTexCoord =
            rawSpelling.size() >= 8 &&
            (rawSpelling[0] == 'T' || rawSpelling[0] == 't') &&
            std::equal(rawSpelling.begin(), rawSpelling.begin() + 8,
                       "TEXCOORD",
                       [](char a, char b) {
                           return std::toupper(static_cast<unsigned char>(a))
                                  == static_cast<unsigned char>(b);
                       });
        return (wroteTexCoord ? kCgTexCoord0 : kCgTex0) + semIndex;
    }
    if (semUpper == "CLP" && semIndex >= 0 && semIndex < 6)
        return kCgClp0 + semIndex;
    if (semUpper == "PSIZE" && semIndex == 0)
        return kCgPsiz;
    if (semUpper == "FOG" || semUpper == "FOGC")
        return kCgFogCoord;
    return 0;
}

}  // namespace

VpContainerResult emitVertexContainerImpl(
    const IRModule&              module,
    const std::string&           entryName,
    const std::vector<uint32_t>& ucode,
    const nv40::VpAttributes&    attrs,
    bool                         compactCgb)
{
    VpContainerResult result;

    const IRFunction* entry = nullptr;
    for (const auto& fn : module.functions)
    {
        if (fn && fn->name == entryName) { entry = fn.get(); break; }
    }
    if (!entry)
    {
        result.diagnostics.push_back(
            "cg-container-vp: entry '" + entryName + "' not in IR module");
        return result;
    }

    // Detect struct-flattened entry params.  If any IR parameter is
    // typed `void`, the IR builder collapsed an entry-point struct
    // into a single placeholder + per-field LdAttr/StOut.  In that
    // case we synthesise the parameter table from the LdAttr/StOut
    // walk instead of from entry->parameters.
    //
    // the established compiler names struct fields as:
    //   - inputs:  `<param-instance-name>.<field-name>`  ("input.pos")
    //   - outputs: `<entry-function-name>.<field-name>`  ("main.pos")
    //
    // Both pieces are now carried on each LoadAttribute /
    // StoreOutput instruction by the IR builder; we synthesise
    // ParamDescs from them here.
    const bool isStructFlattened =
        std::any_of(entry->parameters.begin(), entry->parameters.end(),
                    [](const IRParameter& p) {
                        return p.type.baseType == IRType::Void;
                    });

    // ----- Build the parameter list, in the same iteration order as
    // the established compiler: shader entry parameters in declaration order, with
    // matrix uniforms expanded into parent + N row entries. -----
    struct ParamDesc
    {
        std::string name;
        std::string semantic;
        uint32_t    type;
        uint32_t    res;
        uint32_t    var;
        uint32_t    direction;
        uint32_t    paramno;
        uint32_t    resIndex    = kInvalidIndex;
        uint32_t    isReferenced = 1;
        uint32_t    isShared     = 0;
        // Literal-pool slot — non-empty only for `internal-constant-N`
        // params.  Holds the four packed float values; the param's
        // `defaultValue` table field will be backfilled with the
        // offset of the embedded 16-byte block during strings emit.
        bool        isLiteralPool = false;
        float       litValues[4]   = {0, 0, 0, 0};
        uint32_t    defaultValueOffset = 0;
        // Compiled default of an initialised file-scope uniform - the same
        // 16-byte float[4] block the literal pool uses, on an ordinary
        // user-visible parameter (uniform-default-records).  Measured placement, VP
        // fixture `uniform float4 gTint : C3 = float4(1,2,3,4)`: semantic
        // 'C3' at 540, block at 544, name at 560 - semantic, then block,
        // then name, the same order as the fragment container.  The
        // literal-pool path above emits its block BEFORE the semantic;
        // that is untested rather than contradictory, because an
        // `internal-constant-N` param never carries one.
        std::vector<float> defaultValue;
        // A sampler record: res is a texture unit, and compact CGB lists it
        // with the unit as its resource.
        bool        isSampler = false;
    };

    std::vector<ParamDesc> params;
    params.reserve(entry->parameters.size() + 4);

    const bool hasBlendMatrixPalette =
        std::any_of(module.globals.begin(), module.globals.end(),
                    [](const IRGlobal& g) { return g.name == "gBlendMatrices"; });

    // Mirror VP allocator: matrices grow from c[256] upward, scalars
    // from c[467] downward, as the general VP lowering allocates them.
    int nextMatrixReg = 256;
    int nextVectorReg = 467;
    const auto explicitBindings = attrs.resolvedExplicitBindings
        ? rsx_cg::resolveVpExplicitUniformBindings(*entry, module)
        : rsx_cg::VpExplicitUniformBindings{};
    if (!explicitBindings.diagnostics.empty()) {
        result.diagnostics = explicitBindings.diagnostics;
        return result;
    }

    // Array uniforms share the lowering's use classification and cursors:
    // matrices grow upward by rows, scalar/vector elements downward by one.
    // Constant indexing assigns only referenced elements; dynamic indexing
    // assigns every element contiguously. Unreferenced elements and their
    // matrix rows are still declared, with no resource (matrix-array-layout).
    const rsx_cg::ArrayUniformUses arrayUses =
        rsx_cg::classifyArrayUniformUses(*entry);
    constexpr uint32_t kCgUnassignedRes = 3256u;  // 0x0cb8: declared, no register
    // An unread, unpinned uniform takes no c[] register (the established compiler
    // declares it with no resource, register -1, isReferenced 0) and moves
    // no cursor; the lowering skips it from the same set (vpReadUniforms).
    // Recorded by (name, paramno) and rewritten after the records are built:
    // a parameter member and a file-scope uniform can share a name.
    const std::set<IRValueID> vpRead = rsx_cg::vpStructReadGlobals(module, *entry);
    std::string structDiagnostic;
    const auto structShapes = rsx_cg::classifyVpUniformStructShapes(module, *entry, structDiagnostic);
    if (!structShapes) {
        result.diagnostics.push_back(structDiagnostic);
        return result;
    }
    for (const auto& shape : *structShapes) {
        if (!attrs.uniformStructLayouts.count(shape.first)) {
            result.diagnostics.push_back("cg-container-vp: dynamic struct array has no backend layout");
            return result;
        }
    }
    std::set<std::pair<std::string, uint32_t>> unreadUniforms;

    // Samplers take a texture unit and never a c[] register, so no cursor
    // moves for them.  Built from the same layout the general lowering
    // allocated from (fp_sampler_bindings.h), so the unit a record names
    // is the unit the TXL word carries.  The legacy lowering keeps the
    // records it always had.  Measured record: resIndex -1, var uniform,
    // defaultValue and embeddedConst 0, isReferenced from use; the unit
    // survives on an UNUSED sampler bound in range (TEXUNIT2, isRef 0),
    // otherwise an unused sampler is 0xcb8; the semantic is TEXUNITn for
    // `: TEXUNITn` and `register(sn)` alike, empty for an implicit unit.
    const bool vpSamplers = attrs.resolvedExplicitBindings;
    const rsx_cg::FpSamplerLayout samplerLayout = vpSamplers
        ? rsx_cg::buildVpSamplerLayout(module, *entry)
        : rsx_cg::FpSamplerLayout{};
    const auto appendSampler = [&](const auto& decl, uint32_t paramno) {
        ParamDesc d;
        d.name      = decl.name;
        d.semantic  = rsx_cg::samplerRecordSemantic(decl);
        d.type      = cgSamplerType(decl.type.baseType);
        const int unit = samplerLayout.unit(decl.valueId);
        d.res       = unit < 0 ? kCgUnassignedRes
                               : kCgTexUnit0 + static_cast<uint32_t>(unit);
        d.var       = kCgUniform;
        d.direction = kCgIn;
        d.paramno   = paramno;
        d.resIndex  = kInvalidIndex;
        d.isReferenced = samplerLayout.used.count(decl.valueId) ? 1u : 0u;
        d.isShared  = rsx_cg::samplerRecordShared(decl, d.isReferenced != 0);
        d.isSampler = true;
        if (!decl.type.isArray())
        {
            params.push_back(d);
            return;
        }
        // One record per element, each with its own unit (measured).
        for (int k = 0; k < decl.type.arraySize; ++k)
        {
            const int elementUnit = samplerLayout.arrayUnit(decl.valueId, static_cast<unsigned>(k));
            d.name = rsx_cg::arrayElementName(decl.name, k, decl.type);
            d.res  = elementUnit < 0 ? kCgUnassignedRes : kCgTexUnit0 + static_cast<uint32_t>(elementUnit);
            d.isReferenced = samplerLayout.arrayElementUsed(decl.valueId, static_cast<unsigned>(k)) ? 1u : 0u;
            d.isShared = rsx_cg::samplerRecordShared(decl, d.isReferenced != 0);
            params.push_back(d);
        }
    };
    const auto appendArrayElements = [&](IRValueID valueId,
                                         const std::string& name,
                                         const IRTypeInfo& type,
                                         uint32_t paramno,
                                         uint32_t isShared,
                                         const rsx_cg::ExplicitUniformBinding* binding) {
        const auto useIt = arrayUses.find(valueId);
        const int count = type.arraySize;
        const auto use = useIt != arrayUses.end() ? useIt->second : rsx_cg::ArrayUniformUse{};
        const std::vector<int> regs = binding ? binding->registers : type.isMatrix()
            ? rsx_cg::vpMatrixArrayElementRegisters(use, count, type.matrixRows, nextMatrixReg)
            : rsx_cg::vpArrayElementRegisters(use, count, nextVectorReg);
        for (int k = 0; k < count; ++k)
        {
            const int reg = regs[static_cast<size_t>(k)];
            const bool referenced = reg >= 0;
            ParamDesc e;
            e.name      = rsx_cg::arrayElementName(name, k, type);
            e.semantic  = binding ? binding->semantic : "";
            e.type      = type.isMatrix()
                ? cgMatrixType(type.matrixRows, type.matrixCols) : cgTypeForIRType(type);
            e.var       = kCgUniform;
            e.direction = kCgIn;
            e.paramno   = paramno;
            e.isShared  = binding ? static_cast<uint32_t>(referenced) : isShared;
            if (referenced)
            {
                e.res          = kCgConst;
                e.isReferenced = 1;
                e.resIndex     = static_cast<uint32_t>(reg);
            }
            else
            {
                e.res          = kCgUnassignedRes;
                e.isReferenced = 0;
                e.resIndex     = kInvalidIndex;
            }
            params.push_back(e);
            if (type.isMatrix()) {
                for (int row = 0; row < type.matrixRows; ++row) {
                    ParamDesc r = e;
                    r.name += "[" + std::to_string(row) + "]";
                    // Row width is the COLUMN count, not the row count.
                    r.type = cgMatrixRowType(type.matrixCols);
                    if (referenced)
                        r.resIndex += row;
                    params.push_back(r);
                }
            }
        }
    };

    // A varying ARRAY input is one record per element, `name[k]`, each on
    // its own attribute with the declared semantic string, referenced when
    // its element is loaded (measured: `float4 w[3] : TEXCOORD2` declares
    // w[0..2] on TEXCOORD2..4).  The IR builder seeds one load per element.
    const auto appendVaryingArray = [&](const IRParameter& p, uint32_t paramno) {
        IRTypeInfo elementType = p.type;
        elementType.arraySize = 0;
        const std::string semUpper = toUpper(p.semanticName);
        const bool repeated = semUpper == "POSITION" || semUpper == "NORMAL" ||
                              semUpper == "TANGENT" || semUpper == "BINORMAL" ||
                              semUpper == "DIFFUSE" || semUpper == "SPECULAR";
        for (int k = 0; k < p.type.arraySize; ++k)
        {
            const std::string name = rsx_cg::arrayElementName(p.name, k, p.type);
            bool loaded = false;
            for (const auto& blockPtr : entry->blocks)
            {
                if (!blockPtr) continue;
                for (const auto& instPtr : blockPtr->instructions)
                    if (instPtr && instPtr->op == IROp::LoadAttribute &&
                        instPtr->structParamName.empty() &&
                        instPtr->fieldName == rsx_cg::arrayElementName(p.name, k))
                        loaded = true;
            }
            ParamDesc e;
            e.name      = name;
            e.semantic  = p.unnamed ? std::string{} : rsx_cg::writtenSemantic(p);
            e.type      = cgTypeForIRType(elementType);
            e.var       = kCgVarying;
            e.direction = kCgIn;
            e.paramno   = paramno;
            e.res       = vpInputResource(semUpper, p.semanticIndex + (repeated ? 0 : k));
            if (p.inferredSemantic)
            {
                const int slot = k < static_cast<int>(p.elementSlots.size()) ? p.elementSlots[k] : -1;
                e.semantic.clear();
                e.res = slot < 0 ? kCgNoAttribute : vpInputResource(semUpper, slot);
            }
            e.isReferenced = loaded ? 1u : 0u;
            params.push_back(e);
        }
    };
    const auto isVaryingArrayInput = [](const IRParameter& p) {
        return (p.storage == StorageQualifier::In || p.storage == StorageQualifier::None) &&
               p.type.isArray() && !p.type.isMatrix() && !isSamplerIRType(p.type.baseType);
    };
    const auto appendVpVaryingMatrixRows =
        [](std::vector<ParamDesc>& dst, const ParamDesc& parent,
           const IRTypeInfo& matType, const std::string& semUpper,
           int baseSemIdx, uint32_t unassignedRes) {
            if (!matType.isMatrix() || matType.isArray()) return;
            const int rows = std::max(1, matType.matrixRows);
            const int cols = std::max(1, matType.matrixCols);
            const bool repeated = (semUpper == "POSITION" || semUpper == "NORMAL" ||
                                   semUpper == "TANGENT" || semUpper == "BINORMAL" ||
                                   semUpper == "DIFFUSE" || semUpper == "SPECULAR");
            for (int r = 0; r < rows; ++r)
            {
                ParamDesc row = parent;
                row.name = rsx_cg::arrayElementName(parent.name, r);
                row.type = cgMatrixRowType(cols);
                row.res  = (unassignedRes != 0)
                               ? unassignedRes
                               : vpInputResource(semUpper, baseSemIdx + (repeated ? 0 : r));
                dst.push_back(row);
            }
        };
    const auto appendVpVaryingMatrixOutputRows =
        [&](std::vector<ParamDesc>& dst, const ParamDesc& parent,
           const IRTypeInfo& matType, const std::string& semUpper,
           int baseSemIdx, const std::string& rawSpelling) {
            if (!matType.isMatrix() || matType.isArray()) return;
            const int rows = std::max(1, matType.matrixRows);
            const int cols = std::max(1, matType.matrixCols);
            for (int r = 0; r < rows; ++r)
            {
                ParamDesc row = parent;
                row.name = rsx_cg::arrayElementName(parent.name, r);
                row.type = cgMatrixRowType(cols);
                row.res  = (parent.res == kCgUnassignedRes)
                               ? kCgUnassignedRes
                               : vpOutputResource(semUpper, baseSemIdx + r, rawSpelling);
                dst.push_back(row);
            }
        };

    // A struct-typed file-scope uniform is declared through its flattened
    // members (`IN_global.video_size`, ...); the established compiler writes no record
    // for the struct itself, and it takes no register.
    const auto isStructUniformParent = [&](const IRGlobal& g) {
        // An array of structs likewise ("light[0].position", ...).
        const std::string prefix = g.name + ".", element = g.name + "[0].";
        return std::any_of(module.globals.begin(), module.globals.end(), [&](const IRGlobal& o) {
            return o.storage == StorageQualifier::Uniform &&
                   (o.name.compare(0, prefix.size(), prefix) == 0 ||
                    o.name.compare(0, element.size(), element) == 0); });
    };

    // A struct member stored through an OUT struct parameter is that
    // parameter's record: `o.a` at the parameter's ordinal (measured), where
    // a returned struct's member is `<entry>.a` with no ordinal.
    const auto nameOutputMember = [&](const IRInstruction& in, std::string& name, uint32_t& paramno) {
        if (in.structParamName.empty()) return;
        name = in.structParamName + "." + in.fieldName;
        for (size_t k = 0; k < entry->parameters.size(); ++k)
            if (entry->parameters[k].name == in.structParamName)
                paramno = irParamOrdinal(entry->parameters[k], k);
    };

    // ----- Struct-flattened path: synthesize params from
    // LdAttr / StOut walk.  Per the established compiler:
    //   - all input struct fields share the same paramno = 0 (they
    //     all come from the single struct entry param)
    //   - output struct fields have paramno = 0xFFFFFFFF — they're
    //     synthesised from `return o;`, not from a user param
    // The semantic (name + index) of every output the program writes.  An `out`
    // parameter is referenced only when a write to its semantic exists
    // (measured: a `: TEXCOORD3` the program never assigns is isReferenced 0,
    // with and without a struct among the parameters).
    std::unordered_set<std::string> writtenOutputs;
    for (const auto& blockPtr : entry->blocks)
    {
        if (!blockPtr) continue;
        for (const auto& instPtr : blockPtr->instructions)
            if (instPtr && instPtr->op == IROp::StoreOutput)
                writtenOutputs.insert(toUpper(instPtr->semanticName) + ":" +
                                      std::to_string(instPtr->semanticIndex));
    }
    const auto isOutputWritten = [&](const auto& p) {
        return writtenOutputs.count(toUpper(p.semanticName) + ":" +
                                    std::to_string(p.semanticIndex)) != 0;
    };

    if (isStructFlattened)
    {
        // Find the user paramno for the struct entry parameter
        // (typically 0 — it's the only param in struct-style entries).
        uint32_t inputStructParamNo = 0;
        for (size_t i = 0; i < entry->parameters.size(); ++i)
        {
            if (entry->parameters[i].type.baseType == IRType::Void)
            {
                inputStructParamNo = static_cast<uint32_t>(i);
                break;
            }
        }

        struct LoadedVpMatrixMeta {
            IRTypeInfo type;
            std::string semUpper;
            int semIndex = 0;
        };
        std::unordered_map<std::string, LoadedVpMatrixMeta> loadedVpMatrixMeta;
        for (const auto& blockPtr : entry->blocks)
        {
            if (!blockPtr) continue;
            for (const auto& instPtr : blockPtr->instructions)
            {
                if (!instPtr) continue;
                const IRInstruction& in = *instPtr;
                if (in.op == IROp::LoadAttribute && !in.structParamName.empty())
                {
                    ParamDesc d;
                    d.name      = (!in.structParamName.empty() ? in.structParamName + "." : std::string{})
                                + in.fieldName;
                    d.semantic  = in.unnamed ? std::string{} : rsx_cg::writtenSemantic(in);
                    d.type      = cgTypeForIRType(in.resultType);
                    d.var       = kCgVarying;
                    d.direction = kCgIn;
                    // The member belongs to ITS struct parameter: a second
                    // struct's members carry that parameter's ordinal (measured:
                    // V v, W w -> w.c paramno 1; all were 0 - review).
                    d.paramno   = inputStructParamNo;
                    for (size_t k = 0; k < entry->parameters.size(); ++k)
                        if (entry->parameters[k].name == in.structParamName &&
                            entry->parameters[k].type.baseType == IRType::Void)
                            d.paramno = irParamOrdinal(entry->parameters[k], k);
                    d.res       = vpInputResource(toUpper(in.semanticName), in.semanticIndex);
                    params.push_back(d);
                    if (in.resultType.isMatrix() && !in.resultType.isArray())
                        loadedVpMatrixMeta[d.name] = {
                            in.resultType, toUpper(in.semanticName), in.semanticIndex};
                }
            }
        }

        // The established compiler declares every member of a varying struct
        // parameter in struct order, read or not: an unread member with
        // isReferenced 0 and its semantic's resource, or 0xcb8 and no
        // semantic string when it has none (measured).  Lay the loaded
        // records out in that order with the unread members between them;
        // a load the member list does not name keeps its record after.
        // Uniform members are left where the uniform parameters put them.
        std::vector<ParamDesc> loaded = std::move(params);
        params.clear();
        for (size_t i = 0; i < entry->parameters.size(); ++i)
        {
            const auto& sp = entry->parameters[i];
            if (sp.type.baseType != IRType::Void || sp.inputMembers.empty()) continue;
            const std::string prefix = sp.name + ".";
            for (const auto& m : sp.inputMembers)
            {
                if (m.uniform) continue;
                const std::string name = prefix + m.path;
                const auto hit = std::find_if(loaded.begin(), loaded.end(),
                    [&](const ParamDesc& d) { return d.name == name; });
                if (hit != loaded.end())
                {
                    ParamDesc parent = *hit;
                    params.push_back(parent);
                    const auto mit = loadedVpMatrixMeta.find(name);
                    if (mit != loadedVpMatrixMeta.end())
                        appendVpVaryingMatrixRows(params, parent, mit->second.type,
                                                  mit->second.semUpper, mit->second.semIndex, 0u);
                    loaded.erase(std::remove_if(loaded.begin(), loaded.end(),
                        [&](const ParamDesc& d) { return d.name == name; }), loaded.end());
                    continue;
                }
                ParamDesc d;
                d.name      = name;
                d.semantic  = m.inferredSemantic ? std::string{}
                            : rsx_cg::writtenSemantic(m);
                d.type      = cgTypeForIRType(m.type);
                d.var       = kCgVarying;
                d.direction = kCgIn;
                d.paramno   = irParamOrdinal(sp, i);
                d.res       = m.inferredSemantic
                                  ? kCgUnassignedRes
                                  : vpInputResource(toUpper(m.semanticName), m.semanticIndex);
                d.isReferenced = 0;
                params.push_back(d);
                appendVpVaryingMatrixRows(params, d, m.type, toUpper(m.semanticName),
                                          m.semanticIndex, m.inferredSemantic ? kCgUnassignedRes : 0u);
            }
        }
        for (const auto& rem : loaded)
        {
            params.push_back(rem);
            const auto mit = loadedVpMatrixMeta.find(rem.name);
            if (mit != loadedVpMatrixMeta.end())
                appendVpVaryingMatrixRows(params, rem, mit->second.type,
                                          mit->second.semUpper, mit->second.semIndex, 0u);
        }

        // Non-struct entry parameters (typically uniforms) remain real
        // function parameters and must be emitted between flattened
        // struct inputs and synthetic struct outputs.
        for (size_t i = 0; i < entry->parameters.size(); ++i)
        {
            const auto& p = entry->parameters[i];
            const auto* binding = explicitBindings.find(p.valueId);
            if (p.type.baseType == IRType::Void)
                continue;
            if (isVaryingArrayInput(p))
            {
                appendVaryingArray(p, irParamOrdinal(entry->parameters[i], i));
                continue;
            }
            if (vpSamplers && p.storage == StorageQualifier::Uniform &&
                isSamplerIRType(p.type.baseType))
            {
                appendSampler(p, irParamOrdinal(entry->parameters[i], i));
                continue;
            }

            ParamDesc d;
            d.name      = p.name;
            d.semantic  = p.unnamed ? std::string{} : rsx_cg::writtenSemantic(p);
            d.type      = cgTypeForIRType(p.type);
            d.paramno   = irParamOrdinal(entry->parameters[i], i);

            const bool isUniform = (p.storage == StorageQualifier::Uniform);
            if (isUniform)
            {
                d.var       = kCgUniform;
                d.direction = kCgIn;
                d.res       = kCgConst;
                if (p.type.isMatrix() && !p.type.isArray())
                {
                    const bool unread = !binding && !vpRead.count(p.valueId);
                    if (unread) unreadUniforms.insert({p.name, irParamOrdinal(entry->parameters[i], i)});
                    const int base = binding ? binding->registers[0] : (unread ? -1 : nextMatrixReg);
                    if (!binding && !unread) nextMatrixReg += p.type.matrixRows;
                    d.resIndex = static_cast<uint32_t>(base);
                    params.push_back(d);
                    for (int row = 0; row < p.type.matrixRows; ++row)
                    {
                        ParamDesc r;
                        r.name      = p.name + "[" + std::to_string(row) + "]";
                        r.semantic  = d.semantic;
                        r.type      = cgMatrixRowType(p.type.matrixCols);
                        r.var       = kCgUniform;
                        r.direction = kCgIn;
                        r.res       = kCgConst;
                        r.paramno   = irParamOrdinal(entry->parameters[i], i);
                        r.isReferenced = 1;
                        r.resIndex = static_cast<uint32_t>(base + row);
                        r.defaultValue = uniformDefaultSlice(
                            p, static_cast<size_t>(row) *
                                   static_cast<size_t>(p.type.matrixCols),
                            static_cast<size_t>(p.type.matrixCols));
                        params.push_back(r);
                    }
                    continue;
                }
                if (p.type.isArray())
                {
                    appendArrayElements(p.valueId, p.name, p.type,
                                        static_cast<uint32_t>(i), 0u, binding);
                    continue;
                }

                const bool unread = !binding && !vpRead.count(p.valueId);
                if (unread) unreadUniforms.insert({p.name, irParamOrdinal(entry->parameters[i], i)});
                d.resIndex = static_cast<uint32_t>(binding ? binding->registers[0]
                                                           : (unread ? -1 : nextVectorReg--));
                d.defaultValue = uniformDefaultSlice(
                    p, 0u, static_cast<size_t>(p.type.componentCount()));
            }
            else
            {
                d.var = kCgVarying;
                const bool isOut = (p.storage == StorageQualifier::Out);
                d.direction = isOut ? kCgOut : kCgIn;
                const std::string semUpper = toUpper(p.semanticName);
                d.res = isOut ? vpOutputResource(semUpper, p.semanticIndex,
                                                 p.rawSemanticName)
                              : vpInputResource(semUpper, p.semanticIndex);
                // An implicit input the program never reads binds nothing
                // (bindImplicitAttributes cleared its ATTR): no resource.
                if (!isOut && p.inferredSemantic && p.semanticName.empty())
                    d.res = kCgNoAttribute;
                // An implicit output, as in the plain-parameter walk below.
                if (isOut && p.inferredSemantic) d.semantic.clear();
                if (isOut && p.semanticName.empty() && !p.type.isArray())
                {
                    d.res = kCgUnassignedRes;
                    d.isReferenced = 0;
                }
                // An input the program never reads is declared unreferenced
                // (measured: an unused `float2 t1 : TEXCOORD1` parameter is
                // isReferenced 0).  It is read through its value id.
                if (p.storage != StorageQualifier::Out)
                    if (!p.type.isArray() && !vpRead.count(p.valueId)) d.isReferenced = 0;
                // An output the program never writes is declared unreferenced.
                if (isOut && !p.type.isArray() && !isOutputWritten(p)) d.isReferenced = 0;
            }
            params.push_back(d);
            if (!isUniform && p.storage != StorageQualifier::Out && p.storage != StorageQualifier::InOut &&
                p.type.isMatrix() && !p.type.isArray())
            {
                const uint32_t unassigned = (p.inferredSemantic && p.semanticName.empty()) ? kCgNoAttribute : 0u;
                appendVpVaryingMatrixRows(params, d, p.type, toUpper(p.semanticName), p.semanticIndex, unassigned);
            }
            else if (!isUniform && p.storage == StorageQualifier::Out &&
                     p.type.isMatrix() && !p.type.isArray())
            {
                appendVpVaryingMatrixOutputRows(params, d, p.type, toUpper(p.semanticName),
                                                p.semanticIndex, p.rawSemanticName);
            }
        }

        // Every record so far belongs to an entry parameter and carries its
        // source ordinal; the established compiler lists them in that order, struct
        // inputs at their parameter's place (measured: `float4 pre, V v,
        // W w` lists pre, v.*, w.*; the struct inputs used to come first).
        std::stable_sort(params.begin(), params.end(),
                         [](const ParamDesc& a, const ParamDesc& b) { return a.paramno < b.paramno; });

        // File-scope uniforms — the established compiler emits these between the
        // struct-flat inputs and outputs.  They're treated as
        // "shared" (constant-buffer linkage rather than function
        // parameters): paramno = 0xFFFFFFFF (synthetic) and isShared
        // = 1.  Matrices expand into a parent float4x4 entry plus N
        // float4 row entries that share the parent's semantic
        // string.  An explicit `: register(CN)` binding pins
        // resIndex to the requested const slot; otherwise the auto-
        // allocator picks one (matrices grow up from c[256]).
        for (const auto& g : module.globals)
        {
            if (g.storage != StorageQualifier::Uniform) continue;
            if (isStructUniformParent(g)) continue;
            if (vpSamplers && isSamplerIRType(g.type.baseType))
            {
                appendSampler(g, kInvalidIndex);
                continue;
            }
            const auto* binding = explicitBindings.find(g.valueId);

            const bool hasExplicit = (g.explicitRegisterBank == 'C');
            std::string semantic;
            if (hasBlendMatrixPalette && g.name == "gProjectionMtx")
            {
                semantic = "PROJECTION";
            }
            else if (hasExplicit)
            {
                semantic = "C" + std::to_string(g.explicitRegisterIndex);
            }

            if (g.type.isArray() && (binding || !hasExplicit))
            {
                appendArrayElements(g.valueId, g.name, g.type, kInvalidIndex, 1u, binding);
                continue;
            }

            ParamDesc d;
            d.name      = g.name;
            d.semantic  = semantic;
            d.type      = cgTypeForIRType(g.type);
            d.var       = kCgUniform;
            d.direction = kCgIn;
            d.res       = kCgConst;
            d.paramno   = kInvalidIndex;
            d.isReferenced = 1;
            d.isShared     = 1;

            if (g.type.isMatrix())
            {
                int base;
                if (binding)
                {
                    base = binding->registers[0];
                }
                else if (hasExplicit)
                {
                    base = g.explicitRegisterIndex;
                }
                else if (!vpRead.count(g.valueId))
                {
                    unreadUniforms.insert({g.name, kInvalidIndex});
                    base = -1;
                }
                else
                {
                    base = nextMatrixReg;
                    nextMatrixReg += g.type.matrixRows;
                }
                d.resIndex = static_cast<uint32_t>(base);
                params.push_back(d);
                for (int row = 0; row < g.type.matrixRows; ++row)
                {
                    ParamDesc r;
                    r.name      = g.name + "[" + std::to_string(row) + "]";
                    r.semantic  = semantic;
                    r.type      = cgMatrixRowType(g.type.matrixCols);
                    r.var       = kCgUniform;
                    r.direction = kCgIn;
                    r.res       = kCgConst;
                    r.paramno   = kInvalidIndex;
                    r.isReferenced = 1;
                    r.isShared     = 1;
                    r.resIndex     = static_cast<uint32_t>(base + row);
                    r.defaultValue = uniformDefaultSlice(
                        g, static_cast<size_t>(row) *
                               static_cast<size_t>(g.type.matrixCols),
                        static_cast<size_t>(g.type.matrixCols));
                    params.push_back(r);
                }
            }
            else
            {
                int reg;
                if (binding)
                {
                    reg = binding->registers[0];
                }
                else if (hasExplicit)
                {
                    reg = g.explicitRegisterIndex;
                }
                else if (!vpRead.count(g.valueId))
                {
                    unreadUniforms.insert({g.name, kInvalidIndex});
                    reg = -1;
                }
                else
                {
                    reg = nextVectorReg--;
                }
                d.resIndex = static_cast<uint32_t>(reg);
                d.defaultValue = uniformDefaultSlice(
                    g, 0u, static_cast<size_t>(g.type.componentCount()));
                params.push_back(d);
            }
        }

        for (const auto& blockPtr : entry->blocks)
        {
            if (!blockPtr) continue;
            for (const auto& instPtr : blockPtr->instructions)
            {
                if (!instPtr) continue;
                const IRInstruction& in = *instPtr;
                if (in.op == IROp::StoreOutput)
                {
                    if (in.fieldName.empty()) continue;  // non-struct out; not in scope here
                    ParamDesc d;
                    d.name      = entry->name + "." + in.fieldName;   // the established compiler convention
                    d.semantic  = in.inferredSemantic ? std::string{} : rsx_cg::writtenSemantic(in);
                    // The IR builder stashes the source-level field
                    // type on StoreOutput so narrowed struct outputs
                    // (`float2 texcoord : TEX0`) size their parameter
                    // entry like the established compiler.
                    uint32_t fieldType = cgTypeForIRType(in.resultType);
                    d.type      = (fieldType != 0) ? fieldType : kCgFloat4;
                    d.var       = kCgVarying;
                    d.direction = kCgOut;
                    d.paramno   = kInvalidIndex;   // synthetic — no user param number
                    nameOutputMember(in, d.name, d.paramno);
                    d.res       = vpOutputResource(toUpper(in.semanticName),
                                                   in.semanticIndex,
                                                   "TEXCOORD");
                    params.push_back(d);
                    appendVpVaryingMatrixOutputRows(params, d, in.resultType,
                                                    toUpper(in.semanticName), in.semanticIndex,
                                                    "TEXCOORD");
                }
            }
        }
    }
    else
    {
    for (size_t i = 0; i < entry->parameters.size(); ++i)
    {
        const auto& p = entry->parameters[i];
        const auto* binding = explicitBindings.find(p.valueId);
        if (vpSamplers && p.storage == StorageQualifier::Uniform &&
            isSamplerIRType(p.type.baseType))
        {
            appendSampler(p, irParamOrdinal(entry->parameters[i], i));
            continue;
        }
        if (isVaryingArrayInput(p))
        {
            appendVaryingArray(p, irParamOrdinal(entry->parameters[i], i));
            continue;
        }
        ParamDesc d;
        d.name      = p.name;
        d.semantic  = p.unnamed ? std::string{} : rsx_cg::writtenSemantic(p);
        d.type      = cgTypeForIRType(p.type);
        d.paramno   = irParamOrdinal(entry->parameters[i], i);

        const bool isUniform = (p.storage == StorageQualifier::Uniform);
        if (isUniform)
        {
            d.var       = kCgUniform;
            d.direction = kCgIn;
            d.res       = kCgConst;
            if (p.type.isMatrix() && !p.type.isArray())
            {
                const bool unread = !binding && !vpRead.count(p.valueId);
                if (unread) unreadUniforms.insert({p.name, irParamOrdinal(entry->parameters[i], i)});
                const int base = binding ? binding->registers[0] : (unread ? -1 : nextMatrixReg);
                if (!binding && !unread) nextMatrixReg += p.type.matrixRows;
                d.resIndex = static_cast<uint32_t>(base);
                params.push_back(d);
                // Expand into per-row entries.  Each child shares the
                // parent's paramno (the established compiler keeps the user-facing
                // parameter index for all rows).
                for (int row = 0; row < p.type.matrixRows; ++row)
                {
                    ParamDesc r;
                    r.name      = p.name + "[" + std::to_string(row) + "]";
                    r.semantic  = "";
                    r.type      = cgMatrixRowType(p.type.matrixCols);
                    r.res       = kCgConst;
                    r.var       = kCgUniform;
                    r.direction = kCgIn;
                    r.paramno   = irParamOrdinal(entry->parameters[i], i);
                    r.resIndex  = static_cast<uint32_t>(base + row);
                    r.defaultValue = uniformDefaultSlice(
                        p, static_cast<size_t>(row) *
                               static_cast<size_t>(p.type.matrixCols),
                        static_cast<size_t>(p.type.matrixCols));
                    params.push_back(r);
                }
                continue;
            }
            else if (p.type.isArray())
            {
                appendArrayElements(p.valueId, p.name, p.type,
                                    static_cast<uint32_t>(i), 0u, binding);
                continue;
            }
            else
            {
                const bool unread = !binding && !vpRead.count(p.valueId);
                if (unread) unreadUniforms.insert({p.name, irParamOrdinal(entry->parameters[i], i)});
                const int reg = binding ? binding->registers[0] : (unread ? -1 : nextVectorReg--);
                d.resIndex = static_cast<uint32_t>(reg);
                d.defaultValue = uniformDefaultSlice(
                    p, 0u, static_cast<size_t>(p.type.componentCount()));
            }
        }
        else
        {
            d.var = kCgVarying;
            const bool isOut = (p.storage == StorageQualifier::Out);
            d.direction = isOut ? kCgOut : kCgIn;
            const std::string semUpper = toUpper(p.semanticName);
            d.res = isOut ? vpOutputResource(semUpper, p.semanticIndex,
                                             p.rawSemanticName)
                          : vpInputResource (semUpper, p.semanticIndex);
            if (!isOut && p.inferredSemantic && p.semanticName.empty())
                d.res = kCgNoAttribute;
            // An output bound by the implicit rule has a resource but no
            // semantic string; one the program never writes has neither and is
            // declared unreferenced (measured).
            if (isOut && p.inferredSemantic) d.semantic.clear();
            if (isOut && p.semanticName.empty() && !p.type.isArray())
            {
                d.res = kCgUnassignedRes;
                d.isReferenced = 0;
            }
            // An input the program never reads is declared unreferenced
            // (measured: an unused `float2 t1 : TEXCOORD1` parameter is
            // isReferenced 0).  It is read through its value id.
            if (p.storage != StorageQualifier::Out)
                if (!p.type.isArray() && !vpRead.count(p.valueId)) d.isReferenced = 0;
            // An output the program never writes is declared unreferenced.
            if (isOut && !p.type.isArray() && !isOutputWritten(p)) d.isReferenced = 0;
        }
        params.push_back(d);
        if (!isUniform && p.storage != StorageQualifier::Out && p.storage != StorageQualifier::InOut &&
            p.type.isMatrix() && !p.type.isArray())
        {
            const uint32_t unassigned = (p.inferredSemantic && p.semanticName.empty()) ? kCgNoAttribute : 0u;
            appendVpVaryingMatrixRows(params, d, p.type, toUpper(p.semanticName), p.semanticIndex, unassigned);
        }
        else if (!isUniform && p.storage == StorageQualifier::Out &&
                 p.type.isMatrix() && !p.type.isArray())
        {
            appendVpVaryingMatrixOutputRows(params, d, p.type, toUpper(p.semanticName),
                                            p.semanticIndex, p.rawSemanticName);
        }
    }

    // File-scope uniforms — Cg implicitly treats `float4x4 gFoo;` at
    // file scope as a uniform.  The established compiler appends these
    // after the user-declared entry params, with paramno = 0xFFFFFFFF
    // (synthetic) and isShared driven by whether the source pinned an
    // explicit `: register(CN)` binding.  Matrix parents expand into
    // N per-row child entries that share the parent's paramno.
    for (const auto& g : module.globals)
    {
        if (g.storage != StorageQualifier::Uniform) continue;
        const auto structRoot = attrs.uniformStructLayouts.find(g.valueId);
        if (structRoot != attrs.uniformStructLayouts.end()) {
            // Use the backend's reservation, not a second allocation walk.
            nextVectorReg = static_cast<int>(structRoot->second.firstRegister) - 1;
            continue;
        }
        if (isStructUniformParent(g)) continue;
        if (vpSamplers && isSamplerIRType(g.type.baseType))
        {
            appendSampler(g, kInvalidIndex);
            continue;
        }
        const auto* binding = explicitBindings.find(g.valueId);

        const bool hasExplicit = (g.explicitRegisterBank == 'C');
        std::string semantic;
        if (hasBlendMatrixPalette && g.name == "gProjectionMtx")
            semantic = "PROJECTION";
        else if (hasExplicit)
            semantic = "C" + std::to_string(g.explicitRegisterIndex);

        if (g.type.isArray() && (binding || !hasExplicit))
        {
            appendArrayElements(g.valueId, g.name, g.type, kInvalidIndex, 0u, binding);
            continue;
        }

        ParamDesc d;
        d.name      = g.name;
        d.semantic  = semantic;
        d.type      = cgTypeForIRType(g.type);
        d.var       = kCgUniform;
        d.direction = kCgIn;
        d.res       = kCgConst;
        d.paramno   = kInvalidIndex;
        d.isReferenced = 1;
        d.isShared     = hasExplicit ? 1u : 0u;

        if (g.type.isMatrix())
        {
            int base;
            if (binding)
                base = binding->registers[0];
            else if (hasExplicit)
                base = g.explicitRegisterIndex;
            else if (!vpRead.count(g.valueId))
            {
                unreadUniforms.insert({g.name, kInvalidIndex});
                base = -1;
            }
            else
            {
                base = nextMatrixReg;
                nextMatrixReg += g.type.matrixRows;
            }
            d.resIndex = static_cast<uint32_t>(base);
            params.push_back(d);
            for (int row = 0; row < g.type.matrixRows; ++row)
            {
                ParamDesc r;
                r.name      = g.name + "[" + std::to_string(row) + "]";
                r.semantic  = semantic;
                r.type      = cgMatrixRowType(g.type.matrixCols);
                r.var       = kCgUniform;
                r.direction = kCgIn;
                r.res       = kCgConst;
                r.paramno   = kInvalidIndex;
                r.isReferenced = 1;
                r.isShared     = hasExplicit ? 1u : 0u;
                r.resIndex     = static_cast<uint32_t>(base + row);
                // An initialised matrix uniform's compiled default lives on
                // the ROWS, never on the parent: the established compiler leaves the
                // parent record's defaultValue at 0 and gives each row its
                // own 16-byte block holding that row's columns, zero-padded.
                // Measured on `float3x3 M = float3x3(nine scalars)`:
                // M[0] [0.2209,0.339,0.4184,0], M[1] [0.1138,0.678,0.7319,0],
                // M[2] [0.0102,0.113,0.2969,0] (uniform-default-records A3).
                r.defaultValue = uniformDefaultSlice(
                    g, static_cast<size_t>(row) *
                           static_cast<size_t>(g.type.matrixCols),
                    static_cast<size_t>(g.type.matrixCols));
                params.push_back(r);
            }
        }
        else
        {
            int reg;
            const auto structLayout = g.uniformStructMember
                ? attrs.uniformStructLayouts.find(g.uniformStructMember->root)
                : attrs.uniformStructLayouts.end();
            if (structLayout != attrs.uniformStructLayouts.end()) {
                const auto& origin = *g.uniformStructMember;
                auto physical = rsx_cg::vpUniformStructRegister(structLayout->second,
                    origin.element, origin.leaf, 0, structDiagnostic);
                if (!physical) {
                    result.diagnostics.push_back(structDiagnostic);
                    return result;
                }
                const bool used = structLayout->second.shape.leaves[origin.leaf].referencedElements.count(origin.element) != 0;
                reg = used ? static_cast<int>(*physical) : -1;
                if (!used) unreadUniforms.insert({g.name, kInvalidIndex});
            }
            else if (binding)
                reg = binding->registers[0];
            else if (hasExplicit)
                reg = g.explicitRegisterIndex;
            else if (!vpRead.count(g.valueId))
            {
                unreadUniforms.insert({g.name, kInvalidIndex});
                reg = -1;
            }
            else
                reg = nextVectorReg--;
            d.resIndex = static_cast<uint32_t>(reg);
            // An initialised file-scope uniform carries a compiled
            // default.  ir_builder evaluates the initialiser onto IRGlobal
            // (ir.h:501-502) and refuses rather than dropping it when it
            // cannot, so the value is already in hand here; we wrote zero
            // over it (uniform-default-records A2).
            d.defaultValue = uniformDefaultSlice(
                g, 0u, static_cast<size_t>(g.type.componentCount()));
            params.push_back(d);
        }
    }

    // Synthetic struct-return outputs — `OUT.field = ...` member
    // assignments emit StoreOutput with a fieldName.  The established compiler
    // compiler names the synthetic param `<entry>.<field>` and uses
    // paramno = 0xFFFFFFFF (no user-facing parameter index).
    for (const auto& blockPtr : entry->blocks)
    {
        if (!blockPtr) continue;
        for (const auto& instPtr : blockPtr->instructions)
        {
            if (!instPtr) continue;
            const IRInstruction& in = *instPtr;
            if (in.op != IROp::StoreOutput) continue;
            if (in.fieldName.empty()) continue;
            ParamDesc d;
            d.name      = entry->name + "." + in.fieldName;
            d.semantic  = in.inferredSemantic ? std::string{} : rsx_cg::writtenSemantic(in);
            // The IR builder stashes the source-level field type on
            // the StoreOutput's resultType so we can size the param
            // entry to match the source (`float2 texCoord` -> float2).
            uint32_t fieldType = cgTypeForIRType(in.resultType);
            d.type      = (fieldType != 0) ? fieldType : kCgFloat4;
            d.var       = kCgVarying;
            d.direction = kCgOut;
            d.paramno   = kInvalidIndex;
            d.res       = vpOutputResource(toUpper(in.semanticName),
                                           in.semanticIndex,
                                           in.rawSemanticName);
            nameOutputMember(in, d.name, d.paramno);
            params.push_back(d);
            appendVpVaryingMatrixOutputRows(params, d, in.resultType,
                                            toUpper(in.semanticName), in.semanticIndex,
                                            in.rawSemanticName);
        }
    }
    }

    // The returned struct's records in declaration order, with each
    // semantic-less member it never writes declared between them: no
    // resource, no semantic string, isReferenced 0 (measured; they were
    // missing).  A record the order does not name keeps its place after.
    if (!entry->returnMemberOrder.empty())
    {
        const std::string prefix = entry->name + ".";
        const auto isMember = [&](const ParamDesc& d) {
            return d.direction == kCgOut && d.paramno == kInvalidIndex &&
                   d.name.compare(0, prefix.size(), prefix) == 0;
        };
        const auto first = std::find_if(params.begin(), params.end(), isMember);
        const size_t at = static_cast<size_t>(first - params.begin());
        std::vector<ParamDesc> members;
        std::vector<ParamDesc> rest;
        for (size_t k = at; k < params.size(); ++k)
            (isMember(params[k]) ? members : rest).push_back(params[k]);
        params.resize(at);
        for (const std::string& path : entry->returnMemberOrder)
        {
            const std::string name = prefix + path;
            const auto hit = std::find_if(members.begin(), members.end(),
                [&](const ParamDesc& d) { return d.name == name; });
            if (hit != members.end())
            {
                params.push_back(*hit);
                members.erase(hit);
                const std::string rowPrefix = name + "[";
                for (auto it = members.begin(); it != members.end(); )
                {
                    if (it->name.compare(0, rowPrefix.size(), rowPrefix) == 0)
                    {
                        params.push_back(*it);
                        it = members.erase(it);
                    }
                    else ++it;
                }
                continue;
            }
            // A member with a semantic the program never writes is
            // declared too, on its resource, isReferenced 0 (measured:
            // an unwritten `float4 unused : COLOR1` in a nested struct).
            for (const auto& declared : entry->returnOutputs)
            {
                if (declared.name != path) continue;
                ParamDesc d;
                d.name      = name;
                d.semantic  = rsx_cg::writtenSemantic(declared);
                d.type      = cgTypeForIRType(declared.type);
                d.var       = kCgVarying;
                d.direction = kCgOut;
                d.paramno   = kInvalidIndex;
                d.res       = vpOutputResource(toUpper(declared.semanticName), declared.semanticIndex, declared.rawSemanticName);
                d.isReferenced = 0;
                params.push_back(d);
                appendVpVaryingMatrixOutputRows(params, d, declared.type,
                                                toUpper(declared.semanticName), declared.semanticIndex,
                                                declared.rawSemanticName);
            }
            for (const auto& unwritten : entry->unwrittenImplicitOutputs)
            {
                if (unwritten.name != path) continue;
                ParamDesc d;
                d.name      = name;
                d.semantic  = std::string{};
                d.type      = cgTypeForIRType(unwritten.type);
                d.var       = kCgVarying;
                d.direction = kCgOut;
                d.paramno   = kInvalidIndex;
                d.res       = kCgUnassignedRes;
                d.isReferenced = 0;
                params.push_back(d);
                appendVpVaryingMatrixOutputRows(params, d, unwritten.type,
                                                std::string{}, 0, std::string{});
            }
        }
        params.insert(params.end(), members.begin(), members.end());
        params.insert(params.end(), rest.begin(), rest.end());
    }

    // Declared array outputs keep every element record, including unwritten
    // ones. Their raw semantic spelling is shared; only the resource advances.
    // The IR has no StoreOutput for an unwritten element and must not acquire
    // one merely to make its reflection record visible.
    for (const auto& output : entry->returnOutputs)
    {
        if (output.name.find('[') == std::string::npos) continue;
        const std::string name = entry->name + "." + output.name;
        if (std::any_of(params.begin(), params.end(),
                [&](const ParamDesc& p) { return p.name == name; })) continue;
        ParamDesc d;
        d.name = name;
        d.semantic = rsx_cg::writtenSemantic(output);
        d.type = cgTypeForIRType(output.type);
        d.var = kCgVarying;
        d.direction = kCgOut;
        d.paramno = kInvalidIndex;
        d.res = vpOutputResource(toUpper(output.semanticName), output.semanticIndex, output.rawSemanticName);
        d.isReferenced = 0;
        params.push_back(d);
    }

    // Direct scalar returns have no fieldName.  The return value is one
    // record named after the entry (measured: `float4 main_vertex(...) :
    // POSITION` declares main_vertex, POSITION, after the file-scope
    // uniforms); it used to be written only for PSIZE and CLP.  Kept
    // alongside explicit out parameters without duplicating them.
    for (const auto& block : entry->blocks)
        for (const auto& instruction : block->instructions)
        {
            const auto& in = *instruction;
            if (in.op != IROp::StoreOutput || !in.fieldName.empty()) continue;
            const auto sem = toUpper(in.semanticName);
            if (sem != "PSIZE" && sem != "CLP" && entry->returnType.baseType == IRType::Void)
                continue;
            const auto resource = vpOutputResource(sem, in.semanticIndex, in.rawSemanticName);
            bool present = false;
            for (const auto& param : params)
                if (param.direction == kCgOut && param.res == resource) present = true;
            if (present) continue;
            ParamDesc d;
            d.name = entry->name;
            d.semantic = rsx_cg::writtenSemantic(in);
            d.type = cgTypeForIRType(entry->returnType);
            d.var = kCgVarying;
            d.direction = kCgOut;
            d.paramno = kInvalidIndex;
            d.res = resource;
            params.push_back(d);
            appendVpVaryingMatrixOutputRows(params, d, entry->returnType,
                                            sem, in.semanticIndex,
                                            in.rawSemanticName);
        }

    // Unread uniforms (and a matrix's rows, named `m[k]`): declared, no
    // resource, no register, not referenced - the established compiler's record.
    for (auto& param : params)
    {
        if (param.var != kCgUniform) continue;
        std::string base = param.name;
        if (!unreadUniforms.count({base, param.paramno}))
        {
            const auto open = base.rfind('[');
            if (open == std::string::npos || base.back() != ']') continue;
            base = base.substr(0, open);
            if (!unreadUniforms.count({base, param.paramno})) continue;
        }
        param.res          = kCgUnassignedRes;
        param.resIndex     = kInvalidIndex;
        param.isReferenced = 0;
    }

    // The active backend owns the binding contract. Apply general's shared
    // resolver to every synthesized record after both entry-table paths have
    // built their names/types/defaults. Legacy keeps its existing contract.
    if (attrs.resolvedExplicitBindings) {
        // Names may be shadowed by entry parameters. The parameter number
        // distinguishes those records from the file-scope declaration.
        struct RecordBinding { std::string semantic; int reg; bool shared; bool nameOnly; };
        std::map<std::pair<std::string, uint32_t>, RecordBinding> recordBindings;
        const auto addRecords = [&](const auto& uniform, uint32_t paramno) {
            const auto* binding = explicitBindings.find(uniform.valueId);
            const bool shared = rsx_cg::samplerRecordSharedName(uniform);
            if (!binding) {
                // No C register: the allocator's register stays, only the written name is recorded.
                if (uniform.storage != StorageQualifier::Uniform || isSamplerIRType(uniform.type.baseType)) return;
                const std::string written = rsx_cg::samplerRecordSemantic(uniform);
                if (written.empty()) return;
                const int count = uniform.type.isArray() ? uniform.type.arraySize : 1;
                for (int element = 0; element < count; ++element) {
                    const std::string name = uniform.type.isArray()
                        ? rsx_cg::arrayElementName(uniform.name, element, uniform.type)
                        : uniform.name;
                    recordBindings[{name, paramno}] = {written, -1, shared, true};
                    if (uniform.type.isMatrix())
                        for (int row = 0; row < uniform.type.matrixRows; ++row)
                            recordBindings[{name + "[" + std::to_string(row) + "]", paramno}] = {written, -1, shared, true};
                }
                return;
            }
            for (size_t element = 0; element < binding->registers.size(); ++element) {
                const int base = binding->registers[element];
                const std::string name = uniform.type.isArray()
                    ? rsx_cg::arrayElementName(uniform.name, static_cast<int>(element), uniform.type)
                    : uniform.name;
                recordBindings[{name, paramno}] = {binding->semantic, base, shared, false};
                if (uniform.type.isMatrix())
                    for (int row = 0; row < uniform.type.matrixRows; ++row)
                        recordBindings[{name + "[" + std::to_string(row) + "]", paramno}] =
                            {binding->semantic, base >= 0 ? base + row : -1, shared, false};
            }
        };
        for (size_t i = 0; i < entry->parameters.size(); ++i)
            addRecords(entry->parameters[i], irParamOrdinal(entry->parameters[i], i));
        for (const auto& global : module.globals) addRecords(global, kInvalidIndex);
        for (auto& param : params) {
            if (param.var != kCgUniform || param.isSampler) continue;   // a sampler's record is complete
            // PS3_475: shared 1 only for a referenced explicit binding, also
            // on struct-flattened entries (explicit-binding-shared-reflection). Unused pins keep C<N>
            // but have UNDEFINED/no index/isRef0/isShared0.
            param.isShared = 0;
            const auto it = recordBindings.find({param.name, param.paramno});
            if (it == recordBindings.end()) continue;
            if (it->second.nameOnly) {
                param.semantic = it->second.semantic;
                param.isShared = param.isReferenced && it->second.shared ? 1u : 0u;
                continue;
            }
            const int reg = it->second.reg;
            param.semantic = it->second.semantic;
            param.resIndex = reg >= 0 ? static_cast<uint32_t>(reg) : kInvalidIndex;
            param.res = reg >= 0 ? kCgConst : kCgUnassignedRes;
            param.isReferenced = reg >= 0 ? 1u : 0u;
            param.isShared = reg >= 0 && it->second.shared ? 1u : 0u;
        }
    }

    // Array uniforms, pinned or not, retain their compiled defaults
    // too: one slice per element (per row for a matrix element).  The
    // runtime uploads these when it binds the program, so an unpatched
    // `uniform float4 L[2] = {...}` read zeros without them.
    // Ordinary scalar/matrix records already carry A2/A3's slices.
    const auto addArrayDefaults = [&params](const auto& global, uint32_t paramno) {
        if (!global.type.isArray() || global.storage != StorageQualifier::Uniform) return;
        const size_t cols = static_cast<size_t>(global.type.isMatrix()
            ? global.type.matrixCols : global.type.componentCount());
        const int rows = global.type.isMatrix() ? global.type.matrixRows : 1;
        for (int element = 0; element < global.type.arraySize; ++element)
            for (int row = 0; row < rows; ++row) {
                std::string name = rsx_cg::arrayElementName(global.name, element, global.type);
                if (global.type.isMatrix()) name += "[" + std::to_string(row) + "]";
                for (auto& param : params)
                    if (param.name == name && param.paramno == paramno)
                        param.defaultValue = uniformDefaultSlice(global,
                            (static_cast<size_t>(element) * rows + row) * cols, cols);
            }
    };
    for (size_t i = 0; i < entry->parameters.size(); ++i)
        addArrayDefaults(entry->parameters[i], irParamOrdinal(entry->parameters[i], i));
    for (const auto& global : module.globals) addArrayDefaults(global, kInvalidIndex);

    // An out struct parameter's member records sit at the parameter's place
    // in source order, before later parameters and the file-scope uniforms
    // (measured: op, o.a, o.b, ts for `out float4 op, out S o, uniform ts`).
    for (size_t k = 0; k < params.size(); ++k)
    {
        const ParamDesc d = params[k];
        if (d.direction != kCgOut || d.paramno == kInvalidIndex ||
            d.name.find('.') == std::string::npos) continue;
        size_t to = 0;
        while (to < k && (params[to].paramno <= d.paramno)) ++to;
        if (to == k) continue;
        params.erase(params.begin() + static_cast<std::ptrdiff_t>(k));
        params.insert(params.begin() + static_cast<std::ptrdiff_t>(to), d);
    }

    // ----- Append literal-pool params (one per c[N] reg the back-end
    // reserved for unique float literals).  These follow user-declared
    // params in the param table and get their own embedded 16-byte
    // default-value blocks in the strings region. -----
    for (size_t i = 0; i < attrs.literalPool.size(); ++i)
    {
        const auto& slot = attrs.literalPool[i];
        ParamDesc d;
        d.name      = "internal-constant-" + std::to_string(i);
        d.semantic  = "";
        d.type      = (slot.usedLanes == 1) ? kCgFloat1
                    : (slot.usedLanes == 2) ? kCgFloat2
                    : (slot.usedLanes == 3) ? kCgFloat3
                    :                         kCgFloat4;
        d.res       = kCgConst;
        d.var       = kCgInternalConst;
        d.direction = kCgIn;
        d.paramno   = kLiteralPoolParamno;
        d.resIndex  = slot.constReg;
        d.isReferenced = 1;
        d.isShared     = 0;
        d.isLiteralPool = true;
        d.litValues[0] = slot.values[0];
        d.litValues[1] = slot.values[1];
        d.litValues[2] = slot.values[2];
        d.litValues[3] = slot.values[3];
        params.push_back(d);
    }

    // Clip resource types describe the physical output prefix: CLP0/3 use
    // y (float2), CLP1/4 z (float3), CLP2/5 w (float4), even for scalar Cg
    // declarations. Measured with every clip alone and all six plus FOG/PSIZE.
    for (auto& param : params)
        if (param.direction == kCgOut && param.res >= kCgClp0 && param.res < kCgClp0 + 6)
            param.type = kCgFloat2 + (param.res - kCgClp0) % 3;

    if (compactCgb)
    {
        // Compact CGB mode is the runtime-facing `the established compiler -mcgb` container.
        // LevelA carries register indices, padded to 16 bytes, followed by
        // their float4 values. In particular PSIZE's implicit clamp needs it.
        std::vector<rsx_cg::CompactLeaf> leaves;
        rsx_cg::CompactArraySizes arraySizes;
        for (size_t i = 0; i < params.size(); ++i)
        {
            const auto& d = params[i];
            // A matrix is listed once, with its first register.
            const int rows = rsx_cg::matrixRowRecords(params, i);
            i += static_cast<size_t>(rows);
            if (d.name.empty() || d.direction != kCgIn || d.isLiteralPool)
                continue;
            rsx_cg::countArrayElement(arraySizes, d.paramno, d.name);
            uint32_t resource = 0;
            if (d.var == kCgVarying && d.res >= kCgAttr0 && d.res < kCgAttr0 + 16u)
                resource = d.res - kCgAttr0;
            else if (d.isSampler && d.res >= kCgTexUnit0 && d.res < kCgTexUnit0 + 4u)
                resource = d.res - kCgTexUnit0;      // hm on TEXUNIT2 -> 2
            else if (d.var == kCgUniform && !d.isSampler && d.res == kCgConst && d.resIndex < 0xFFFFu)
                resource = d.resIndex;
            else
                continue;
            if (d.isReferenced)
                leaves.push_back({d.paramno, d.name, static_cast<uint16_t>(resource), rows ? rows : 1});
        }
        const auto entries = rsx_cg::buildCompactTree(leaves, arraySizes, true);
        if (entries.empty() && !leaves.empty())
        {
            result.diagnostics.push_back("cg-container-vp: compact CGB LevelB too large");
            return result;
        }

        std::vector<uint8_t> strings;
        strings.push_back(0);
        std::vector<uint32_t> nameOffsets;
        nameOffsets.reserve(entries.size());
        for (const auto& e : entries)
        {
            nameOffsets.push_back(static_cast<uint32_t>(strings.size()));
            putString(strings, e.name);
        }

        const uint32_t ucodeSize = static_cast<uint32_t>(ucode.size() * 4u);
        if (ucodeSize > 0xFFFFu)
        {
            result.diagnostics.push_back("cg-container-vp: compact CGB ucode exceeds u16 size");
            return result;
        }

        const uint32_t constantCount = static_cast<uint32_t>(attrs.literalPool.size());
        const uint32_t constantValuesOffset = (4u + 2u * constantCount + 15u) & ~15u;
        const uint32_t levelASize = constantValuesOffset + 16u * constantCount;
        const uint32_t levelBSize = 6u
            + static_cast<uint32_t>(entries.size() * 8u)
            + static_cast<uint32_t>(strings.size());
        if (levelASize > 0xFFFFu || levelBSize > 0xFFFFu || entries.size() > 0xFFFFu)
        {
            result.diagnostics.push_back("cg-container-vp: compact CGB LevelB too large");
            return result;
        }

        auto& out = result.bytes;
        out.reserve(0x20u + ucodeSize + levelASize + levelBSize);

        put32(out, 0x43474200u);                         // "CGB\0"
        put16(out, 0);                                   // format version
        put16(out, 0);                                   // compiler version
        put16(out, static_cast<uint16_t>(ucodeSize));
        out.push_back(0);                                // vertex profile
        out.push_back(0x03);                             // LevelA | LevelB

        put16(out, static_cast<uint16_t>(attrs.attributeInputMask));
        out.push_back(static_cast<uint8_t>(attrs.registerCount));
        out.push_back(0);
        put32(out, attrs.attributeOutputMask);
        put32(out, attrs.userClipMask);
        put16(out, static_cast<uint16_t>(attrs.instructionSlot));
        put16(out, 0);
        put32(out, 0);

        for (uint32_t w : ucode) put32(out, w);

        put16(out, static_cast<uint16_t>(levelASize));
        put16(out, static_cast<uint16_t>(constantCount));
        for (const auto& slot : attrs.literalPool)
            put16(out, static_cast<uint16_t>(slot.constReg));
        while (out.size() < 0x20u + ucodeSize + constantValuesOffset)
            out.push_back(0);
        for (const auto& slot : attrs.literalPool)
            for (float value : slot.values)
            {
                uint32_t bits;
                std::memcpy(&bits, &value, sizeof(bits));
                put32(out, bits);
            }
        while (out.size() < 0x20u + ucodeSize + levelASize)
            out.push_back(0);

        put16(out, static_cast<uint16_t>(levelBSize));
        put16(out, static_cast<uint16_t>(entries.size()));
        put16(out, 0);                                   // FP resource offset count
        for (size_t i = 0; i < entries.size(); ++i)
        {
            put32(out, nameOffsets[i]);
            put16(out, entries[i].parent);
            put16(out, entries[i].resource);
        }
        out.insert(out.end(), strings.begin(), strings.end());

        result.ok = true;
        return result;
    }

    // `: TEXUNITn` on a struct entry parameter: every member record shows
    // the struct's spelling unless it carries one of its own (measured:
    // mdapt's PASSPREV4.video_size ... .texture all read TEXUNIT1).
    if (entry)
        for (size_t i = 0; i < entry->parameters.size(); ++i)
        {
            const auto& sp = entry->parameters[i];
            if (sp.structRecordSemantic.empty()) continue;
            const std::string prefix = sp.name + ".";
            const uint32_t ordinal = irParamOrdinal(sp, i);
            for (auto& d : params)
                if (d.paramno == ordinal && d.semantic.empty() &&
                    d.name.compare(0, prefix.size(), prefix) == 0)
                    d.semantic = sp.structRecordSemantic;
        }

    // ----- Strings region: per-param, semantic\0 then name\0.
    // Literal-pool params interleave a 16-byte float[4] block between
    // the prior strings and the param's own name string (the established compiler lays
    // it out exactly like that — defaultValue points at the floats,
    // nameOffset points at the trailing name). -----
    const uint32_t headerSize     = 0x20u;
    const uint32_t paramTableSize = static_cast<uint32_t>(params.size() * 48u);
    const uint32_t stringsStart   = headerSize + paramTableSize;

    std::vector<uint8_t> stringsBlob;
    struct StringSlots { uint32_t semanticOffset = 0; uint32_t nameOffset = 0; };
    std::vector<StringSlots> slots(params.size());

    auto padBlobTo = [&](size_t alignment)
    {
        while (stringsBlob.size() % alignment) stringsBlob.push_back(0);
    };

    for (size_t i = 0; i < params.size(); ++i)
    {
        if (params[i].isLiteralPool)
        {
            // Pad to 16-byte alignment, emit float[4] block, point
            // defaultValueOffset at it.  The 16-byte alignment is what
            // the established compiler uses; without it the runtime's load step picks
            // up garbage from the prior string's tail.
            padBlobTo(16);
            params[i].defaultValueOffset =
                stringsStart + static_cast<uint32_t>(stringsBlob.size());
            for (int j = 0; j < 4; ++j)
            {
                uint32_t bits;
                std::memcpy(&bits, &params[i].litValues[j], sizeof(bits));
                stringsBlob.push_back(static_cast<uint8_t>((bits >> 24) & 0xFF));
                stringsBlob.push_back(static_cast<uint8_t>((bits >> 16) & 0xFF));
                stringsBlob.push_back(static_cast<uint8_t>((bits >>  8) & 0xFF));
                stringsBlob.push_back(static_cast<uint8_t>((bits >>  0) & 0xFF));
            }
        }
        if (!params[i].semantic.empty())
        {
            slots[i].semanticOffset =
                stringsStart + static_cast<uint32_t>(stringsBlob.size());
            putString(stringsBlob, params[i].semantic);
        }
        if (!params[i].isLiteralPool && !params[i].defaultValue.empty())
        {
            // Same 16-byte float[4] block as the literal pool, after the
            // semantic and before the name - see the measurement on
            // ParamDesc::defaultValue.  Four floats always, zero-padded
            // above the declared component count.
            padBlobTo(16);
            params[i].defaultValueOffset =
                stringsStart + static_cast<uint32_t>(stringsBlob.size());
            for (int j = 0; j < 4; ++j)
            {
                const float v =
                    (static_cast<size_t>(j) < params[i].defaultValue.size())
                        ? params[i].defaultValue[static_cast<size_t>(j)]
                        : 0.0f;
                uint32_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                stringsBlob.push_back(static_cast<uint8_t>((bits >> 24) & 0xFF));
                stringsBlob.push_back(static_cast<uint8_t>((bits >> 16) & 0xFF));
                stringsBlob.push_back(static_cast<uint8_t>((bits >>  8) & 0xFF));
                stringsBlob.push_back(static_cast<uint8_t>((bits >>  0) & 0xFF));
            }
        }
        if (!params[i].name.empty())
        {
            slots[i].nameOffset =
                stringsStart + static_cast<uint32_t>(stringsBlob.size());
            putString(stringsBlob, params[i].name);
        }
    }

    const uint32_t stringsEndUnpadded =
        stringsStart + static_cast<uint32_t>(stringsBlob.size());
    const uint32_t programOffset = align16(stringsEndUnpadded);

    // CgBinaryVertexProgram subtype = 24 bytes content; pad to 16.
    constexpr uint32_t programSubtypeBytes = 24u;
    const uint32_t ucodeOffset =
        align16(programOffset + programSubtypeBytes);

    const uint32_t ucodeSize = static_cast<uint32_t>(ucode.size() * 4u);
    const uint32_t totalSize = ucodeOffset + ucodeSize;

    auto& out = result.bytes;
    out.reserve(totalSize);

    // Header.
    put32(out, kProfileVpRsx);
    put32(out, kBinaryFormatRevision);
    put32(out, totalSize);
    put32(out, static_cast<uint32_t>(params.size()));
    put32(out, headerSize);
    put32(out, programOffset);
    put32(out, ucodeSize);
    put32(out, ucodeOffset);

    // Parameter table.
    for (size_t i = 0; i < params.size(); ++i)
    {
        const auto& d = params[i];
        put32(out, d.type);
        put32(out, d.res);
        put32(out, d.var);
        put32(out, d.resIndex);
        put32(out, slots[i].nameOffset);
        put32(out, d.defaultValueOffset);    // 0 unless this is a literal-pool entry
        put32(out, 0);                       // embeddedConst
        put32(out, slots[i].semanticOffset);
        put32(out, d.direction);
        put32(out, d.paramno);
        put32(out, d.isReferenced);
        put32(out, d.isShared);
    }

    // Strings + padding.
    out.insert(out.end(), stringsBlob.begin(), stringsBlob.end());
    padTo(out, 16);

    // CgBinaryVertexProgram subtype.
    put32(out, static_cast<uint32_t>(ucode.size() / 4));     // instructionCount
    put32(out, attrs.instructionSlot);
    put32(out, attrs.registerCount);
    put32(out, attrs.attributeInputMask);
    put32(out, attrs.attributeOutputMask);
    put32(out, attrs.userClipMask);
    padTo(out, 16);

    // ucode (big-endian raw words).
    for (uint32_t w : ucode) put32(out, w);

    if (out.size() != totalSize)
    {
        result.diagnostics.push_back(
            "cg-container-vp: emitted " + std::to_string(out.size()) +
            " bytes, expected " + std::to_string(totalSize));
        return result;
    }

    result.ok = true;
    return result;
}

VpContainerResult emitVertexContainer(
    const IRModule&              module,
    const std::string&           entryName,
    const std::vector<uint32_t>& ucode,
    const nv40::VpAttributes&    attrs)
{
    return emitVertexContainerImpl(module, entryName, ucode, attrs, false);
}

VpContainerResult emitVertexCompactCgb(
    const IRModule&              module,
    const std::string&           entryName,
    const std::vector<uint32_t>& ucode,
    const nv40::VpAttributes&    attrs)
{
    return emitVertexContainerImpl(module, entryName, ucode, attrs, true);
}

}  // namespace cg_container
