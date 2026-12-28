/*
 * .fpo (CgBinaryProgram + CgBinaryFragmentProgram) emitter.
 *
 * Layout (offsets in the resulting blob, big-endian throughout):
 *
 *   0x00  CgBinaryProgram header (32 bytes — see cgBinary.h)
 *   0x20  CgBinaryParameter[parameterCount] (48 bytes each)
 *         (immediately after the header — the established compiler lays
 *          this out contiguously without any pad, parameterArray = 0x20)
 *   <X>   string region (zero-terminated names + semantics, in
 *         per-parameter declaration order: emit semantic, then name).
 *         Padded with NUL bytes so the next section starts at a
 *         16-byte boundary.
 *   <Y>   CgBinaryFragmentProgram subtype (22 bytes content +
 *         padding to a 16-byte boundary).
 *   <Z>   raw ucode (16-byte aligned).
 *
 * Strings are NOT deduplicated — the established compiler emits a fresh
 * copy of each semantic + name per parameter, even when two parameters
 * share the same semantic ("COLOR" appears twice in identity_f.fpo).
 *
 * Resource codes (CGresource enum, from cg_bindlocations.h):
 *   - FP COLOR / COLOR0 → CG_COLOR0  = 2757 = 0x0ac5
 *   - FP TEXCOORDn      → CG_TEXCOORD0 + n = 3220+n = 0x0c94+n
 *   - FP sampler        → CG_TEXUNIT0 + n  = 2048+n = 0x0800+n
 *
 * CGtype values (from cg_datatypes.h, indexed from CG_TYPE_START_ENUM=1024):
 *   - CG_FLOAT2    = 1046 = 0x0416
 *   - CG_FLOAT3    = 1047 = 0x0417
 *   - CG_FLOAT4    = 1048 = 0x0418
 *   - CG_FLOAT4x4  = 1064 = 0x0428
 *   - CG_SAMPLER2D = 1066 = 0x042a
 *
 * CGenum (from cg_enums.h):
 *   - CG_IN      = 4097 = 0x1001
 *   - CG_OUT     = 4098 = 0x1002
 *   - CG_VARYING = 4101 = 0x1005
 *   - CG_UNIFORM = 4102 = 0x1006
 */

#include "cg_container_fp.h"
#include "nv40/nv40_emit.h"
#include "array_uniforms.h"
#include "compact_parameter_tree.h"
#include "fp_sampler_bindings.h"
#include "uniform_bindings.h"

#include "ir.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <set>
#include <unordered_map>

namespace cg_container
{

namespace
{

constexpr uint32_t kProfileFpRsx           = 0x00001b5cu;
constexpr uint32_t kBinaryFormatRevision   = 6u;
constexpr uint32_t kCgIn                   = 0x00001001u;
constexpr uint32_t kCgOut                  = 0x00001002u;
constexpr uint32_t kCgInOut                = 0x00001003u;
constexpr uint32_t kCgVarying              = 0x00001005u;
constexpr uint32_t kCgUniform              = 0x00001006u;
constexpr uint32_t kInvalidIndex           = 0xFFFFFFFFu;

// CGresource bind locations.
constexpr uint32_t kCgTexUnit0   = 2048u;  // 0x0800
constexpr uint32_t kCgWPos       = 2373u;  // 0x0945  (FP WPOS semantic, CG_WPOS, sdk/include/Cg/NV/cg_bindlocations.h:69)
constexpr uint32_t kCgColor0     = 2757u;  // 0x0ac5  (FP COLOR semantic)
constexpr uint32_t kCgUnassignedRes = 3256u;  // 0x0cb8: declared, no register
constexpr uint32_t kCgDepth0     = 2933u;  // 0x0b75  (FP DEPTH semantic)
constexpr uint32_t kCgTexCoord0  = 3220u;  // 0x0c94

// CG_UNDEFINED = 3256 = 0x0cb8 — the established compiler uses this resource code for
// two cases: (1) FP uniforms without a specific binding, (2) the
// synthetic `$kill_NNNN` parameters emitted by #pragma alphakill.
// The runtime distinguishes via var / direction / embeddedConst.
constexpr uint32_t kCgUndefined  = 3256u;  // 0x0cb8
constexpr uint32_t kCgConst      = 2178u;  // CG_C for an explicitly bound uniform
constexpr uint32_t kCgKillMarker = kCgUndefined;  // alphakill is res=UNDEFINED too

// CGtype values.
constexpr uint32_t kCgFloat       = 1045u;
constexpr uint32_t kCgFloat2      = 1046u;
constexpr uint32_t kCgFloat3      = 1047u;
constexpr uint32_t kCgFloat4      = 1048u;
constexpr uint32_t kCgFloat1      = 1091u;  // one-column matrix row, not scalar CG_FLOAT
constexpr uint32_t kCgFloat2x2    = 1054u;
constexpr uint32_t kCgFloat3x3    = 1059u;
constexpr uint32_t kCgFloat4x4    = 1064u;
constexpr uint32_t kCgSampler1D   = 1065u;
constexpr uint32_t kCgSampler2D   = 1066u;
constexpr uint32_t kCgSampler3D   = 1067u;
constexpr uint32_t kCgSamplerRect = 1068u;
constexpr uint32_t kCgSamplerCube = 1069u;

std::string toUpper(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::toupper(c); });
    return s;
}

// Round a byte offset up to a 16-byte boundary.
inline uint32_t align16(uint32_t v) { return (v + 15u) & ~15u; }

// Big-endian writers.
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

// Map an IR type to a CGtype enum value.  Only the subset we currently
// support is mapped; the rest will be filled in as more shaders need
// them.
uint32_t cgTypeForIRType(const IRTypeInfo& t)
{
    // Native reflection keeps generic sampler declarations as CG_SAMPLER2D;
    // overload identity and the supported fetch dimension remain separate.
    if (t.baseType == IRType::SamplerGeneric) return kCgSampler2D;
    if (t.baseType == IRType::Sampler1D)   return kCgSampler1D;
    if (t.baseType == IRType::Sampler2D)   return kCgSampler2D;
    if (t.baseType == IRType::Sampler3D)   return kCgSampler3D;
    if (t.baseType == IRType::SamplerRect) return kCgSamplerRect;
    if (t.baseType == IRType::SamplerCube) return kCgSamplerCube;
    if (t.isMatrix()) {
        // CGtype packs every RxC shape as kCgFloat1x1 + (rows-1)*4 + (cols-1)
        // (2x2 = 1054, 3x3 = 1059, 3x4 = 1060, 4x3 = 1063, 4x4 = 1064); the
        // established compiler records half matrices with the float codes in FP
        // (measured 2026-09-15, rectangular-matrices: half3x4 B -> 1060, rows 1048).
        if (t.matrixRows >= 1 && t.matrixRows <= 4 && t.matrixCols >= 1 && t.matrixCols <= 4)
            return kCgFloat4x4 - 15u + (t.matrixRows - 1) * 4u + (t.matrixCols - 1);
    }
    switch (t.baseType)
    {
    case IRType::Float32: return kCgFloat;
    // A `half` scalar is recorded as FLOAT by the established compiler (measured:
    // `uniform half u_w` -> CGtype 1045, `half u_w[3]` elements 1045,
    // `half4 u_h[3]` elements 1048); this returned 0 for it, so every
    // half scalar uniform's record carried no type at all.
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

// FP semantic → CGresource code.  Returns 0 when the semantic doesn't
// map (uniform parameters, etc.).
uint32_t fpResourceFor(const std::string& semUpper, int semIndex)
{
    // The established compiler canonicalises COL to COLOR (2757..2760 family), confirmed
    // on the established compiler for both inputs and outputs.  Fragment MRT supports up to 4 targets
    // (indices 0..3: 2757..2760, fragment-colour-reflection).  Indices > 3 are refused by the
    // established compiler (error C5102) and by our lowering only on the output side
    // (nv40_general_lowering.cpp:742); our compiler accepts them as inputs.
    // 0 is the deliberate choice for an out-of-range index with no
    // reference-defined bind location.
    if (semUpper == "COLOR" || semUpper == "COL")
    {
        if (semIndex >= 0 && semIndex <= 3)
            return kCgColor0 + static_cast<uint32_t>(semIndex);
        return 0;
    }
    // DIFFUSE and SPECULAR are accepted by our frontend as legacy aliases mapping
    // to COLOR0/COLOR1 (2757/2758); the established compiler refuses them in fragment profile
    // (error C5108: unknown semantics).  Tracked under leniency card unknown-semantic-leniency.
    // An indexed DIFFUSE1 stays unmapped (0).
    if (semUpper == "DIFFUSE"  && semIndex == 0) return kCgColor0;
    if (semUpper == "SPECULAR" && semIndex == 0) return kCgColor0 + 1;
    if (semUpper == "TEXCOORD" || semUpper == "TEX")
        return kCgTexCoord0 + semIndex;
    // The fragment DEPTH output.  Ours left this at 0, which the
    // established compiler disassembler prints as '???'; measured against the
    // established compiler on a `float depth : DEPTH` fixture, it is CG_DEPTH0
    // (fragment-depth-export).  Only DEPTH0 exists — there is one depth output.
    if ((semUpper == "DEPTH" || semUpper == "DEPTH0") && semIndex == 0)
        return kCgDepth0;
    // Fragment WPOS varying input (fragment-wpos-reflection).  Matches CG_WPOS = 2373
    // per sdk/include/Cg/NV/cg_bindlocations.h:69 and confirmed against
    // reference ShowDepth_frag.reference.bin inputs.wPos.
    // Index 0 only (WPOS is unindexed).
    if (semUpper == "WPOS" && semIndex == 0)
        return kCgWPos;
    // Fragment FOG and FACE inputs, measured on unread struct members:
    // FOG records CG_FOGCOORD (3156) and FACE records 2199 (the SSA bind
    // location in cg_bindlocations.h).
    if ((semUpper == "FOG" || semUpper == "FOGC") && semIndex == 0)
        return 3156u;
    // FOGFRAC (the fog register's Y lane) records the same CG_FOGCOORD
    // (measured: the SDK fw_fog's `float fogparam : FOGFRAC`).
    if (semUpper == "FOGFRAC" && semIndex == 0)
        return 3156u;
    if (semUpper == "FACE" && semIndex == 0)
        return 2199u;
    return 0;
}

// The same for an input: an index past the last colour or texture coordinate
// names no register, nor does a vertex attribute (measured).
uint32_t fpInputResource(const std::string& semUpper, int semIndex)
{
    const bool color = semUpper == "COLOR" || semUpper == "COL";
    const bool coord = semUpper == "TEXCOORD" || semUpper == "TEX";
    if (semUpper == "ATTR" || (color && semIndex > 1) || (coord && semIndex > 9)) return kCgUndefined;
    return fpResourceFor(semUpper, semIndex);
}

// The established compiler records the DEPTH output parameter's CGtype as FLOAT3,
// not the FLOAT the Cg source declares (measured: type 0x0417 where we
// emitted 0x0415).  Byte identity depends on reproducing it, so it is
// recorded here rather than normalised away.
bool isFpDepthOutput(const std::string& semUpper, int semIndex)
{
    return (semUpper == "DEPTH" || semUpper == "DEPTH0") && semIndex == 0;
}

}  // namespace

ContainerResult emitFragmentContainerImpl(
    const IRModule&              module,
    const std::string&           entryName,
    const std::vector<uint32_t>& ucode,
    const nv40::FpAttributes&    attrs,
    const ContainerOptions&      opts,
    bool                         compactCgb)
{
    ContainerResult result;

    // Find entry function.
    const IRFunction* entry = nullptr;
    for (const auto& fn : module.functions)
    {
        if (fn && fn->name == entryName) { entry = fn.get(); break; }
    }
    if (!entry)
    {
        result.diagnostics.push_back(
            "cg-container-fp: entry '" + entryName + "' not in IR module");
        return result;
    }

    // ----- Parameter table description.  Same iteration order as
    // the established compiler: shader entry parameters, in declaration order. -----
    struct ParamDesc
    {
        std::string name;
        std::string semantic;
        uint32_t    type;
        uint32_t    res;
        uint32_t    var;
        uint32_t    direction;
        uint32_t    paramno;
        uint32_t    isReferenced = 0;
        uint32_t    resIndex = kInvalidIndex;
        uint32_t    isShared = 0;
        // Set by the FP-uniform pass below.  When non-empty, the
        // string-region layout emits a CgBinaryEmbeddedConstant
        // record right after the semantic (or at the start of the
        // param's slot if no semantic) and writes its offset into
        // the param entry's embeddedConst field.
        std::vector<uint32_t> embeddedConstUcodeOffsets;
        // Compiled default value of an initialised file-scope uniform.
        // When non-empty the string-region layout emits a 16-byte
        // float[4] block (zero-padded above the declared component
        // count) between the semantic string and the embedded-constant
        // record, and writes its offset into the param entry's
        // defaultValue field.  Measured against the established compiler on
        // `uniform float4 light : C3 = {1,2,3,4}`: semantic 'C3' at
        // 0xc3, default block at 0xd0, embeddedConst at 0xe0, name
        // 'light' at 0xe8 (uniform-default-records).
        std::vector<float> defaultValue;
    };

    std::vector<ParamDesc> params;
    params.reserve(entry->parameters.size());

    // A matrix uniform is referenced as a whole: when the program reads any
    // row, the established compiler marks the parent record and every row referenced,
    // and none of them when it reads no row (measured: `M[1] * t` marks M and
    // M[0..3]; an unread float4x4 is all 0).  Applied to the parent and the
    // `rows` row records just pushed.
    const auto markMatrixReferenced = [](std::vector<ParamDesc>& ps, size_t rows) {
        const auto first = ps.end() - static_cast<std::ptrdiff_t>(rows + 1);
        const bool any = std::any_of(first + 1, ps.end(),
                                     [](const ParamDesc& d) { return d.isReferenced != 0; });
        for (auto it = first; it != ps.end(); ++it)
            it->isReferenced = any ? 1u : 0u;
    };

    const auto samplerLayout = rsx_cg::buildFpSamplerLayout(module, *entry);
    if (!samplerLayout.diagnostics.empty()) {
        result.diagnostics = samplerLayout.diagnostics;
        return result;
    }
    for (size_t i = 0; i < entry->parameters.size(); ++i)
    {
        const auto& p = entry->parameters[i];

        // A void-typed parameter is the IR builder's placeholder for a
        // collapsed entry-point STRUCT: the real inputs live on the
        // LoadAttribute instructions (structParamName + fieldName +
        // semantic), exactly as in the VP writer's synthesis.  Emitting
        // the placeholder raw produced '???: input: in.UNDEFINED: ???'
        // rows - 43 of the 51 metadata defects the split instrument
        // found.  Synthesize one entry per distinct loaded field
        // instead, then lay them out in STRUCT order with the unread
        // members between them (p.inputMembers): the established compiler declares
        // every member, an unread one with isReferenced 0, its semantic's
        // resource, or 0xcb8 and no semantic string when it has none
        // (measured).  An unread POSITION member is not declared at all in
        // a fragment program.  Without a member list the loaded members
        // stay in first-use order.
        if (p.type.baseType == IRType::Void)
        {
            const auto appendFpVaryingMatrixRows =
                [](std::vector<ParamDesc>& dst, const ParamDesc& parent,
                   const IRTypeInfo& matType, const std::string& semUpper,
                   int baseSemIdx, bool unassigned) {
                    if (!matType.isMatrix() || matType.isArray()) return;
                    const int rows = std::max(1, matType.matrixRows);
                    const int cols = std::max(1, matType.matrixCols);
                    const IRTypeInfo rowType = (cols == 2) ? IRTypeInfo::Float2()
                                             : (cols == 3) ? IRTypeInfo::Float3()
                                                           : IRTypeInfo::Float4();
                    const uint32_t cgRowType = (cols == 1) ? kCgFloat1 : cgTypeForIRType(rowType);
                    const bool repeated = (semUpper == "FOG" || semUpper == "FOGC" ||
                                           semUpper == "FOGFRAC" || semUpper == "WPOS" ||
                                           semUpper == "POSITION" || semUpper == "FACE" ||
                                           semUpper == "DIFFUSE" || semUpper == "SPECULAR");
                    for (int r = 0; r < rows; ++r)
                    {
                        ParamDesc row = parent;
                        row.name = rsx_cg::arrayElementName(parent.name, r);
                        row.type = cgRowType;
                        row.res  = unassigned
                                       ? kCgUndefined
                                       : fpInputResource(semUpper, baseSemIdx + (repeated ? 0 : r));
                        dst.push_back(row);
                    }
                };
            struct LoadedMatrixMeta {
                IRTypeInfo type;
                std::string semUpper;
                int semIndex = 0;
            };
            std::unordered_map<std::string, LoadedMatrixMeta> loadedMatrixMeta;
            const size_t firstLoaded = params.size();
            std::set<std::string> seenFields;
            for (const auto& blockPtr : entry->blocks)
            {
                if (!blockPtr) continue;
                for (const auto& instPtr : blockPtr->instructions)
                {
                    if (!instPtr) continue;
                    const IRInstruction& in = *instPtr;
                    if (in.op != IROp::LoadAttribute &&
                        in.op != IROp::LoadVarying)
                        continue;
                    // Scope the walk to THIS placeholder's struct:
                    // with two struct params, an unfiltered walk
                    // would emit every field under both paramnos.
                    if (in.structParamName != p.name)
                        continue;
                    const std::string key =
                        in.structParamName + "." + in.fieldName;
                    if (in.fieldName.empty() || !seenFields.insert(key).second)
                        continue;
                    ParamDesc fd;
                    fd.name      = (!in.structParamName.empty()
                                        ? in.structParamName + "."
                                        : std::string{})
                                 + in.fieldName;
                    // A member bound by the implicit-TEXCOORD rule carries the
                    // resource but no semantic string, as a bare parameter does.
                    fd.semantic  = in.inferredSemantic ? std::string{}
                                 : in.rawSemanticName.empty()
                                       ? in.semanticName
                                       : in.rawSemanticName;
                    fd.type      = cgTypeForIRType(in.resultType);
                    fd.var       = kCgVarying;
                    fd.direction = kCgIn;
                    fd.paramno   = irParamOrdinal(entry->parameters[i], i);
                    fd.res       = fpInputResource(toUpper(in.semanticName),
                                                 in.semanticIndex);
                    fd.isReferenced = 1;
                    params.push_back(fd);
                    if (in.resultType.isMatrix() && !in.resultType.isArray())
                    {
                        loadedMatrixMeta[fd.name] = {
                            in.resultType, toUpper(in.semanticName), in.semanticIndex};
                    }
                }
            }
            if (p.inputMembers.empty())
            {
                if (!loadedMatrixMeta.empty())
                {
                    std::vector<ParamDesc> expanded;
                    expanded.reserve(params.size() - firstLoaded);
                    for (size_t k = firstLoaded; k < params.size(); ++k)
                    {
                        expanded.push_back(params[k]);
                        const auto mit = loadedMatrixMeta.find(params[k].name);
                        if (mit != loadedMatrixMeta.end())
                            appendFpVaryingMatrixRows(expanded, params[k], mit->second.type,
                                                      mit->second.semUpper, mit->second.semIndex, false);
                    }
                    params.resize(firstLoaded);
                    params.insert(params.end(), expanded.begin(), expanded.end());
                }
                continue;
            }

            std::vector<ParamDesc> loaded(params.begin() + static_cast<std::ptrdiff_t>(firstLoaded),
                                          params.end());
            params.resize(firstLoaded);
            const uint32_t paramno = irParamOrdinal(entry->parameters[i], i);
            for (const auto& m : p.inputMembers)
            {
                const std::string name = p.name + "." + m.path;
                if (m.uniform)
                {
                    // Bound as its own parameter ahead of this placeholder;
                    // move its record into the member's place.
                    for (size_t k = 0; k < params.size(); ++k)
                    {
                        if (params[k].name != name || params[k].paramno != paramno) continue;
                        ParamDesc moved = params[k];
                        params.erase(params.begin() + static_cast<std::ptrdiff_t>(k));
                        params.push_back(moved);
                        break;
                    }
                    continue;
                }
                const auto hit = std::find_if(loaded.begin(), loaded.end(),
                    [&](const ParamDesc& d) { return d.name == name; });
                if (hit != loaded.end())
                {
                    ParamDesc parent = *hit;
                    params.push_back(parent);
                    const auto mit = loadedMatrixMeta.find(name);
                    if (mit != loadedMatrixMeta.end())
                        appendFpVaryingMatrixRows(params, parent, mit->second.type,
                                                  mit->second.semUpper, mit->second.semIndex, false);
                    loaded.erase(hit);
                    continue;
                }
                if (!m.inferredSemantic && toUpper(m.semanticName) == "POSITION")
                    continue;
                ParamDesc fd;
                fd.name      = name;
                fd.semantic  = m.inferredSemantic ? std::string{}
                             : m.rawSemanticName.empty() ? m.semanticName : m.rawSemanticName;
                fd.type      = cgTypeForIRType(m.type);
                fd.var       = kCgVarying;
                fd.direction = kCgIn;
                fd.paramno   = paramno;
                fd.res       = m.inferredSemantic
                                   ? kCgUndefined
                                   : fpInputResource(toUpper(m.semanticName), m.semanticIndex);
                fd.isReferenced = 0;
                params.push_back(fd);
                appendFpVaryingMatrixRows(params, fd, m.type, toUpper(m.semanticName),
                                          m.semanticIndex, m.inferredSemantic);
            }
            // A load the member list does not name keeps its record.
            for (const auto& rem : loaded)
            {
                params.push_back(rem);
                const auto mit = loadedMatrixMeta.find(rem.name);
                if (mit != loadedMatrixMeta.end())
                    appendFpVaryingMatrixRows(params, rem, mit->second.type,
                                              mit->second.semUpper, mit->second.semIndex, false);
            }
            continue;
        }

        // An ARRAY uniform parameter is one record PER ELEMENT, named
        // `name[k]`, typed as the element, all sharing the parameter's
        // source ordinal as paramno, declared whether used or not; a used
        // element carries its own inline-const relocation offsets and
        // isReferenced.  Its slots come from the shared rule, so the
        // lowering's sources, the emitter's seeding and these records
        // count the same way (array_uniforms.h, constant-uniform-array-index).
        if (p.storage == StorageQualifier::Uniform && p.type.isArray())
        {
            const unsigned base  = rsx_cg::fpParameterSlotBases(*entry)[i];
            const unsigned count = rsx_cg::fpUniformSlotCount(p.type);
            for (unsigned k = 0; k < count; ++k)
            {
                ParamDesc e;
                e.name      = rsx_cg::arrayElementName(p.name, static_cast<int>(k), p.type);
                e.semantic  = std::string{};
                e.type      = cgTypeForIRType(p.type);
                e.paramno   = irParamOrdinal(entry->parameters[i], i);
                e.res       = kCgUndefined;
                e.var       = kCgUniform;
                e.direction = kCgIn;
                if (isSamplerIRType(p.type.baseType)) {
                    const int unit = samplerLayout.arrayUnit(p.valueId, k);
                    e.semantic = rsx_cg::samplerRecordSemantic(p);
                    e.res = unit < 0 ? kCgUndefined : kCgTexUnit0 + unit;
                    e.isReferenced = samplerLayout.arrayElementUsed(p.valueId, k) ? 1u : 0u;
                    e.isShared = rsx_cg::samplerRecordShared(p, e.isReferenced != 0);
                    params.push_back(e);
                    continue;
                }
                for (const auto& eu : attrs.embeddedUniforms)
                {
                    if (eu.entryParamIndex == base + k)
                    {
                        e.embeddedConstUcodeOffsets = eu.ucodeByteOffsets;
                        break;
                    }
                }
                e.isReferenced = e.embeddedConstUcodeOffsets.empty() ? 0u : 1u;
                // One default for each element, referenced or not, as for a
                // file-scope array.
                const size_t cols = static_cast<size_t>(p.type.isMatrix()
                    ? p.type.matrixCols : p.type.componentCount());
                if (p.initialValue.size() >= (k + 1) * cols)
                    e.defaultValue.assign(
                        p.initialValue.begin() + static_cast<std::ptrdiff_t>(k * cols),
                        p.initialValue.begin() + static_cast<std::ptrdiff_t>((k + 1) * cols));
                params.push_back(e);
            }
            continue;
        }

        // A varying ARRAY input is one record per element, `name[k]`, each
        // on its own semantic slot with the declared semantic string,
        // referenced when its element is loaded (measured: `float4 arr[2] :
        // TEXCOORD4` declares arr[0] on TEXCOORD4 and arr[1] on TEXCOORD5).
        if (p.storage != StorageQualifier::Uniform && p.storage != StorageQualifier::Out &&
            p.storage != StorageQualifier::InOut && p.type.isArray() && !p.type.isMatrix() &&
            !isSamplerIRType(p.type.baseType))
        {
            IRTypeInfo elementType = p.type;
            elementType.arraySize = 0;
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
                e.semantic  = p.inferredSemantic ? std::string{}
                            : p.rawSemanticName.empty() ? p.semanticName : p.rawSemanticName;
                e.type      = cgTypeForIRType(elementType);
                e.var       = kCgVarying;
                e.direction = kCgIn;
                e.paramno   = irParamOrdinal(entry->parameters[i], i);
                const std::string semUpper = toUpper(p.semanticName);
                const bool repeated = semUpper == "FOG" || semUpper == "FOGC";
                e.res       = fpInputResource(semUpper, p.semanticIndex + (repeated ? 0 : k));
                if (p.inferredSemantic)
                {
                    const int slot = k < static_cast<int>(p.elementSlots.size()) ? p.elementSlots[k] : -1;
                    e.res = slot < 0 ? kCgUndefined : fpInputResource(semUpper, slot);
                }
                e.isReferenced = loaded ? 1u : 0u;
                params.push_back(e);
            }
            continue;
        }

        if (p.storage == StorageQualifier::Uniform && p.type.isMatrix())
        {
            const unsigned base = rsx_cg::fpParameterSlotBases(*entry)[i];
            const int rows = std::max(1, p.type.matrixRows);
            const int cols = std::max(1, p.type.matrixCols);
            IRTypeInfo rowType = (cols == 2) ? IRTypeInfo::Float2() :
                                 (cols == 3) ? IRTypeInfo::Float3() : IRTypeInfo::Float4();

            ParamDesc parent;
            parent.name = p.name;
            parent.semantic = std::string{};
            parent.type = cgTypeForIRType(p.type);
            parent.paramno = irParamOrdinal(entry->parameters[i], i);
            parent.res = kCgUndefined;
            parent.var = kCgUniform;
            parent.direction = kCgIn;
            parent.isReferenced = 1;
            params.push_back(parent);

            for (int k = 0; k < rows; ++k)
            {
                ParamDesc e;
                e.name = rsx_cg::arrayElementName(p.name, k, p.type);
                e.semantic = std::string{};
                e.type = cols == 1 ? kCgFloat1 : cgTypeForIRType(rowType);
                e.paramno = irParamOrdinal(entry->parameters[i], i);
                e.res = kCgUndefined;
                e.var = kCgUniform;
                e.direction = kCgIn;
                for (const auto& eu : attrs.embeddedUniforms)
                {
                    if (eu.entryParamIndex == base + static_cast<unsigned>(k))
                    {
                        e.embeddedConstUcodeOffsets = eu.ucodeByteOffsets;
                        break;
                    }
                }
                e.isReferenced = e.embeddedConstUcodeOffsets.empty() ? 0u : 1u;
                // A matrix ENTRY PARAMETER's default lives on the rows, the
                // same rule a file-scope matrix follows: the parent's block
                // stays 0 and each row carries its own columns, zero-padded.
                // Measured on `uniform float3x3 M = float3x3(1..9)`: rows at
                // 336/368/400 holding [1,2,3,0] [4,5,6,0] [7,8,9,0]
                // (uniform-default-records A1; found in review, which also found that we
                // accepted this shape and computed with ZERO rows).
                if (!p.initialValue.empty() &&
                    p.initialValue.size() >=
                        static_cast<size_t>(k + 1) * static_cast<size_t>(cols))
                {
                    e.defaultValue.assign(
                        p.initialValue.begin() +
                            static_cast<std::ptrdiff_t>(
                                static_cast<size_t>(k) * static_cast<size_t>(cols)),
                        p.initialValue.begin() +
                            static_cast<std::ptrdiff_t>(
                                static_cast<size_t>(k + 1) * static_cast<size_t>(cols)));
                }
                params.push_back(e);
            }
            markMatrixReferenced(params, static_cast<size_t>(rows));
            continue;
        }

        // A POSITION input is not visible to a fragment program: the
        // established compiler does not declare it, and the parameters after it keep
        // their source ordinals (measured: `float4 pos : POSITION, float2
        // tc : TEXCOORD0` declares only tc, paramno 1).
        if (p.storage != StorageQualifier::Uniform && p.storage != StorageQualifier::Out &&
            p.storage != StorageQualifier::InOut && !p.inferredSemantic &&
            toUpper(p.semanticName) == "POSITION")
            continue;

        ParamDesc d;
        d.name      = p.name;
        // Preserve original source spelling — the established compiler stores "TEXCOORD0"
        // when the user wrote "TEXCOORD0", and "TEXCOORD" when they wrote
        // "TEXCOORD".  Falls back to the bare name if the front-end
        // didn't capture the raw form.
        // Suppress the semantic string when the front-end inferred the
        // binding from an unbound entry-point param: the .fpo carries
        // the resource code (e.g. TEXCOORD0 → 0x0c94) but writes a zero
        // semantic-string offset, matching the established compiler.
        d.semantic  = p.inferredSemantic
                        ? std::string{}
                        : (!p.bracketText.empty() ? p.semanticName + "[" + std::to_string(std::stoi(p.bracketText, nullptr, 0)) + "]"
                                                   : (p.rawSemanticName.empty() ? p.semanticName : p.rawSemanticName));
        d.type      = cgTypeForIRType(p.type);
        if (p.storage == StorageQualifier::Out &&
            isFpDepthOutput(toUpper(p.semanticName), p.semanticIndex))
            d.type = kCgFloat3;
        d.paramno   = irParamOrdinal(entry->parameters[i], i);

        // Shared predicate: this omitted SamplerRect while the emit side
        // counted it, so a samplerRECT ENTRY PARAMETER took a texture unit
        // on one side and not the other, permuting every sampler declared
        // after it.  Same disagreement as the file-scope one below.
        const bool isSampler = isSamplerIRType(p.type.baseType);

        if (p.storage == StorageQualifier::Uniform && isSampler)
        {
            const int unit = samplerLayout.unit(p.valueId);
            d.res = unit < 0 ? kCgUndefined : kCgTexUnit0 + unit;
            if (p.explicitRegisterBank == 'S' || toUpper(p.semanticName) == "C" || p.explicitRegisterBank == 'C')
                d.semantic = rsx_cg::samplerRecordSemantic(p);
            d.isShared  = rsx_cg::samplerRecordShared(p, samplerLayout.used.count(p.valueId) != 0);
            d.var       = kCgUniform;
            d.direction = kCgIn;
        }
        else if (p.storage == StorageQualifier::Uniform)
        {
            // FP non-sampler uniforms use res=CG_UNDEFINED because
            // they're patched via the CgBinaryEmbeddedConstant inline
            // blob mechanism rather than bound to a fixed slot.  The
            // runtime identifies them by the embeddedConst offset.
            d.res       = kCgUndefined;
            d.var       = kCgUniform;
            d.direction = kCgIn;

            // A uniform ENTRY PARAMETER's default is recorded exactly like a
            // file-scope uniform's initialiser - same 16-byte block, same
            // placement (uniform-default-records A1).  Measured on the established compiler:
            // `uniform float4 light = {1,2,3,4}` -> defOff 208 [1,2,3,4];
            // `uniform float3 Ka = 0.6f` -> [0.6,0.6,0.6,0], broadcast;
            // `uniform float s = 2.5` -> [2.5,0,0,0].  isReferenced does not
            // gate it: an UNREFERENCED defaulted uniform still gets its block,
            // with isRef 0.
            if (!p.initialValue.empty())
            {
                d.defaultValue.assign(
                    p.initialValue.begin(),
                    p.initialValue.begin() +
                        static_cast<std::ptrdiff_t>(
                            std::min<size_t>(4u, p.initialValue.size())));
            }
            else if (!p.initialIntValues.empty())
            {
                const size_t n = std::min<size_t>(4u, p.initialIntValues.size());
                d.defaultValue.reserve(n);
                for (size_t k = 0; k < n; ++k)
                    d.defaultValue.push_back(
                        static_cast<float>(p.initialIntValues[k]));
            }

            // Attach the per-use ucode offsets from the lowering pass.
            // The slot is the parameter's index unless an earlier array
            // parameter widened the numbering (shared rule).
            const unsigned slot = rsx_cg::fpParameterSlotBases(*entry)[i];
            for (const auto& eu : attrs.embeddedUniforms)
            {
                if (eu.entryParamIndex == slot)
                {
                    d.embeddedConstUcodeOffsets = eu.ucodeByteOffsets;
                    break;
                }
            }
        }
        else
        {
            d.var = kCgVarying;
            const bool isOut = (p.storage == StorageQualifier::Out);
            d.direction = isOut ? kCgOut : kCgIn;
            d.res       = isOut ? fpResourceFor(toUpper(p.semanticName), p.semanticIndex)
                                : fpInputResource(toUpper(p.semanticName), p.semanticIndex);
            // A plain `out` without a semantic that the program writes has its
            // COLOR index from the implicit-output rule; one it never writes
            // has no resource (measured).  An explicitly unsupported semantic
            // (out float4 c : FOO) must stay unresolved.
            const bool unwrittenOut = isOut && d.res == 0 && p.semanticName.empty() && !p.type.isArray();
            if (unwrittenOut) d.res = kCgUnassignedRes;
            // An implicit input the program never reads binds nothing
            // (bindImplicitTexCoords cleared its TEXCOORD): UNDEFINED, as
            // the established compiler records it.
            if (!isOut && p.inferredSemantic && p.semanticName.empty())
                d.res = kCgUndefined;
        }
        // isReferenced reflects whether the IR actually consumes the
        // param.  Synthesised inside emitFragmentProgramEx by walking
        // every instruction's operand list; `out` params are added
        // unconditionally (StoreOutput keys off semantic, not operand).
        d.isReferenced = attrs.referencedParamIndices.count(
                             static_cast<unsigned>(i)) ? 1u : 0u;
        if (d.res == kCgUnassignedRes && p.storage == StorageQualifier::Out) d.isReferenced = 0u;
        if (isSampler && p.storage == StorageQualifier::Uniform)
            d.isReferenced = samplerLayout.used.count(p.valueId) ? 1u : 0u;
        params.push_back(d);
        if (p.storage != StorageQualifier::Uniform && p.storage != StorageQualifier::Out &&
            p.storage != StorageQualifier::InOut && p.type.isMatrix() && !p.type.isArray())
        {
            const int rows = std::max(1, p.type.matrixRows);
            const int cols = std::max(1, p.type.matrixCols);
            const IRTypeInfo rowType = (cols == 2) ? IRTypeInfo::Float2()
                                     : (cols == 3) ? IRTypeInfo::Float3()
                                                   : IRTypeInfo::Float4();
            const uint32_t cgRowType = (cols == 1) ? kCgFloat1 : cgTypeForIRType(rowType);
            const std::string semUpper = toUpper(p.semanticName);
            const bool repeated = (semUpper == "FOG" || semUpper == "FOGC" ||
                                   semUpper == "FOGFRAC" || semUpper == "WPOS" ||
                                   semUpper == "POSITION" || semUpper == "FACE" ||
                                   semUpper == "DIFFUSE" || semUpper == "SPECULAR");
            const bool unassigned = (p.inferredSemantic && p.semanticName.empty());
            for (int r = 0; r < rows; ++r)
            {
                ParamDesc row = d;
                row.name = rsx_cg::arrayElementName(d.name, r);
                row.type = cgRowType;
                row.res  = unassigned
                               ? kCgUndefined
                               : fpInputResource(semUpper, p.semanticIndex + (repeated ? 0 : r));
                params.push_back(row);
            }
        }
    }

    // File-scope uniforms — Cg implicitly treats `float gFoo;` /
    // `sampler2D gTex;` etc. at file scope as `uniform`.  The
    // back-end allocates them at slot indices >= entry->parameters.size()
    // (matching the FP emit's `firstGlobalSlot` numbering); container
    // entries get paramno = 0xFFFFFFFF (synthetic) and the embedded-
    // constant ucode-offset list comes from those higher slot ids.
    {
        const unsigned firstGlobalSlot = rsx_cg::fpFirstGlobalSlot(*entry);
        unsigned globalSlotCursor = firstGlobalSlot;
        for (const auto& g : module.globals)
        {
            if (g.storage != StorageQualifier::Uniform) continue;

            if (g.type.isArray() && isSamplerIRType(g.type.baseType)) {
                for (int k = 0; k < g.type.arraySize; ++k) {
                    ParamDesc e;
                    e.name = rsx_cg::arrayElementName(g.name, k, g.type);
                    e.type = cgTypeForIRType(g.type);
                    e.paramno = kInvalidIndex;
                    const int unit = samplerLayout.arrayUnit(g.valueId, k);
                    e.semantic = rsx_cg::samplerRecordSemantic(g);
                    e.res = unit < 0 ? kCgUndefined : kCgTexUnit0 + unit;
                    e.var = kCgUniform;
                    e.direction = kCgIn;
                    e.isReferenced = samplerLayout.arrayElementUsed(g.valueId, k) ? 1u : 0u;
                    e.isShared = rsx_cg::samplerRecordShared(g, e.isReferenced != 0);
                    params.push_back(e);
                }
                continue;
            }

            // A file-scope ARRAY uniform: one record per element, each on
            // its own slot, in the same order the lowering numbered them.
            if (g.type.isArray() && !isSamplerIRType(g.type.baseType))
            {
                const unsigned count = rsx_cg::fpUniformSlotCount(g.type);
                // An array of STRUCTS is declared through its flattened
                // element members ("s[0].a", ...); the established compiler writes no
                // "s[k]" record.  Its slots still count, as the lowering
                // numbered them.
                const std::string elementPrefix = g.name + "[0].";
                if (std::any_of(module.globals.begin(), module.globals.end(), [&](const IRGlobal& o) {
                        return o.storage == StorageQualifier::Uniform &&
                               o.name.compare(0, elementPrefix.size(), elementPrefix) == 0; }))
                {
                    globalSlotCursor += count;
                    continue;
                }
                for (unsigned k = 0; k < count; ++k)
                {
                    const unsigned slot = globalSlotCursor++;
                    ParamDesc e;
                    e.name      = rsx_cg::arrayElementName(g.name, static_cast<int>(k), g.type);
                    // Record the written semantic for array elements too (C1[5],
                    // FOO1[2], TEXCOORD12); the bracket is appended and parsed.
                    {
                        std::string sem;
                        if (!g.rawSemanticName.empty())
                            sem = g.rawSemanticName;
                        else if (!g.semanticName.empty())
                            sem = g.semanticName;
                        if (!sem.empty()) {
                            std::transform(sem.begin(), sem.end(), sem.begin(),
                                           [](unsigned char c){ return static_cast<char>(std::toupper(c)); });
                            if (!g.bracketText.empty()) {
                                const long long index = std::stoll(g.bracketText, nullptr, 0);
                                const size_t bracket = sem.find('[');
                                sem = (bracket == std::string::npos ? sem : sem.substr(0, bracket))
                                      + "[" + std::to_string(index) + "]";
                            }
                        }
                        e.semantic = sem;
                    }
                    e.type      = cgTypeForIRType(g.type);
                    e.paramno   = kInvalidIndex;
                    e.res       = kCgUndefined;
                    e.var       = kCgUniform;
                    e.direction = kCgIn;
                    for (const auto& eu : attrs.embeddedUniforms)
                    {
                        if (eu.entryParamIndex == slot)
                        {
                            e.embeddedConstUcodeOffsets = eu.ucodeByteOffsets;
                            break;
                        }
                    }
                    e.isReferenced = e.embeddedConstUcodeOffsets.empty() ? 0u : 1u;
                    // An initialised array carries one default per element,
                    // referenced or not (measured: `const float3 L[2] =
                    // {1,2,3, 4,5,6}` -> L[0] [1,2,3,0], L[1] [4,5,6,0]).
                    // One slot is one ROW of a matrix element (the slot
                    // count is fpUniformSlotCount), so a matrix slices by
                    // its column count; the lowering refuses FP matrix
                    // arrays today, this keeps the writer right if it stops.
                    const size_t cols = static_cast<size_t>(g.type.isMatrix()
                        ? g.type.matrixCols : g.type.componentCount());
                    const size_t first = static_cast<size_t>(k) * cols;
                    if (g.initialValue.size() >= first + cols)
                        e.defaultValue.assign(
                            g.initialValue.begin() + static_cast<std::ptrdiff_t>(first),
                            g.initialValue.begin() + static_cast<std::ptrdiff_t>(first + cols));
                    else if (g.initialIntValues.size() >= first + cols)
                        for (size_t c = 0; c < cols; ++c)
                            e.defaultValue.push_back(
                                static_cast<float>(g.initialIntValues[first + c]));
                    params.push_back(e);
                }
                continue;
            }

            if (g.type.isMatrix() && !isSamplerIRType(g.type.baseType))
            {
                const int rows = std::max(1, g.type.matrixRows);
                const int cols = std::max(1, g.type.matrixCols);
                IRTypeInfo rowType = (cols == 2) ? IRTypeInfo::Float2() :
                                     (cols == 3) ? IRTypeInfo::Float3() : IRTypeInfo::Float4();

                ParamDesc parent;
                parent.name      = g.name;
                parent.semantic  = std::string{};
                parent.type      = cgTypeForIRType(g.type);
                parent.paramno   = kInvalidIndex;
                parent.res       = kCgUndefined;
                parent.var       = kCgUniform;
                parent.direction = kCgIn;
                parent.isReferenced = 1;
                params.push_back(parent);

                for (int k = 0; k < rows; ++k)
                {
                    const unsigned slot = globalSlotCursor++;
                    ParamDesc e;
                    e.name      = rsx_cg::arrayElementName(g.name, static_cast<int>(k), g.type);
                    e.semantic  = std::string{};
                    e.type      = cols == 1 ? kCgFloat1 : cgTypeForIRType(rowType);
                    e.paramno   = kInvalidIndex;
                    e.res       = kCgUndefined;
                    e.var       = kCgUniform;
                    e.direction = kCgIn;
                    for (const auto& eu : attrs.embeddedUniforms)
                    {
                        if (eu.entryParamIndex == slot)
                        {
                            e.embeddedConstUcodeOffsets = eu.ucodeByteOffsets;
                            break;
                        }
                    }
                    e.isReferenced = e.embeddedConstUcodeOffsets.empty() ? 0u : 1u;
                    // An initialised matrix uniform's compiled default lives
                    // on the ROWS, never on the parent - the established compiler leaves
                    // the parent's defaultValue at 0 and gives each row its
                    // own 16-byte block holding that row's columns,
                    // zero-padded.  Measured on `float3x3 M = float3x3(0.25,
                    // 0.5, 0.75, 1.5, 2.5, 3.5, -1, -2, -4)`: M[0] at 528
                    // [0.25,0.5,0.75,0], M[1] at 560 [1.5,2.5,3.5,0], M[2] at
                    // 592 [-1,-2,-4,0] (uniform-default-records A3).  ir_builder hands the
                    // value over flattened row-major.
                    const size_t rowBase =
                        static_cast<size_t>(k) * static_cast<size_t>(cols);
                    if (g.initialValue.size() >= rowBase + static_cast<size_t>(cols))
                    {
                        e.defaultValue.assign(
                            g.initialValue.begin() +
                                static_cast<std::ptrdiff_t>(rowBase),
                            g.initialValue.begin() +
                                static_cast<std::ptrdiff_t>(
                                    rowBase + static_cast<size_t>(cols)));
                    }
                    params.push_back(e);
                }
                markMatrixReferenced(params, static_cast<size_t>(rows));
                continue;
            }

            ParamDesc d;
            d.name      = g.name;
            // A file-scope uniform records its written semantic name when it has
            // one (C5, C1[5], FOO1[2], TEXCOORD12); the bracket is appended and
            // its content parsed as a number (C[010] -> C[8]).  A uniform with
            // no semantic records the empty string.
            {
                std::string sem;
                if (!g.rawSemanticName.empty())
                    sem = g.rawSemanticName;
                else if (!g.semanticName.empty())
                    sem = g.semanticName;
                if (!sem.empty()) {
                    std::transform(sem.begin(), sem.end(), sem.begin(),
                                   [](unsigned char c){ return static_cast<char>(std::toupper(c)); });
                    if (!g.bracketText.empty()) {
                        const long long index = std::stoll(g.bracketText, nullptr, 0);
                        const size_t bracket = sem.find('[');
                        sem = (bracket == std::string::npos ? sem : sem.substr(0, bracket))
                              + "[" + std::to_string(index) + "]";
                    }
                }
                d.semantic = sem;
            }
            d.type      = cgTypeForIRType(g.type);
            d.paramno   = kInvalidIndex;
            d.isReferenced = 1;

            // Same predicate as the emit side's declaration-order
            // numbering: a sampler takes a texture unit, not a const slot.
            const bool isSampler = isSamplerIRType(g.type.baseType);

            if (isSampler)
            {
                const int unit = samplerLayout.unit(g.valueId);
                d.res = unit < 0 ? kCgUndefined : kCgTexUnit0 + unit;
                d.isReferenced = samplerLayout.used.count(g.valueId) ? 1u : 0u;
                d.semantic  = rsx_cg::samplerRecordSemantic(g);
                d.isShared  = rsx_cg::samplerRecordShared(g, d.isReferenced != 0);
                d.var       = kCgUniform;
                d.direction = kCgIn;
            }
            else
            {
                d.res       = kCgUndefined;
                d.var       = kCgUniform;
                d.direction = kCgIn;

                // An initialised file-scope uniform carries a COMPILED
                // DEFAULT.  ir_builder evaluates the initialiser into
                // IRGlobal::initialValue / initialIntValues (ir.h:501-502)
                // and refuses rather than dropping it when it cannot be
                // evaluated, so by the time the container is built the
                // value is already in hand - we were writing zero over it.
                // The established compiler records it in the parameter table and its
                // runtime returns it from cgGetParameterDefaultValue
                // (uniform-default-records).  Measured: `uniform float4 gTint =
                // float4(1,2,3,4)` -> [1,2,3,4]; `uniform float gK = 0.75`
                // -> [0.75,0,0,0]; a half4 default is recorded as four
                // FLOATS, matching the half=float rule the array-uniform
                // records already follow.
                if (!g.initialValue.empty())
                {
                    d.defaultValue.assign(
                        g.initialValue.begin(),
                        g.initialValue.begin() +
                            static_cast<std::ptrdiff_t>(
                                std::min<size_t>(4u, g.initialValue.size())));
                }
                else if (!g.initialIntValues.empty())
                {
                    const size_t n = std::min<size_t>(4u, g.initialIntValues.size());
                    d.defaultValue.reserve(n);
                    for (size_t k = 0; k < n; ++k)
                        d.defaultValue.push_back(
                            static_cast<float>(g.initialIntValues[k]));
                }

                const unsigned slot = globalSlotCursor++;
                for (const auto& eu : attrs.embeddedUniforms)
                {
                    if (eu.entryParamIndex == slot)
                    {
                        d.embeddedConstUcodeOffsets = eu.ucodeByteOffsets;
                        break;
                    }
                }
                // Referenced only when the program reads it: every read of
                // a fragment uniform is an inline constant with a patch
                // offset (measured: an unread `float tau` and an unread
                // struct member are isReferenced 0).
                d.isReferenced = d.embeddedConstUcodeOffsets.empty() ? 0u : 1u;
            }
            // A struct-typed uniform is declared through its flattened
            // members (`IN_global.video_size`, ...); the established compiler writes no
            // record for the struct itself.  Its slot still counted above.
            // An array of structs likewise ("light[0].position", ...).
            const std::string memberPrefix = g.name + ".", elementPrefix = g.name + "[0].";
            if (std::any_of(module.globals.begin(), module.globals.end(), [&](const IRGlobal& o) {
                    return o.storage == StorageQualifier::Uniform &&
                           (o.name.compare(0, memberPrefix.size(), memberPrefix) == 0 ||
                            o.name.compare(0, elementPrefix.size(), elementPrefix) == 0); }))
                continue;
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
            if (in.fieldName.empty()) continue;  // non-struct out; handled below

            ParamDesc d;
            d.name      = entry->name + "." + in.fieldName;
            d.semantic  = in.inferredSemantic ? std::string{} : in.rawSemanticName.empty() ? in.semanticName : in.rawSemanticName;
            d.type      = cgTypeForIRType(in.resultType);
            if (d.type == 0) d.type = kCgFloat4;
            if (isFpDepthOutput(toUpper(in.semanticName), in.semanticIndex))
                d.type = kCgFloat3;
            d.var       = kCgVarying;
            d.direction = kCgOut;
            d.paramno   = kInvalidIndex;
            // A member of an `out` struct parameter is that parameter's record
            // (`d.c`, at its ordinal), not a return field (measured).
            if (!in.structParamName.empty())
            {
                d.name = in.structParamName + "." + in.fieldName;
                for (size_t k = 0; k < entry->parameters.size(); ++k)
                    if (entry->parameters[k].name == in.structParamName)
                        d.paramno = irParamOrdinal(entry->parameters[k], k);
            }
            d.res       = fpResourceFor(toUpper(in.semanticName), in.semanticIndex);
            d.isReferenced = 1;
            // A program with more than one return stores each output once per
            // return; the output is still one record (a second `main_fragment`
            // record was emitted for an early return).
            if (std::any_of(params.begin(), params.end(), [&](const ParamDesc& o) {
                    return o.direction == kCgOut && o.name == d.name; }))
                continue;
            params.push_back(d);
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
                continue;
            }
            // A member with a semantic the program never writes is
            // declared too, on its resource, isReferenced 0 (measured:
            // an unwritten `float4 unused : COLOR1` in a nested struct).
            for (const auto& declared : entry->returnOutputs)
            {
                if (declared.name != path) continue;
                // A fragment program declares only its own outputs: an
                // unwritten TEXCOORD member is not one (measured).
                {
                    const std::string semUpper = toUpper(declared.semanticName);
                    if (semUpper != "COLOR" && semUpper != "COL" &&
                        semUpper != "DEPTH" && semUpper != "DEPR") continue;
                }
                ParamDesc d;
                d.name      = name;
                d.semantic  = declared.rawSemanticName.empty() ? declared.semanticName
                                                               : declared.rawSemanticName;
                d.type      = cgTypeForIRType(declared.type);
                d.var       = kCgVarying;
                d.direction = kCgOut;
                d.paramno   = kInvalidIndex;
                d.res       = fpResourceFor(toUpper(declared.semanticName), declared.semanticIndex);
                d.isReferenced = 0;
                params.push_back(d);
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
                d.res       = kCgUndefined;
                d.isReferenced = 0;
                params.push_back(d);
            }
        }
        params.insert(params.end(), members.begin(), members.end());
        params.insert(params.end(), rest.begin(), rest.end());
    }

    // Synthetic return-value output — the entry point's return type
    // Keep declaration records for unwritten array outputs without emitting
    // stores or filling their lanes with invented values.
    for (const auto& output : entry->returnOutputs)
    {
        if (output.name.find('[') == std::string::npos) continue;
        const std::string name = entry->name + "." + output.name;
        if (std::any_of(params.begin(), params.end(),
                [&](const ParamDesc& p) { return p.name == name; })) continue;
        ParamDesc d;
        d.name = name;
        d.semantic = output.rawSemanticName.empty() ? output.semanticName : output.rawSemanticName;
        d.type = cgTypeForIRType(output.type);
        d.var = kCgVarying;
        d.direction = kCgOut;
        d.paramno = kInvalidIndex;
        d.res = fpResourceFor(toUpper(output.semanticName), output.semanticIndex);
        d.isReferenced = 0;
        params.push_back(d);
    }

    // A scalar return carries a semantic (`float4 main(...) : COLOR { return ... }`)
    // and the IR builder emits a StoreOutput for the return value.
    // The container needs a param entry for that synthetic output
    // named `<entry>` (matching the established compiler) with paramno =
    // 0xFFFFFFFF.  Skip if the entry uses an `out` parameter shape
    // (already covered above).
    {
        bool returnHasOutParam = false;
        for (const auto& p : entry->parameters)
            if (p.storage == StorageQualifier::Out ||
                p.storage == StorageQualifier::InOut)
            { returnHasOutParam = true; break; }

        if (!returnHasOutParam)
        {
            for (const auto& blockPtr : entry->blocks)
            {
                if (!blockPtr) continue;
                for (const auto& instPtr : blockPtr->instructions)
                {
                    if (!instPtr) continue;
                    const IRInstruction& in = *instPtr;
                    if (in.op != IROp::StoreOutput) continue;
                    if (!in.fieldName.empty()) continue;  // struct-return path handled separately
                    ParamDesc d;
                    d.name      = entry->name;
                    d.semantic  = in.rawSemanticName.empty() ? in.semanticName : in.rawSemanticName;
                    d.type      = cgTypeForIRType(in.resultType);
                    if (d.type == 0) d.type = kCgFloat4;
                    d.var       = kCgVarying;
                    d.direction = kCgOut;
                    d.paramno   = kInvalidIndex;
                    d.res       = fpResourceFor(toUpper(in.semanticName), in.semanticIndex);
                    d.isReferenced = 1;
                    // A program with more than one return stores each output once per
                    // return; the output is still one record (a second `main_fragment`
                    // record was emitted for an early return).
                    if (std::any_of(params.begin(), params.end(), [&](const ParamDesc& o) {
                            return o.direction == kCgOut && o.name == d.name; }))
                        continue;
                    params.push_back(d);
                }
            }
        }
    }

    // Append one synthetic $kill_NNNN parameter per #pragma alphakill
    // sampler (in source-order, which the established compiler preserves and indexes
    // sequentially regardless of the original sampler's position).  These
    // params have no name/semantic in the source — the established compiler generates the
    // name and sets paramno = 0xFFFFFFFF (no user param number).  The
    // unique resource code 0x0cb8 is what the runtime keys off of.
    for (size_t k = 0; k < opts.alphakillSamplers.size(); ++k)
    {
        ParamDesc d;
        // the established compiler names these `$kill_<4-digit zero-padded index>`.
        // 32-byte buffer covers any practical sampler count without
        // -Wformat-truncation noise.
        char buf[32];
        std::snprintf(buf, sizeof(buf), "$kill_%04zu", k);
        d.name         = buf;
        d.semantic     = "";  // the established compiler emits no semantic string for these
        d.type         = kCgFloat4;
        d.res          = kCgKillMarker;
        d.var          = kCgVarying;
        d.direction    = kCgOut;
        d.paramno      = kInvalidIndex;
        d.isReferenced = 0;
        params.push_back(d);
    }

    // When a shader uses `discard;` (KIL opcode) without a #pragma
    // alphakill directive, the established compiler still emits one $kill_0000
    // CgBinaryParameter per discard instruction at the end of the
    // table.
    if (attrs.pixelKillCount > 0 && opts.alphakillSamplers.empty())
    {
        for (uint8_t k = 0; k < attrs.pixelKillCount; ++k)
        {
            ParamDesc d;
            char buf[32];
            std::snprintf(buf, sizeof(buf), "$kill_%04u", k);
            d.name         = buf;
            d.semantic     = "";  // no semantic string
            d.type         = kCgFloat4;
            d.res          = kCgKillMarker;
            d.var          = kCgVarying;
            d.direction    = kCgOut;
            d.paramno      = kInvalidIndex;
            d.isReferenced = 0;
            params.push_back(d);
        }
    }

    // C<N> is reflection metadata on FP: the actual value remains in the
    // existing inline block, patched through embeddedConst. Do not alter
    // those slots or apply VP's c255 limit. Owners distinguish a global
    // from a shadowing entry parameter with the same visible record name.
    const auto bindings = rsx_cg::resolveFpExplicitUniformBindings(*entry, module);
    if (!bindings.diagnostics.empty()) {
        result.diagnostics = bindings.diagnostics;
        return result;
    }
    struct BoundRecord { std::string semantic; int reg; bool matrixParent; bool shared; bool referenced; bool nameOnly; };
    std::map<std::pair<std::string, uint32_t>, BoundRecord> boundRecords;
    const auto addBinding = [&](const auto& uniform, uint32_t paramno) {
        const auto* binding = bindings.find(uniform.valueId);
        // The shared flag follows the C-digits-name rule (fp_sampler_bindings.h):
        // set for a used C-family record whose written name is C + digits.
        const bool sharedName = rsx_cg::samplerRecordSharedName(uniform);
        if (!binding) {
            // No C register: only the written name is recorded, and for a name
            // like C1[5] the constant resource (measured).
            if (uniform.storage != StorageQualifier::Uniform || isSamplerIRType(uniform.type.baseType)) return;
            const std::string written = rsx_cg::samplerRecordSemantic(uniform);
            if (written.empty()) return;
            const int count = uniform.type.isArray() ? uniform.type.arraySize : 1;
            for (int element = 0; element < count; ++element) {
                const std::string name = uniform.type.isArray()
                    ? rsx_cg::arrayElementName(uniform.name, element, uniform.type)
                    : uniform.name;
                boundRecords[{name, paramno}] = {written, -1, uniform.type.isMatrix(), sharedName, false, true};
                if (uniform.type.isMatrix())
                    for (int row = 0; row < uniform.type.matrixRows; ++row)
                        boundRecords[{name + "[" + std::to_string(row) + "]", paramno}] = {written, row, false, sharedName, false, true};
            }
            return;
        }
        for (size_t element = 0; element < binding->registers.size(); ++element) {
            const int base = binding->registers[element];
            const std::string name = uniform.type.isArray()
                ? rsx_cg::arrayElementName(uniform.name, static_cast<int>(element), uniform.type)
                : uniform.name;
            boundRecords[{name, paramno}] = {binding->semantic, base, uniform.type.isMatrix(), sharedName, binding->used[element], false};
            if (uniform.type.isMatrix())
                for (int row = 0; row < uniform.type.matrixRows; ++row)
                    boundRecords[{name + "[" + std::to_string(row) + "]", paramno}] =
                        {binding->semantic, base >= 0 ? base + row : -1, false, sharedName, binding->used[element], false};
        }
    };
    for (size_t i = 0; i < entry->parameters.size(); ++i)
        addBinding(entry->parameters[i], irParamOrdinal(entry->parameters[i], i));
    for (const auto& global : module.globals) addBinding(global, kInvalidIndex);
    for (auto& param : params) {
        if (param.var != kCgUniform) continue;
        const auto found = boundRecords.find({param.name, param.paramno});
        if (found == boundRecords.end()) continue;
        const auto& bound = found->second;
        if (bound.nameOnly) {
            param.semantic = bound.semantic;
            if (!param.isReferenced || !bound.shared) continue;
            param.isShared = 1u;
            if (!bound.matrixParent) {
                param.res = kCgConst;
                param.resIndex = bound.reg >= 0 ? static_cast<uint32_t>(bound.reg) : kInvalidIndex;
            }
            continue;
        }
        const bool used = bound.reg >= 0;
        param.semantic = bound.semantic;
        param.res = used && !bound.matrixParent ? kCgConst : kCgUndefined;
        param.resIndex = used && !bound.matrixParent
            ? static_cast<uint32_t>(bound.reg) : kInvalidIndex;
        // These coincide only for explicit bindings: referenced means used,
        // shared means bound AND used AND a C-digits name, not a general
        // identity between flags.
        param.isReferenced = bound.referenced ? 1u : 0u;
        param.isShared = bound.referenced && bound.shared ? 1u : 0u;
    }

    if (compactCgb)
    {
        if (!opts.alphakillSamplers.empty() || attrs.pixelKillCount > 0)
        {
            result.diagnostics.push_back(
                "cg-container-fp: compact CGB alphakill/discard resources are not implemented yet");
            return result;
        }

        constexpr uint16_t kFpResourceStart = 0x0400u;

        std::vector<rsx_cg::CompactLeaf> leaves;
        std::vector<uint16_t>            fpResources;

        for (size_t i = 0; i < params.size(); ++i)
        {
            const auto& d = params[i];
            // Only what the program reads is listed; a matrix by its rows.
            if (d.name.empty() || d.var != kCgUniform || d.direction != kCgIn ||
                !d.isReferenced || rsx_cg::matrixRowRecords(params, i))
                continue;

            rsx_cg::CompactLeaf e;
            e.declaration = d.paramno;
            e.path = d.name;

            if (d.res >= kCgTexUnit0 && d.res < kCgTexUnit0 + 16u)
            {
                e.resource = static_cast<uint16_t>(d.res - kCgTexUnit0);
            }
            else
            {
                // A row the program does not read is patched nowhere.
                if (d.embeddedConstUcodeOffsets.empty())
                    continue;
                if (fpResources.size() > 0xFFFEu)
                {
                    result.diagnostics.push_back("cg-container-fp: compact CGB FP resource table too large");
                    return result;
                }
                e.resource = static_cast<uint16_t>(kFpResourceStart + fpResources.size());
                fpResources.push_back(0xFFFFu);  // RIN: not a fixed register input
                if (d.embeddedConstUcodeOffsets.size() > 0xFFFFu)
                {
                    result.diagnostics.push_back("cg-container-fp: compact CGB embedded offset list too large");
                    return result;
                }
                fpResources.push_back(static_cast<uint16_t>(d.embeddedConstUcodeOffsets.size()));
                auto offsets = d.embeddedConstUcodeOffsets;
                std::sort(offsets.begin(), offsets.end());
                for (uint32_t off : offsets)
                {
                    if (off > 0xFFFFu)
                    {
                        result.diagnostics.push_back("cg-container-fp: compact CGB embedded offset exceeds u16");
                        return result;
                    }
                    fpResources.push_back(static_cast<uint16_t>(off));
                }
            }
            leaves.push_back(e);
        }
        const auto entries = rsx_cg::buildCompactTree(leaves, {}, false);
        if (entries.empty() && !leaves.empty())
        {
            result.diagnostics.push_back("cg-container-fp: compact CGB LevelB too large");
            return result;
        }

        std::vector<uint8_t> strings;
        if (!entries.empty())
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
            result.diagnostics.push_back("cg-container-fp: compact CGB ucode exceeds u16 size");
            return result;
        }

        const uint32_t levelASize = 0x10u;
        const uint32_t levelBSize = 6u
            + static_cast<uint32_t>(entries.size() * 8u)
            + static_cast<uint32_t>(fpResources.size() * 2u)
            + static_cast<uint32_t>(strings.size());
        if (levelBSize > 0xFFFFu || entries.size() > 0xFFFFu || fpResources.size() > 0xFFFFu)
        {
            result.diagnostics.push_back("cg-container-fp: compact CGB LevelB too large");
            return result;
        }

        uint32_t fragmentControl = attrs.outputFromH0 ? 0x0eu : 0x40u;
        if (attrs.pixelKillCount > 0)
            fragmentControl |= (1u << 7);
        fragmentControl |= (1u << 10);

        auto& out = result.bytes;
        out.reserve(0x20u + ucodeSize + levelASize + levelBSize);

        put32(out, 0x43474200u);                         // "CGB\0"
        put16(out, 0);                                   // format version
        put16(out, 0);                                   // compiler version
        put16(out, static_cast<uint16_t>(ucodeSize));
        out.push_back(1);                                // fragment profile
        out.push_back(0x03);                             // LevelA | LevelB

        put32(out, attrs.attributeInputMask);
        put16(out, attrs.texCoordsInputMask);
        put16(out, attrs.texCoords2D);
        put16(out, attrs.texCoordsCentroid);
        put16(out, 0);
        put32(out, fragmentControl);
        out.push_back(attrs.registerCount);
        out.push_back(0);
        put16(out, 0);

        for (uint32_t w : ucode) put32(out, w);

        put16(out, static_cast<uint16_t>(levelASize));
        put16(out, 0);                                   // constant count
        while (out.size() < 0x20u + ucodeSize + levelASize)
            out.push_back(0);

        put16(out, static_cast<uint16_t>(levelBSize));
        put16(out, static_cast<uint16_t>(entries.size()));
        put16(out, static_cast<uint16_t>(fpResources.size()));
        for (size_t i = 0; i < entries.size(); ++i)
        {
            put32(out, nameOffsets[i]);
            put16(out, entries[i].parent);
            put16(out, entries[i].resource);
        }
        for (uint16_t v : fpResources)
            put16(out, v);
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

    // ----- Build the strings region in the established compiler's order: per param,
    // emit semantic (if non-empty) then name.  Track each string's
    // offset relative to the start of the container. -----
    const uint32_t headerSize     = 0x20u;
    const uint32_t paramTableSize = static_cast<uint32_t>(params.size() * 48u);
    const uint32_t stringsStart   = headerSize + paramTableSize;

    std::vector<uint8_t> stringsBlob;
    struct StringSlots
    {
        uint32_t semanticOffset = 0;
        uint32_t nameOffset     = 0;
        uint32_t embeddedConstOffset = 0;
        uint32_t defaultValueOffset  = 0;
    };
    std::vector<StringSlots> slots(params.size());

    // Per-param the established compiler layout order (verified 2026-04-18,
    // step 2 added 2026-09-13 for uniform-default-records):
    //   1. Semantic string (if any)
    //   2. Compiled default value block (if any) - 16-byte aligned,
    //      exactly 16 bytes, four big-endian floats zero-padded above
    //      the declared component count
    //   3. CgBinaryEmbeddedConstant record (if any) - 16-byte aligned
    //      { u32 ucodeCount; u32 ucodeOffset[ucodeCount]; }
    //   4. Name string
    // Strings region as a whole is padded to a 16-byte boundary at the
    // end (see padTo(out, 16) below).
    //
    // Step 2's position is measured, not assumed.  Reference fixture
    // `uniform float4 light : C3 = {1.0,2.0,3.0,4.0}` compiled with
    // the established compiler -p sce_fp_rsx lays the region out as: semantic 'C3' at
    // 0xc3, pad, DEFAULT BLOCK at 0xd0, embeddedConst at 0xe0, name
    // 'light' at 0xe8.  The same block appears with no semantic at
    // 0xd0 in the braced-default fixture and at 0x270/0x290 on the
    // vertex profile, always 16-byte aligned and always immediately
    // before the param's own embedded-constant record and name.
    for (size_t i = 0; i < params.size(); ++i)
    {
        if (!params[i].semantic.empty())
        {
            slots[i].semanticOffset =
                stringsStart + static_cast<uint32_t>(stringsBlob.size());
            putString(stringsBlob, params[i].semantic);
        }
        if (!params[i].defaultValue.empty())
        {
            while (stringsBlob.size() % 16) stringsBlob.push_back(0);
            slots[i].defaultValueOffset =
                stringsStart + static_cast<uint32_t>(stringsBlob.size());
            for (int j = 0; j < 4; ++j)
            {
                const float v = (static_cast<size_t>(j) < params[i].defaultValue.size())
                                    ? params[i].defaultValue[static_cast<size_t>(j)]
                                    : 0.0f;
                uint32_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                put32(stringsBlob, bits);
            }
        }
        if (!params[i].embeddedConstUcodeOffsets.empty())
        {
            // The established compiler aligns CgBinaryEmbeddedConstant records to the
            // LESSER of 8-byte and "next 16 if the 8-byte slot would
            // be mid-16-byte line" — in practice observed probes
            // always land on 16-byte boundaries.  Using 16 here
            // matches byte-for-byte on the tests we have (add_f,
            // uniform_mov_f, mad_*_f, rhs_*_f, branch_varying_f).
            while (stringsBlob.size() % 16) stringsBlob.push_back(0);
            slots[i].embeddedConstOffset =
                stringsStart + static_cast<uint32_t>(stringsBlob.size());
            put32(stringsBlob,
                  static_cast<uint32_t>(params[i].embeddedConstUcodeOffsets.size()));
            // the established compiler writes ucode offsets in descending order.
            auto sorted = params[i].embeddedConstUcodeOffsets;
            std::sort(sorted.begin(), sorted.end(), std::greater<uint32_t>());
            for (uint32_t off : sorted)
                put32(stringsBlob, off);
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

    // CgBinaryFragmentProgram subtype = 22 bytes; pad to 16-byte
    // boundary so ucode lands aligned.
    constexpr uint32_t programSubtypeBytes = 22u;
    const uint32_t ucodeOffset =
        align16(programOffset + programSubtypeBytes);

    const uint32_t ucodeSize  = static_cast<uint32_t>(ucode.size() * 4u);
    const uint32_t totalSize  = ucodeOffset + ucodeSize;

    // ----- Emit the container. -----
    auto& out = result.bytes;
    out.reserve(totalSize);

    // Header.
    put32(out, kProfileFpRsx);
    put32(out, kBinaryFormatRevision);
    put32(out, totalSize);
    put32(out, static_cast<uint32_t>(params.size()));
    // parameterArray: the established compiler writes 0, not the header size, when
    // there is no parameter table at all (SDK fnop.cg, 'void main() {}').
    put32(out, params.empty() ? 0u : headerSize);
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
        put32(out, params[i].resIndex);         // explicit C<N>, otherwise -1
        put32(out, slots[i].nameOffset);        // 0 if no name
        put32(out, slots[i].defaultValueOffset); // 0 unless the param carries a compiled default
        put32(out, slots[i].embeddedConstOffset);
        put32(out, slots[i].semanticOffset);    // 0 if no semantic
        put32(out, d.direction);
        put32(out, d.paramno);
        put32(out, d.isReferenced);
        put32(out, params[i].isShared);
    }

    // Strings (already absolute offsets baked into the param table).
    out.insert(out.end(), stringsBlob.begin(), stringsBlob.end());
    padTo(out, 16);

    // CgBinaryFragmentProgram subtype.
    put32(out, static_cast<uint32_t>(ucode.size() / 4));     // instructionCount
    put32(out, attrs.attributeInputMask);
    put32(out, attrs.partialTexType);
    put16(out, attrs.texCoordsInputMask);
    put16(out, attrs.texCoords2D);
    put16(out, attrs.texCoordsCentroid);
    out.push_back(attrs.registerCount);
    out.push_back(attrs.outputFromH0);
    out.push_back(attrs.depthReplace);
    out.push_back(attrs.pixelKillCount > 0 ? uint8_t(1) : uint8_t(0));
    padTo(out, 16);

    // ucode: words come from FpAssembler in on-disk halfword-swapped
    // form (matches the established compiler).  Container is BE, ucode is treated as
    // raw u32 BE.
    for (uint32_t w : ucode) put32(out, w);

    if (out.size() != totalSize)
    {
        result.diagnostics.push_back(
            "cg-container-fp: emitted " + std::to_string(out.size()) +
            " bytes, expected " + std::to_string(totalSize));
        return result;
    }

    result.ok = true;
    return result;
}

ContainerResult emitFragmentContainer(
    const IRModule&              module,
    const std::string&           entryName,
    const std::vector<uint32_t>& ucode,
    const nv40::FpAttributes&    attrs,
    const ContainerOptions&      opts)
{
    return emitFragmentContainerImpl(module, entryName, ucode, attrs, opts, false);
}

ContainerResult emitFragmentCompactCgb(
    const IRModule&              module,
    const std::string&           entryName,
    const std::vector<uint32_t>& ucode,
    const nv40::FpAttributes&    attrs,
    const ContainerOptions&      opts)
{
    return emitFragmentContainerImpl(module, entryName, ucode, attrs, opts, true);
}

}  // namespace cg_container
