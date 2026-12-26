#pragma once
// Implicit TEXCOORD binding from the inputs a fragment program READS
// (t_3289f98f).
//
// Measured on the established compiler: a semantic-less fragment input - a bare
// parameter or a struct member, each instance on its own - takes the lowest
// TEXCOORD<N> no explicit input claims, in declaration order, but ONLY when
// the program reads it.  An unread one is a varying record with an
// UNDEFINED resource and consumes no index:
//
//   float4 main(float2 u, float2 k) : COLOR reading k only   u UNDEF, k TEX0
//   struct d { float2 a; float2 b; }; main(d v) reading v.b   v.a UNDEF, v.b TEX0
//   struct S { float2 uv; }; main(S a, S b, S c), b.uv c.uv   a.uv UNDEF, b TEX0, c TEX1
//
// The semantic pass assigned provisional indices in declaration order
// regardless of use (and kept them on the shared struct field), so the
// program read TEXCOORD1 where the application feeds TEXCOORD0 - a wrong
// varying with exit 0.  This runs after dead-code elimination, when "read"
// means "still loaded", and rewrites every implicit binding from the
// recorded declaration order.

#include "ir.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <variant>
#include <set>
#include <string>
#include <vector>

namespace rsx_cg {

// A select on a constant condition is its chosen operand.  Measured: an
// input read only under `if (false)`, `false ? u : k` or a `static const
// bool` that is false is UNREAD on the established compiler (UNDEFINED, no index), but
// such a select survives into the backend here (review), keeping
// the dead load alive.  Fold it before deciding what is read; returns
// whether anything changed (the caller re-runs dead-code elimination).
enum class SelectFold { Unchanged, Changed, Failed };

inline SelectFold foldConstantSelects(IRFunction& entry, const std::vector<IRGlobal>& globals)
{
    // SSA is acyclic, so the number of selects bounds both a replacement
    // chain and the rounds to a fixed point.  Reaching that bound means a
    // cycle or a bug: report it (the caller refuses by name) rather than
    // return an intermediate value whose dead arm stays live and shifts an
    // implicit TEXCOORD (review - fixed caps of 64/16 did exactly
    // that on a 65-deep chain).
    size_t selects = 0;
    for (const auto& block : entry.blocks)
        if (block)
            for (const auto& inst : block->instructions)
                if (inst && (inst->op == IROp::Select || inst->op == IROp::LogicalAnd ||
                             inst->op == IROp::LogicalOr || inst->op == IROp::LogicalNot)) ++selects;
    if (selects == 0) return SelectFold::Unchanged;
    const size_t bound = selects + 1;

    // A comparison of two scalar constants is a constant condition too:
    // `if (0 > 1)` leaves an input as unread as `if (false)` on the
    // established compiler (measured, VP and FP), but nothing folds the compare here.
    const auto number = [](const IRConstant* c, double& out) {
        if (!c || !c->type.isScalar()) return false;
        if (std::holds_alternative<float>(c->value)) out = std::get<float>(c->value);
        else if (std::holds_alternative<int32_t>(c->value)) out = std::get<int32_t>(c->value);
        else if (std::holds_alternative<uint32_t>(c->value)) out = std::get<uint32_t>(c->value);
        else if (std::holds_alternative<bool>(c->value)) out = std::get<bool>(c->value) ? 1.0 : 0.0;
        else return false;
        return true;
    };
    std::map<IRValueID, bool> constCompare;
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst || inst->operands.size() != 2) continue;
            double x, y;
            const auto* cx = dynamic_cast<const IRConstant*>(entry.getValue(inst->operands[0]));
            const auto* cy = dynamic_cast<const IRConstant*>(entry.getValue(inst->operands[1]));
            if (!number(cx, x) || !number(cy, y)) continue;
            // Compared in the common type, as the program would: a whole
            // number against a float is first a float (16777217 == 16777216.0
            // holds), a signed against an unsigned is first unsigned.
            const bool fx = std::holds_alternative<float>(cx->value), fy = std::holds_alternative<float>(cy->value);
            const bool ux = std::holds_alternative<uint32_t>(cx->value), uy = std::holds_alternative<uint32_t>(cy->value);
            if (fx || fy) { x = static_cast<double>(static_cast<float>(x)); y = static_cast<double>(static_cast<float>(y)); }
            else if (ux != uy) {
                x = static_cast<double>(static_cast<uint32_t>(static_cast<int64_t>(x)));
                y = static_cast<double>(static_cast<uint32_t>(static_cast<int64_t>(y)));
            }
            switch (inst->op) {
            case IROp::CmpEq: constCompare[inst->result] = x == y; break;
            case IROp::CmpNe: constCompare[inst->result] = x != y; break;
            case IROp::CmpLt: constCompare[inst->result] = x <  y; break;
            case IROp::CmpLe: constCompare[inst->result] = x <= y; break;
            case IROp::CmpGt: constCompare[inst->result] = x >  y; break;
            case IROp::CmpGe: constCompare[inst->result] = x >= y; break;
            default: break;
            }
        }
    }

    std::map<IRValueID, IRValueID> chosen;
    bool failed = false;
    const auto resolve = [&](IRValueID v) {
        for (size_t step = 0; step <= bound; ++step) {
            const auto it = chosen.find(v);
            if (it == chosen.end()) return v;
            v = it->second;
        }
        failed = true;   // longer than the number of selects: a cycle
        return v;
    };
    // `&&`, `||` and `!` on a condition that is known.  A switch written as
    // a macro comes out this way: `((index) < SLOTS && count > (index) + 0.5)`
    // with SLOTS a number.  false && x is false and true || x is true; true
    // && x and false || x are x.  Only the VALUE is replaced.  Cg runs both
    // operands of `&&` and `||` (measured on the established compiler: a
    // helper behind a constant-false `&&` still writes its out parameter and
    // still discards), and here an operand's writes and its discard are
    // instructions of their own, which this leaves where they are.
    const auto known = [&](IRValueID v, bool& truth) {
        const auto cmp = constCompare.find(v);
        if (cmp != constCompare.end()) { truth = cmp->second; return true; }
        const auto* c = dynamic_cast<const IRConstant*>(entry.getValue(v));
        if (!c || !c->type.isScalar() || !std::holds_alternative<bool>(c->value)) return false;
        truth = std::get<bool>(c->value);
        return true;
    };
    const auto scalarBool = [&](const IRInstruction& i) {
        return i.resultType.isScalar() && i.resultType.baseType == IRType::Bool;
    };
    // The type of a value: of the instruction that makes it, else of the
    // constant or parameter it is.
    std::map<IRValueID, IRTypeInfo> madeAs;
    for (const auto& block : entry.blocks)
        if (block)
            for (const auto& inst : block->instructions)
                if (inst && inst->result != InvalidIRValue) madeAs[inst->result] = inst->resultType;
    const auto isScalarBool = [&](IRValueID v) {
        const auto it = madeAs.find(v);
        if (it != madeAs.end()) return it->second.isScalar() && it->second.baseType == IRType::Bool;
        const auto* value = entry.getValue(v);
        return value && value->type.isScalar() && value->type.baseType == IRType::Bool;
    };
    // A value proved to be 0 or 1: a comparison, a bool constant, or `!`,
    // `&&`, `||` of such values.  A value that only has the TYPE bool need
    // not be (a helper declared bool4 that returns a float4 hands the raw
    // number on), and `false || x` makes 0 or 1 of it where x itself does not.
    std::map<IRValueID, const IRInstruction*> madeBy;
    for (const auto& block : entry.blocks)
        if (block)
            for (const auto& inst : block->instructions)
                if (inst && inst->result != InvalidIRValue) madeBy[inst->result] = inst.get();
    // Each value is judged once for each round: `b = b && b` many times over
    // shares its operands, and judging them again for each use doubles the
    // work with every line.
    std::map<IRValueID, bool> judged;
    std::function<bool(IRValueID, size_t)> zeroOrOneNow;
    std::function<bool(IRValueID, size_t)> zeroOrOne = [&](IRValueID v, size_t depth) -> bool {
        const auto seen = judged.find(v);
        if (seen != judged.end()) return seen->second;
        const bool is = zeroOrOneNow(v, depth);
        judged[v] = is;
        return is;
    };
    zeroOrOneNow = [&](IRValueID v, size_t depth) -> bool {
        if (depth > bound) return false;
        if (constCompare.count(v)) return true;
        const auto it = madeBy.find(v);
        if (it == madeBy.end()) {
            const auto* c = dynamic_cast<const IRConstant*>(entry.getValue(v));
            return c && c->type.isScalar() && std::holds_alternative<bool>(c->value);
        }
        const IRInstruction* inst = it->second;
        if (!inst->resultType.isScalar()) return false;
        switch (inst->op) {
        case IROp::CmpEq: case IROp::CmpNe: case IROp::CmpLt:
        case IROp::CmpLe: case IROp::CmpGt: case IROp::CmpGe:
            return true;
        case IROp::LogicalNot: case IROp::LogicalAnd: case IROp::LogicalOr:
            for (IRValueID op : inst->operands)
                if (!zeroOrOne(resolve(op), depth + 1)) return false;
            return true;
        default:
            return false;
        }
    };
    const auto foldLogic = [&]() {
        bool grew = false;
        judged.clear();   // what is known has grown since the last round
        for (const auto& block : entry.blocks) {
            if (!block) continue;
            for (const auto& inst : block->instructions) {
                if (!inst || !scalarBool(*inst)) continue;
                if (constCompare.count(inst->result) || chosen.count(inst->result)) continue;
                if (inst->op == IROp::LogicalNot && inst->operands.size() == 1) {
                    bool t;
                    if (known(resolve(inst->operands[0]), t)) { constCompare[inst->result] = !t; grew = true; }
                    continue;
                }
                if ((inst->op != IROp::LogicalAnd && inst->op != IROp::LogicalOr) ||
                    inst->operands.size() != 2) continue;
                const bool isAnd = inst->op == IROp::LogicalAnd;
                const IRValueID a = resolve(inst->operands[0]), b = resolve(inst->operands[1]);
                bool ta = false, tb = false;
                const bool ka = known(a, ta), kb = known(b, tb);
                if (!ka && !kb) continue;
                // The operand that decides alone: false for &&, true for ||.
                if ((ka && ta != isAnd) || (kb && tb != isAnd)) constCompare[inst->result] = !isAnd;
                else if (ka && kb) constCompare[inst->result] = isAnd;
                else {
                    // The known operand is the neutral one: the result is the other.
                    const IRValueID other = ka ? b : a;
                    if (!isScalarBool(other) || !zeroOrOne(other, 0)) continue;
                    chosen[inst->result] = other;
                }
                grew = true;
            }
        }
        return grew;
    };

    // To a fixed point: a condition may itself be a select that an earlier
    // round folded to a constant - `bool b = true ? false : (u.x > 0);
    // b ? u : k` (review; measured u UNREAD on the established compiler).
    // float2 w = true ? v.x : v.xy; repeats v.x.  Such a select becomes that
    // construction; replacing it by the number would lose the width.
    std::map<IRValueID, IRValueID> repeated;
    // Parameters and file-scope variables are read by their bare id.
    std::map<IRValueID, IRTypeInfo> declared;
    for (const auto& parameter : entry.parameters)
        if (parameter.valueId != InvalidIRValue) declared[parameter.valueId] = parameter.type;
    for (const auto& global : globals)
        if (global.valueId != InvalidIRValue) declared[global.valueId] = global.type;
    const auto isOneNumber = [&](IRValueID id) {
        const auto* value = entry.getValue(id);
        const auto made = madeAs.find(id);
        const auto named = declared.find(id);
        const IRTypeInfo* type = made != madeAs.end() ? &made->second : named != declared.end() ? &named->second
                               : value ? &value->type : nullptr;
        return type && type->isScalar() && type->arraySize == 0;
    };
    bool converged = false;
    for (size_t round = 0; round <= bound && !failed; ++round) {
        bool grew = foldLogic();
        for (const auto& block : entry.blocks) {
            if (!block) continue;
            for (const auto& inst : block->instructions) {
                if (!inst || inst->op != IROp::Select || inst->operands.size() != 3) continue;
                if (chosen.count(inst->result) || repeated.count(inst->result)) continue;
                const IRValueID cond = resolve(inst->operands[0]);
                const auto cmp = constCompare.find(cond);
                const auto* c = dynamic_cast<const IRConstant*>(entry.getValue(cond));
                if (cmp == constCompare.end() && (!c || !c->type.isScalar()))
                    continue;   // a vector condition selects per lane
                bool truth;
                if (cmp != constCompare.end()) truth = cmp->second;
                else if (std::holds_alternative<bool>(c->value)) truth = std::get<bool>(c->value);
                else if (std::holds_alternative<int32_t>(c->value)) truth = std::get<int32_t>(c->value) != 0;
                else if (std::holds_alternative<uint32_t>(c->value)) truth = std::get<uint32_t>(c->value) != 0;
                else if (std::holds_alternative<float>(c->value)) truth = std::get<float>(c->value) != 0.0f;
                else continue;
                const IRValueID arm = truth ? inst->operands[1] : inst->operands[2];
                const bool repeat = inst->resultType.isVector() && inst->resultType.arraySize == 0 && isOneNumber(arm);
                (repeat ? repeated : chosen)[inst->result] = arm;
                grew = true;
            }
        }
        if (!grew) { converged = true; break; }
    }
    if (failed || !converged) return SelectFold::Failed;
    // A known `&&`, `||` or `!` that something other than a select reads
    // (a discard, a conversion to a number) becomes the constant itself.
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst || chosen.count(inst->result)) continue;
            if (inst->op != IROp::LogicalAnd && inst->op != IROp::LogicalOr && inst->op != IROp::LogicalNot) continue;
            const auto it = constCompare.find(inst->result);
            if (it == constCompare.end()) continue;
            chosen[inst->result] = entry.createConstant(IRTypeInfo::Bool(), it->second)->id;
        }
    }
    if (chosen.empty() && repeated.empty()) return SelectFold::Unchanged;
    // Path-compress every replacement to its final value, then rewrite.
    std::map<IRValueID, IRValueID> finalOf;
    for (const auto& kv : chosen) finalOf[kv.first] = resolve(kv.first);
    if (failed) return SelectFold::Failed;
    for (auto& block : entry.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst) continue;
            if (const auto arm = repeated.find(inst->result); inst->op == IROp::Select && arm != repeated.end()) {
                inst->op = IROp::VecConstruct;
                inst->operands.assign(static_cast<size_t>(inst->resultType.vectorSize), arm->second);
            }
            for (IRValueID& op : inst->operands) {
                const auto it = finalOf.find(op);
                if (it != finalOf.end()) op = it->second;
            }
        }
    }
    // A discard whose own condition is now known never to hold is no
    // discard: `if (3 < 0 && x) discard;` goes like `if (3 < 0) discard;`.
    for (auto& block : entry.blocks) {
        if (!block) continue;
        auto& insts = block->instructions;
        for (size_t i = 0; i < insts.size(); ) {
            const IRInstruction* inst = insts[i].get();
            bool never = false;
            if (inst && inst->op == IROp::Discard && inst->operands.size() == 1) {
                const auto* c = dynamic_cast<const IRConstant*>(entry.getValue(inst->operands[0]));
                if (c && c->type.isScalar() && std::holds_alternative<bool>(c->value))
                    never = std::get<bool>(c->value) == inst->guardIsNegated;
            }
            if (never) insts.erase(insts.begin() + static_cast<std::ptrdiff_t>(i));
            else ++i;
        }
    }
    return SelectFold::Changed;
}

// The name an implicit input goes by: `v[1]` for an element of a parameter,
// `s.uv` or `s.v[1]` for a member.
inline std::string implicitInputName(const IRInstruction& load)
{
    return load.structParamName.empty() ? load.fieldName : load.structParamName + "." + load.fieldName;
}

inline void bindImplicitTexCoords(IRFunction& entry,
                                  const std::vector<std::string>& order,
                                  const std::set<int>& explicitTexCoords)
{
    if (order.empty()) return;

    // Which implicit inputs survive and how many consecutive TEXCOORD slots
    // each needs (1 for scalar/vector, matrixRows for a matrix).
    std::set<std::string> read;
    std::set<IRValueID> used;
    std::map<std::string, int> slotCount;
    for (const auto& p : entry.parameters) {
        if (p.type.baseType == IRType::Void) {
            for (const auto& m : p.inputMembers)
                if (!m.uniform && m.inferredSemantic)
                    slotCount[p.name + "." + m.path] =
                        (m.type.isMatrix() && !m.type.isArray()) ? std::max(1, m.type.matrixRows) : 1;
        } else if (p.inferredSemantic) {
            slotCount[p.name] =
                (p.type.isMatrix() && !p.type.isArray()) ? std::max(1, p.type.matrixRows) : 1;
        }
    }
    for (const auto& block : entry.blocks) {
        if (!block) continue;
        for (const auto& inst : block->instructions) {
            if (!inst) continue;
            for (IRValueID op : inst->operands) used.insert(op);
            if ((inst->op == IROp::LoadAttribute || inst->op == IROp::LoadVarying) &&
                inst->inferredSemantic && !inst->fieldName.empty()) {
                const std::string qname = implicitInputName(*inst);
                read.insert(qname);
                if (!slotCount.count(qname))
                    slotCount[qname] = (inst->resultType.isMatrix() && !inst->resultType.isArray())
                        ? std::max(1, inst->resultType.matrixRows) : 1;
            }
        }
    }
    for (const auto& p : entry.parameters)
        if (p.inferredSemantic && used.count(p.valueId))
            read.insert(p.name);
    // An input that flows into an inlined call's return value claims its
    // slot even when nothing reads it any more (t_8c4a982e, measured); its
    // record stays unreferenced.
    read.insert(entry.claimedImplicitInputs.begin(), entry.claimedImplicitInputs.end());

    // Lowest free contiguous block of `slots` indices, declaration order,
    // explicit TEXCOORDs reserved (measured: an implicit 3x3 matrix skips a
    // 1-slot gap before an explicit TEXCOORD1 and takes TEX2..4, then a later
    // scalar/vector fills TEX0).
    std::set<int> usedSlots(explicitTexCoords.begin(), explicitTexCoords.end());
    std::map<std::string, int> index;
    const auto take = [&](const std::string& name) {
        if (!read.count(name) || index.count(name)) return;
        const auto scIt = slotCount.find(name);
        const int slots = (scIt != slotCount.end()) ? scIt->second : 1;
        int base = 0;
        for (;; ++base) {
            bool free = true;
            for (int r = 0; r < slots; ++r)
                if (usedSlots.count(base + r)) { free = false; break; }
            if (free) break;
        }
        for (int r = 0; r < slots; ++r) usedSlots.insert(base + r);
        index[name] = base;
    };
    // Each element of an array is an input of its own (measured: v[3] with
    // v[0] and v[2] read takes two indices).
    int elements = 0;
    for (const std::string& name : read)
        if (const size_t at = name.rfind('['); at != std::string::npos)
            elements = std::max(elements, std::atoi(name.c_str() + at + 1) + 1);
    for (const std::string& name : order) {
        take(name);
        for (int k = 0; k < elements; ++k) take(name + "[" + std::to_string(k) + "]");
    }

    for (auto& block : entry.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst || !inst->inferredSemantic || inst->fieldName.empty()) continue;
            if (inst->op != IROp::LoadAttribute && inst->op != IROp::LoadVarying) continue;
            const auto it = index.find(implicitInputName(*inst));
            if (it == index.end()) continue;   // not an implicit TEXCOORD
            inst->semanticIndex = it->second;
            inst->rawSemanticName = "TEXCOORD" + std::to_string(it->second);
        }
    }
    for (auto& p : entry.parameters) {
        if (!p.inferredSemantic || p.semanticName != "TEXCOORD") continue;
        if (p.type.isArray()) {
            p.elementSlots.clear();
            for (int k = 0; k < p.type.arraySize; ++k) {
                const auto it = index.find(p.name + "[" + std::to_string(k) + "]");
                p.elementSlots.push_back(it == index.end() ? -1 : it->second);
            }
            continue;
        }
        const auto it = index.find(p.name);
        if (it != index.end()) {
            p.semanticIndex = it->second;
            p.rawSemanticName = "TEXCOORD" + std::to_string(it->second);
        } else {
            // Unread: no TEXCOORD; the container records it UNDEFINED.
            p.semanticName.clear();
            p.rawSemanticName.clear();
        }
    }
}

} // namespace rsx_cg
