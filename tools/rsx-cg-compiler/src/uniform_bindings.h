#ifndef RSX_CG_COMPILER_UNIFORM_BINDINGS_H
#define RSX_CG_COMPILER_UNIFORM_BINDINGS_H

#include <cstdint>
#include <cctype>
#include <map>
#include <limits>
#include <string>
#include <vector>
#include "array_uniforms.h"

namespace rsx_cg {

struct ExplicitUniformBinding {
    std::string semantic;
    // One base per array element, or one for an ordinary scalar/vector/matrix.
    // Unreferenced elements have no register. Matrix rows follow their base.
    std::vector<int> registers;
    // Which of them the program uses, also when no register is recorded.
    std::vector<bool> used;
};

struct ExplicitUniformBindings {
    std::map<IRValueID, ExplicitUniformBinding> uniforms;
    std::vector<std::string> diagnostics;

    const ExplicitUniformBinding* find(IRValueID owner) const {
        const auto it = uniforms.find(owner);
        return it == uniforms.end() ? nullptr : &it->second;
    }
};

// PS3_475, vp-explicit-binding: register(CN) and :CN are the same binding, both
// already carried by IR. Explicit pins do not consume either auto cursor.
// A referenced ordinary matrix occupies all rows; an array allocates only
// referenced elements, or all elements for dynamic indexing. In particular,
// M[2]:C252 using only M[0] fits four rows; unused M[1] stays UNDEFINED.
// Used elements must fit c0..255. Unused C256 is legal and stays UNDEFINED.
// Explicit aliases are legal: this is not a disjoint-range allocator.
inline ExplicitUniformBindings resolveExplicitUniformBindings(
    const IRFunction& entry, const IRModule& module, bool vertexRegisters)
{
    ExplicitUniformBindings result;
    const auto add = [&](const auto& uniform) {
        if (uniform.storage != StorageQualifier::Uniform) return;
        // A sampler's C<N> is a texture-unit binding in the established compiler,
        // not CG_C metadata. Its allocation belongs to the sampler layouts
        // (fp_sampler_bindings.h) in both profiles: a vertex sampler takes
        // a texture unit and never a c[] register either, and rewriting
        // its resource here would also corrupt compact CGB.
        if (isSamplerIRType(uniform.type.baseType)) return;
        const bool explicitBank = uniform.explicitRegisterBank == 'C';
        if (!explicitBank && uniform.semanticName != "C" &&
            uniform.semanticName != "c") return;
        if (result.uniforms.count(uniform.valueId)) return;
        const int base = explicitBank ? uniform.explicitRegisterIndex
                                      : uniform.semanticIndex;
        const int count = uniform.type.isArray() ? uniform.type.arraySize : 1;
        const int rows = uniform.type.isMatrix() ? uniform.type.matrixRows : 1;
        ExplicitUniformBinding binding;
        binding.semantic = "C" + std::to_string(base);
        // A semantic spelling keeps its leading zeros: PS3_475 records
        // :C009 as C009, while :c9 and register(c9) both record C9.
        if (!explicitBank && !uniform.rawSemanticName.empty()) {
            binding.semantic = uniform.rawSemanticName;
            std::transform(binding.semantic.begin(), binding.semantic.end(),
                           binding.semantic.begin(), [](unsigned char c) {
                               return static_cast<char>(std::toupper(c));
                           });
        }
        // A bracketed C[n] records the bracket with the index parsed as a
        // number: C[5] -> C[5], C[010] -> C[8].  The bracket is appended to
        // whatever name the spelling gave (C, C1).
        if (!explicitBank && !uniform.bracketText.empty()) {
            const long long index = std::stoll(uniform.bracketText, nullptr, 0);
            // Strip a trailing bracket-less "C" name and re-add with bracket.
            const std::string baseName = binding.semantic.empty()
                ? std::string("C")
                : binding.semantic.substr(0, binding.semantic.find('[') == std::string::npos
                                            ? binding.semantic.size() : binding.semantic.find('['));
            binding.semantic = baseName + "[" + std::to_string(index) + "]";
        }
        // Name shape, read from the card (claude_PS3DK, 2026-12-28):
        //   C<n>   (C5, C009, c9): names register n; shared=1.
        //   C[n]   (C[5], C[010]): VP names register n; FP names nothing
        //           (cb8,ffffffff); shared=0.
        //   C1[n]  (C1[5]): names no register (next free, like no semantic);
        //           shared=1; FP resource 882 with index ffffffff.
        //   other   (FOO1[2], TEXCOORD12): cb8,ffffffff; shared=0.
        // The "digits outside the bracket" test separates C5/C009/C1[5]
        // (shared=1) from C[5] (shared=0).
        const bool cFamily = !explicitBank &&
            (uniform.semanticName == "C" || uniform.semanticName == "c");
        // Digits in the written name OUTSIDE any bracket: C5, C009, C1[5] yes;
        // C[5], C[010] no (the only characters are C and the bracket).
        std::string writtenName;
        if (!uniform.rawSemanticName.empty())
            writtenName = uniform.rawSemanticName;
        else
            writtenName = uniform.semanticName;
        bool digitsOutsideBracket = false;
        {
            const size_t bracket = writtenName.find('[');
            const std::string head = bracket == std::string::npos
                ? writtenName : writtenName.substr(0, bracket);
            for (char c : head)
                if (std::isdigit(static_cast<unsigned char>(c))) { digitsOutsideBracket = true; break; }
        }
        const bool bracketedConstant = cFamily && !uniform.bracketText.empty();
        binding.registers.assign(static_cast<size_t>(std::max(0, count)), -1);
        binding.used.assign(binding.registers.size(), false);
        bool ordinaryUsed = false;
        ArrayUniformUse arrayUse;
        for (const auto& block : entry.blocks) {
            if (!block) continue;
            for (const auto& instruction : block->instructions) {
                if (!instruction) continue;
                if (std::find(instruction->operands.begin(), instruction->operands.end(),
                              uniform.valueId) != instruction->operands.end())
                    ordinaryUsed = true;
                if (instruction->op != IROp::LoadUniform ||
                    instruction->uniformSource != uniform.valueId) continue;
                ordinaryUsed = true;
                using Kind = IRInstruction::ArrayIndexKind;
                int folded = 0;
                if (instruction->arrayIndexKind == Kind::Constant)
                    arrayUse.constantElements.insert(instruction->componentIndex);
                else if (instruction->arrayIndexKind == Kind::Dynamic &&
                         !instruction->operands.empty() &&
                         foldConstantIndex(entry, instruction->operands[0], folded))
                    arrayUse.constantElements.insert(folded);
                else if (instruction->arrayIndexKind == Kind::Dynamic)
                    arrayUse.dynamic = true;
            }
        }
        // FP limit 1024, VP limit 256 (measured, claude_PS3DK 2026-12-28):
        // a USED C<n>/C[n] is refused from register 256 (VP) / 1024 (FP) on.
        // C1[n] names no register, so it is never refused.  Unused never refused.
        const int64_t limit = vertexRegisters ? 256 : 1024;
        for (int element = 0; element < count; ++element) {
            const bool used = uniform.type.isArray()
                ? arrayUse.dynamic || arrayUse.constantElements.count(element)
                : ordinaryUsed;
            if (!used) continue;
            binding.used[static_cast<size_t>(element)] = true;
            // C1[n] (digits outside the bracket) names no register: leave -1,
            // the container's auto path gives it the next free one.  Never refused.
            if (bracketedConstant && digitsOutsideBracket) continue;
            const int64_t first = static_cast<int64_t>(base) +
                                  static_cast<int64_t>(element) * rows;
            // A USED C<n>/C[n] is refused from register 256 (VP) / 1024 (FP) on
            // (measured, claude_PS3DK 2026-12-28).  Unused is never refused.
            if (rows <= 0 || first < 0 || first + rows > limit) {
                result.diagnostics.push_back(
                    std::string(vertexRegisters ? "nv40-general-vp: " : "cg-container-fp: ") +
                    "explicit constant binding " + binding.semantic +
                    " for '" + uniform.name + "' exceeds the usable constant range for referenced element " +
                    std::to_string(element) + "; refusing");
                continue;
            }
            // FP bracketed C[n] (no digits outside) names nothing: the record
            // carries cb8,ffffffff.  VP keeps the register.
            if (!vertexRegisters && bracketedConstant && !digitsOutsideBracket) continue;
            binding.registers[static_cast<size_t>(element)] = static_cast<int>(first);
        }
        result.uniforms.emplace(uniform.valueId, std::move(binding));
    };
    for (const auto& parameter : entry.parameters) add(parameter);
    for (const auto& global : module.globals) add(global);
    return result;
}

using VpExplicitUniformBindings = ExplicitUniformBindings;
inline ExplicitUniformBindings resolveVpExplicitUniformBindings(
    const IRFunction& entry, const IRModule& module)
{
    return resolveExplicitUniformBindings(entry, module, true);
}

inline ExplicitUniformBindings resolveFpExplicitUniformBindings(
    const IRFunction& entry, const IRModule& module)
{
    auto result = resolveExplicitUniformBindings(entry, module, false);
    // FP aliases share ownership of embedded-constant patch sites in the
    // established compiler. Until shared-embedded-patch-ownership coalesces those sites, exposing independent
    // blocks as one binding would give a runtime patch the wrong reach.
    // Unused aliases carry no sites and remain legal (measurement u-only/v-only).
    std::map<int, std::string> usedRegisters;
    const auto check = [&](const auto& uniform) {
        const auto* binding = result.find(uniform.valueId);
        if (!binding) return;
        const int rows = uniform.type.isMatrix() ? uniform.type.matrixRows : 1;
        for (int base : binding->registers) {
            if (base < 0) continue;
            for (int row = 0; row < rows; ++row) {
                const auto inserted = usedRegisters.emplace(base + row, uniform.name);
                if (!inserted.second) {
                    result.diagnostics.push_back(
                        "cg-container-fp: overlapping used FP constant bindings for '" +
                        inserted.first->second + "' and '" + uniform.name + "' at C" +
                        std::to_string(base + row) +
                        "; interim refusal until shared embedded patch ownership (shared-embedded-patch-ownership)");
                    return;
                }
            }
        }
    };
    for (const auto& parameter : entry.parameters) check(parameter);
    for (const auto& global : module.globals) check(global);
    return result;
}

} // namespace rsx_cg
#endif
