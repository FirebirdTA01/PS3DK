#ifndef RSX_CG_FP_SAMPLER_BINDINGS_H
#define RSX_CG_FP_SAMPLER_BINDINGS_H

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "ir.h"
#include "array_uniforms.h"

namespace rsx_cg {

// Both lowering paths and reflection consume this layout. Reserving explicit
// units in only one of them produces valid containers that sample the wrong
// texture. Classify the surviving IR, after dead-fetch/alpha-kill decisions:
// an unused declaration neither reserves a unit nor makes an invalid unit fatal.
struct FpSamplerLayout {
    std::unordered_map<IRValueID, int> units;
    std::unordered_set<IRValueID> used;
    std::vector<std::string> diagnostics;
    std::unordered_map<IRValueID, std::vector<int>> arrayUnits;
    std::unordered_map<IRValueID, std::vector<bool>> arrayUsed;
    std::unordered_map<IRValueID, int> arrayLoads;

    int unit(IRValueID id) const {
        const auto it = units.find(id);
        return it == units.end() ? -1 : it->second;
    }
    int arrayUnit(IRValueID id, unsigned element) const {
        const auto it = arrayUnits.find(id);
        return it == arrayUnits.end() || element >= it->second.size() ? -1 : it->second[element];
    }
    bool arrayElementUsed(IRValueID id, unsigned element) const {
        const auto it = arrayUsed.find(id);
        return it != arrayUsed.end() && element < it->second.size() && it->second[element];
    }
};

inline std::string samplerSemanticUpper(std::string semantic) {
    for (char& c : semantic)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return semantic;
}

// `: C<n>` and `: register(C<n>)` on a sampler name texture unit n, like
// `: TEXUNIT<n>` and `: register(S<n>)` (measured).  A bare `: C` names none.
// A bracketed `C[2]` names unit 2 as well; the digits before a bracket, `C1[2]`,
// make the name C1 (semanticName "C1" != "C"), so the sampler takes no unit.
template<class Declaration>
inline bool samplerNamesConstantRegister(const Declaration& declaration) {
    if (declaration.explicitRegisterBank) return declaration.explicitRegisterBank == 'C';
    if (samplerSemanticUpper(declaration.semanticName) != "C") return false;
    // Bracketed C[n]: the parser puts the bracket in bracketText, rawSemanticName is empty.
    if (!declaration.bracketText.empty()) return true;
    const std::string& raw = declaration.rawSemanticName;
    if (raw.empty()) return false;
    // No bracket: raw is "C" + digits (C2, C009, C5) -> constant binding.
    // Bracket: part before '[' is "C" (semanticName already confirmed) -> constant binding.
    // Bracket with digits before it (C1[2]): semanticName is "C1" not "C", rejected above.
    const size_t bracket = raw.find('[');
    if (bracket == std::string::npos)
        return std::isdigit(static_cast<unsigned char>(raw.back()));
    return true;
}

template<class Declaration>
inline int explicitFpSamplerUnit(const Declaration& declaration) {
    if (declaration.explicitRegisterBank == 'S')
        return declaration.explicitRegisterIndex;
    if (samplerNamesConstantRegister(declaration))
        return declaration.explicitRegisterBank ? declaration.explicitRegisterIndex
                                                : declaration.semanticIndex;
    return samplerSemanticUpper(declaration.semanticName) == "TEXUNIT" ? declaration.semanticIndex : -1;
}

// The unit a sampler's record shows when the program does not use it: a TEXUNIT
// name inside the stage's units, a C name up to the stage's constant registers
// (measured).  A used one outside the units is refused by the layouts below.
template<class Declaration>
inline int recordedSamplerUnit(const Declaration& declaration, int unitCount, bool vertex) {
    const int unit = explicitFpSamplerUnit(declaration);
    const int limit = samplerNamesConstantRegister(declaration) ? (vertex ? 256 : 1024) : unitCount;
    return unit >= 0 && unit < limit ? unit : -1;
}

// The written spelling of a declaration's semantic, as the established
// compiler records it: the name in capitals, with the bracket appended when
// present, its content parsed as a number and re-printed (C[010] -> C[8]).
// Empty when no name was written; an inferred semantic keeps its empty name.
inline std::string writtenSemanticText(const std::string& rawName,
                                       const std::string& name,
                                       const std::string& bracketText) {
    std::string out;
    if (!rawName.empty())
        out = samplerSemanticUpper(rawName);
    else if (!name.empty())
        out = samplerSemanticUpper(name);
    if (!out.empty() && !bracketText.empty()) {
        const long long index = std::stoll(bracketText, nullptr, 0);
        out += "[" + std::to_string(index) + "]";
    }
    return out;
}

template<class Declaration>
inline std::string writtenSemantic(const Declaration& declaration) {
    return writtenSemanticText(declaration.rawSemanticName,
                               declaration.semanticName,
                               declaration.bracketText);
}

// The semantic string of a sampler's record.  The general rule (measured):
// the recorded string is the written spelling, uppercased, with the bracket
// appended when present -- TEXUNIT2, TEXUNIT[2], TEXUNIT01, C2, C[2], C1[2],
// C009, C[8] (from C[010]), FOO1[2], TEXCOORD1[2], TEXCOORD12.  The
// exceptions are register(S2) -> TEXUNIT2 and register(C2) -> C2, which the
// explicitRegisterBank branch handles, and the TEXUNIT<n> family where the
// allocator picked a unit (no semantic written).
template<class Declaration>
inline std::string samplerRecordSemantic(const Declaration& declaration) {
    if (declaration.explicitRegisterBank)
        return (declaration.explicitRegisterBank == 'S' ? std::string("TEXUNIT")
                                                        : std::string(1, declaration.explicitRegisterBank)) +
               std::to_string(declaration.explicitRegisterIndex);
    std::string out = writtenSemantic(declaration);
    if (!out.empty()) return out;
    // No semantic written: the allocator picked a unit for a TEXUNIT sampler.
    const int unit = explicitFpSamplerUnit(declaration);
    if (unit >= 0) return "TEXUNIT" + std::to_string(unit);
    return std::string{};
}

// A used sampler on a C register is a shared record (measured) -- but only
// when the name has no bracket: C2, C009, register(C2) are shared (11);
// bracketed C[2], C[010] are not (10).
// The shared flag (f[11]) is set for a used C-family record whose written
// name is C followed by one or more digits: C2, C009, C1[5] (name C1), c9
// (C9), register(C2).  It is clear for C[5] (name C, no digit), C[010], and
// every non-C name (FOO1[2], TEXCOORD1[2], TEXUNIT*).  Measured on the
// established compiler for both samplers and uniforms.
template<class Declaration>
inline bool samplerRecordSharedName(const Declaration& declaration) {
    // An explicit register(C<N>) binding is a C-family name by definition.
    if (declaration.explicitRegisterBank == 'C') return true;
    std::string name;
    if (!declaration.rawSemanticName.empty())
        name = samplerSemanticUpper(declaration.rawSemanticName);
    else
        name = samplerSemanticUpper(declaration.semanticName);
    // The written name before any bracket: for a bracketed spelling the parser
    // keeps the bare name in rawSemanticName/semanticName, so the name above is
    // already the pre-bracket name.  Match C[0-9]+.
    if (name.size() < 2 || name[0] != 'C') return false;
    for (size_t i = 1; i < name.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(name[i]))) return false;
    return true;
}

template<class Declaration>
inline unsigned samplerRecordShared(const Declaration& declaration, bool used) {
    if (!used) return 0u;
    return samplerRecordSharedName(declaration) ? 1u : 0u;
}

// Array loads identify an element by declaration ID and constant index. Keep
// that identity through unit allocation, lowering and container reflection.
// Both stages give units to used elements in first-use order; a vertex program
// has four units, a fragment program sixteen (measured).
inline FpSamplerLayout buildArraySamplerLayout(const IRModule& module,
                                              const IRFunction& entry, bool vertex) {
    const int unitCount = vertex ? 4 : 16;
    const std::string stage = vertex ? "vertex" : "fragment";
    struct Binding {
        IRValueID root;
        int element;
        int explicitUnit;
        int recordedUnit;
        std::string name;
    };
    FpSamplerLayout layout;
    std::vector<Binding> bindings;
    std::unordered_map<IRValueID, size_t> identity;
    std::unordered_map<IRValueID, size_t> arrayBase;
    std::unordered_map<std::string, IRValueID> globals;
    const auto add = [&](const auto& declaration) {
        if (declaration.storage != StorageQualifier::Uniform ||
            !isSamplerIRType(declaration.type.baseType)) return;
        const int explicitUnit = explicitFpSamplerUnit(declaration);
        const int recordedUnit = recordedSamplerUnit(declaration, unitCount, vertex);
        if (!declaration.type.isArray()) {
            identity[declaration.valueId] = bindings.size();
            bindings.push_back({declaration.valueId, -1, explicitUnit, recordedUnit, declaration.name});
            return;
        }
        if (declaration.type.baseType != IRType::Sampler2D) {
            layout.diagnostics.push_back(stage + " sampler arrays require sampler2D elements; refusing");
            return;
        }
        arrayBase[declaration.valueId] = bindings.size();
        layout.arrayUnits[declaration.valueId].assign(declaration.type.arraySize, -1);
        layout.arrayUsed[declaration.valueId].assign(declaration.type.arraySize, false);
        for (int k = 0; k < declaration.type.arraySize; ++k)
            bindings.push_back({declaration.valueId, k, explicitUnit, recordedUnit,
                                declaration.name + "[" + std::to_string(k) + "]"});
    };
    for (const auto& p : entry.parameters) add(p);
    for (const auto& g : module.globals) {
        add(g);
        if (isSamplerIRType(g.type.baseType)) globals[g.name] = g.valueId;
    }
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& ip : block->instructions) {
            if (!ip || ip->op != IROp::LoadUniform) continue;
            const auto array = arrayBase.find(ip->uniformSource);
            if (array != arrayBase.end()) {
                int element = ip->componentIndex;
                const bool constant = ip->arrayIndexKind == IRInstruction::ArrayIndexKind::Constant ||
                    (ip->arrayIndexKind == IRInstruction::ArrayIndexKind::Dynamic &&
                     !ip->operands.empty() && foldConstantIndex(entry, ip->operands[0], element));
                if (!constant || element < 0 ||
                    static_cast<size_t>(element) >= layout.arrayUnits[ip->uniformSource].size()) {
                    layout.diagnostics.push_back(stage + " sampler array requires an in-range constant index; refusing");
                    continue;
                }
                identity[ip->result] = array->second + static_cast<size_t>(element);
            } else {
                const auto g = globals.find(ip->targetName);
                if (g != globals.end() && identity.count(g->second))
                    identity[ip->result] = identity.at(g->second);
            }
        }
    }
    std::vector<size_t> firstUse;
    std::unordered_set<size_t> used;
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& ip : block->instructions) {
            if (!ip) continue;
            switch (ip->op) {
            case IROp::TexSample: case IROp::TexSampleProj:
            case IROp::TexSampleLod: case IROp::TexSampleGrad:
            case IROp::TexSampleBias: case IROp::TexFetch: break;
            default: continue;
            }
            if (ip->operands.empty()) continue;
            const auto binding = identity.find(ip->operands[0]);
            if (binding == identity.end()) {
                layout.diagnostics.push_back(stage + " texture unit: sampler operand has no known element binding; refusing");
            } else if (used.insert(binding->second).second) {
                firstUse.push_back(binding->second);
            }
        }
    }
    std::array<bool, 16> reserved{};
    std::vector<int> assigned(bindings.size(), -1);
    for (size_t i = 0; i < bindings.size(); ++i) {
        const int n = bindings[i].explicitUnit;
        assigned[i] = bindings[i].recordedUnit;
        if (!used.count(i) || n < 0) continue;
        if (n >= unitCount)
            layout.diagnostics.push_back(stage + " texture unit outside 0.." + std::to_string(unitCount - 1) +
                                         " for sampler '" + bindings[i].name + "'; refusing");
        else reserved[static_cast<size_t>(n)] = true;
    }
    for (size_t i : firstUse) {
        if (bindings[i].explicitUnit >= 0) continue;
        int n = 0;
        while (n < unitCount && reserved[static_cast<size_t>(n)]) ++n;
        if (n == unitCount)
            layout.diagnostics.push_back(stage + " texture unit allocation exhausted for sampler '" + bindings[i].name + "'; refusing");
        else {
            reserved[static_cast<size_t>(n)] = true;
            assigned[i] = n;
        }
    }
    for (size_t i = 0; i < bindings.size(); ++i) {
        const auto& b = bindings[i];
        if (used.count(i)) layout.used.insert(b.root);
        if (b.element < 0) layout.units[b.root] = assigned[i];
        else {
            layout.arrayUnits[b.root][b.element] = assigned[i];
            layout.arrayUsed[b.root][b.element] = used.count(i) != 0;
        }
    }
    for (const auto& id : identity)
        if (bindings[id.second].element >= 0)
            layout.arrayLoads[id.first] = assigned[id.second];
    return layout;
}

inline bool hasSamplerArray(const IRModule& module, const IRFunction& entry) {
    const auto arraySampler = [](const auto& d) {
        return d.storage == StorageQualifier::Uniform && d.type.isArray() &&
               isSamplerIRType(d.type.baseType);
    };
    return std::any_of(entry.parameters.begin(), entry.parameters.end(), arraySampler) ||
           std::any_of(module.globals.begin(), module.globals.end(), arraySampler);
}

inline FpSamplerLayout buildFpSamplerLayout(const IRModule& module,
                                           const IRFunction& entry) {
    if (hasSamplerArray(module, entry)) return buildArraySamplerLayout(module, entry, false);
    struct Sampler { IRValueID id; std::string name; int explicitUnit; int recordedUnit; };
    FpSamplerLayout layout;
    std::vector<Sampler> samplers;
    std::unordered_map<std::string, IRValueID> globals;
    std::unordered_map<IRValueID, IRValueID> identity;
    const auto add = [&](const auto& d) {
        if (d.storage != StorageQualifier::Uniform ||
            !isSamplerIRType(d.type.baseType)) return;
        samplers.push_back({d.valueId, d.name, explicitFpSamplerUnit(d), recordedSamplerUnit(d, 16, false)});
        identity[d.valueId] = d.valueId;
    };
    for (const auto& p : entry.parameters) add(p);
    for (const auto& g : module.globals) {
        add(g);
        if (isSamplerIRType(g.type.baseType)) globals[g.name] = g.valueId;
    }
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst || inst->op != IROp::LoadUniform) continue;
            const auto g = globals.find(inst->targetName);
            if (g != globals.end()) identity[inst->result] = g->second;
        }
    }
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst) continue;
            // Keep this texture-op list in step with DeadCodeElimination's
            // m_preserveTextureReads cases in ir_passes.cpp. A new fetch
            // (e.g. TexSampleBias) must count here when alpha-kill preserves it.
            switch (inst->op) {
            case IROp::TexSample: case IROp::TexSampleProj:
            case IROp::TexSampleLod: case IROp::TexSampleGrad:
            case IROp::TexSampleBias: case IROp::TexFetch: break;
            default: continue;
            }
            if (inst->operands.empty()) continue; // lowering diagnoses arity
            const auto sampler = identity.find(inst->operands[0]);
            if (sampler == identity.end()) {
                layout.diagnostics.push_back("fragment texture unit: sampler operand %" +
                    std::to_string(inst->operands[0]) + " has no known binding; refusing");
            } else {
                layout.used.insert(sampler->second);
            }
        }
    }
    std::array<bool, 16> reserved{};
    for (const auto& s : samplers) {
        const bool used = layout.used.count(s.id) != 0;
        const int n = s.explicitUnit;
        layout.units[s.id] = s.recordedUnit;
        if (!used || n < 0) continue;
        if (n >= 16) {
            layout.diagnostics.push_back("fragment texture unit " + std::to_string(n) +
                " for sampler '" + s.name + "' is outside 0..15; refusing");
        } else {
            reserved[static_cast<size_t>(n)] = true;
        }
    }
    // Preserve relative declaration order among used implicit samplers. The
    // established compiler can use first-use order; that existing byte-layout gap is
    // independent of honouring explicit bindings and keeping metadata coherent.
    for (const auto& s : samplers) {
        if (!layout.used.count(s.id) || s.explicitUnit >= 0) continue;
        int n = 0;
        while (n < 16 && reserved[static_cast<size_t>(n)]) ++n;
        if (n == 16) {
            layout.diagnostics.push_back("fragment texture unit allocation exhausted for sampler '" +
                s.name + "'; refusing");
        } else {
            reserved[static_cast<size_t>(n)] = true;
            layout.units[s.id] = n;
        }
    }
    return layout;
}

// The vertex side of the same contract, with the vertex unit's own rules
// (measured on the established compiler, sce_vp_rsx):
//   - four texture units; TXL carries the unit in two bits;
//   - implicit units go to used samplers in FIRST-USE order, lowest free
//     unit first, around the explicit ones (declared a-then-b, b fetched
//     first: b gets unit 0);
//   - a USED sampler bound to TEXUNIT4 or above is refused (C5102); an
//     unused one is accepted and simply has no unit;
//   - an unused sampler bound in range keeps its unit (isReferenced 0);
//   - a fifth used sampler is refused (C6012).
// Kept separate from the fragment layout: that one allocates in declaration
// order, and the fragment programs that depend on it must not move.
inline FpSamplerLayout buildVpSamplerLayout(const IRModule& module,
                                           const IRFunction& entry) {
    if (hasSamplerArray(module, entry)) return buildArraySamplerLayout(module, entry, true);
    constexpr int kVpTextureUnits = 4;
    struct Sampler { IRValueID id; std::string name; int explicitUnit; int recordedUnit; bool constantName; };
    FpSamplerLayout layout;
    std::vector<Sampler> samplers;
    std::unordered_map<std::string, IRValueID> globals;
    std::unordered_map<IRValueID, IRValueID> identity;
    const auto add = [&](const auto& d) {
        if (d.storage != StorageQualifier::Uniform ||
            !isSamplerIRType(d.type.baseType)) return;
        samplers.push_back({d.valueId, d.name, explicitFpSamplerUnit(d),
                            recordedSamplerUnit(d, kVpTextureUnits, true), samplerNamesConstantRegister(d)});
        identity[d.valueId] = d.valueId;
    };
    for (const auto& p : entry.parameters) add(p);
    for (const auto& g : module.globals) {
        add(g);
        if (isSamplerIRType(g.type.baseType)) globals[g.name] = g.valueId;
    }
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst || inst->op != IROp::LoadUniform) continue;
            const auto g = globals.find(inst->targetName);
            if (g != globals.end()) identity[inst->result] = g->second;
        }
    }
    std::vector<IRValueID> firstUse;
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst) continue;
            switch (inst->op) {
            case IROp::TexSample: case IROp::TexSampleProj:
            case IROp::TexSampleLod: case IROp::TexSampleGrad:
            case IROp::TexSampleBias: case IROp::TexFetch: break;
            default: continue;
            }
            if (inst->operands.empty()) continue; // lowering diagnoses arity
            const auto sampler = identity.find(inst->operands[0]);
            if (sampler == identity.end()) {
                layout.diagnostics.push_back("vertex texture unit: sampler operand %" +
                    std::to_string(inst->operands[0]) + " has no known binding; refusing");
            } else if (layout.used.insert(sampler->second).second) {
                firstUse.push_back(sampler->second);
            }
        }
    }
    std::array<bool, kVpTextureUnits> reserved{};
    for (const auto& s : samplers) {
        const bool used = layout.used.count(s.id) != 0;
        const int n = s.explicitUnit;
        layout.units[s.id] = s.recordedUnit;
        if (!used || n < 0) continue;
        if (n < kVpTextureUnits) {
            reserved[static_cast<size_t>(n)] = true;
        } else if (s.constantName) {
            layout.diagnostics.push_back("vertex texture unit " + std::to_string(n) +
                " for sampler '" + s.name + "' is outside 0..3; refusing");
        } else {
            layout.diagnostics.push_back(
                "vertex texture unit: error C5102: input semantic attribute "
                "\"TEXUNIT\" has too big of a numeric index (" + std::to_string(n) +
                ") on sampler '" + s.name + "'; the vertex unit has TEXUNIT0..3; refusing");
        }
    }
    for (IRValueID id : firstUse) {
        const auto s = std::find_if(samplers.begin(), samplers.end(),
            [&](const Sampler& candidate) { return candidate.id == id; });
        if (s == samplers.end() || s->explicitUnit >= 0) continue;
        int n = 0;
        while (n < kVpTextureUnits && reserved[static_cast<size_t>(n)]) ++n;
        if (n == kVpTextureUnits) {
            layout.diagnostics.push_back(
                "vertex texture unit: error C6012: Sampler limit exceeded; more than 4 "
                "samplers needed to compile program (no unit left for sampler '" +
                s->name + "'); refusing");
            break;
        }
        reserved[static_cast<size_t>(n)] = true;
        layout.units[id] = n;
    }
    return layout;
}

} // namespace rsx_cg
#endif
