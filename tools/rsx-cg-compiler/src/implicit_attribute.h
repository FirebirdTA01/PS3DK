#pragma once
// Implicit vertex-attribute binding from the inputs a vertex program READS.
//
// Measured on the established compiler: a semantic-less vertex input - a bare parameter
// or a varying struct member, each instance on its own - takes the lowest
// ATTR<N> no explicit input semantic claims (POSITION = ATTR0, NORMAL =
// ATTR2, COLOR = ATTR3, ...), in declaration order across the parameters
// and their members, but ONLY when the program reads it.  An unread one is
// declared with no resource (0xcb8) and consumes no index:
//
//   struct S { a; b; c; d; }, reading a and c          a ATTR0, c ATTR1
//   struct S { a..f }, col : COLOR, all read            a0 b1 c2 d4 e5 f6
//   main(float4 x, float4 y, float4 z), y unread        x ATTR0, z ATTR1
//   main(S{a,b} s, T{c,d} t), a unread                  s.b 0, t.c 1, t.d 2
//   struct S { a; b : NORMAL; c; }                      a0 b2 c1
//
// Ours bound a member to its position in the struct and a bare parameter
// to its position among the bare parameters, so `d` landed on ATTR3 beside
// a COLOR input and `c` on ATTR2 beside a NORMAL one: two inputs reading
// one attribute, with exit 0.  This runs after dead-code elimination, when
// "read" means "still loaded", and rewrites every implicit binding.

#include "ir.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>

namespace rsx_cg {

// The ATTR index an explicit vertex-input semantic binds, -1 for none.
// The one table: the container's resource codes are ATTR0 + this.
inline int vpInputAttrIndex(const std::string& semUpper, int semIndex)
{
    if (semUpper.empty() && semIndex >= 0 && semIndex < 16) return semIndex;
    if (semUpper == "ATTR" && semIndex >= 0 && semIndex < 16) return semIndex;
    if (semUpper == "POSITION") return 0;
    if (semUpper == "NORMAL")   return 2;
    // Indices past the last colour or texture coordinate name no attribute.
    if (semUpper == "COLOR" || semUpper == "COL") return semIndex == 0 || semIndex == 1 ? 3 + semIndex : -1;
    // Index-less aliases of COLOR0/COLOR1; DIFFUSE1 stays unmapped.
    if (semUpper == "DIFFUSE"  && semIndex == 0) return 3;
    if (semUpper == "SPECULAR" && semIndex == 0) return 4;
    if (semUpper == "BLENDWEIGHT" || semUpper == "WEIGHT") return 1;
    if (semUpper == "BLENDINDICES" || semUpper == "INDICES") return 7;
    if (semUpper == "TEXCOORD" || semUpper == "TEX") return semIndex >= 0 && semIndex < 8 ? 8 + semIndex : -1;
    if (semUpper == "TANGENT" && semIndex == 0) return 14;
    if (semUpper == "BINORMAL" && semIndex == 0) return 15;
    return -1;
}

inline std::string upperSemantic(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// An implicit bare parameter: the semantic pass gave it a provisional ATTR.
inline bool isImplicitVertexParam(const IRParameter& p)
{
    return p.inferredSemantic && p.semanticName == "ATTR" &&
           (p.storage == StorageQualifier::In || p.storage == StorageQualifier::None) &&
           !p.type.isArray();
}

// The same for an array, whose elements are inputs of their own.
inline bool isImplicitVertexArray(const IRParameter& p)
{
    return p.inferredSemantic && p.semanticName == "ATTR" &&
           (p.storage == StorageQualifier::In || p.storage == StorageQualifier::None) &&
           p.type.isArray();
}

// Non-array varying matrices are lowered as consecutive row attributes and
// reserve all matrixRows slots. Keep refusing unmodelled shapes: arrays of
// matrices, matrices inside unmodelled arrays of structs beside an implicit
// input, or an implicit array of matrices.
inline std::string unsupportedVaryingMatrixInput(const IRFunction& entry)
{
    bool hasMatrix = false;
    bool hasUnmodelledMatrixStruct = false;
    bool hasImplicit = false;
    bool hasImplicitMatrixArray = false;
    for (const auto& p : entry.parameters) {
        if (!p.varyingMatrixPaths.empty()) {
            hasMatrix = true;
            if (p.type.isArray()) {
                hasUnmodelledMatrixStruct = true;
            } else if (p.type.baseType == IRType::Void) {
                for (const auto& path : p.varyingMatrixPaths) {
                    const bool modelled = std::any_of(
                        p.inputMembers.begin(), p.inputMembers.end(),
                        [&](const IRInputMember& m) {
                            return !m.uniform && m.path == path &&
                                   m.type.isMatrix() && !m.type.isArray();
                        });
                    if (!modelled) {
                        hasUnmodelledMatrixStruct = true;
                        break;
                    }
                }
            }
        }
        hasImplicit |= p.hasImplicitVaryingInput || isImplicitVertexParam(p);
        if (p.type.baseType != IRType::Void && p.inferredSemantic && p.type.isArray() && p.type.isMatrix() &&
            (p.storage == StorageQualifier::In || p.storage == StorageQualifier::None))
            hasImplicitMatrixArray = true;
    }
    if (!hasMatrix) return {};
    if (hasUnmodelledMatrixStruct && hasImplicit)
        return "a varying matrix inside an array of structs beside an implicit input needs row reservations";
    if (hasImplicitMatrixArray)
        return "an implicit array of matrices needs row reservations";
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst) continue;
            if (inst->op == IROp::LoadAttribute && inst->resultType.isMatrix() && inst->resultType.isArray())
                return "a varying matrix array read needs row loads";
        }
    }
    return {};
}

inline void bindImplicitAttributes(IRFunction& entry)
{
    const auto isInput = [](const IRParameter& p) {
        return p.storage == StorageQualifier::In || p.storage == StorageQualifier::None;
    };

    // What explicit semantics claim, on every input, read or not.  An inout
    // parameter is an input too, also when only its output is used.
    std::set<int> claimed;
    const auto claim = [&](const std::string& sem, int index) {
        const int a = vpInputAttrIndex(upperSemantic(sem), index);
        if (a >= 0) claimed.insert(a);
    };
    const auto isRepeatedVpSem = [](const std::string& sem) {
        return sem == "POSITION" || sem == "NORMAL" || sem == "TANGENT" ||
               sem == "BINORMAL" || sem == "DIFFUSE" || sem == "SPECULAR";
    };
    for (const auto& p : entry.parameters) {
        if (!isInput(p) && p.storage != StorageQualifier::InOut) continue;
        if (isImplicitVertexParam(p) || isImplicitVertexArray(p)) continue;
        if (p.type.baseType == IRType::Void) {
            for (const auto& m : p.inputMembers) {
                if (m.uniform || m.inferredSemantic || m.semanticName.empty()) continue;
                const std::string sem = upperSemantic(m.semanticName);
                const int count = (m.type.isMatrix() && !m.type.isArray() && !isRepeatedVpSem(sem))
                    ? std::max(1, m.type.matrixRows) : 1;
                for (int k = 0; k < count; ++k) claim(m.semanticName, m.semanticIndex + k);
            }
            continue;
        }
        if (p.semanticName.empty()) continue;
        const std::string sem = upperSemantic(p.semanticName);
        const bool repeated = isRepeatedVpSem(sem);
        int count = 1;
        if (!repeated) {
            if (p.type.isMatrix() && !p.type.isArray()) count = std::max(1, p.type.matrixRows);
            else if (p.type.isArray()) count = std::max(1, p.type.arraySize);
        }
        for (int k = 0; k < count; ++k) claim(p.semanticName, p.semanticIndex + k);
    }

    // Which implicit inputs survive: a member by its load's qualified name,
    // a bare parameter by any remaining use of its value.
    const auto isArrayElement = [](const IRInstruction& inst) {
        return inst.op == IROp::LoadAttribute && inst.inferredSemantic && inst.semanticName == "ATTR" &&
               inst.structParamName.empty() && !inst.fieldName.empty();
    };
    std::set<std::string> read;
    std::set<IRValueID> used;
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst) continue;
            for (IRValueID op : inst->operands) used.insert(op);
            if (inst->op == IROp::LoadAttribute && inst->semanticName.empty() &&
                !inst->structParamName.empty())
                read.insert(inst->structParamName + "." + inst->fieldName);
            if (isArrayElement(*inst)) read.insert(inst->fieldName);
        }
    }

    // Lowest free contiguous block of `slots` indices, declaration order
    // (measured: an implicit 3x3 matrix skips a 1-slot gap before ATTR2 and
    // takes ATTR3..5, then a later vector fills ATTR1).
    std::map<std::string, int> index;
    const auto take = [&](const std::string& name, int slots) {
        if (!read.count(name) || index.count(name)) return;
        int base = 0;
        for (;; ++base) {
            bool free = true;
            for (int r = 0; r < slots; ++r)
                if (claimed.count(base + r)) { free = false; break; }
            if (free) break;
        }
        for (int r = 0; r < slots; ++r) claimed.insert(base + r);
        index[name] = base;
    };
    for (const auto& p : entry.parameters) {
        if (!isInput(p)) continue;
        if (p.type.baseType == IRType::Void) {
            for (const auto& m : p.inputMembers)
                if (!m.uniform && m.inferredSemantic && m.semanticName.empty()) {
                    const int slots = (m.type.isMatrix() && !m.type.isArray())
                        ? std::max(1, m.type.matrixRows) : 1;
                    take(p.name + "." + m.path, slots);
                }
        } else if (isImplicitVertexParam(p)) {
            if (used.count(p.valueId)) read.insert(p.name);
            const int slots = (p.type.isMatrix() && !p.type.isArray())
                ? std::max(1, p.type.matrixRows) : 1;
            take(p.name, slots);
        } else if (isImplicitVertexArray(p)) {
            for (int k = 0; k < p.type.arraySize; ++k) take(p.name + "[" + std::to_string(k) + "]", 1);
        }
    }

    for (auto& block : entry.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (inst && isArrayElement(*inst)) {
                if (const auto it = index.find(inst->fieldName); it != index.end()) {
                    inst->semanticIndex = it->second;
                    inst->rawSemanticName = "ATTR" + std::to_string(it->second);
                    inst->unnamed = true;
                }
                continue;
            }
            if (!inst || inst->op != IROp::LoadAttribute || !inst->semanticName.empty() ||
                inst->structParamName.empty())
                continue;
            const auto it = index.find(inst->structParamName + "." + inst->fieldName);
            if (it != index.end()) inst->semanticIndex = it->second;
        }
    }
    for (auto& p : entry.parameters) {
        if (isImplicitVertexArray(p)) {
            p.elementSlots.clear();
            for (int k = 0; k < p.type.arraySize; ++k) {
                const auto it = index.find(p.name + "[" + std::to_string(k) + "]");
                p.elementSlots.push_back(it == index.end() ? -1 : it->second);
            }
        }
        if (!isImplicitVertexParam(p)) continue;
        const auto it = index.find(p.name);
        if (it != index.end()) {
            p.semanticIndex = it->second;
            p.rawSemanticName = "ATTR" + std::to_string(it->second);
            p.unnamed = true;
        } else {
            // Unread: no attribute; the container records it unassigned.
            p.semanticName.clear();
            p.rawSemanticName.clear();
        }
    }
}

} // namespace rsx_cg
