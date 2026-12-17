#pragma once
// One value id per distinct constant.  The frontend gives every literal
// its own IRConstant, so `1.0 / k.x` written twice was two divides that
// common-subexpression elimination could not merge: it compares operand
// ids, and the two `1.0`s had different ones (measured: the established compiler
// computes the reciprocal once).  Constants with the same type and the
// same bits (so 0.0 and -0.0, or two NaN payloads, stay apart) are
// rewritten to the lowest id among them.

#include "ir.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace rsx_cg {

inline std::string constantKey(const IRConstant& c)
{
    const IRTypeInfo& t = c.type;
    std::string key = std::to_string(static_cast<int>(t.baseType)) + ":" +
                      std::to_string(static_cast<int>(t.elementType)) + ":" +
                      std::to_string(t.vectorSize) + ":" + std::to_string(t.matrixRows) + ":" +
                      std::to_string(t.matrixCols) + ":" + std::to_string(t.arraySize) + "|" +
                      std::to_string(c.value.index()) + "|";
    const auto bits = [](float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; };
    if (const auto* v = std::get_if<bool>(&c.value)) key += *v ? "1" : "0";
    else if (const auto* v = std::get_if<int32_t>(&c.value)) key += std::to_string(*v);
    else if (const auto* v = std::get_if<uint32_t>(&c.value)) key += std::to_string(*v);
    else if (const auto* v = std::get_if<float>(&c.value)) key += std::to_string(bits(*v));
    else if (const auto* v = std::get_if<std::vector<float>>(&c.value))
        for (float f : *v) key += std::to_string(bits(f)) + ",";
    key += "|";
    for (int64_t i : c.intValues) key += std::to_string(i) + ",";
    return key;
}

// Returns whether any operand was rewritten.
inline bool canonicalizeConstants(IRFunction& fn)
{
    std::map<IRValueID, const IRConstant*> constants;   // ordered: lowest id wins
    for (const auto& [id, value] : fn.values)
        if (const auto* c = dynamic_cast<const IRConstant*>(value.get())) constants[id] = c;
    std::map<std::string, IRValueID> first;
    std::map<IRValueID, IRValueID> canonical;
    for (const auto& [id, c] : constants) {
        const auto [it, inserted] = first.emplace(constantKey(*c), id);
        if (!inserted) canonical[id] = it->second;
    }
    if (canonical.empty()) return false;
    bool changed = false;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst) continue;
            for (IRValueID& op : inst->operands) {
                const auto it = canonical.find(op);
                if (it != canonical.end()) { op = it->second; changed = true; }
            }
        }
    }
    return changed;
}

// One spelling per lane read.  `v.y` is a scalar VecShuffle of v, while the
// lowering of any(v) or of a lane of a sub-swizzle (`v.zw[0]`) produces a
// VecExtract with a constant index, possibly of a VecShuffle.  The emitter
// reads both the same way, but common-subexpression elimination compares
// opcodes and operand ids, so once fragment literals share one id the
// explicit spelling merged its comparisons and any(v) did not (any-reduction:
// 31 vs 40 instructions for the two forms).  A constant-index extract becomes
// a scalar shuffle, and a shuffle of a shuffle becomes one shuffle of the
// original vector.  Matrices are left alone (an extract there is a row).
// Returns whether any instruction was rewritten.
inline bool canonicalizeLaneReads(IRFunction& fn)
{
    std::map<IRValueID, IRInstruction*> defs;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions)
            if (inst && inst->result != InvalidIRValue) defs[inst->result] = inst.get();
    }
    const auto vectorOf = [&](IRValueID id) -> int {   // lanes of a plain vector value, 0 otherwise
        const IRTypeInfo* t = nullptr;
        if (const IRValue* v = fn.getValue(id)) t = &v->type;
        else if (const auto d = defs.find(id); d != defs.end()) t = &d->second->resultType;
        if (!t || t->matrixRows > 0 || t->matrixCols > 0 || t->arraySize > 0) return 0;
        return t->vectorSize;
    };
    const auto constantLane = [&](IRValueID id, int& out) -> bool {
        const auto* c = dynamic_cast<const IRConstant*>(fn.getValue(id));
        if (!c) return false;
        if (const auto* i = std::get_if<int32_t>(&c->value)) out = *i;
        else if (const auto* u = std::get_if<uint32_t>(&c->value)) out = static_cast<int>(*u);
        else if (const auto* f = std::get_if<float>(&c->value)) {
            if (static_cast<float>(static_cast<int>(*f)) != *f) return false;
            out = static_cast<int>(*f);
        } else return false;
        return true;
    };
    bool changed = false;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst || inst->operands.empty()) continue;
            const int width = inst->resultType.vectorSize;
            if (inst->resultType.matrixRows > 0 || inst->resultType.matrixCols > 0 ||
                inst->resultType.arraySize > 0 || width < 1 || width > 4)
                continue;
            if (inst->op == IROp::VecExtract && width == 1) {
                const int lanes = vectorOf(inst->operands[0]);
                int lane = inst->componentIndex;
                if (lanes < 2 || (inst->operands.size() >= 2 && !constantLane(inst->operands[1], lane)) ||
                    lane < 0 || lane >= lanes)
                    continue;
                inst->op = IROp::VecShuffle;
                inst->operands.resize(1);
                inst->swizzleMask = lane;
                inst->componentIndex = 0;
                changed = true;
            }
            if (inst->op != IROp::VecShuffle || inst->operands.size() != 1) continue;
            const auto inner = defs.find(inst->operands[0]);
            if (inner == defs.end() || inner->second->op != IROp::VecShuffle ||
                inner->second->operands.size() != 1 || vectorOf(inner->second->operands[0]) < 2)
                continue;
            int mask = 0;
            for (int i = 0; i < width; ++i) {
                const int mid = (inst->swizzleMask >> (2 * i)) & 3;
                mask |= ((inner->second->swizzleMask >> (2 * mid)) & 3) << (2 * i);
            }
            inst->operands[0] = inner->second->operands[0];
            inst->swizzleMask = mask;
            changed = true;
        }
    }
    return changed;
}

// `v.w = 1; c = v.xyz;` reads lanes the component write left alone.  When every
// reader of the written vector does, they read the vector from before the
// write and the write dies; a vertex program otherwise builds the whole vector
// in a register first.  A write another reader needs stays as it is: its
// vector is in a register anyway, and a second live vector costs instructions
// (measured on three shaders).  Returns whether any instruction was rewritten.
inline bool readPastComponentWrites(IRFunction& fn)
{
    std::map<IRValueID, std::vector<IRInstruction*>> readers;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions)
            if (inst) for (const IRValueID operand : inst->operands) readers[operand].push_back(inst.get());
    }
    const auto lanesRead = [](const IRInstruction& inst) -> unsigned {   // 15 when not a plain lane read
        const IRTypeInfo& type = inst.resultType;
        if (inst.operands.size() != 1 || type.matrixRows > 0 || type.matrixCols > 0 || type.arraySize > 0) return 15u;
        if (inst.op == IROp::VecExtract && inst.componentIndex >= 0 && inst.componentIndex < 4)
            return 1u << inst.componentIndex;
        if (inst.op != IROp::VecShuffle || type.vectorSize < 1 || type.vectorSize > 4) return 15u;
        unsigned read = 0;
        for (int i = 0; i < type.vectorSize; ++i) read |= 1u << ((inst.swizzleMask >> (2 * i)) & 3);
        return read;
    };
    bool changed = false;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        // Last write first: its readers then count as readers of the one before.
        for (auto it = block->instructions.rbegin(); it != block->instructions.rend(); ++it) {
            const IRInstruction* write = it->get();
            if (!write || write->op != IROp::VecInsert || write->operands.size() != 2 ||
                write->operands[0] == InvalidIRValue || write->resultType.matrixRows > 0 ||
                write->resultType.matrixCols > 0 || write->resultType.arraySize > 0 ||
                write->componentIndex < 0 || write->componentIndex > 3)
                continue;
            const auto found = readers.find(write->result);
            if (found == readers.end()) continue;
            const std::vector<IRInstruction*> all = found->second;
            if (all.empty() || std::any_of(all.begin(), all.end(), [&](const IRInstruction* reader) {
                    return (lanesRead(*reader) & (1u << write->componentIndex)) != 0; }))
                continue;
            std::vector<IRInstruction*>& before = readers[write->operands[0]];
            before.erase(std::remove(before.begin(), before.end(), write), before.end());
            for (IRInstruction* reader : all) {
                reader->operands[0] = write->operands[0];
                before.push_back(reader);
            }
            readers.erase(write->result);
            changed = true;
        }
    }
    return changed;
}

// Arithmetic on fixed numbers: a sum of filter weights is one number, not one
// instruction for each weight.  Full-precision float only, calculated in
// binary32 like the instructions it replaces.  A result that is not a normal
// number or 0 is left to the program.  Returns whether anything was replaced.
inline bool foldFixedArithmetic(IRFunction& fn)
{
    const auto plainFloat = [](const IRTypeInfo& t) {
        return t.matrixRows == 0 && t.matrixCols == 0 && t.arraySize == 0 && t.vectorSize >= 1 && t.vectorSize <= 4 &&
               (t.vectorSize == 1 ? t.baseType : t.elementType) == IRType::Float32;
    };
    const auto numbers = [&](IRValueID id, size_t width, std::vector<float>& out) {
        const auto* c = dynamic_cast<const IRConstant*>(fn.getValue(id));
        if (!c || !plainFloat(c->type)) return false;
        if (const auto* f = std::get_if<float>(&c->value)) out.assign(width, *f);
        else if (const auto* v = std::get_if<std::vector<float>>(&c->value)) out = *v;
        else return false;
        return out.size() == width;
    };
    std::map<IRValueID, IRValueID> fixed;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst) continue;
            for (IRValueID& operand : inst->operands)
                if (const auto it = fixed.find(operand); it != fixed.end()) operand = it->second;
            const bool unary = inst->op == IROp::Neg;
            if ((!unary && inst->op != IROp::Add && inst->op != IROp::Sub && inst->op != IROp::Mul &&
                 inst->op != IROp::Div) || inst->operands.size() != (unary ? 1u : 2u) || !plainFloat(inst->resultType))
                continue;
            const size_t width = static_cast<size_t>(inst->resultType.vectorSize);
            std::vector<float> a, b;
            if (!numbers(inst->operands[0], width, a) || !numbers(inst->operands[unary ? 0 : 1], width, b)) continue;
            bool normal = true;
            for (size_t i = 0; i < width; ++i) {
                const float x = a[i], y = b[i];
                if (inst->op == IROp::Div && y == 0.0f) { normal = false; break; }
                a[i] = unary ? -x : inst->op == IROp::Add ? x + y : inst->op == IROp::Sub ? x - y
                             : inst->op == IROp::Mul ? x * y : x / y;
                const bool zeroFromMul = inst->op == IROp::Mul && a[i] == 0.0f && x != 0.0f && y != 0.0f;
                const bool zeroFromDiv = inst->op == IROp::Div && a[i] == 0.0f && x != 0.0f;
                normal = normal && (a[i] == 0.0f || std::isnormal(a[i])) && !zeroFromMul && !zeroFromDiv;
            }
            if (!normal) continue;
            fixed[inst->result] = width == 1 ? fn.createConstant(inst->resultType, a[0])->id
                                             : fn.createConstant(inst->resultType, a)->id;
        }
    }
    if (fixed.empty()) return false;
    for (auto& block : fn.blocks) {   // readers in front of the definition in block order
        if (!block) continue;
        for (auto& inst : block->instructions)
            if (inst)
                for (IRValueID& operand : inst->operands)
                    if (const auto it = fixed.find(operand); it != fixed.end()) operand = it->second;
        auto& list = block->instructions;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const std::unique_ptr<IRInstruction>& inst) {
            return inst && fixed.count(inst->result) != 0; }), list.end());
    }
    return true;
}

// `uv + float2(x, 0)`: (uv.x + x, uv.y).  The vector with the 0 took a load of
// the 0 and the calculation of x before the addition; now x is calculated and
// added in one step and uv.y is copied.  Only where nothing else reads that
// vector and one component of it is not 0: with a second reader it is built
// once for both, so equal vectors have to be merged before this runs.  Not
// where x is a product that one instruction cannot add to: a factor from
// another interpolated input (an instruction reads one input), or two fixed
// factors, which are one number as long as the product stands alone.
// Returns whether anything was rewritten.
inline bool splitAdditionsOfZero(IRFunction& fn)
{
    std::map<IRValueID, const IRInstruction*> defs;
    std::map<IRValueID, int> uses;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst) continue;
            if (inst->result != InvalidIRValue) defs[inst->result] = inst.get();
            for (const IRValueID operand : inst->operands) ++uses[operand];
        }
    }
    const auto typeOf = [&](IRValueID id) -> const IRTypeInfo* {
        if (const auto d = defs.find(id); d != defs.end()) return &d->second->resultType;
        const IRValue* v = fn.getValue(id);
        return v ? &v->type : nullptr;
    };
    const auto floatLanes = [](const IRTypeInfo* t) -> int {   // 0: not a plain float or half value
        if (!t || t->matrixRows > 0 || t->matrixCols > 0 || t->arraySize > 0) return 0;
        const IRType e = t->vectorSize > 1 ? t->elementType : t->baseType;
        return e == IRType::Float32 || e == IRType::Float16 ? t->vectorSize : 0;
    };
    const auto isZero = [&](IRValueID id) {
        const auto* c = dynamic_cast<const IRConstant*>(fn.getValue(id));
        if (!c) return false;
        if (const auto* f = std::get_if<float>(&c->value)) return *f == 0.0f;
        if (const auto* i = std::get_if<int32_t>(&c->value)) return *i == 0;
        return false;
    };
    const auto scalar = [](const IRTypeInfo& t) {
        return t.elementType == IRType::Float16 ? IRTypeInfo::Half() : IRTypeInfo::Float();
    };
    const auto behindLaneReads = [&](IRValueID id) {
        for (auto d = defs.find(id); d != defs.end() && d->second->op == IROp::VecShuffle &&
                                     d->second->operands.size() == 1; d = defs.find(id))
            id = d->second->operands[0];
        return id;
    };
    const auto isFixed = [&](IRValueID id) { return dynamic_cast<const IRConstant*>(fn.getValue(id)) != nullptr; };
    const auto isInput = [&](IRValueID id) {
        const auto d = defs.find(id);
        if (d != defs.end()) return d->second->op == IROp::LoadAttribute;
        return std::any_of(fn.parameters.begin(), fn.parameters.end(), [&](const IRParameter& p) {
            return p.valueId == id && p.storage != StorageQualifier::Uniform; });
    };
    const auto joins = [&](IRValueID part, IRValueID plain) {
        const auto product = defs.find(part);
        if (product == defs.end() || product->second->op != IROp::Mul) return true;
        const IRValueID base = behindLaneReads(plain);
        bool fixedFactor = false, fixedInside = false;
        for (const IRValueID operand : product->second->operands) {
            const IRValueID factor = behindLaneReads(operand);
            if (isInput(factor) && isInput(base) && factor != base) return false;
            fixedFactor |= isFixed(factor);
            if (const auto inner = defs.find(factor); inner != defs.end() && inner->second->op == IROp::Mul)
                for (const IRValueID f : inner->second->operands) fixedInside |= isFixed(behindLaneReads(f));
        }
        return !(fixedFactor && fixedInside);
    };
    bool changed = false;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (size_t at = 0; at < block->instructions.size(); ++at) {
            IRInstruction* inst = block->instructions[at].get();
            if (!inst || (inst->op != IROp::Add && inst->op != IROp::Sub) || inst->operands.size() != 2 ||
                inst->shortCircuitRhs) continue;
            const int width = floatLanes(&inst->resultType);
            if (width < 2 || width > 4) continue;
            int side = -1, lane = -1;
            for (int k = inst->op == IROp::Sub ? 1 : 0; k < 2 && side < 0; ++k) {
                const auto built = defs.find(inst->operands[k]);
                if (built == defs.end() || built->second->op != IROp::VecConstruct || uses[built->first] != 1 ||
                    built->second->operands.size() != static_cast<size_t>(width) ||
                    floatLanes(&built->second->resultType) != width || floatLanes(typeOf(inst->operands[1 - k])) != width)
                    continue;
                int others = 0;
                for (int i = 0; i < width; ++i)
                    if (!isZero(built->second->operands[i])) { ++others; lane = i; }
                if (others == 1 && floatLanes(typeOf(built->second->operands[lane])) == 1 &&
                    joins(built->second->operands[lane], inst->operands[1 - k])) side = k;
            }
            if (side < 0) continue;
            const IRInstruction* built = defs[inst->operands[side]];
            const IRValueID plain = inst->operands[1 - side];
            const IRTypeInfo from = scalar(*typeOf(plain)), to = scalar(inst->resultType);
            std::vector<std::unique_ptr<IRInstruction>> made;
            std::vector<IRValueID> parts;
            for (int i = 0; i < width; ++i) {
                auto read = std::make_unique<IRInstruction>(IROp::VecShuffle, fn.allocateValueId(), from);
                read->addOperand(plain);
                read->swizzleMask = i;
                read->loc = inst->loc;
                parts.push_back(read->result);
                made.push_back(std::move(read));
            }
            auto sum = std::make_unique<IRInstruction>(inst->op, fn.allocateValueId(), to);
            sum->addOperand(side == 0 ? built->operands[lane] : parts[lane]);
            sum->addOperand(side == 0 ? parts[lane] : built->operands[lane]);
            sum->loc = inst->loc;
            parts[lane] = sum->result;
            made.push_back(std::move(sum));
            inst->op = IROp::VecConstruct;
            inst->operands = parts;
            for (auto& one : made) one->parentBlock = block.get();
            const size_t count = made.size();
            block->instructions.insert(block->instructions.begin() + static_cast<std::ptrdiff_t>(at),
                                       std::make_move_iterator(made.begin()), std::make_move_iterator(made.end()));
            at += count;
            changed = true;
        }
    }
    return changed;
}

// `int(floor(x))`: the value is whole already, its readers take it as it is.
inline bool dropWholeCuts(IRFunction& fn)
{
    std::map<IRValueID, const IRInstruction*> defs;
    std::map<IRValueID, IRValueID> whole;
    for (auto& block : fn.blocks)
        if (block)
            for (auto& inst : block->instructions)
                if (inst) defs[inst->result] = inst.get();
    for (const auto& [id, inst] : defs) {
        const IRType element = inst->resultType.isVector() ? inst->resultType.elementType : inst->resultType.baseType;
        if (inst->op != IROp::FloatToInt || inst->operands.size() != 1 || element != IRType::Int32) continue;
        auto def = defs.find(inst->operands[0]);
        while (def != defs.end() && def->second->op == IROp::VecShuffle && def->second->operands.size() == 1)
            def = defs.find(def->second->operands[0]);
        if (def != defs.end() && (def->second->op == IROp::Floor || def->second->op == IROp::Ceil ||
                                  def->second->op == IROp::Round || def->second->op == IROp::Trunc))
            whole[id] = inst->operands[0];
    }
    if (whole.empty()) return false;
    bool changed = false;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst) continue;
            for (IRValueID& operand : inst->operands)
                if (const auto it = whole.find(operand); it != whole.end()) {
                    operand = it->second;
                    changed = true;
                }
        }
    }
    return changed;
}

// `(s + t % 2) % 2 == 0`: a remainder by a power of two whose sign nobody sees.
// x % c is x - c * trunc(x / c); with floor instead of trunc, two instructions
// shorter, it differs by exactly c for a negative x.  That changes neither a
// test against zero nor another remainder by c (or a divisor of c) taken the
// same way.  Only for powers of two: x / c is exact there, so floor is too.
inline bool floorSignlessRemainders(IRFunction& fn)
{
    std::map<IRValueID, IRInstruction*> defs;
    std::map<IRValueID, std::vector<IRInstruction*>> readers;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst) continue;
            defs[inst->result] = inst.get();
            for (const IRValueID operand : inst->operands) readers[operand].push_back(inst.get());
        }
    }
    const auto number = [&](IRValueID id, double& out) {
        const auto* c = dynamic_cast<const IRConstant*>(fn.getValue(id));
        if (!c) return false;
        if (const auto* f = std::get_if<float>(&c->value)) out = *f;
        else if (const auto* i = std::get_if<int32_t>(&c->value)) out = *i;
        else if (const auto* u = std::get_if<uint32_t>(&c->value)) out = *u;
        else return false;
        return true;
    };
    const auto isInt = [](const IRInstruction& inst) {
        return inst.resultType.baseType == IRType::Int32 && inst.resultType.vectorSize <= 1 &&
               inst.resultType.matrixRows == 0 && inst.resultType.arraySize == 0;
    };
    struct Remainder { IRInstruction *sub, *cut, *ratio; IRValueID x; double divisor; };
    std::vector<Remainder> all;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst || inst->op != IROp::Sub || inst->operands.size() != 2 || !isInt(*inst)) continue;
            const auto product = defs.find(inst->operands[1]);
            if (product == defs.end() || product->second->op != IROp::Mul || product->second->operands.size() != 2 ||
                readers[product->first].size() != 1) continue;
            for (int k = 0; k < 2; ++k) {
                double divisor = 0, factor = 0;
                const auto cut = defs.find(product->second->operands[1 - k]);
                if (!number(product->second->operands[k], divisor) || divisor < 2 ||
                    (static_cast<int64_t>(divisor) & (static_cast<int64_t>(divisor) - 1)) != 0 || cut == defs.end() ||
                    (cut->second->op != IROp::FloatToInt && cut->second->op != IROp::Floor) ||
                    cut->second->operands.size() != 1 || readers[cut->first].size() != 1) continue;
                const auto ratio = defs.find(cut->second->operands[0]);
                if (ratio == defs.end() || ratio->second->op != IROp::Mul || ratio->second->operands.size() != 2) continue;
                const int x = ratio->second->operands[0] == inst->operands[0] ? 0 : 1;
                if (ratio->second->operands[x] != inst->operands[0] ||
                    !number(ratio->second->operands[1 - x], factor) || factor * divisor != 1.0) continue;
                all.push_back({inst.get(), cut->second, ratio->second, inst->operands[0], divisor});
                break;
            }
        }
    }
    const auto floored = [&](IRValueID x, double divisor) {   // every reader belongs to such a remainder
        const std::vector<IRInstruction*>& uses = readers[x];
        return !uses.empty() && std::all_of(uses.begin(), uses.end(), [&](const IRInstruction* use) {
            return std::any_of(all.begin(), all.end(), [&](const Remainder& r) {
                return r.x == x && r.cut->op == IROp::Floor && (use == r.sub || use == r.ratio) &&
                       std::fmod(divisor, r.divisor) == 0.0; }); });
    };
    bool changed = false;
    for (bool again = true; again;) {
        again = false;
        for (Remainder& r : all) {
            if (r.cut->op == IROp::Floor) continue;
            const std::vector<IRInstruction*>& uses = readers[r.sub->result];
            if (uses.empty() || !std::all_of(uses.begin(), uses.end(), [&](const IRInstruction* use) {
                    double zero = 1;
                    if ((use->op == IROp::CmpEq || use->op == IROp::CmpNe) && use->operands.size() == 2)
                        return number(use->operands[use->operands[0] == r.sub->result ? 1 : 0], zero) && zero == 0;
                    return ((use->op == IROp::Add || use->op == IROp::Sub) && isInt(*use) &&
                            floored(use->result, r.divisor)) || floored(r.sub->result, r.divisor);
                })) continue;
            r.cut->op = IROp::Floor;
            changed = again = true;
        }
    }
    return changed;
}

inline bool sameShape(const IRTypeInfo& a, const IRTypeInfo& b)
{
    return a.baseType == b.baseType && a.elementType == b.elementType && a.vectorSize == b.vectorSize &&
           a.arraySize == b.arraySize && a.isMatrix() == b.isMatrix();
}

// `if (a) k = t.x; else if (b) k = t.y; ...` with an int k: one float-to-int
// after the selection instead of one in every arm, three instructions each.
// A constant arm is a whole number already, so cutting it changes nothing.
inline bool cutAfterSelection(IRFunction& fn)
{
    std::map<IRValueID, IRInstruction*> defs;
    std::map<IRValueID, int> uses;
    for (auto& block : fn.blocks) {
        if (!block) continue;
        for (auto& inst : block->instructions) {
            if (!inst) continue;
            if (inst->op == IROp::LoopBegin) return false;   // never move a conversion into a loop
            defs[inst->result] = inst.get();
            for (const IRValueID operand : inst->operands) ++uses[operand];
        }
    }
    bool changed = false;
    for (bool again = true; again;) {
        again = false;
        for (auto& block : fn.blocks) {
            if (!block) continue;
            auto& insts = block->instructions;
            for (size_t i = 0; i < insts.size(); ++i) {
                IRInstruction* select = insts[i].get();
                if (!select || select->op != IROp::Select || select->operands.size() != 3 ||
                    select->resultType.isMatrix() || select->resultType.arraySize != 0) continue;
                IRTypeInfo real = select->resultType;
                IRType& element = real.isVector() ? real.elementType : real.baseType;
                if (element != IRType::Int32 && element != IRType::UInt32) continue;
                element = IRType::Float32;
                IRValueID arms[2] = {InvalidIRValue, InvalidIRValue};
                int cuts = 0;
                for (int k = 0; k < 2; ++k) {
                    const IRValueID arm = select->operands[k + 1];
                    const auto def = defs.find(arm);
                    if (def != defs.end() && def->second->op == IROp::FloatToInt && uses[arm] == 1 &&
                        def->second->operands.size() == 1 && sameShape(def->second->resultType, select->resultType)) {
                        arms[k] = def->second->operands[0];
                        ++cuts;
                    } else if (const auto* c = dynamic_cast<const IRConstant*>(fn.getValue(arm)); c && !real.isVector()) {
                        if (const auto* s = std::get_if<int32_t>(&c->value); s && std::abs(static_cast<double>(*s)) <= 16777216.0)
                            arms[k] = fn.createConstant(IRTypeInfo::Float(), static_cast<float>(*s))->id;
                        else if (const auto* u = std::get_if<uint32_t>(&c->value); u && *u <= 16777216u)
                            arms[k] = fn.createConstant(IRTypeInfo::Float(), static_cast<float>(*u))->id;
                    }
                }
                if (cuts == 0 || arms[0] == InvalidIRValue || arms[1] == InvalidIRValue) continue;
                auto cut = std::make_unique<IRInstruction>(IROp::FloatToInt, select->result, select->resultType);
                select->result = fn.allocateValueId();
                select->resultType = real;
                select->operands[1] = arms[0];
                select->operands[2] = arms[1];
                cut->operands = {select->result};
                defs[cut->result] = cut.get();
                defs[select->result] = select;
                ++uses[arms[0]];
                ++uses[arms[1]];
                uses[select->result] = 1;
                insts.insert(insts.begin() + static_cast<std::ptrdiff_t>(i) + 1, std::move(cut));
                changed = again = true;
            }
        }
    }
    return changed;
}

} // namespace rsx_cg
