#include <algorithm>
#include <vector>
#include "ir_builder.h"
#include "ir_last_definition.h"
#include "../frontend/ast_walk.h"
#include "../frontend/typed_texture_table.h"
#include "../../fp_sampler_bindings.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <sstream>
#include <set>
#include <unordered_set>
#include <functional>
#include <utility>

static bool exprHasSideEffects(const ExprNode* e);
namespace
{
bool writesTo(const StmtNode* code, const DeclNode* variable);
bool writesTo(const ExprNode* code, const DeclNode* variable);
bool extractFloatComponents(IRFunction& fn, IRValueID id, std::vector<float>& out);
bool extractIntScalar(IRFunction& fn, IRValueID id, int32_t& out);
}

// A half matrix is put together from float rows: a run-time value stored in a half
// keeps all its digits until it is computed with, as in a half variable (measured).
static bool isFloatOrHalf(IRType type) { return type == IRType::Float32 || type == IRType::Float16; }
static bool sameNumberKind(IRType a, IRType b) { return a == b || (isFloatOrHalf(a) && isFloatOrHalf(b)); }

// Selection of a uniform struct argument observes completed argument state,
// except when the index itself changes state. Unknown calls cannot safely be
// assigned either evaluation time.
enum class StructIndexEffect { Pure, Writes, Unknown };
static StructIndexEffect structIndexEffect(const ExprNode* e)
{
    using E = StructIndexEffect;
    if (!e) return E::Unknown;
    auto merge = [](E a, E b) { return std::max(a, b); };
    switch (e->kind) {
    case ExprKind::Identifier: case ExprKind::Literal: case ExprKind::Sizeof:
        return E::Pure;
    case ExprKind::Unary: {
        const auto* u = static_cast<const UnaryExpr*>(e);
        const bool writes = u->op == UnaryOp::PreIncrement || u->op == UnaryOp::PostIncrement ||
            u->op == UnaryOp::PreDecrement || u->op == UnaryOp::PostDecrement;
        return merge(writes ? E::Writes : E::Pure, structIndexEffect(u->operand.get()));
    }
    case ExprKind::Binary: {
        const auto* b = static_cast<const BinaryExpr*>(e);
        const bool writes = TypeOperations::isAssignmentOp(b->op);
        return merge(writes ? E::Writes : E::Pure,
            merge(structIndexEffect(b->left.get()), structIndexEffect(b->right.get())));
    }
    case ExprKind::Call: {
        const auto* c = static_cast<const CallExpr*>(e);
        static const std::unordered_set<std::string> pure = {
            "abs", "floor", "ceil", "round", "trunc", "min", "max", "clamp",
            "sign", "frac", "saturate", "sqrt", "rsqrt", "pow", "exp", "exp2",
            "log", "log2", "sin", "cos", "tan", "asin", "acos", "atan", "atan2"
        };
        if (c->resolvedFunction || !pure.count(c->functionName)) return E::Unknown;
        E effect = E::Pure;
        for (const auto& a : c->arguments) effect = merge(effect, structIndexEffect(a.get()));
        return effect;
    }
    case ExprKind::Constructor: {
        E effect = E::Pure;
        for (const auto& a : static_cast<const ConstructorExpr*>(e)->arguments)
            effect = merge(effect, structIndexEffect(a.get()));
        return effect;
    }
    case ExprKind::Cast: return structIndexEffect(static_cast<const CastExpr*>(e)->operand.get());
    case ExprKind::MemberAccess: return structIndexEffect(static_cast<const MemberAccessExpr*>(e)->object.get());
    case ExprKind::Index: {
        const auto* i = static_cast<const IndexExpr*>(e);
        return merge(structIndexEffect(i->array.get()), structIndexEffect(i->index.get()));
    }
    case ExprKind::Ternary: {
        const auto* t = static_cast<const TernaryExpr*>(e);
        return merge(structIndexEffect(t->condition.get()),
            merge(structIndexEffect(t->thenExpr.get()), structIndexEffect(t->elseExpr.get())));
    }
    default: return E::Unknown;
    }
}

namespace
{
bool arrayStorageKey(ExprNode* expr, std::string& key,
                     const std::function<bool(ExprNode*, int64_t&)>* rowIndex = nullptr);
constexpr float kPiDiv180 = 0.017453292519943295769f;
constexpr float k180DivPi = 57.295779513082320876f;

std::optional<float> angleConversionScale(const std::string& name)
{
    if (name == "radians") return kPiDiv180;
    if (name == "degrees") return k180DivPi;
    return std::nullopt;
}

// The binding of one member of a file-scope uniform struct (measured).  Its own
// semantic wins.  Else it takes the one of the struct: `uniform S p : C5` gives
// the members c5, c6, ..., one register per matrix row and array element, and
// each records C5.  A sampler takes the unit at the current position and does
// not move it; a member with its own semantic does not move it either.  A plain
// C, or any other name, is only recorded.  Returns false for a TEXUNIT on a
// number, which the established compiler refuses.
template<class Semantic>
bool bindUniformMember(IRGlobal& member, const StructField& field, const Semantic& outer, int& position)
{
    const auto take = [&](const Semantic& semantic) {
        member.semanticName = semantic.name;
        member.rawSemanticName = semantic.rawName;
        member.bracketText = semantic.bracket;
        member.semanticIndex = semantic.index;
        if (semantic.hasExplicitRegister())
        {
            member.explicitRegisterBank = semantic.explicitRegisterBank;
            member.explicitRegisterIndex = semantic.explicitRegisterIndex;
        }
    };
    const bool sampler = field.type &&
        (field.type->isSampler() || (field.type->elementType && field.type->elementType->isSampler()));
    if (!field.semantic.isEmpty()) { take(field.semantic); return true; }
    if (outer.isEmpty()) return true;

    take(outer);
    const char bank = member.explicitRegisterBank;
    if (bank == 'C' || bank == 'S')
    {
        // As a name, so that every member records the number that was written.
        member.semanticName = bank == 'C' ? "C" : "TEXUNIT";
        member.semanticIndex = member.explicitRegisterIndex;
        member.rawSemanticName = member.semanticName + std::to_string(member.semanticIndex);
        member.bracketText.clear();
        member.explicitRegisterBank = IRGlobal{}.explicitRegisterBank;
        member.explicitRegisterIndex = IRGlobal{}.explicitRegisterIndex;
    }
    std::string name = member.semanticName;
    for (char& letter : name) letter = static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
    if (name == "TEXUNIT") return sampler;
    if (name != "C") return true;
    const std::string& written = member.rawSemanticName;
    const bool numbered = !member.bracketText.empty() ||
        (!written.empty() && std::isdigit(static_cast<unsigned char>(written.back())));
    if (numbered) member.semanticIndex += position;
    else if (!sampler) member.semanticName.clear();
    if (!sampler)
        position += (member.type.isMatrix() ? member.type.matrixRows : 1) *
                    (member.type.isArray() ? member.type.arraySize : 1);
    return true;
}

// Broadcast a one-element vector to n copies of that element.  Written as
// v.assign(n, v[0]) this is undefined behaviour - assign's value may not be a
// reference into the container - and the result depends on the standard
// library: libstdc++ copies the value first, libc++ reads it after clearing
// the storage and broadcasts garbage, which made a libc++-built compiler
// refuse `uniform float4 c = 0.5;` (tests/shader-compiler/
// cross-stl-determinism-test.sh).  Copy the element first.
template <class V>
void broadcastFirst(V& v, size_t n)
{
    const typename V::value_type first = v[0];
    v.assign(n, first);
}
}

// ============================================================================
// Constructor/Destructor
// ============================================================================

IRBuilder::IRBuilder() = default;
IRBuilder::~IRBuilder() = default;

// ============================================================================
// Error Handling
// ============================================================================

void IRBuilder::error(const std::string& msg)
{
    errors_.push_back("IR generation error: " + withSourceNames(msg));
}

void IRBuilder::error(const SourceLocation& loc, const std::string& msg)
{
    errors_.push_back(loc.toString() + ": IR generation error: " + withSourceNames(msg));
}

std::string IRBuilder::makeLabel(const std::string& prefix)
{
    return prefix + std::to_string(labelCounter_++);
}

static bool isBitOp(IROp op)
{
    return op == IROp::And || op == IROp::Or || op == IROp::Xor || op == IROp::Shl || op == IROp::Shr;
}

static bool holdsFloats(const IRTypeInfo& type)
{
    const IRType element = type.isVector() ? type.elementType : type.baseType;
    return element == IRType::Float32 || element == IRType::Float16;
}

static bool isSmallInteger(BaseType type)
{
    return type == BaseType::Short || type == BaseType::UShort || type == BaseType::Char || type == BaseType::UChar;
}

static bool isSmallInteger(const ExprNode* e)
{
    return e && e->resolvedType && isSmallInteger(e->resolvedType->baseType);
}

static bool isUnsignedSmall(BaseType type)
{
    return type == BaseType::UShort || type == BaseType::UChar;
}

// The type in which two operands of small types meet, for + - * / % and the
// comparisons: the wider one, or the unsigned one of two with the same width.
// (short)-9 / (unsigned short)2 is 65527 / 2.  None when one is no small type: an
// unsigned short or char counts as an int next to an int.
static std::optional<BaseType> commonSmallType(const ExprNode* left, const ExprNode* right)
{
    if (!isSmallInteger(left) || !isSmallInteger(right)) return std::nullopt;
    const BaseType a = left->resolvedType->baseType, b = right->resolvedType->baseType;
    const auto isShort = [](BaseType t) { return t == BaseType::Short || t == BaseType::UShort; };
    if (isShort(a) != isShort(b)) return isShort(a) ? a : b;
    return isUnsignedSmall(b) ? b : a;
}

// Next to an unsigned right side the left one is converted, unless the right side
// is small and the left one is wider.
static bool comparesUnsigned(const BinaryExpr* e)
{
    if (const auto common = commonSmallType(e->left.get(), e->right.get())) return isUnsignedSmall(*common);
    return !isSmallInteger(e->right.get());
}

static int64_t cutToSmall(BaseType type, int64_t value)
{
    switch (type)
    {
    case BaseType::Short:  return static_cast<int16_t>(value);
    case BaseType::UShort: return static_cast<uint16_t>(value);
    case BaseType::Char:   return static_cast<int8_t>(value);
    case BaseType::UChar:  return static_cast<uint8_t>(value);
    default:               return value;
    }
}

// min and max of constants.  Of two equal zeros min gives the second and max the
// first (measured); fmin and fmax leave that sign to the C library.
static float constantMin(float a, float b)
{
    return std::isnan(b) || a < b ? a : b;
}

static float constantMax(float a, float b)
{
    return std::isnan(a) || a < b ? b : a;
}

// A number without its fraction modulo 2^32, for the unsigned types; 0 when it
// is not finite.  The remainder comes before the cast: -1e20 fits no integer type.
static uint32_t lowWord(double d)
{
    return std::isfinite(d) ? static_cast<uint32_t>(static_cast<int64_t>(std::fmod(d, 4294967296.0))) : 0;
}

// ============================================================================
// Main Build Entry Point
// ============================================================================

// Evaluate a file-scope const's initialiser to floats (file-scope-const-initializer).
// Deliberately NARROW: a scalar literal, or a constructor whose arguments
// are all scalar literals, with an optional leading unary minus.  Anything
// else returns false and the caller REFUSES the shader.
//
// Narrow rather than a general constant folder on purpose: the initialisers
// real shaders use are nearly all of this shape, and a half-right folder
// would put wrong numbers into containers that are otherwise well formed -
// the same class of silent damage this evaluator exists to remove.
namespace {

struct ConstEvalScalar
{
    enum class Kind { Int, UInt, Float, Bool };
    Kind kind = Kind::Int;
    int64_t i = 0;
    uint64_t u = 0;
    double f = 0.0;
    bool b = false;

    static ConstEvalScalar fromInt(int64_t val)
    {
        ConstEvalScalar s;
        s.kind = Kind::Int;
        s.i = val;
        return s;
    }

    static ConstEvalScalar fromUInt(uint64_t val)
    {
        ConstEvalScalar s;
        s.kind = Kind::UInt;
        s.u = val;
        return s;
    }

    static ConstEvalScalar fromFloat(double val)
    {
        ConstEvalScalar s;
        s.kind = Kind::Float;
        s.f = val;
        return s;
    }

    static ConstEvalScalar fromBool(bool val)
    {
        ConstEvalScalar s;
        s.kind = Kind::Bool;
        s.b = val;
        return s;
    }

    bool isTruthy() const
    {
        switch (kind)
        {
        case Kind::Int:   return i != 0;
        case Kind::UInt:  return u != 0;
        case Kind::Float: return f != 0.0;
        case Kind::Bool:  return b;
        }
        return false;
    }

    double asDouble() const
    {
        switch (kind)
        {
        case Kind::Int:   return static_cast<double>(i);
        case Kind::UInt:  return static_cast<double>(u);
        case Kind::Float: return f;
        case Kind::Bool:  return b ? 1.0 : 0.0;
        }
        return 0.0;
    }

    int64_t asInt64() const
    {
        switch (kind)
        {
        case Kind::Int:   return i;
        case Kind::UInt:  return static_cast<int64_t>(u);
        case Kind::Float: return static_cast<int64_t>(f);
        case Kind::Bool:  return b ? 1 : 0;
        }
        return 0;
    }
};

static bool convertScalar(const ConstEvalScalar& in, BaseType targetType, ConstEvalScalar& out)
{
    switch (targetType)
    {
    case BaseType::Bool:
        out = ConstEvalScalar::fromBool(in.isTruthy());
        return true;

    case BaseType::Int:
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            out = ConstEvalScalar::fromInt(static_cast<int32_t>(in.i));
            return true;
        case ConstEvalScalar::Kind::UInt:
            out = ConstEvalScalar::fromInt(static_cast<int32_t>(static_cast<uint32_t>(in.u)));
            return true;
        case ConstEvalScalar::Kind::Float: {
            double d = in.f;
            if (std::isnan(d) || std::isinf(d) || d < -2147483648.0 || d >= 2147483648.0)
                out = ConstEvalScalar::fromInt(-2147483648LL);
            else
                out = ConstEvalScalar::fromInt(static_cast<int32_t>(d));
            return true;
        }
        case ConstEvalScalar::Kind::Bool:
            out = ConstEvalScalar::fromInt(in.b ? 1 : 0);
            return true;
        }
        return false;

    case BaseType::UInt:
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            out = ConstEvalScalar::fromUInt(static_cast<uint32_t>(in.i));
            return true;
        case ConstEvalScalar::Kind::UInt:
            out = ConstEvalScalar::fromUInt(static_cast<uint32_t>(in.u));
            return true;
        case ConstEvalScalar::Kind::Float: {
            out = ConstEvalScalar::fromUInt(lowWord(in.f));
            return true;
        }
        case ConstEvalScalar::Kind::Bool:
            out = ConstEvalScalar::fromUInt(in.b ? 1 : 0);
            return true;
        }
        return false;

    case BaseType::Short:
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            out = ConstEvalScalar::fromInt(static_cast<int16_t>(in.i));
            return true;
        case ConstEvalScalar::Kind::UInt:
            out = ConstEvalScalar::fromInt(static_cast<int16_t>(static_cast<uint16_t>(in.u)));
            return true;
        case ConstEvalScalar::Kind::Float: {
            double d = in.f;
            int32_t i32 = (std::isnan(d) || std::isinf(d) || d < -2147483648.0 || d >= 2147483648.0)
                              ? static_cast<int32_t>(-2147483648LL)
                              : static_cast<int32_t>(d);
            out = ConstEvalScalar::fromInt(static_cast<int16_t>(i32));
            return true;
        }
        case ConstEvalScalar::Kind::Bool:
            out = ConstEvalScalar::fromInt(in.b ? 1 : 0);
            return true;
        }
        return false;

    case BaseType::UShort:
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            out = ConstEvalScalar::fromUInt(static_cast<uint16_t>(in.i));
            return true;
        case ConstEvalScalar::Kind::UInt:
            out = ConstEvalScalar::fromUInt(static_cast<uint16_t>(in.u));
            return true;
        case ConstEvalScalar::Kind::Float: {
            // Through int, as for the signed types: 3e9 gives 0 (measured).
            const double d = in.f;
            const uint32_t u32 = d >= -2147483648.0 && d < 2147483648.0
                                     ? static_cast<uint32_t>(static_cast<int32_t>(d)) : 2147483648u;
            out = ConstEvalScalar::fromUInt(static_cast<uint16_t>(u32));
            return true;
        }
        case ConstEvalScalar::Kind::Bool:
            out = ConstEvalScalar::fromUInt(in.b ? 1 : 0);
            return true;
        }
        return false;

    case BaseType::Char:
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            out = ConstEvalScalar::fromInt(static_cast<int8_t>(in.i));
            return true;
        case ConstEvalScalar::Kind::UInt:
            out = ConstEvalScalar::fromInt(static_cast<int8_t>(static_cast<uint8_t>(in.u)));
            return true;
        case ConstEvalScalar::Kind::Float: {
            double d = in.f;
            int32_t i32 = (std::isnan(d) || std::isinf(d) || d < -2147483648.0 || d >= 2147483648.0)
                              ? static_cast<int32_t>(-2147483648LL)
                              : static_cast<int32_t>(d);
            out = ConstEvalScalar::fromInt(static_cast<int8_t>(i32));
            return true;
        }
        case ConstEvalScalar::Kind::Bool:
            out = ConstEvalScalar::fromInt(in.b ? 1 : 0);
            return true;
        }
        return false;

    case BaseType::UChar:
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            out = ConstEvalScalar::fromUInt(static_cast<uint8_t>(in.i));
            return true;
        case ConstEvalScalar::Kind::UInt:
            out = ConstEvalScalar::fromUInt(static_cast<uint8_t>(in.u));
            return true;
        case ConstEvalScalar::Kind::Float: {
            // Through int, as for the signed types: 3e9 gives 0 (measured).
            const double d = in.f;
            const uint32_t u32 = d >= -2147483648.0 && d < 2147483648.0
                                     ? static_cast<uint32_t>(static_cast<int32_t>(d)) : 2147483648u;
            out = ConstEvalScalar::fromUInt(static_cast<uint8_t>(u32));
            return true;
        }
        case ConstEvalScalar::Kind::Bool:
            out = ConstEvalScalar::fromUInt(in.b ? 1 : 0);
            return true;
        }
        return false;

    case BaseType::Float:
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            out = ConstEvalScalar::fromFloat(static_cast<double>(in.i));
            return true;
        case ConstEvalScalar::Kind::UInt:
            out = ConstEvalScalar::fromFloat(static_cast<double>(in.u));
            return true;
        case ConstEvalScalar::Kind::Float:
            out = in;
            return true;
        case ConstEvalScalar::Kind::Bool:
            out = ConstEvalScalar::fromFloat(in.b ? 1.0 : 0.0);
            return true;
        }
        return false;

    case BaseType::Half:
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            out = ConstEvalScalar::fromFloat(static_cast<double>(IRUtils::roundToHalf(static_cast<float>(in.i))));
            return true;
        case ConstEvalScalar::Kind::UInt:
            out = ConstEvalScalar::fromFloat(static_cast<double>(IRUtils::roundToHalf(static_cast<float>(in.u))));
            return true;
        case ConstEvalScalar::Kind::Float:
            out = ConstEvalScalar::fromFloat(static_cast<double>(IRUtils::roundToHalf(static_cast<float>(in.f))));
            return true;
        case ConstEvalScalar::Kind::Bool:
            out = ConstEvalScalar::fromFloat(in.b ? 1.0 : 0.0);
            return true;
        }
        return false;

    case BaseType::Fixed: {
        double d = 0.0;
        switch (in.kind)
        {
        case ConstEvalScalar::Kind::Int:
            d = static_cast<double>(in.i);
            break;
        case ConstEvalScalar::Kind::UInt:
            d = static_cast<double>(in.u);
            break;
        case ConstEvalScalar::Kind::Float:
            d = in.f;
            break;
        case ConstEvalScalar::Kind::Bool:
            d = in.b ? 1.0 : 0.0;
            break;
        }
        out = ConstEvalScalar::fromFloat(fixedValue(d));
        return true;
    }

    default:
        return false;
    }
}

static bool evaluateConstScalar(const ExprNode* e, ConstEvalScalar& out)
{
    if (!e) return false;
    if (e->kind == ExprKind::Literal)
    {
        const auto* lit = static_cast<const LiteralExpr*>(e);
        switch (lit->literalKind)
        {
        case LiteralExpr::LiteralKind::Int:
            out = lit->suffix == "u" ? ConstEvalScalar::fromUInt(static_cast<uint64_t>(std::get<int64_t>(lit->value)))
                                     : ConstEvalScalar::fromInt(std::get<int64_t>(lit->value));
            return true;
        case LiteralExpr::LiteralKind::Bool:
            out = ConstEvalScalar::fromBool(std::get<bool>(lit->value));
            return true;
        case LiteralExpr::LiteralKind::Float:
            // 16777217.0 is the float 16777216; (float)16777217 keeps the 1 (measured).
            out = ConstEvalScalar::fromFloat(static_cast<float>(std::get<double>(lit->value)));
            return true;
        default:
            return false;
        }
    }
    if (e->kind == ExprKind::Unary)
    {
        const auto* u = static_cast<const UnaryExpr*>(e);
        ConstEvalScalar operandVal;
        if (!evaluateConstScalar(u->operand.get(), operandVal))
            return false;
        switch (u->op)
        {
        case UnaryOp::LogicalNot:
            out = ConstEvalScalar::fromBool(!operandVal.isTruthy());
            return true;
        case UnaryOp::Negate:
            switch (operandVal.kind)
            {
            case ConstEvalScalar::Kind::Int:
                out = ConstEvalScalar::fromInt(-operandVal.i);
                return true;
            case ConstEvalScalar::Kind::UInt:
                out = ConstEvalScalar::fromUInt(static_cast<uint32_t>(-static_cast<int64_t>(operandVal.u & 0xFFFFFFFFULL)));
                return true;
            case ConstEvalScalar::Kind::Float:
                out = ConstEvalScalar::fromFloat(-static_cast<float>(operandVal.f));
                return true;
            case ConstEvalScalar::Kind::Bool:
                return false;
            }
            return false;
        case UnaryOp::BitwiseNot:
            switch (operandVal.kind)
            {
            case ConstEvalScalar::Kind::Int:
                out = ConstEvalScalar::fromInt(~operandVal.i);
                return true;
            case ConstEvalScalar::Kind::UInt:
                out = ConstEvalScalar::fromUInt(~operandVal.u & 0xFFFFFFFFULL);
                return true;
            case ConstEvalScalar::Kind::Float:
            case ConstEvalScalar::Kind::Bool:
                return false;
            }
            return false;
        default:
            return false;
        }
    }
    if (e->kind == ExprKind::Constructor)
    {
        const auto* ctor = static_cast<const ConstructorExpr*>(e);
        if (ctor->arguments.size() != 1 || !ctor->constructedType)
            return false;
        ConstEvalScalar argVal;
        if (!evaluateConstScalar(ctor->arguments[0].get(), argVal))
            return false;
        return convertScalar(argVal, ctor->constructedType->baseType, out);
    }
    if (e->kind == ExprKind::Cast)
    {
        const auto* cast = static_cast<const CastExpr*>(e);
        if (!cast->targetType)
            return false;
        ConstEvalScalar argVal;
        if (!evaluateConstScalar(cast->operand.get(), argVal))
            return false;
        return convertScalar(argVal, cast->targetType->baseType, out);
    }
    return false;
}

} // namespace


// ---------------------------------------------------------------------------
// Constant VALUE evaluation for file-scope initialisers (file-scope-initializer-fold).
//
// The established compiler folds an initialiser expression before it becomes a default
// or an inline constant.  Measured on the established compiler (initializer probes, byte
// twins against hand-folded literals):
//   - int op int is integer arithmetic: 7/2 is 3, -7/2 is -3, 7%3 is 1;
//   - any float operand makes it FLOAT arithmetic, each operation rounded to
//     single precision: (16777216.0f + 1.0f + 1.0f) - 16777216.0f is 0, so
//     folding in double and rounding once would be WRONG;
//   - comparisons and the ternary fold (1 < 2 ? 0.5f : 0.25f is 0.5);
//   - a vector and a scalar combine by broadcast (float2(1,2) * 0.5f);
//   - a constructor flattens its arguments (float2(1.0f/1280.0f, ...) and
//     the brace spelling are byte-identical);
//   - an identifier naming a file-scope const that is itself folded is a
//     constant; a uniform is not (it stays refused here, with the established compiler's
//     runtime evaluation of that shape recorded as a separate gap).
// A zero divisor, an assignment operator, a bitwise operator on a float and
// anything not listed make the expression NOT a constant: the caller refuses
// rather than compiling a guess.
// ---------------------------------------------------------------------------
namespace
{

using ConstLanes = std::vector<ConstEvalScalar>;

// The shape of a constant value: a scalar (all zero), a vector (width), a
// matrix (rows x cols) or an array of `elems` elements of `elemLanes` lanes.
// Index needs it to select a matrix ROW, an array ELEMENT or a vector LANE
// from the flat lane list; a flat list alone selected M[1] as lane 1.
struct ConstShape
{
    int width = 1;     // vector width of one element (1 for scalar)
    int rows = 0;      // matrix rows (0 = not a matrix)
    int cols = 0;
    int elems = 0;     // array element count (0 = not an array)
    int laneCount() const
    {
        const int per = rows > 0 ? rows * cols : width;
        return (elems > 0 ? elems : 1) * per;
    }
    bool isScalar() const { return elems == 0 && rows == 0 && width == 1; }
};

// An array type node is `BaseType::Array` with the element in `elementType`;
// the scalar kind and the vector/matrix shape both live on the element.
const TypeNode* elementOf(const TypeNode* t)
{
    while (t && t->baseType == BaseType::Array && t->elementType)
        t = t->elementType.get();
    return t;
}

BaseType scalarBaseOf(const TypeNode* t)
{
    const TypeNode* e = elementOf(t);
    return e ? e->baseType : BaseType::Void;
}

ConstShape shapeOfType(const TypeNode* t)
{
    ConstShape sh;
    if (!t) return sh;
    int elems = 0;
    const TypeNode* e = t;
    while (e && e->baseType == BaseType::Array && e->elementType)
    {
        elems = elems > 0 ? elems * e->arraySize : e->arraySize;
        e = e->elementType.get();
    }
    if (e->matrixRows > 0 && e->matrixCols > 0) { sh.rows = e->matrixRows; sh.cols = e->matrixCols; }
    else sh.width = e->vectorSize > 0 ? e->vectorSize : 1;
    if (elems > 0) sh.elems = elems;
    else if (t->arraySize > 0) sh.elems = t->arraySize;
    return sh;
}

ConstShape shapeOfIRType(const IRTypeInfo& t)
{
    ConstShape sh;
    if (t.matrixRows > 0 && t.matrixCols > 0) { sh.rows = t.matrixRows; sh.cols = t.matrixCols; }
    else sh.width = t.vectorSize > 0 ? t.vectorSize : 1;
    if (t.arraySize > 0) sh.elems = t.arraySize;
    return sh;
}

// The shape two elementwise operands combine to: equal shapes, or a scalar
// broadcast against anything.
bool combineShapes(const ConstShape& a, const ConstShape& b, ConstShape& out)
{
    if (a.isScalar()) { out = b; return true; }
    if (b.isScalar()) { out = a; return true; }
    if (a.laneCount() == b.laneCount()) { out = a; return true; }
    return false;
}

ConstEvalScalar::Kind promotedKind(const ConstEvalScalar& a, const ConstEvalScalar& b)
{
    using K = ConstEvalScalar::Kind;
    if (a.kind == K::Float || b.kind == K::Float) return K::Float;
    if (a.kind == K::UInt || b.kind == K::UInt) return K::UInt;
    return K::Int;
}

int64_t wrapInt32(int64_t v)
{
    return static_cast<int64_t>(static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint64_t>(v))));
}

bool foldBinaryScalar(BinaryOp op, const ConstEvalScalar& a, const ConstEvalScalar& b, ConstEvalScalar& out)
{
    using K = ConstEvalScalar::Kind;
    switch (op)
    {
    case BinaryOp::Comma:      out = b; return true;
    case BinaryOp::LogicalAnd: out = ConstEvalScalar::fromBool(a.isTruthy() && b.isTruthy()); return true;
    case BinaryOp::LogicalOr:  out = ConstEvalScalar::fromBool(a.isTruthy() || b.isTruthy()); return true;
    default: break;
    }
    if (TypeOperations::isBitwiseOp(op))
    {
        const bool shift = op == BinaryOp::ShiftLeft || op == BinaryOp::ShiftRight;
        if (a.kind == K::Float || (b.kind == K::Float && !shift) || (shift && a.kind == K::Bool)) return false;
        const bool isUnsigned = a.kind == K::UInt || (b.kind == K::UInt && !shift);
        // 3 << 1.9 shifts by 1.
        ConstEvalScalar count = b;
        if (b.kind == K::Float && !convertScalar(b, BaseType::Int, count)) return false;
        const auto bits = foldBits(op, a.asInt64(), count.asInt64(), isUnsigned);
        if (!bits) return false;
        out = isUnsigned ? ConstEvalScalar::fromUInt(static_cast<uint64_t>(*bits)) : ConstEvalScalar::fromInt(*bits);
        // true ^ true is a bool.
        if (a.kind == K::Bool && b.kind == K::Bool) out = ConstEvalScalar::fromBool(*bits != 0);
        return true;
    }
    const K kind = promotedKind(a, b);
    if (kind == K::Float)
    {
        // Only the result is rounded: (float)16777217 - 1.0 is 16777216 (measured).
        const double x = a.asDouble(), y = b.asDouble();
        double r = 0.0;
        switch (op)
        {
        case BinaryOp::Add: r = x + y; break;
        case BinaryOp::Sub: r = x - y; break;
        case BinaryOp::Mul: r = x * y; break;
        case BinaryOp::Div:
            if (y == 0.0) return false;   // the established compiler's value for x/0 is unmeasured
            r = x / y; break;
        case BinaryOp::Mod:
            if (y == 0.0) return false;
            r = std::fmod(x, y); break;
        case BinaryOp::Equal:        out = ConstEvalScalar::fromBool(x == y); return true;
        case BinaryOp::NotEqual:     out = ConstEvalScalar::fromBool(x != y); return true;
        case BinaryOp::Less:         out = ConstEvalScalar::fromBool(x <  y); return true;
        case BinaryOp::LessEqual:    out = ConstEvalScalar::fromBool(x <= y); return true;
        case BinaryOp::Greater:      out = ConstEvalScalar::fromBool(x >  y); return true;
        case BinaryOp::GreaterEqual: out = ConstEvalScalar::fromBool(x >= y); return true;
        default: return false;       // bitwise, shifts, assignments
        }
        const float rounded = static_cast<float>(r);
        if (!std::isfinite(rounded)) return false;
        out = ConstEvalScalar::fromFloat(rounded);
        return true;
    }
    if (kind == K::UInt)
    {
        const uint64_t x = static_cast<uint64_t>(a.asInt64()) & 0xFFFFFFFFULL;
        const uint64_t y = static_cast<uint64_t>(b.asInt64()) & 0xFFFFFFFFULL;
        uint64_t r = 0;
        switch (op)
        {
        case BinaryOp::Add: r = x + y; break;
        case BinaryOp::Sub: r = x - y; break;
        case BinaryOp::Mul: r = x * y; break;
        case BinaryOp::Div: if (y == 0) return false; r = x / y; break;
        case BinaryOp::Mod: if (y == 0) return false; r = x % y; break;
        case BinaryOp::Equal:        out = ConstEvalScalar::fromBool(x == y); return true;
        case BinaryOp::NotEqual:     out = ConstEvalScalar::fromBool(x != y); return true;
        case BinaryOp::Less:         out = ConstEvalScalar::fromBool(x <  y); return true;
        case BinaryOp::LessEqual:    out = ConstEvalScalar::fromBool(x <= y); return true;
        case BinaryOp::Greater:      out = ConstEvalScalar::fromBool(x >  y); return true;
        case BinaryOp::GreaterEqual: out = ConstEvalScalar::fromBool(x >= y); return true;
        default: return false;
        }
        out = ConstEvalScalar::fromUInt(r & 0xFFFFFFFFULL);
        return true;
    }
    // Int (bool operands promote to 0/1)
    const int64_t x = a.asInt64();
    const int64_t y = b.asInt64();
    int64_t r = 0;
    switch (op)
    {
    case BinaryOp::Add: r = x + y; break;
    case BinaryOp::Sub: r = x - y; break;
    case BinaryOp::Mul: r = x * y; break;
    case BinaryOp::Div: if (y == 0) return false; r = x / y; break;   // truncates toward zero, as measured
    case BinaryOp::Mod: if (y == 0) return false; r = x % y; break;
    case BinaryOp::Equal:        out = ConstEvalScalar::fromBool(x == y); return true;
    case BinaryOp::NotEqual:     out = ConstEvalScalar::fromBool(x != y); return true;
    case BinaryOp::Less:         out = ConstEvalScalar::fromBool(x <  y); return true;
    case BinaryOp::LessEqual:    out = ConstEvalScalar::fromBool(x <= y); return true;
    case BinaryOp::Greater:      out = ConstEvalScalar::fromBool(x >  y); return true;
    case BinaryOp::GreaterEqual: out = ConstEvalScalar::fromBool(x >= y); return true;
    default: return false;
    }
    out = ConstEvalScalar::fromInt(wrapInt32(r));
    return true;
}

// The type both branches of a ternary convert to before anything uses the
// result: (true ? 7 : 2.0f) / 2 is 3.5 on the established compiler, not 3 (the review's cell).
BaseType commonBaseType(const ConstEvalScalar& a, const ConstEvalScalar& b)
{
    using K = ConstEvalScalar::Kind;
    if (a.kind == K::Float || b.kind == K::Float) return BaseType::Float;
    if (a.kind == K::UInt || b.kind == K::UInt) return BaseType::UInt;
    if (a.kind == K::Bool && b.kind == K::Bool) return BaseType::Bool;
    return BaseType::Int;
}

bool foldUnaryScalar(UnaryOp op, const ConstEvalScalar& v, ConstEvalScalar& out)
{
    using K = ConstEvalScalar::Kind;
    switch (op)
    {
    case UnaryOp::LogicalNot:
        out = ConstEvalScalar::fromBool(!v.isTruthy()); return true;
    case UnaryOp::Negate:
        switch (v.kind)
        {
        case K::Int:   out = ConstEvalScalar::fromInt(wrapInt32(-v.i)); return true;
        case K::UInt:  out = ConstEvalScalar::fromUInt(static_cast<uint64_t>(-static_cast<int64_t>(v.u & 0xFFFFFFFFULL)) & 0xFFFFFFFFULL); return true;
        case K::Float: out = ConstEvalScalar::fromFloat(-static_cast<float>(v.f)); return true;
        case K::Bool:  return false;
        }
        return false;
    case UnaryOp::BitwiseNot:
        switch (v.kind)
        {
        case K::Int:  out = ConstEvalScalar::fromInt(wrapInt32(~v.i)); return true;
        case K::UInt: out = ConstEvalScalar::fromUInt(~v.u & 0xFFFFFFFFULL); return true;
        default: return false;
        }
    default:
        return false;
    }
}

int laneOfSwizzleLetter(char ch)
{
    switch (ch)
    {
    case 'x': case 'r': return 0;
    case 'y': case 'g': return 1;
    case 'z': case 'b': return 2;
    case 'w': case 'a': return 3;
    default: return -1;
    }
}

int componentCountOf(const TypeNode* t)
{
    if (!t) return 1;
    if (t->matrixRows > 0 && t->matrixCols > 0) return t->matrixRows * t->matrixCols;
    return t->vectorSize > 0 ? t->vectorSize : 1;
}

struct ConstEvalContext
{
    bool allowBuiltinCalls;
    std::unordered_set<const DeclNode*> validated;
    std::unordered_set<const DeclNode*> active;
};

// Its numbers are clipped and stepped as fixed.
bool isFixedExpr(const ExprNode* e)
{
    return e && e->resolvedType && e->resolvedType->baseType == BaseType::Fixed;
}

// A constant operation with a fixed or a half result converts its operands and
// its result to that type.
bool isNarrowType(BaseType type) { return type == BaseType::Fixed || type == BaseType::Half; }
bool isNarrowExpr(const ExprNode* e) { return e && e->resolvedType && isNarrowType(e->resolvedType->baseType); }
double narrowValue(BaseType type, double value)
{
    return type == BaseType::Half ? static_cast<double>(halfValue(static_cast<float>(value))) : fixedValue(value);
}

// 2x < 2 compares two fixed numbers, both 1.99902 (measured).
bool comparesAsFixed(const BinaryExpr* e)
{
    switch (e->op)
    {
    case BinaryOp::Equal: case BinaryOp::NotEqual: case BinaryOp::Less:
    case BinaryOp::LessEqual: case BinaryOp::Greater: case BinaryOp::GreaterEqual: break;
    default: return false;
    }
    const auto fits = [](const ExprNode* side) {
        const TypeNode* type = side->resolvedType.get();
        return type && (type->baseType == BaseType::Fixed || type->baseType == BaseType::Int ||
                        type->baseType == BaseType::UInt || type->baseType == BaseType::Bool);
    };
    return (isFixedExpr(e->left.get()) && fits(e->right.get())) ||
           (isFixedExpr(e->right.get()) && fits(e->left.get()));
}

// The constant arms of c ? 1x : 3 become fixed.  A scalar fixed beside an
// int vector leaves the vector alone (measured).
bool armsAreFixed(const TernaryExpr* e)
{
    const auto scalarFixed = [](const ExprNode* arm) { return isFixedExpr(arm) && !arm->resolvedType->isVector(); };
    // Two float numbers next to a fixed are limited already (takeTypeOf).
    if (!isFixedExpr(e->thenExpr.get()) && !isFixedExpr(e->elseExpr.get())) return false;
    return isFixedExpr(e) && !(e->resolvedType->isVector() &&
                               (scalarFixed(e->thenExpr.get()) || scalarFixed(e->elseExpr.get())));
}

bool evaluateConstValueImpl(const ExprNode* e, ConstLanes& out, ConstShape& shape,
                            IRModule* module, ConstEvalContext& context);

// Builtin folding is opt-in for initializer callers. Runtime condition analysis
// uses this evaluator too, with its own scope and control-flow restrictions.
bool evaluateConstValue(const ExprNode* e, ConstLanes& out, ConstShape& shape,
                        IRModule* module, bool allowBuiltinCalls = false)
{
    ConstEvalContext context{allowBuiltinCalls, {}, {}};
    return evaluateConstValueImpl(e, out, shape, module, context);
}

bool evaluateConstValueImpl(const ExprNode* e, ConstLanes& out, ConstShape& shape,
                            IRModule* module, ConstEvalContext& context)
{
    out.clear();
    shape = ConstShape();
    if (!e) return false;
    switch (e->kind)
    {
    case ExprKind::Literal:
    {
        ConstEvalScalar v;
        if (!evaluateConstScalar(e, v)) return false;
        out.push_back(v);
        return true;
    }
    case ExprKind::Call:
    {
        const auto* call = static_cast<const CallExpr*>(e);
        // Source functions may shadow these names. A successfully resolved
        // builtin has no source declaration; an unresolved call has no valid
        // result type. Neither a source function nor a dormant bad call folds.
        const TypeNode* type = call->resolvedType.get();
        if (!context.allowBuiltinCalls || call->resolvedFunction || !type || type->baseType != BaseType::Float)
            return false;
        shape = shapeOfType(type);
        if (shape.rows || shape.elems || shape.width < 1 || shape.width > 4)
            return false;
        const std::string& name = call->functionName;
        const size_t arity = (name == "ceil" || name == "abs") ? 1
                           : (name == "min" || name == "max") ? 2
                           : name == "clamp" ? 3 : 0;
        if (!arity || call->arguments.size() != arity) return false;
        std::vector<ConstLanes> args(arity);
        for (size_t i = 0; i < arity; ++i)
        {
            const ExprNode* arg = call->arguments[i].get();
            // Low precision and integer overload conversions are separate
            // measured debts, not permission to evaluate them as float.
            if (!arg || !arg->resolvedType || arg->resolvedType->baseType != BaseType::Float)
                return false;
            ConstShape sh;
            if (!evaluateConstValueImpl(arg, args[i], sh, module, context) || sh.rows || sh.elems ||
                (sh.width != 1 && sh.width != shape.width) ||
                args[i].size() != static_cast<size_t>(sh.width)) return false;
            for (const auto& lane : args[i])
                if (!std::isfinite(static_cast<float>(lane.asDouble()))) return false;
        }
        for (int lane = 0; lane < shape.width; ++lane)
        {
            float v[3] = {};
            for (size_t i = 0; i < arity; ++i)
                v[i] = static_cast<float>(args[i][args[i].size() == 1 ? 0 : lane].asDouble());
            // ceil keeps -0 and abs clears it, as the ordinary operations do.
            // clamp is measured: of two equal zeros the first one below stays.
            float result = 0;
            if (name == "ceil") result = std::ceil(v[0]);
            else if (name == "abs") result = std::fabs(v[0]);
            else if (name == "min") result = constantMin(v[0], v[1]);
            else if (name == "max") result = constantMax(v[0], v[1]);
            else
            {
                // Reversed bounds give the lower one, as at run time.
                result = std::max(v[1], std::min(v[0], v[2]));
            }
            out.push_back(ConstEvalScalar::fromFloat(static_cast<double>(result)));
        }
        return true;
    }
    case ExprKind::Unary:
    {
        const auto* u = static_cast<const UnaryExpr*>(e);
        ConstLanes v; ConstShape sh;
        if (!evaluateConstValueImpl(u->operand.get(), v, sh, module, context)) return false;
        for (const auto& lane : v)
        {
            ConstEvalScalar r;
            if (!foldUnaryScalar(u->op, lane, r)) return false;
            if (isFixedExpr(e)) convertScalar(ConstEvalScalar(r), BaseType::Fixed, r);
            // -(unsigned short)5 stays one: 65531.
            if (e->resolvedType && isSmallInteger(e->resolvedType->baseType) &&
                !convertScalar(ConstEvalScalar(r), e->resolvedType->baseType, r)) return false;
            out.push_back(r);
        }
        shape = sh;
        return !out.empty();
    }
    case ExprKind::Binary:
    {
        const auto* b = static_cast<const BinaryExpr*>(e);
        ConstLanes l, r; ConstShape ls, rs;
        if (!evaluateConstValueImpl(b->left.get(), l, ls, module, context)) return false;
        if (!evaluateConstValueImpl(b->right.get(), r, rs, module, context)) return false;
        if (l.empty() || r.empty()) return false;
        if (!combineShapes(ls, rs, shape)) return false;
        const size_t n = std::max(l.size(), r.size());
        for (size_t i = 0; i < n; ++i)
        {
            ConstEvalScalar a = l[l.size() == 1 ? 0 : i];
            ConstEvalScalar c = r[r.size() == 1 ? 0 : i];
            ConstEvalScalar v;
            // An unsigned short or char counts as an int next to an int:
            // (-8 | (unsigned short)0) >> 1 is -4.
            const auto promote = [](const ExprNode* side, ConstEvalScalar& number) {
                if (number.kind == ConstEvalScalar::Kind::UInt && side->resolvedType && isSmallInteger(side->resolvedType->baseType) &&
                    convertScalar(ConstEvalScalar(number), side->resolvedType->baseType, number))
                    number = ConstEvalScalar::fromInt(number.asInt64());
            };
            const bool shifts = b->op == BinaryOp::ShiftLeft || b->op == BinaryOp::ShiftRight;
            if (const auto common = shifts ? std::nullopt : commonSmallType(b->left.get(), b->right.get()))
            {
                if (!convertScalar(ConstEvalScalar(a), *common, a) || !convertScalar(ConstEvalScalar(c), *common, c)) return false;
            }
            else
            {
                promote(b->left.get(), a);
                promote(b->right.get(), c);
            }
            const bool narrow = isNarrowExpr(e);
            const BaseType type = narrow ? e->resolvedType->baseType : BaseType::Fixed;
            if ((narrow || comparesAsFixed(b)) && !(convertScalar(ConstEvalScalar(a), type, a) &&
                           convertScalar(ConstEvalScalar(c), type, c))) return false;
            if (!foldBinaryScalar(b->op, a, c, v)) return false;
            // Two shorts give a short, and so does a shifted one: (short)16384 << 1
            // is -32768.
            if (e->resolvedType && isSmallInteger(e->resolvedType->baseType) &&
                !convertScalar(ConstEvalScalar(v), e->resolvedType->baseType, v)) return false;
            // A division by 0 keeps its infinity.
            if (narrow && std::isfinite(v.asDouble())) convertScalar(ConstEvalScalar(v), type, v);
            out.push_back(v);
        }
        return true;
    }
    case ExprKind::Ternary:
    {
        const auto* t = static_cast<const TernaryExpr*>(e);
        ConstLanes cond, a, c; ConstShape cs, as, bs;
        if (!evaluateConstValueImpl(t->condition.get(), cond, cs, module, context) || cond.size() != 1) return false;
        // Both branches are evaluated: the result takes their COMMON type and
        // the common shape, whichever branch is selected.
        if (!evaluateConstValueImpl(t->thenExpr.get(), a, as, module, context)) return false;
        if (!evaluateConstValueImpl(t->elseExpr.get(), c, bs, module, context)) return false;
        if (a.empty() || c.empty() || !combineShapes(as, bs, shape)) return false;
        // An unsigned short or char is an int next to an int, and two arms of one
        // small type keep it: (true ? -8 : (unsigned short)0) / 2 is -4.
        const auto small = [](const ExprNode* x) { return x->resolvedType && isSmallInteger(x->resolvedType->baseType); };
        const auto promoted = [&](const ExprNode* arm, const ConstEvalScalar& number) {
            return small(arm) ? ConstEvalScalar::fromInt(number.asInt64()) : number;
        };
        const BaseType common = small(e) ? e->resolvedType->baseType
            : commonBaseType(promoted(t->thenExpr.get(), a[0]), promoted(t->elseExpr.get(), c[0]));
        const ConstLanes& chosen = cond[0].isTruthy() ? a : c;
        const size_t n = static_cast<size_t>(shape.laneCount());
        for (size_t i = 0; i < n; ++i)
        {
            ConstEvalScalar v;
            if (!convertScalar(chosen[chosen.size() == 1 ? 0 : i], armsAreFixed(t) ? BaseType::Fixed : common, v)) return false;
            out.push_back(v);
        }
        return true;
    }
    case ExprKind::Cast:
    {
        const auto* cast = static_cast<const CastExpr*>(e);
        if (!cast->targetType) return false;
        ConstLanes v; ConstShape sh;
        if (!evaluateConstValueImpl(cast->operand.get(), v, sh, module, context)) return false;
        shape = shapeOfType(cast->targetType.get());
        const int n = shape.laneCount();
        if (v.size() == 1 && n > 1) broadcastFirst(v, static_cast<size_t>(n));
        if (static_cast<int>(v.size()) != n) return false;
        for (const auto& lane : v)
        {
            ConstEvalScalar c;
            if (!convertScalar(lane, scalarBaseOf(cast->targetType.get()), c)) return false;
            out.push_back(c);
        }
        return true;
    }
    case ExprKind::Constructor:
    {
        const auto* ctor = static_cast<const ConstructorExpr*>(e);
        if (ctor->arguments.empty() || !ctor->constructedType) return false;
        const TypeNode* ctorType = ctor->constructedType.get();
        const BaseType elemType = scalarBaseOf(ctorType);   // an array's scalar kind is its element's
        ConstLanes flat;
        for (const auto& a : ctor->arguments)
        {
            ConstLanes v; ConstShape sh;
            if (!evaluateConstValueImpl(a.get(), v, sh, module, context)) return false;
            for (const auto& lane : v)
            {
                ConstEvalScalar c;
                if (!convertScalar(lane, elemType, c)) return false;
                flat.push_back(c);
            }
        }
        shape = shapeOfType(ctorType);
        const int n = shape.laneCount();
        if (flat.size() == 1 && n > 1) broadcastFirst(flat, static_cast<size_t>(n));
        // The constructed value has exactly its type's lanes: a brace list or
        // constructor with more data than the type holds is C1058 "too much
        // data" on the established compiler (measured, initializer probe s6) and is
        // not a constant here either.
        if (static_cast<int>(flat.size()) != n) return false;
        out = flat;
        return true;
    }
    case ExprKind::Identifier:
    {
        if (!module) return false;
        const auto* id = static_cast<const IdentifierExpr*>(e);
        IRGlobal* g = module->findGlobal(id->name);
        // Only a STATIC const is a constant here: the established compiler treats a
        // non-static file-scope const as a uniform with a default, and an
        // initialiser that reads one is C1059 there (measured, initializer
        // probe c6), so it must not fold.
        if (!g || g->storage != StorageQualifier::Const || !g->declaredStatic) return false;
        if (g->initialValue.empty() && g->initialIntValues.empty()) return false;
        if (!context.allowBuiltinCalls)
        {
            // Checking only the immediate Call node misses transitive forms:
            // static const A=ceil(...); const K=A also loses K's binding.
            // Recheck the already evaluated declaration's dependency chain
            // under this caller's policy before consuming its saved value.
            const DeclNode* decl = id->resolvedDecl;
            if (!decl || decl->kind != DeclKind::Variable) return false;
            if (!context.validated.count(decl))
            {
                if (!context.active.insert(decl).second) return false;
                const auto* var = static_cast<const VarDecl*>(decl);
                ConstLanes dependency; ConstShape dependencyShape;
                if (!evaluateConstValueImpl(var->initializer.get(), dependency, dependencyShape,
                                            module, context)) return false;
                context.active.erase(decl);
                context.validated.insert(decl);
            }
        }
        const IRType bt = g->type.isVector() || g->type.isMatrix() ? g->type.elementType : g->type.baseType;
        const bool useInts = !g->initialIntValues.empty() &&
                             (bt == IRType::Int32 || bt == IRType::UInt32 || bt == IRType::Bool);
        if (useInts)
        {
            for (int64_t v : g->initialIntValues)
                out.push_back(bt == IRType::UInt32 ? ConstEvalScalar::fromUInt(static_cast<uint64_t>(v) & 0xFFFFFFFFULL)
                            : bt == IRType::Bool ? ConstEvalScalar::fromBool(v != 0)
                            : ConstEvalScalar::fromInt(v));
        }
        else
        {
            for (float v : g->initialValue)
                out.push_back(ConstEvalScalar::fromFloat(static_cast<double>(v)));
        }
        shape = shapeOfIRType(g->type);
        if (static_cast<int>(out.size()) != shape.laneCount()) return false;
        return !out.empty();
    }
    case ExprKind::MemberAccess:
    {
        const auto* m = static_cast<const MemberAccessExpr*>(e);
        if (!m->isSwizzle || m->member.empty() || m->member.size() > 4) return false;
        ConstLanes v; ConstShape sh;
        if (!evaluateConstValueImpl(m->object.get(), v, sh, module, context)) return false;
        if (sh.rows > 0 || sh.elems > 0) return false;   // a swizzle reads a vector
        for (char ch : m->member)
        {
            const int lane = laneOfSwizzleLetter(ch);
            if (lane < 0 || lane >= sh.width) return false;
            out.push_back(v[static_cast<size_t>(lane)]);
        }
        shape.width = static_cast<int>(m->member.size());
        return true;
    }
    case ExprKind::Index:
    {
        const auto* ix = static_cast<const IndexExpr*>(e);
        ConstLanes v, idx; ConstShape sh, is;
        if (!evaluateConstValueImpl(ix->array.get(), v, sh, module, context)) return false;
        if (!evaluateConstValueImpl(ix->index.get(), idx, is, module, context) || idx.size() != 1) return false;
        if (idx[0].kind == ConstEvalScalar::Kind::Float) return false;   // float selectors are the IR path's rule, not this one's
        const int64_t i = idx[0].asInt64();
        int count = 0, stride = 0;
        ConstShape elem;
        if (sh.elems > 0)            // array: element i
        {
            count = sh.elems; elem = sh; elem.elems = 0; stride = elem.laneCount();
        }
        else if (sh.rows > 0)        // matrix: row i, a vector of cols lanes
        {
            count = sh.rows; elem.width = sh.cols; stride = sh.cols;
        }
        else if (sh.width > 1)       // vector: lane i
        {
            count = sh.width; stride = 1;
        }
        else return false;
        if (i < 0 || i >= count) return false;
        const size_t begin = static_cast<size_t>(i) * static_cast<size_t>(stride);
        if (begin + static_cast<size_t>(stride) > v.size()) return false;
        out.assign(v.begin() + begin, v.begin() + begin + stride);
        shape = elem;
        return true;
    }
    default:
        return false;
    }
}

} // namespace

bool IRBuilder::evaluateConstInitializerTyped(const ExprNode* init,
                                             const TypeNode* declType,
                                             std::vector<float>& floatOut,
                                             std::vector<int64_t>& intOut,
                                             IRModule* module, bool allowBuiltinCalls)
{
    floatOut.clear();
    intOut.clear();
    if (!init)
        return false;

    ConstLanes lanes;
    ConstShape shape;
    if (!evaluateConstValue(init, lanes, shape, module, allowBuiltinCalls) || lanes.empty())
        return false;

    if (declType)
    {
        // A scalar initialiser broadcasts to a vector (float2 d = 1.0f is
        // (1,1)).  A WIDER vector narrows to the declared type's leading
        // lanes: `float2 u = float4(1,2,3,4)` is byte-identical to
        // `float2(1,2)` on the established compiler (measured, initializer probe s5).
        // Too much data inside one constructor is refused above, not here.
        // A declared ARRAY has arraySize * element lanes and is never
        // narrowed: it must be initialised by a value of the same shape.
        const ConstShape declared = shapeOfType(declType);
        const int n = declared.laneCount();
        if (declared.elems > 0 || declared.rows > 0)
        {
            if (static_cast<int>(lanes.size()) != n) return false;
        }
        else
        {
            if (lanes.size() == 1 && n > 1)
                broadcastFirst(lanes, static_cast<size_t>(n));
            if (shape.rows > 0 || shape.elems > 0) return false;   // a matrix or array is not a vector
            if (static_cast<int>(lanes.size()) > n)
                lanes.resize(static_cast<size_t>(n));
        }
    }

    for (const auto& lane : lanes)
    {
        ConstEvalScalar converted = lane;
        if (declType && !convertScalar(lane, scalarBaseOf(declType), converted))
            return false;
        floatOut.push_back(static_cast<float>(converted.asDouble()));
        intOut.push_back(converted.asInt64());
    }
    return true;
}

bool IRBuilder::evaluateConstInitializer(const ExprNode* init,
                                         std::vector<float>& out)
{
    std::vector<int64_t> dummyInt;
    return evaluateConstInitializerTyped(init, nullptr, out, dummyInt);
}

bool IRBuilder::evaluateConstIntInitializer(const ExprNode* init,
                                            std::vector<int64_t>& out)
{
    std::vector<float> dummyFloat;
    return evaluateConstInitializerTyped(init, nullptr, dummyFloat, out);
}

std::unique_ptr<IRModule> IRBuilder::build(TranslationUnit& unit, const SemanticAnalyzer& semantic)
{
    semantic_ = &semantic;
    module_ = std::make_unique<IRModule>(unit.filename);
    globalDeclarations_.clear();
    staticStructs_.clear();
    startValueSlots_.clear();
    depthDecodeUniforms_.clear();

    // Set shader stage
    module_->shaderStage = semantic.shaderInfo().stage;
    module_->entryPointName = semantic.shaderInfo().entryPointName;

    // Build globals (uniforms, attributes, etc.)
    buildGlobals(unit);

    // LOWER ONLY WHAT THE ENTRY CAN REACH.  The established compiler emits no code for an
    // unreachable function and reports no name error from inside one - the
    // semantic pass already holds those back (function-visibility), and lowering one
    // anyway would re-raise them here as "IR generation error: Unknown
    // identifier".  Type and arity errors are NOT affected: pass 2 analyses
    // every body, reachable or not, which is what the established compiler does too.
    const std::unordered_set<const FunctionDecl*> reachable =
        semantic.entryReachableDefinitions();
    for (auto& decl : unit.declarations)
    {
        if (decl->kind == DeclKind::Function)
        {
            auto* funcDecl = static_cast<FunctionDecl*>(decl.get());
            if (!funcDecl->isPrototype() && !funcDecl->isIntrinsic)
            {
                // An empty set means there is no entry at all, which the
                // semantic pass has already refused; lower everything then
                // rather than silently emitting nothing.
                if (!reachable.empty() && reachable.find(funcDecl) == reachable.end())
                {
                    continue;
                }
                buildFunction(funcDecl);
            }
        }
    }

    // Set entry point
    module_->entryPoint = module_->getFunction(module_->entryPointName);

    // Bool matrices currently have local value semantics only. Container
    // reflection still describes matrix parameters/globals as float matrices.
    for (const auto& global : module_->globals)
        if (global.type.isMatrix() && global.type.elementType == IRType::Bool)
            error(SourceLocation{}, "bool matrix globals are not implemented: '" + global.name + "'");
    if (module_->entryPoint)
        for (const auto& parameter : module_->entryPoint->parameters)
            if (parameter.type.isMatrix() && parameter.type.elementType == IRType::Bool)
                error(SourceLocation{}, "bool matrix entry parameters are not implemented: '" + parameter.name + "'");

    return std::move(module_);
}

// ============================================================================
// Global Building
// ============================================================================

void IRBuilder::buildGlobals(TranslationUnit& unit)
{
    for (auto& decl : unit.declarations)
    {
        if (decl->kind == DeclKind::Variable)
        {
            auto* varDecl = static_cast<VarDecl*>(decl.get());

            // Cg implicitly treats file-scope variables with no explicit
            // storage qualifier as `uniform` (e.g. `float4x4 gMtx;`).
            // So are `extern float k;` and `const float k;` without a value;
            // semantic analysis has already refused writes to the latter.
            if (varDecl->storage == StorageQualifier::None || varDecl->storage == StorageQualifier::Extern ||
                (varDecl->storage == StorageQualifier::Const && !varDecl->isStatic && !varDecl->initializer))
                varDecl->storage = StorageQualifier::Uniform;

            // A file-scope declaration's initialiser is evaluated here, and
            // it means two different things depending on the qualifier:
            //
            //   const   - the established compiler FOLDS to the value, so the value
            //             must be known or the fold is a zero (file-scope-const-initializer).
            //   uniform - the value is the parameter's COMPILED DEFAULT,
            //             written into the same inline const block that a
            //             runtime patch later overwrites.  So `uniform
            //             float4 c = float4(1,0,0,1);` works unpatched AND
            //             stays patchable by name, which is what the
            //             established compiler does (general-lowering-default).
            //
            // A uniform WITHOUT an initialiser is untouched: no compiled
            // default, blocks stay zero-filled, exactly as before.
            std::vector<float> constInit;
            std::vector<int64_t> constIntInit;
            // A struct is its members.  The writes to a `const` one have been
            // refused by now; what is left is a variable with a start value
            // (static) or uniforms with defaults (not static).
            const bool isStruct = getStructFields(varDecl->type.get()) != nullptr ||
                                  structArrayElement(varDecl->type.get());
            if (isStruct && varDecl->storage == StorageQualifier::Const)
                varDecl->storage = varDecl->isStatic ? StorageQualifier::Static : StorageQualifier::Uniform;
            const bool isFileScopeConst =
                varDecl->storage == StorageQualifier::Const;
            const bool isInitialisedUniform =
                varDecl->storage == StorageQualifier::Uniform &&
                varDecl->initializer != nullptr;
            // A mutable `static` starts each invocation at its initialiser
            // (measured: `static float k = 0.5;` read before any write folds
            // to 0.5, `static float2 aspect = float2(1.0, 0.5)` to the pair,
            // a brace-initialised static array to its elements).  The value
            // is bound at the entry's start, and writes rebind it like any
            // other file-scope name.
            const bool isInitialisedStatic =
                varDecl->storage == StorageQualifier::Static &&
                varDecl->initializer != nullptr;
            // Non-static const reflection is an existing separate debt: it
            // currently materializes literals instead of a patchable default.
            // Do not newly accept builtin expressions in that context until
            // the binding path is corrected. Explicit uniforms remain allowed.
            if (isStruct)
            {
                if (isInitialisedStatic && !varDecl->type->isArray()) runtimeStaticInits_.push_back(varDecl);
            }
            else if (isFileScopeConst || isInitialisedUniform || isInitialisedStatic)
            {
                if (!evaluateConstInitializerTyped(varDecl->initializer.get(),
                                                   varDecl->type.get(),
                                                   constInit,
                                                   constIntInit,
                                                   module_.get(),
                                                   !isFileScopeConst || varDecl->isStatic))
                {
                    // REFUSE rather than drop it.  Silently emitting zero for
                    // a value we could not evaluate is the defect this fix
                    // exists to remove, and a wrong constant is invisible in
                    // a container that is otherwise well formed.  A uniform
                    // is no safer: a compiled default of zero where the
                    // source says otherwise is a shader that renders wrong
                    // until something patches it.
                    // A mutable STATIC is the exception: it is not seeded
                    // (no value is invented), so an UNREAD static with an
                    // initialiser this evaluator cannot fold - a helper call,
                    // `static float g = f(0.25);` - stays accepted, as it was
                    // before statics were seeded (fp_reach_init_root_valid_f),
                    // and a READ of it still refuses at the read.
                    // A static const is bound the same way, `m = g.k` for a static g.
                    if (isInitialisedStatic || (isFileScopeConst && varDecl->isStatic))
                        runtimeStaticInits_.push_back(varDecl);
                    else
                        error(varDecl->loc,
                              std::string("file-scope ") +
                              (isFileScopeConst ? "const '" : "uniform '") +
                              varDecl->name +
                              "' has an initialiser this compiler cannot evaluate; "
                              "refusing rather than compiling it as zero");
                    constInit.clear();
                    constIntInit.clear();
                }
            }

            IRGlobal global;
            globalDeclarations_.insert(varDecl);
            if (varDecl->storage == StorageQualifier::Static && isStruct)
            {
                if (varDecl->type->isArray()) declareStaticStructArray(*varDecl);
                else staticStructs_[varDecl->name] = varDecl->type.get();
            }
            global.name = varDecl->name;
            global.type = getIRType(varDecl->type.get());
            global.valueId = module_->allocateGlobalId();
            global.storage = varDecl->storage;
            global.declaredStatic = varDecl->isStatic;
            // A non-static file-scope const is an implicit uniform on the
            // established compiler: its record carries the initialiser as the default
            // and it is read from the patchable inline const block (VP: a
            // constant register), never folded - `const float k = 0.5;
            // ... k * 2.0` multiplies at run time.  Arrays take one record
            // per element (`const float3 lines[12] = {...}` in xbr-lv3).
            // It takes the initialised-uniform path; the declaration keeps
            // its const qualifier, so writes are still refused.  A static
            // const still folds to its literal.
            if (global.storage == StorageQualifier::Const && !varDecl->isStatic)
                global.storage = StorageQualifier::Uniform;

            if (!varDecl->semantic.isEmpty())
            {
                global.semanticName = varDecl->semantic.name;
                global.rawSemanticName = varDecl->semantic.rawName;
                global.bracketText = varDecl->semantic.bracket;
                global.semanticIndex = varDecl->semantic.index;
            }

            // Carry explicit `: register(CN)` binding into the global so
            // the const allocator can pin the matrix/vector to the
            // requested constant register instead of the default.
            if (varDecl->semantic.hasExplicitRegister())
            {
                global.explicitRegisterBank  = varDecl->semantic.explicitRegisterBank;
                global.explicitRegisterIndex = varDecl->semantic.explicitRegisterIndex;
            }

            // Cg broadcasts a scalar initialiser across a vector: `float4 c
            // = 1.0;` and `float4 c = float4(1.0);` both mean (1,1,1,1),
            // and the frontend accepts them.  The evaluator above reports
            // what the EXPRESSION held, which is one component, so without
            // this the compiled default is (1,0,0,0) - right in x and zero
            // everywhere else (review finding).  Widen to the
            // DECLARED component count, which is the width a runtime patch
            // of this parameter writes and the width the fold needs.
            if (constInit.size() == 1)
            {
                // An array declaration holds arraySize elements of its
                // component count (file-scope-initializer-fold: `static const float A[3]`
                // is three lanes, not one).
                const int declared = global.type.componentCount() *
                                     (global.type.arraySize > 0 ? global.type.arraySize : 1);
                if (declared > 1)
                    broadcastFirst(constInit, static_cast<size_t>(declared));
            }
            else if (!constInit.empty() &&
                     constInit.size() !=
                         static_cast<size_t>(global.type.componentCount() *
                                             (global.type.arraySize > 0 ? global.type.arraySize : 1)))
            {
                // Any other count mismatch is a form this narrow evaluator
                // does not understand well enough to widen.  Refuse rather
                // than pad with zeros, for the same reason as above.
                error(varDecl->loc,
                      "file-scope '" + varDecl->name + "' has a " +
                      std::to_string(constInit.size()) +
                      "-component initialiser for a " +
                      std::to_string(global.type.componentCount() *
                                     (global.type.arraySize > 0 ? global.type.arraySize : 1)) +
                      "-component declaration; refusing rather than "
                      "padding it with zeros");
                constInit.clear();
                constIntInit.clear();
            }

            if (constIntInit.size() == 1)
            {
                const int declared = global.type.componentCount();
                if (declared > 1)
                    broadcastFirst(constIntInit, static_cast<size_t>(declared));
            }
            global.initialIntValues = constIntInit;
            global.initialValue = constInit;

            if (global.storage == StorageQualifier::Uniform && varDecl->type &&
                varDecl->type->arraySize > 0 && varDecl->type->elementType &&
                varDecl->type->elementType->baseType == BaseType::Struct &&
                !varDecl->type->elementType->isArray()) {
                if (const auto* fields = getStructFields(varDecl->type->elementType.get())) {
                    IRUniformStructRootInfo info;
                    info.extent = static_cast<uint32_t>(varDecl->type->arraySize);
                    info.leafCount = static_cast<uint32_t>(fields->size());
                    if (!varDecl->semantic.isEmpty())
                        info.dynamicRefusalReason = "an aggregate binding";
                    for (const auto& field : *fields) {
                        const auto type = getIRType(field.type.get());
                        if (!field.type || field.type->isArray() || type.isMatrix() ||
                            field.type->baseType == BaseType::Struct ||
                            (field.type->baseType != BaseType::Float && field.type->baseType != BaseType::Half))
                            info.dynamicRefusalReason = "a non-flat float/half scalar/vector field";
                        if (!field.semantic.isEmpty())
                            info.dynamicRefusalReason = "a member binding";
                    }
                    global.uniformStructRoot = std::move(info);
                }
            }

            module_->addGlobal(global);

            // Record the global's value id against its declaration so
            // the lowering can resolve the source const-bank slot.  Other
            // globals stay in nameToValue_ (existing behaviour).
            declToValue_[varDecl] = global.valueId;
            // Uniforms are kept OUT of nameToValue_ so buildIdentifierExpr
            // falls through to findGlobal() and emits a LoadUniform.  A
            // file-scope CONST is kept out for the same reason and a
            // different destination: its reference materialises an
            // IRConstant from the initialiser recorded on the global.
            //
            // It used to be mapped to `global.valueId` - a value id with no
            // IRConstant behind it, because IRGlobal carried no initialiser.
            // Every reference then resolved to a value that was never
            // populated and the constant emitted as ZERO: `const float K =
            // 7.5; uv.x * K` compiled to `uv.x * 0.0`, on both paths, with
            // no diagnostic (file-scope-const-initializer).  A local const never had this
            // problem because buildVarDeclStmt maps the name to
            // buildExpr(initialiser), which is a real IRConstant.
            //
            // File-scope `const` (including `static const` and `const static`,
            // both mapped to StorageQualifier::Const by the parser) folds to its
            // initializer so its value materializes as a typed IRConstant
            // rather than an unbacked uniform load (static-const-qualifiers).
            // Bare file-scope `static` is deliberately excluded here: static
            // variables in Cg are mutable, and folding an initial value at
            // every read would silently drop writes from helpers or other
            // functions (review finding).
            const bool foldableConst =
                varDecl->storage == StorageQualifier::Const &&
                (!global.initialValue.empty() || !global.initialIntValues.empty());
            if (varDecl->storage != StorageQualifier::Uniform && !foldableConst)
            {
                nameToValue_[varDecl->name] = global.valueId;
            }

            // For uniform struct types, also flatten members into separate globals
            // so that "u_data.color" and "u_data.scale" get their own uniform slots
            if (varDecl->storage == StorageQualifier::Uniform &&
                varDecl->type && varDecl->type->baseType == BaseType::Struct)
            {
                const std::vector<StructField>* fields = getStructFields(varDecl->type.get());
                if (fields)
                {
                    // A NESTED struct member flattens by its full path
                    // ("u.in1.a"), the way the established compiler lists it; before
                    // this the inner struct became one struct-typed global no
                    // read could use, and the program was refused.
                    int position = 0;  // of a C<n> on the struct
                    const auto flatten = [&](const auto& self, const std::vector<StructField>& members,
                                             const std::string& prefix, const ExprNode* value) -> void {
                        const auto defaults = memberDefaults(value, members, prefix);
                        for (size_t i = 0; i < members.size(); ++i)
                        {
                            const auto& field = members[i];
                            std::string qualifiedName = prefix + "." + field.name;
                            if (field.type && field.type->baseType == BaseType::Struct &&
                                !field.type->isArray())
                            {
                                if (const auto* inner = getStructFields(field.type.get()))
                                {
                                    self(self, *inner, qualifiedName, defaults[i]);
                                    continue;
                                }
                            }
                            IRTypeInfo fieldIRType = getIRType(field.type.get());

                            IRGlobal memberGlobal;
                            memberGlobal.name = qualifiedName;
                            memberGlobal.type = fieldIRType;
                            memberGlobal.valueId = module_->allocateGlobalId();
                            memberGlobal.storage = StorageQualifier::Uniform;
                            if (!bindUniformMember(memberGlobal, field, varDecl->semantic, position))
                                error(varDecl->loc, "TEXUNIT on the uniform struct '" + varDecl->name +
                                      "' would bind '" + qualifiedName + "', which is not a sampler");
                            setUniformDefault(memberGlobal, field.type.get(), defaults[i]);
                            module_->addGlobal(memberGlobal);
                            nameToValue_[qualifiedName] = memberGlobal.valueId;
                        }
                    };
                    flatten(flatten, *fields, varDecl->name, varDecl->initializer.get());
                }
            }
            // A uniform ARRAY of structs flattens per element and member,
            // "light[3].position", the names and order the established compiler lists
            // (element-major, then field order).  An element member read by
            // a constant index is then an ordinary uniform.
            if (varDecl->storage == StorageQualifier::Uniform && varDecl->type &&
                varDecl->type->arraySize > 0 && varDecl->type->elementType &&
                varDecl->type->elementType->baseType == BaseType::Struct &&
                !varDecl->type->elementType->isArray())
            {
                if (const std::vector<StructField>* fields = getStructFields(varDecl->type->elementType.get()))
                {
                    uint32_t element = 0, leaf = 0;
                    int position = 0;  // of a C<n> on the struct
                    const auto flatten = [&](const auto& self, const std::vector<StructField>& members,
                                             const std::string& prefix, const ExprNode* value) -> void {
                        const auto defaults = memberDefaults(value, members, prefix);
                        for (size_t i = 0; i < members.size(); ++i)
                        {
                            const auto& field = members[i];
                            const std::string qualifiedName = prefix + "." + field.name;
                            if (field.type && field.type->baseType == BaseType::Struct && !field.type->isArray())
                                if (const auto* inner = getStructFields(field.type.get()))
                                {
                                    self(self, *inner, qualifiedName, defaults[i]);
                                    continue;
                                }
                            IRGlobal memberGlobal;
                            memberGlobal.name = qualifiedName;
                            memberGlobal.type = getIRType(field.type.get());
                            memberGlobal.valueId = module_->allocateGlobalId();
                            memberGlobal.storage = StorageQualifier::Uniform;
                            if (!bindUniformMember(memberGlobal, field, varDecl->semantic, position))
                                error(varDecl->loc, "TEXUNIT on the uniform struct '" + varDecl->name +
                                      "' would bind '" + qualifiedName + "', which is not a sampler");
                            setUniformDefault(memberGlobal, field.type.get(), defaults[i]);
                            memberGlobal.uniformStructMember = IRUniformStructMemberOrigin{
                                global.valueId, element, leaf++,
                                qualifiedName.substr((varDecl->name + "[" + std::to_string(element) + "].").size())};
                            module_->addGlobal(memberGlobal);
                        }
                    };
                    const auto* list = varDecl->initializer && varDecl->initializer->kind == ExprKind::Constructor
                        ? &static_cast<const ConstructorExpr*>(varDecl->initializer.get())->arguments : nullptr;
                    if (varDecl->initializer && (!list || list->size() != static_cast<size_t>(varDecl->type->arraySize)))
                    {
                        error(varDecl->loc, "the default of uniform '" + varDecl->name + "' is not a list of its elements");
                        continue;
                    }
                    for (int k = 0; k < varDecl->type->arraySize; ++k) {
                        element = static_cast<uint32_t>(k);
                        leaf = 0;
                        flatten(flatten, *fields, varDecl->name + "[" + std::to_string(k) + "]",
                                list ? (*list)[static_cast<size_t>(k)].get() : nullptr);
                    }
                }
            }
        }
        else if (decl->kind == DeclKind::Buffer)
        {
            // Buffer declarations (BUFFER[N]) - flatten struct members into individual globals
            // e.g., "u_perVFrame : BUFFER[0]" with struct containing u_viewMatrix, u_projectionMatrix
            // becomes globals: "u_perVFrame.u_viewMatrix", "u_perVFrame.u_projectionMatrix"
            auto* bufferDecl = static_cast<BufferDecl*>(decl.get());
            CgType bufferType = semantic_->resolveType(bufferDecl->type.get());

            if (bufferType.isStruct())
            {
                std::string prefix = bufferDecl->name;

                // Flatten each struct field into a separate global
                for (const auto& field : bufferType.structFields())
                {
                    std::string qualifiedName = prefix + "." + field.name;
                    IRTypeInfo fieldIRType = getIRType(field.type.get());

                    IRGlobal global;
                    global.name = qualifiedName;
                    global.type = fieldIRType;
                    global.valueId = module_->allocateGlobalId();
                    global.storage = StorageQualifier::Uniform;  // Buffer members act as uniforms
                    global.semanticName = "BUFFER";
                    global.semanticIndex = bufferDecl->bufferIndex;

                    module_->addGlobal(global);

                    // Map the qualified name to value for member access lookups
                    nameToValue_[qualifiedName] = global.valueId;
                }
            }
        }
    }
}

// A FRAGMENT entry's `out` parameter with NO semantic binds to COLOR.
//
// The established compiler does this - its parameter table for a shader
// declaring `out float4 oColor` with no semantic reads
// "out.UNDEFINED: COLOR0", the declared semantic undefined and the resource
// COLOR0 - and without it we dropped the whole shader (implicit-colour-output).  The
// store was gated on the parameter HAVING a semantic, so no StoreOutput was
// emitted, everything that only fed it went with it, and the container came
// out with eleven instructions, none of them writing the output register:
// exit 0, no diagnostic, an input mask naming three varyings the ucode never
// read.  Four corpus shaders were mismatching on that for two days.
//
// Fragment only, and entry only.  A vertex `out` with no semantic has no such
// default - the established compiler does not give it one - and a non-entry function's
// out parameter is an ordinary reference argument, not a shader output.
bool IRBuilder::isDefaultedFragmentOutput(const ParamDecl* param) const
{
    // An `out` is bound to its own COLOR index before the body is built
    // (bindImplicitOutputs); one still without a semantic is never written.
    if (!param || !param->semantic.isEmpty()) return false;
    if (param->storage != StorageQualifier::InOut) return false;
    if (!module_ || module_->shaderStage != ShaderStage::Fragment) return false;
    if (!currentFunctionDecl_ ||
        currentFunctionDecl_->name != module_->entryPointName) return false;
    return isCurrentFunctionParameter(param);
}

// While a helper is inlined the current function is still the entry.  The
// semantic of the helper's own `out` or `inout` parameter means nothing
// (measured): its value goes to the caller's argument, not to an output.
bool IRBuilder::isCurrentFunctionParameter(const ParamDecl* param) const
{
    if (!param || !currentFunctionDecl_) return false;
    for (const auto& own : currentFunctionDecl_->parameters)
        if (own.get() == param) return true;
    return false;
}

// The semantics of the entry's plain outputs and of the members of its struct
// outputs, as the established compiler
// checks them, whether or not the program writes them (measured).  An `inout`
// needs one that is an input and an output of the stage.
void IRBuilder::checkEntryOutputSemantics(const FunctionDecl* decl)
{
    const bool fragment = module_->shaderStage == ShaderStage::Fragment;
    if (!fragment && module_->shaderStage != ShaderStage::Vertex) return;
    const auto upper = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        return s;
    };
    std::set<std::pair<std::string, int>> bound;
    std::function<void(const Semantic&, TypeNode*, const SourceLocation&)> occupy =
        [&](const Semantic& s, TypeNode* type, const SourceLocation& loc) {
        if (!type) return;
        if (const auto* fields = getStructFields(type))
        {
            for (const auto& field : *fields) occupy(field.semantic, field.type.get(), loc);
            return;
        }
        if (s.isEmpty()) return;
        const IRTypeInfo t = getIRType(type);
        if (t.isArray() || t.isMatrix()) return;
        std::string name = upper(s.name);
        if (name == "TEX") name = "TEXCOORD";
        if (name == "COL") name = "COLOR";
        if (name == "HPOS") name = "POSITION";
        if (name == "PSIZ") name = "PSIZE";
        if (name == "FOGC") name = "FOG";
        if (name == "DEPR") name = "DEPTH";
        // Vertex outputs by the register the lowering gives them.
        int index = s.index;
        if (!fragment)
        {
            if ((name == "COLOR" && index > 1) || (name == "POSITION" && index > 0))
            {
                error(loc, "C5102: the output semantic " + name + std::to_string(index) + " is out of range");
                return;
            }
            if (name == "SPECULAR") { name = "COLOR"; index = 1; }
            else if (name == "DIFFUSE") { name = "COLOR"; index = 0; }
            else if (name == "FOG" || name == "PSIZE") index = 0;
        }
        if (!bound.emplace(name, index).second)
            error(loc, "C5121: multiple outputs bound to the semantic " + name + std::to_string(index));
    };
    occupy(decl->returnSemantic, decl->returnType.get(), decl->loc);
    for (const auto& param : decl->parameters)
    {
        if (!param || (param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut)) continue;
        occupy(param->semantic, param->type.get(), param->loc);
        if (param->storage != StorageQualifier::InOut || param->semantic.isEmpty() ||
            getStructFields(param->type.get())) continue;
        const std::string name = upper(param->semantic.name);
        int count = 0;
        if (fragment) count = (name == "COLOR" || name == "COL") ? 2 : 0;
        else if (name == "POSITION" || name == "PSIZE") count = 1;
        else if (name == "COLOR") count = 2;
        else if (name == "TEXCOORD") count = 8;
        if (count == 0)
            error(param->loc, "C5109: 'inout' parameter '" + param->name + "' has the semantic " + name +
                  ", which is not both an input and an output of this stage");
        else if (param->semantic.index >= count)
            error(param->loc, "C5102: the semantic index of 'inout' parameter '" + param->name + "' is out of range");
    }
}

namespace {
bool loopBodyChanges(StmtNode* body, const std::unordered_set<DeclNode*>& dependencies,
                     bool watchesGlobal, const std::function<void(ExprNode*)>& onWrite = nullptr,
                     const std::function<void(ExprNode*)>& onRead = nullptr);
}

// A VERTEX entry's `out` parameter, or a member of an `out` struct parameter,
// with NO semantic takes the lowest TEXCOORD index no output claims, in
// declaration order.  One the program never writes takes no index and has no
// resource; what counts as written is decided after dead-code elimination, so
// the index given here is provisional (implicit_output.h).  (Measured: out a, t:TEXCOORD1, b -> TEXCOORD0, 1, 2; unwritten
// a, b -> none, TEXCOORD0.)  Every store of such an output was dropped, so the
// next stage read a varying nothing wrote.  Bound here, on the declaration, so
// each place that stores or records an output sees an ordinary semantic.
//
// A FRAGMENT entry's plain `out` parameter follows the same rule with COLOR
// 0..3, after the return value's and the explicit ones.  (Measured: out c, e
// -> COLOR0, 1; c, e:COLOR0 -> 1, 0; unwritten c, e -> none, 0.)  All of them
// went to COLOR0, so the last write replaced the others.
void IRBuilder::bindImplicitOutputs(FunctionDecl* decl)
{
    const bool fragment = module_->shaderStage == ShaderStage::Fragment;
    const std::string family = fragment ? "COLOR" : "TEXCOORD";

    // The module may be built more than once from the same declarations: an
    // index bound by an earlier build is not the source's.
    const std::function<void(Semantic&, TypeNode*)> reset = [&](Semantic& s, TypeNode* type) {
        if (s.inferred) s = Semantic{};
        if (const auto* members = getStructFields(type))
            for (const auto& m : *members) reset(const_cast<StructField&>(m).semantic, m.type.get());
    };
    if (module_->shaderStage == ShaderStage::Vertex || fragment)
        for (const auto& param : decl->parameters)
            if (param && param->storage == StorageQualifier::Out) reset(param->semantic, param->type.get());

    const auto isOpen = [](const ParamDecl* param) {
        return param && param->storage == StorageQualifier::Out && param->semantic.isEmpty();
    };
    if (module_->shaderStage == ShaderStage::Vertex)
        for (const auto& param : decl->parameters)
            if (param && param->storage == StorageQualifier::InOut && param->semantic.isEmpty() &&
                !getStructFields(param->type.get()))
                error(param->loc, "'inout' parameter '" + param->name + "' of a vertex entry has no semantic; its "
                      "implicit output binding is not implemented (implicit-output-binding), refusing rather "
                      "than dropping the write");
    if ((module_->shaderStage != ShaderStage::Vertex && !fragment) || !decl->body)
        return;

    std::set<int> claimed;
    const std::function<void(const Semantic&, TypeNode*)> claim = [&](const Semantic& s, TypeNode* type) {
        if (s.isEmpty())
        {
            if (const auto* members = getStructFields(type))
                for (const auto& m : *members) claim(m.semantic, m.type.get());
            return;
        }
        std::string name = s.name;
        std::transform(name.begin(), name.end(), name.begin(),
            [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (name != family && name != (fragment ? "COL" : "TEX")) return;
        const IRTypeInfo t = type ? getIRType(type) : IRTypeInfo{};
        const int count = (t.isMatrix() && !t.isArray())
            ? std::max(1, t.matrixRows)
            : (t.isArray() && !t.isMatrix() ? t.arraySize : 1);
        for (int k = 0; k < count; ++k) claimed.insert(s.index + k);
    };
    claim(decl->returnSemantic, decl->returnType.get());
    std::vector<const ParamDecl*> defaulted;
    for (const auto& param : decl->parameters)
        if (param && (param->storage == StorageQualifier::Out || param->storage == StorageQualifier::InOut))
        {
            claim(param->semantic, param->type.get());
            // A sampler is no output; it has its own refusal.
            if (isDefaultedFragmentOutput(param.get()) && !isSamplerIRType(getIRType(param->type.get()).baseType))
                defaulted.push_back(param.get());
        }
    // An `inout` without a semantic takes a TEXCOORD as input and a COLOR as
    // output, each by its own count (measured).  Only the single output is
    // implemented: it is COLOR0.
    if (!defaulted.empty() &&
        (defaulted.size() > 1 || !claimed.empty() ||
         std::any_of(decl->parameters.begin(), decl->parameters.end(), [&](const auto& p) { return isOpen(p.get()); })))
        error(defaulted.front()->loc, "'inout' parameter '" + defaulted.front()->name + "' of a fragment entry has no "
              "semantic and is not the only colour output; its implicit binding is not implemented "
              "(implicit-output-binding), refusing rather than storing to the wrong output");
    if (!defaulted.empty()) claimed.insert(0);
    currentFunction_->implicitOutputFamily = family;
    currentFunction_->implicitOutputLimit = fragment ? 4 : 10;
    currentFunction_->explicitOutputs = claimed;
    nextProvisionalOutputIndex_ = 0;

    if (std::none_of(decl->parameters.begin(), decl->parameters.end(),
                     [&](const auto& p) { return isOpen(p.get()); }))
        return;

    // What the body assigns: the parameter and the member path, without
    // swizzles and indices.  A body the walk cannot follow assigns everything.
    std::vector<std::pair<const DeclNode*, std::string>> written;
    const bool unknown = loopBodyChanges(decl->body.get(), {}, false, [&](ExprNode* e) {
        std::string path;
        while (e && (e->kind == ExprKind::MemberAccess || e->kind == ExprKind::Index))
        {
            if (e->kind == ExprKind::Index)
            {
                e = static_cast<IndexExpr*>(e)->array.get();
                continue;
            }
            auto* member = static_cast<MemberAccessExpr*>(e);
            if (!member->isSwizzle) path = member->member + (path.empty() ? "" : "." + path);
            e = member->object.get();
        }
        if (e && e->kind == ExprKind::Identifier)
            written.emplace_back(static_cast<IdentifierExpr*>(e)->resolvedDecl, path);
    });
    const auto isWritten = [&](const ParamDecl* param, const std::string& path) {
        return unknown || std::any_of(written.begin(), written.end(), [&](const auto& w) {
            return w.first == param &&
                (w.second.empty() || w.second == path || path.compare(0, w.second.size() + 1, w.second + ".") == 0);
        });
    };

    const auto bind = [&](Semantic& s, TypeNode* type, const std::string& name) {
        const IRTypeInfo t = getIRType(type);
        if (t.isArray() || (t.isMatrix() && fragment))
        {
            error(decl->loc, "output '" + name + "' has no semantic and is an array or matrix; implicit output "
                  "binding is not implemented for it (implicit-output-binding), refusing rather than dropping the write");
            return;
        }
        const int count = t.isMatrix() ? std::max(1, t.matrixRows) : 1;
        int next = nextProvisionalOutputIndex_;
        while ([&] {
            for (int k = 0; k < count; ++k)
                if (claimed.count(next + k)) return true;
            return false;
        }()) ++next;
        for (int k = 0; k < count; ++k) claimed.insert(next + k);
        nextProvisionalOutputIndex_ = next + count;
        s.name = family;
        s.index = next;
        s.rawName = family + std::to_string(next);
        s.inferred = true;
    };
    for (const auto& param : decl->parameters)
    {
        if (!isOpen(param.get())) continue;
        const auto* fields = getStructFields(param->type.get());
        if (!fields)
        {
            if (isWritten(param.get(), "")) bind(param->semantic, param->type.get(), param->name);
            continue;
        }
        const std::function<void(const std::vector<StructField>&, const std::string&)> members =
            [&](const std::vector<StructField>& list, const std::string& prefix) {
                for (const auto& field : list)
                {
                    const std::string path = prefix + field.name;
                    if (!field.semantic.isEmpty()) continue;
                    if (getStructFields(field.type.get()))
                    {
                        // The copy of the outer struct still shares its inner
                        // types: `out S a, out S b` had one slot for a.n.t and b.n.t.
                        auto own = std::make_shared<TypeNode>(*field.type);
                        const_cast<StructField&>(field).type = own;
                        members(*getStructFields(own.get()), path + ".");
                    }
                    else if (isWritten(param.get(), path))
                    {
                        // Each declaration owns its copy of the struct's fields,
                        // so another use of the same struct type is not touched.
                        bind(const_cast<StructField&>(field).semantic, field.type.get(), param->name + "." + path);
                    }
                }
            };
        members(*fields, "");
    }
}

// ============================================================================
// Function Building
// ============================================================================

static bool returnOnlyShape(const StmtNode* stmt, bool& hasReturn);

void IRBuilder::buildFunction(FunctionDecl* decl)
{
    currentFunction_ = module_->createFunction(decl->name);
    halfSums_.clear();                 // value ids start again
    currentFunctionDecl_ = decl;
    currentFunction_->returnType = getIRType(decl->returnType.get());
    currentFunction_->isEntryPoint = (decl->name == module_->entryPointName);

    // A mutable file-scope `static` with an initialiser starts the program
    // at that value.  Bound here, at the entry's start, so a read before any
    // write is the initialiser and every write - the entry's own or an
    // inlined helper's, which share these bindings - rebinds it the way an
    // assigned file-scope name already does.  An array binds per element.
    // FIRST, before any parameter: a parameter of the same name binds after
    // it and stashes it, as a local shadowing a global does, so the entry
    // reads its parameter and an inlined helper the static (review,
    // static-entry-shadow).
    if (currentFunction_->isEntryPoint)
    {
        for (const IRGlobal& g : module_->globals)
        {
            if (g.storage != StorageQualifier::Static) continue;
            if (g.initialValue.empty() && g.initialIntValues.empty()) continue;
            if (g.type.arraySize > 0 && !g.type.isMatrix())
            {
                IRTypeInfo element = g.type;
                element.arraySize = 0;
                const size_t width = static_cast<size_t>(element.componentCount());
                auto& values = localArrayValues_[g.name];
                values.clear();
                for (int i = 0; i < g.type.arraySize; ++i)
                {
                    const size_t at = static_cast<size_t>(i) * width;
                    std::vector<float> lanes;
                    std::vector<int64_t> intLanes;
                    if (at + width <= g.initialValue.size())
                        lanes.assign(g.initialValue.begin() + at, g.initialValue.begin() + at + width);
                    if (at + width <= g.initialIntValues.size())
                        intLanes.assign(g.initialIntValues.begin() + at,
                                        g.initialIntValues.begin() + at + width);
                    values.push_back(materialiseInitialiser(element, lanes, intLanes));
                }
                continue;
            }
            const IRValueID value = materialiseInitialiser(g.type, g.initialValue, g.initialIntValues);
            if (value != InvalidIRValue) nameToValue_[g.name] = value;
        }
    }


    if (currentFunction_->isEntryPoint) bindImplicitOutputs(decl);

    auto collectReturnOutputs = [&](auto& self, TypeNode* sType, const std::string& pathPrefix) -> void {
        const auto* fields = getStructFields(sType);
        if (!fields) return;
        for (const auto& field : *fields) {
            const std::string fieldPath = pathPrefix.empty() ? field.name : (pathPrefix + "." + field.name);
            if (!getStructFields(field.type.get())) {
                const IRTypeInfo memberType = getIRType(field.type.get());
                if (memberType.isArray() && !memberType.isMatrix())
                    for (int i = 0; i < memberType.arraySize; ++i)
                        currentFunction_->returnMemberOrder.push_back(fieldPath + "[" + std::to_string(i) + "]");
                else
                    currentFunction_->returnMemberOrder.push_back(fieldPath);
            }
            if (!field.semantic.isEmpty()) {
                if (getStructFields(field.type.get())) {
                    continue;
                }
                IRParameter output{};
                output.name = fieldPath;
                output.type = getIRType(field.type.get());
                output.valueId = InvalidIRValue;
                output.storage = StorageQualifier::Out;
                output.semanticName = field.semantic.name;
                output.rawSemanticName = field.semantic.rawName;
                output.bracketText = field.semantic.bracket;
                output.semanticIndex = field.semantic.index;
                if (output.type.isArray() && !output.type.isMatrix())
                {
                    const int count = output.type.arraySize;
                    if (currentFunction_->isEntryPoint)
                    {
                        std::string semantic = output.semanticName;
                        std::transform(semantic.begin(), semantic.end(), semantic.begin(),
                            [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                        int limit = 0;
                        const bool vertex = module_->shaderStage == ShaderStage::Vertex;
                        if (semantic == "COLOR" || semantic == "COL") limit = vertex ? 2 : 4;
                        if (vertex && (semantic == "TEXCOORD" || semantic == "TEX")) limit = 10;
                        const bool singleton = vertex
                            ? (semantic == "POSITION" || semantic == "HPOS" ||
                               semantic == "PSIZE" || semantic == "PSIZ" ||
                               semantic == "FOG" || semantic == "FOGC")
                            : (semantic == "DEPTH" || semantic == "DEPR");
                        if (singleton && count > 1)
                            error(decl->loc, "C5121: multiple bindings to a singleton output semantic");
                        if (limit && (output.semanticIndex < 0 ||
                            output.semanticIndex > limit - count))
                            error(decl->loc, "C5102: output array semantic index exceeds its resource range");
                    }
                    output.type.arraySize = 0;
                    for (int i = 0; i < count; ++i)
                    {
                        IRParameter element = output;
                        element.name += "[" + std::to_string(i) + "]";
                        element.semanticIndex += i;
                        currentFunction_->returnOutputs.push_back(std::move(element));
                    }
                }
                else
                {
                    if (output.type.isMatrix() && !output.type.isArray() && currentFunction_->isEntryPoint)
                    {
                        const int rows = std::max(1, output.type.matrixRows);
                        std::string semantic = output.semanticName;
                        std::transform(semantic.begin(), semantic.end(), semantic.begin(),
                            [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                        const bool vertex = module_->shaderStage == ShaderStage::Vertex;
                        int limit = 0;
                        if (semantic == "COLOR" || semantic == "COL" || (vertex && semantic == "BCOL"))
                            limit = vertex ? 2 : 4;
                        if (vertex && (semantic == "TEXCOORD" || semantic == "TEX"))
                            limit = 10;
                        const bool singleton = vertex
                            ? (semantic == "POSITION" || semantic == "HPOS" ||
                               semantic == "PSIZE" || semantic == "PSIZ" ||
                               semantic == "FOG" || semantic == "FOGC" ||
                               semantic == "CLP")
                            : (semantic == "DEPTH" || semantic == "DEPR");
                        if (singleton && rows > 1)
                            error(decl->loc, "C5121: multiple bindings to a singleton output semantic");
                        else if (limit && (output.semanticIndex < 0 || output.semanticIndex > limit - rows))
                            error(decl->loc, "C5102: output matrix semantic index exceeds its resource range");
                    }
                    currentFunction_->returnOutputs.push_back(std::move(output));
                }
            } else if (getStructFields(field.type.get())) {
                self(self, field.type.get(), fieldPath);
            }
        }
    };
    if (decl->returnType) {
        collectReturnOutputs(collectReturnOutputs, decl->returnType.get(), "");
    }

    // Build parameters
    int sourceOrdinal = -1;
    for (auto& param : decl->parameters)
    {
        ++sourceOrdinal;
        // `: TEXUNITn` on a struct entry parameter binds each sampler member
        // that names no unit of its own to unit n (measured: two samplers in
        // one struct both take unit n), and every member's record shows the
        // struct's spelling.  Semantic analysis admits only TEXUNIT here.
        const auto bindStructTexUnit = [&](IRParameter& member, const StructField& field) {
            if (!currentFunction_->isEntryPoint || param->semantic.isEmpty() ||
                !param->type || param->type->baseType != BaseType::Struct)
                return;
            const std::string raw = param->semantic.rawName.empty()
                ? param->semantic.name + std::to_string(param->semantic.index)
                : param->semantic.rawName;
            if (!field.semantic.isEmpty()) return;   // a member's own binding wins (unmeasured mix)
            if (field.type && field.type->isSampler())
            {
                member.semanticName = param->semantic.name;
                member.semanticIndex = param->semantic.index;
            }
            member.rawSemanticName = raw;
            member.bracketText = param->semantic.bracket;
        };
        // A UNIFORM STRUCT ENTRY PARAMETER is a set of uniforms, one per
        // member, named `param.member` and sharing the parameter's paramno
        // (measured on the established compiler: `uniform input IN` lists IN.video_size,
        // IN.texture_size, ... all at paramno 1, an unread member included
        // and marked unreferenced; a later parameter keeps its own ordinal).
        // Flatten it into one uniform parameter per member so every member
        // takes the ordinary uniform-parameter path; a member read resolves
        // through nameToValue_ by its qualified name.  Before this a member
        // read became an attribute load indexed by the member's position and
        // the program was refused as an unsupported input semantic (libretro
        // COMPAT_IN_FRAGMENT's `uniform input IN`).
        if (currentFunction_->isEntryPoint &&
            param->storage == StorageQualifier::Uniform && param->type &&
            param->type->baseType == BaseType::Struct && !param->type->isArray())
        {
            const std::vector<StructField>* fields = getStructFields(param->type.get());
            if (fields && !fields->empty())
            {
                // The established compiler gives each member its own default record
                // (`IN.b = 1 2`); per-member defaults are not evaluated here
                // yet, so a default refuses by name rather than being dropped.
                if (param->defaultValue)
                {
                    error(param->loc, "uniform struct entry parameter '" + param->name +
                          "' has a default value; per-member defaults are not emitted yet "
                          "(uniform-struct-entry-parameter), refusing rather than dropping it");
                }
                // Stash the file-scope bindings this parameter shadows BEFORE
                // binding the members: the stash records each global key's
                // current binding, so stashing after would save the
                // parameter's members as the global's (review), and a
                // helper reading the file-scope `IN.b` would read the
                // parameter.  The ordinary parameter path stashes first too.
                stashShadowedGlobal(param->name);
                // Nested struct members flatten the same way, named by their
                // full path (the established compiler lists `IN.in1.a`).  An array of
                // scalars or vectors is one member; arrays of structs, matrices or
                // samplers refuse by name.
                const auto flatten = [&](const auto& self, const std::vector<StructField>& members,
                                         const std::string& prefix) -> void {
                    for (const auto& field : members)
                    {
                        const std::string qualified = prefix + "." + field.name;
                        if (field.type && field.type->baseType == BaseType::Struct &&
                            !field.type->isArray())
                        {
                            if (const auto* inner = getStructFields(field.type.get()))
                            {
                                self(self, *inner, qualified);
                                continue;
                            }
                        }
                        const TypeNode* element = field.type && field.type->isArray()
                            ? field.type->elementType.get() : nullptr;
                        if (!field.type || field.type->baseType == BaseType::Struct ||
                            (field.type->isArray() && (!element || element->isArray() || element->isSampler() ||
                                                       element->baseType == BaseType::Struct ||
                                                       getIRType(field.type.get()).isMatrix())))
                        {
                            error(param->loc, "uniform struct entry parameter member '" + qualified +
                                  "' is an array of structs, matrices, samplers or arrays; only scalar, vector, "
                                  "matrix and struct members and arrays of scalars or vectors "
                                  "are supported (uniform-struct-entry-parameter), refusing");
                            continue;
                        }
                        IRParameter member;
                        member.name = qualified;
                        member.type = getIRType(field.type.get());
                        member.valueId = currentFunction_->allocateValueId();
                        member.storage = StorageQualifier::Uniform;
                        member.sourceOrdinal = sourceOrdinal;
                        // A sampler member's binding carries over, as it does
                        // for a uniform member of a varying struct (measured:
                        // libretro's `sampler2D texture : TEXUNIT0` member is
                        // recorded with semantic TEXUNIT0, and on unit 0 in a
                        // vertex program that never samples it).
                        if (field.type->isSampler())
                        {
                            member.semanticName = field.semantic.name;
                            member.rawSemanticName = field.semantic.rawName;
                            member.bracketText = field.semantic.bracket;
                            member.semanticIndex = field.semantic.index;
                            if (field.semantic.hasExplicitRegister())
                            {
                                member.explicitRegisterBank = field.semantic.explicitRegisterBank;
                                member.explicitRegisterIndex = field.semantic.explicitRegisterIndex;
                            }
                        }
                        bindStructTexUnit(member, field);
                        currentFunction_->parameters.push_back(member);
                        nameToValue_[qualified] = member.valueId;
                    }
                };
                flatten(flatten, *fields, param->name);
                flattenedUniformStructParams_.insert(param->name);
                continue;
            }
        }
        // A VARYING struct entry parameter may declare some members
        // `uniform` (libretro's `struct prev { uniform float2 video_size;
        // uniform sampler2D texture; float2 tex_coord; }` passed as a plain
        // parameter).  The established compiler lists each such member as a uniform
        // named `param.member` at the parameter's paramno, a sampler on its
        // own texture unit, and keeps the other members as varyings
        // (measured: P.size uniform, P.tc TEX1).  Bind the uniform members
        // here as uniform parameters; a member read finds them by qualified
        // name before any attribute load is made.  The parameter itself
        // continues as the varying struct it is.
        if (currentFunction_->isEntryPoint &&
            param->storage != StorageQualifier::Uniform &&
            param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut &&
            param->type && param->type->baseType == BaseType::Struct && !param->type->isArray())
        {
            if (const std::vector<StructField>* fields = getStructFields(param->type.get()))
            {
                bool stashed = false;
                for (const auto& field : *fields)
                {
                    // a sampler member is a uniform whether or not it says so
                    // (measured: an unqualified sampler2D member binds a unit)
                    if (field.storage != StorageQualifier::Uniform &&
                        !(field.type && field.type->isSampler())) continue;
                    const std::string qualified = param->name + "." + field.name;
                    if (!field.type || field.type->baseType == BaseType::Struct || field.type->isArray())
                    {
                        error(param->loc, "uniform member '" + qualified + "' of a varying struct "
                              "parameter is a struct or an array; only scalar, vector, matrix and "
                              "sampler members are supported (varying-struct-uniform-member), refusing");
                        continue;
                    }
                    if (!stashed) { stashShadowedGlobal(param->name); stashed = true; }
                    IRParameter member;
                    member.name = qualified;
                    member.type = getIRType(field.type.get());
                    member.valueId = currentFunction_->allocateValueId();
                    member.storage = StorageQualifier::Uniform;
                    member.sourceOrdinal = sourceOrdinal;
                    // The member's own binding carries over (review;
                    // measured: `sampler2D tex : TEXUNIT3` is unit 3 and
                    // `: register(s5)` unit 5 - without these the sampler
                    // took the next free unit and read the wrong texture).
                    // Only measured for samplers; a numeric member's explicit
                    // register is not carried (unmeasured).
                    if (field.type && field.type->isSampler())
                    {
                        member.semanticName = field.semantic.name;
                        member.rawSemanticName = field.semantic.rawName;
                        member.bracketText = field.semantic.bracket;
                        member.semanticIndex = field.semantic.index;
                        if (field.semantic.hasExplicitRegister())
                        {
                            member.explicitRegisterBank = field.semantic.explicitRegisterBank;
                            member.explicitRegisterIndex = field.semantic.explicitRegisterIndex;
                        }
                    }
                    bindStructTexUnit(member, field);
                    currentFunction_->parameters.push_back(member);
                    nameToValue_[qualified] = member.valueId;
                }
            }
        }
        IRParameter irParam;
        irParam.sourceOrdinal = sourceOrdinal;
        irParam.name = param->name;
        irParam.type = getIRType(param->type.get());
        irParam.valueId = currentFunction_->allocateValueId();
        irParam.storage = param->storage;
        irParam.explicitRegisterBank = param->semantic.explicitRegisterBank;
        irParam.explicitRegisterIndex = param->semantic.explicitRegisterIndex;

        if (!param->semantic.isEmpty() && param->type &&
            param->type->baseType == BaseType::Struct && !param->type->isArray())
        {
            // `: TEXUNITn` on a struct (semantic analysis admits only that):
            // record text for every member; the samplers bound above.  The
            // text is the written spelling: capitals, bracket as a number.
            irParam.structRecordSemantic = rsx_cg::writtenSemanticText(
                param->semantic.rawName, param->semantic.name, param->semantic.bracket);
        }
        else if (!param->semantic.isEmpty())
        {
            irParam.semanticName    = param->semantic.name;
            irParam.rawSemanticName = param->semantic.rawName;
            irParam.bracketText     = param->semantic.bracket;
            irParam.semanticIndex   = param->semantic.index;
            irParam.inferredSemantic = param->semantic.inferred;
        }
        else if (isDefaultedFragmentOutput(param.get()))
        {
            irParam.semanticName     = "COLOR";
            irParam.rawSemanticName  = "COLOR";
            irParam.semanticIndex    = 0;
            irParam.inferredSemantic = true;
        }

        // A UNIFORM entry parameter's default value is its compiled default,
        // the same as a file-scope uniform's initialiser (uniform-default-records A1).
        // Semantic analysis has already refused a default anywhere the
        // established compiler refuses one - C1114, only uniform parameters of the
        // SELECTED entry - so anything reaching here with a defaultValue is
        // a legal one.  Refuse rather than drop when it cannot be evaluated,
        // for the reason the file-scope path gives: a compiled default of
        // zero where the source says otherwise is a shader that renders
        // wrong until something patches it.
        if (param->defaultValue && param->storage == StorageQualifier::Uniform)
        {
            std::vector<float>   pInit;
            std::vector<int64_t> pIntInit;
            if (!evaluateConstInitializerTyped(param->defaultValue.get(),
                                               param->type.get(),
                                               pInit, pIntInit, module_.get()))
            {
                error(param->loc,
                      "uniform entry parameter '" + param->name +
                      "' has a default value this compiler cannot evaluate; "
                      "refusing rather than compiling it as zero");
            }
            else
            {
                irParam.initialValue     = std::move(pInit);
                irParam.initialIntValues = std::move(pIntInit);
                // Cg BROADCASTS a scalar default across a vector, the same
                // as a file-scope initialiser: `uniform float3 Ka = 0.6f`
                // means (0.6,0.6,0.6) and the established compiler records exactly
                // that.  The evaluator reports what the EXPRESSION held -
                // one component - so without this the block is
                // (0.6,0,0,0): right in x and zero elsewhere, which renders
                // as a plausible darker colour rather than as anything
                // obviously wrong.  The file-scope path learned this the
                // same way (review finding); the fixture caught it
                // here before the first review round.
                if (irParam.type.isArray())
                {
                    // Every element is there: the evaluator takes no other count.
                }
                else if (irParam.initialValue.size() == 1)
                {
                    const int declared = irParam.type.componentCount();
                    if (declared > 1)
                    {
                        irParam.initialValue.assign(
                            static_cast<size_t>(declared),
                            irParam.initialValue[0]);
                        if (!irParam.initialIntValues.empty())
                            irParam.initialIntValues.assign(
                                static_cast<size_t>(declared),
                                irParam.initialIntValues[0]);
                    }
                }
                else if (irParam.initialValue.size() >
                         static_cast<size_t>(irParam.type.componentCount()))
                {
                    // NARROWING is legal and the established compiler does it:
                    // `uniform float2 u = float4(1,2,3,4)` is ACCEPTED and
                    // records [1,2,0,0] - the leading components, zero
                    // padded, the same rule a narrowing cast follows.
                    // Measured; the first version of this refused it.
                    irParam.initialValue.resize(
                        static_cast<size_t>(irParam.type.componentCount()));
                    if (!irParam.initialIntValues.empty())
                        irParam.initialIntValues.resize(
                            static_cast<size_t>(irParam.type.componentCount()));
                }
                else if (!irParam.initialValue.empty() &&
                         irParam.initialValue.size() !=
                             static_cast<size_t>(irParam.type.componentCount()))
                {
                    // Narrower than the declared type and not a single
                    // scalar to broadcast.  checkParameterDefaultShape
                    // refuses the source-level forms of this (a short braced
                    // list, a too-narrow constructor), so reaching here means
                    // a shape that check does not model.  Refuse rather than
                    // pad with zeros: a compiled default of zero where the
                    // source says otherwise renders wrong until something
                    // patches it.
                    error(param->loc,
                          "uniform entry parameter '" + param->name +
                          "' has a " +
                          std::to_string(irParam.initialValue.size()) +
                          "-component default for a " +
                          std::to_string(irParam.type.componentCount()) +
                          "-component type; refusing rather than padding it "
                          "with zeros");
                    irParam.initialValue.clear();
                    irParam.initialIntValues.clear();
                }
            }
        }

        // Keep declaration shape independently of the reflection member
        // list below: one unmodelled member clears that list, but must not
        // hide matrix rows or an implicit input from the vertex guard.
        if (currentFunction_->isEntryPoint && module_->shaderStage == ShaderStage::Vertex &&
            param->storage != StorageQualifier::Uniform && param->storage != StorageQualifier::Out)
        {
            auto shape = [&](auto& self, TypeNode* type, const Semantic& sem,
                             const std::string& path) -> void {
                if (!type || type->isSampler()) return;
                // An array (a parameter `S s[2]` or a member `T a[2]`) holds
                // its element's matrices too.  The path stays the array's own,
                // so a read of any element counts as a read of the matrix.
                if (type->isArray() && type->elementType)
                {
                    self(self, type->elementType.get(), sem, path);
                    return;
                }
                if (const auto* fields = getStructFields(type))
                {
                    for (const auto& field : *fields)
                    {
                        if (field.storage == StorageQualifier::Uniform) continue;
                        self(self, field.type.get(), field.semantic,
                             path.empty() ? field.name : path + "." + field.name);
                    }
                    return;
                }
                const bool implicit = sem.inferred || sem.isEmpty();
                irParam.hasImplicitVaryingInput |= implicit;
                if (getIRType(type).isMatrix())
                {
                    irParam.varyingMatrixPaths.push_back(path);
                    irParam.hasImplicitVaryingMatrix |= implicit;
                }
            };
            shape(shape, param->type.get(), param->semantic, "");
        }

        // A varying struct parameter's members, in struct order, for the
        // parameter table: the established compiler declares each one whether the
        // shader reads it or not (measured: an unread `float4 Color : COLOR`
        // member is recorded with its resource and isReferenced 0).  Array
        // members number their elements as the input seeding below does.
        // Matrix members and arrays of structs are not modelled; the list
        // is left empty for them and only loaded members are recorded.
        if (currentFunction_->isEntryPoint &&
            param->storage != StorageQualifier::Uniform &&
            param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut &&
            param->type && param->type->baseType == BaseType::Struct && !param->type->isArray())
        {
            const bool vertex = module_->shaderStage == ShaderStage::Vertex;
            bool modelled = true;
            auto collect = [&](auto& self, const std::vector<StructField>& fields,
                               const std::string& prefix) -> void {
                for (const auto& field : fields)
                {
                    const std::string path = prefix.empty() ? field.name : prefix + "." + field.name;
                    if (!field.type) { modelled = false; return; }
                    if (field.storage == StorageQualifier::Uniform || field.type->isSampler())
                    {
                        IRInputMember m;
                        m.path = path;
                        m.uniform = true;
                        irParam.inputMembers.push_back(m);
                        continue;
                    }
                    if (const auto* inner = getStructFields(field.type.get()))
                    {
                        if (field.type->isArray()) { modelled = false; return; }
                        self(self, *inner, path);
                        continue;
                    }
                    IRTypeInfo type = getIRType(field.type.get());
                    if (type.isMatrix() && type.isArray()) { modelled = false; return; }
                    IRInputMember m;
                    m.semanticName     = field.semantic.name;
                    m.rawSemanticName  = field.semantic.rawName;
                    m.bracketText      = field.semantic.bracket;
                    m.semanticIndex    = field.semantic.index;
                    m.inferredSemantic = field.semantic.inferred || field.semantic.isEmpty();
                    if (!type.isArray())
                    {
                        m.path = path;
                        m.type = type;
                        irParam.inputMembers.push_back(m);
                        continue;
                    }
                    const int count = type.arraySize;
                    type.arraySize = 0;
                    std::string semantic = field.semantic.name;
                    std::transform(semantic.begin(), semantic.end(), semantic.begin(),
                        [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                    const bool repeated =
                        (vertex && (semantic == "POSITION" || semantic == "NORMAL" ||
                                    semantic == "TANGENT" || semantic == "BINORMAL" ||
                                    semantic == "DIFFUSE" || semantic == "SPECULAR")) ||
                        (!vertex && (semantic == "FOG" || semantic == "FOGC"));
                    for (int i = 0; i < count; ++i)
                    {
                        IRInputMember e = m;
                        e.path = path + "[" + std::to_string(i) + "]";
                        e.type = type;
                        e.semanticName = semantic;
                        e.semanticIndex = field.semantic.index + (repeated ? 0 : i);
                        irParam.inputMembers.push_back(e);
                    }
                }
            };
            if (const auto* fields = getStructFields(param->type.get()))
                collect(collect, *fields, "");
            if (!modelled) irParam.inputMembers.clear();
        }

        currentFunction_->parameters.push_back(irParam);

        // A parameter that shadows a file-scope variable is a scope like a
        // local's (inline-entry-parameter-scope): the global keeps its own binding in the
        // stash - unassigned at entry - so an inlined helper naming it
        // reads the global, and a helper's write to it lands in the stash,
        // not on the parameter.  Before this the entry function's parameter
        // was the one binding the flat map could not tell from the global.
        stashShadowedGlobal(param->name);
        // The members of a file-scope struct are hidden with it.
        const std::string members = param->name + ".";
        for (auto it = nameToValue_.begin(); it != nameToValue_.end();)
        {
            const auto global = it->first.compare(0, members.size(), members) == 0
                ? shadowedGlobals_.find(it->first) : shadowedGlobals_.end();
            if (global != shadowedGlobals_.end() && global->second == it->second) it = nameToValue_.erase(it);
            else ++it;
        }
        // Map parameter to value
        declToValue_[param.get()] = irParam.valueId;
        nameToValue_[param->name] = irParam.valueId;
    }

    if (currentFunction_->isEntryPoint) checkEntryOutputSemantics(decl);

    if (currentFunction_->isEntryPoint &&
        std::any_of(currentFunction_->returnOutputs.begin(), currentFunction_->returnOutputs.end(),
            [](const IRParameter& p) { return p.name.find('[') != std::string::npos; }))
    {
        std::unordered_set<std::string> slots;
        auto occupy = [&](const IRParameter& output) {
            std::string semantic = output.semanticName;
            std::transform(semantic.begin(), semantic.end(), semantic.begin(),
                [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            if (semantic == "TEX") semantic = "TEXCOORD";
            if (semantic == "COL") semantic = "COLOR";
            if (semantic == "HPOS") semantic = "POSITION";
            if (semantic == "PSIZ") semantic = "PSIZE";
            if (semantic == "FOGC") semantic = "FOG";
            if (semantic == "DEPR") semantic = "DEPTH";
            if (!semantic.empty() && !slots.insert(semantic + ":" + std::to_string(output.semanticIndex)).second)
                error(decl->loc, "C5121: multiple bindings to an output array semantic slot");
        };
        for (const auto& output : currentFunction_->returnOutputs) occupy(output);
        for (const auto& parameter : currentFunction_->parameters)
            if (parameter.storage == StorageQualifier::Out || parameter.storage == StorageQualifier::InOut)
                occupy(parameter);
    }

    // Create entry block
    currentBlock_ = currentFunction_->createBlock("entry");

    if (currentFunction_->isEntryPoint) bindStaticStructs();

    // A mutable static whose initialiser the constant evaluator cannot fold
    // (`static float g = f(0.25);`) starts at that initialiser BUILT here,
    // at program start: the established compiler folds the call (measured: a read of g
    // is 0.5).  An array or a matrix of another type stays unseeded and a
    // read refuses as before.  A same-named entry parameter has already
    // stashed the name, so the value goes to the stash, not over the
    // parameter.  An unread static's build is dead and removed.
    if (currentFunction_->isEntryPoint)
    {
        for (VarDecl* decl : runtimeStaticInits_)
        {
            const BorrowedStartValue borrowed(*this, *decl);
            const IRTypeInfo declared = getIRType(decl->type.get());
            const IRTypeInfo built = getExprType(decl->initializer.get());
            const bool isStruct = getStructFields(decl->type.get()) != nullptr;
            // A number or vector becomes the declared type as in an assignment.
            const bool same = built.baseType == declared.baseType && built.vectorSize == declared.vectorSize &&
                              built.matrixRows == declared.matrixRows;
            const bool assigned = (built.isScalar() || built.isVector()) && (declared.isScalar() || declared.isVector());
            if (!isStruct && (built.isArray() || declared.isArray() || (!same && !assigned)))
            {
                if (decl->storage == StorageQualifier::Const)
                    error(decl->loc, "file-scope const '" + decl->name + "' has an initialiser this compiler cannot "
                                     "evaluate; refusing rather than compiling it as zero");
                continue;
            }
            // The initialiser is FILE-SCOPE code: build it with the file-scope
            // bindings, not the entry's parameters that have since shadowed
            // some of them (review - `static float y = f(x);` under
            // `main(float x : TEXCOORD0)` reads the static x, measured 0.5).
            // The stash holds each shadowed name's file-scope binding;
            // restore the entry's view afterwards.
            const auto entryNames = nameToValue_;
            const auto entryArrays = localArrayValues_;
            for (const auto& kv : shadowedGlobals_)
            {
                if (kv.second != InvalidIRValue) nameToValue_[kv.first] = kv.second;
                else nameToValue_.erase(kv.first);
            }
            for (const auto& kv : shadowedGlobalArrays_)
            {
                if (!kv.second.empty()) localArrayValues_[kv.first] = kv.second;
                else localArrayValues_.erase(kv.first);
            }
            const auto fileNames = nameToValue_;
            const auto fileArrays = localArrayValues_;
            // Nothing is hidden in this view.  With the entry's stash still in
            // place, a write two calls deep went there and was lost.
            auto entryStash = std::exchange(shadowedGlobals_, {});
            auto entryStashArrays = std::exchange(shadowedGlobalArrays_, {});
            const IRValueID value = buildStartValue(*decl);
            // A helper the initialiser calls may WRITE file-scope state, and
            // the write persists (review; measured: `g = .75` inside
            // f() of `static float y = f();` reads 0.75 afterwards - scalar,
            // array element, a shadowed g, and a later initialiser all
            // see it).  Every binding the build changed is such a write:
            // carry it back, into the stash where the entry shadows it.
            const auto changedNames = nameToValue_;
            const auto changedArrays = localArrayValues_;
            shadowedGlobals_ = std::move(entryStash);
            shadowedGlobalArrays_ = std::move(entryStashArrays);
            nameToValue_ = entryNames;
            localArrayValues_ = entryArrays;
            for (const auto& kv : changedNames)
            {
                auto before = fileNames.find(kv.first);
                if (before != fileNames.end() && before->second == kv.second) continue;
                if (auto st = shadowedGlobals_.find(kv.first); st != shadowedGlobals_.end())
                    st->second = kv.second;
                else
                    nameToValue_[kv.first] = kv.second;
            }
            for (const auto& kv : changedArrays)
            {
                auto before = fileArrays.find(kv.first);
                if (before != fileArrays.end() && before->second == kv.second) continue;
                if (auto st = shadowedGlobalArrays_.find(kv.first); st != shadowedGlobalArrays_.end())
                    st->second = kv.second;
                else
                    localArrayValues_[kv.first] = kv.second;
            }
            if (value == InvalidIRValue) continue;
            if (auto st = shadowedGlobals_.find(decl->name); st != shadowedGlobals_.end())
                st->second = value;
            else
                nameToValue_[decl->name] = value;
        }
    }

    // A semantic array is an array of input values, not a vector whose
    // lanes are its elements. Seed the same array state used by locals and
    // helper argument snapshots, with an element-typed load for each slot.
    // Only the entry owns attributes: helper parameter names must retain
    // the entry loads (and their reflection provenance) when renamed.
    if (currentFunction_->isEntryPoint)
    {
        const bool vertex = module_->shaderStage == ShaderStage::Vertex;
        // One element-typed load per element of a varying array input:
        // `root` names the struct parameter (empty for a bare parameter),
        // `path` the array within it, `key` the array state it seeds.
        auto seedArray = [&](TypeNode* type, const Semantic& sem, const std::string& root,
                             const std::string& path, const std::string& key) -> void {
            IRTypeInfo elementType = getIRType(type);
            if (!elementType.isArray() || elementType.isMatrix()) return;
            const int count = elementType.arraySize;
            elementType.arraySize = 0;
            std::string semantic = sem.name;
            std::transform(semantic.begin(), semantic.end(), semantic.begin(),
                [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            int base = sem.index;
            bool repeated = false;
            if (vertex && (semantic == "POSITION" || semantic == "NORMAL" ||
                     semantic == "TANGENT" || semantic == "BINORMAL" ||
                     semantic == "DIFFUSE" || semantic == "SPECULAR"))
                repeated = true;
            else if (!vertex && (semantic == "FOG" || semantic == "FOGC"))
                repeated = true;
            // Diagnose unmodelled semantics and range overflow only for
            // loads that survive DCE. The established compiler accepts an unused
            // overflowing tail, and a read of its valid first element.
            auto& values = localArrayValues_[key];
            values.clear();
            for (int i = 0; i < count; ++i)
            {
                const IRValueID value = currentFunction_->allocateValueId();
                auto load = std::make_unique<IRInstruction>(IROp::LoadAttribute, value, elementType);
                load->semanticName = semantic;
                load->rawSemanticName = sem.rawName;
                load->bracketText = sem.bracket;
                load->inferredSemantic = sem.inferred;
                load->semanticIndex = base + (repeated ? 0 : i);
                load->structParamName = root;
                load->fieldName = path + "[" + std::to_string(i) + "]";
                currentBlock_->addInstruction(std::move(load));
                values.push_back(value);
            }
        };
        auto seedInputs = [&](auto& self, TypeNode* type, const std::string& root,
                              const std::string& prefix) -> void {
            const auto* fields = getStructFields(type);
            if (!fields) return;
            for (const auto& field : *fields)
            {
                const std::string path = prefix.empty() ? field.name : prefix + "." + field.name;
                if (getStructFields(field.type.get()))
                {
                    self(self, field.type.get(), root, path);
                    continue;
                }
                seedArray(field.type.get(), field.semantic, root, path, root + "." + path);
            }
        };
        // A bare array parameter (`float4 t[2] : TEXCOORD4`) is seeded the
        // same way, element k on semantic index base + k.  It used to be
        // typed as ONE element, so `t[1]` read TEXCOORD4 instead of
        // TEXCOORD5: a silent wrong input (measured against the established compiler,
        // which reads TEXCOORD5 and declares t[0] and t[1]).
        for (const auto& param : decl->parameters)
            if (param->storage != StorageQualifier::Uniform &&
                param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut)
            {
                if (param->type && !getStructFields(param->type.get()))
                    seedArray(param->type.get(), param->semantic, "", param->name, param->name);
                else
                    seedInputs(seedInputs, param->type.get(), param->name, "");
            }
        // A uniform array that the body writes to gets elements of its own,
        // which start with the uniform's.  Until the first write every read
        // still goes to the uniform (uniformElementsKept).
        for (const auto& param : decl->parameters)
        {
            if (!param || param->storage != StorageQualifier::Uniform || !writesTo(decl->body.get(), param.get()))
                continue;
            for (const auto& uniform : currentFunction_->parameters)
            {
                if (uniform.name != param->name &&
                    uniform.name.compare(0, param->name.size() + 1, param->name + ".") != 0) continue;
                if (uniform.storage != StorageQualifier::Uniform || !uniform.type.isArray() ||
                    uniform.type.isMatrix() || isSamplerIRType(uniform.type.baseType)) continue;
                IRTypeInfo element = uniform.type;
                element.arraySize = 0;
                std::vector<IRValueID> values;
                for (int i = 0; i < uniform.type.arraySize; ++i)
                {
                    auto load = std::make_unique<IRInstruction>(IROp::LoadUniform,
                        currentFunction_->allocateValueId(), element);
                    load->targetName = uniform.name;
                    load->uniformSource = uniform.valueId;
                    load->componentIndex = i;
                    load->arrayIndexKind = IRInstruction::ArrayIndexKind::Constant;
                    load->loc = param->loc;
                    values.push_back(load->result);
                    currentBlock_->addInstruction(std::move(load));
                }
                scope_.uniformElements[uniform.name] = {values, uniform.valueId};
                localArrayValues_[uniform.name] = std::move(values);
            }
        }
    }

    // A fragment entry that returns its colour from inside an if
    // (`if (back) return a; ... return b;`).  Built statement by statement
    // it has several return blocks, which the back end takes only in two
    // narrow shapes.  A helper with the same body is fine: the inliner runs
    // each arm with the rest of the body and joins the results with Select.
    // So when the driver asks (after the ordinary build failed to emit), the
    // entry's body is run through that same path and stored once.
    bool mergedReturns = false;
    if (decl->body && currentFunction_->isEntryPoint &&
        module_->shaderStage == ShaderStage::Fragment)
    {
        bool shapeOk = true, insideIf = false;
        for (const auto& s : decl->body->statements)
        {
            bool has = false;
            if (!returnOnlyShape(s.get(), has)) shapeOk = false;
            if (has && s && s->kind != StmtKind::Return) insideIf = true;
        }
        const IRTypeInfo returnType = getIRType(decl->returnType.get());
        bool plainParameters = true;
        for (const auto& param : decl->parameters)
            if (param && (param->storage == StorageQualifier::Out ||
                          param->storage == StorageQualifier::InOut))
                plainParameters = false;
        entryReturnsInsideIf_ = shapeOk && insideIf && plainParameters &&
            !decl->returnSemantic.isEmpty() && returnType.baseType != IRType::Void &&
            !(decl->returnType && decl->returnType->baseType == BaseType::Struct);
        if (entryReturnsInsideIf_ && mergeEntryReturns_)
        {
            mergedReturns = true;
            inlineStack_.push_back(decl);
            blockDeclared_.emplace_back();
            const size_t savedFrameTopBlock = inlineFrameTopBlock_;
            inlineFrameTopBlock_ = blockDeclared_.size() - 1;
            IRValueID merged = InvalidIRValue;
            const bool ok = buildInlineFunctionBody(decl, merged);
            inlineFrameTopBlock_ = savedFrameTopBlock;
            blockDeclared_.pop_back();
            inlineStack_.pop_back();
            if (ok && merged != InvalidIRValue)
            {
                const Semantic& sem = decl->returnSemantic;
                auto inst = std::make_unique<IRInstruction>(IROp::StoreOutput,
                    InvalidIRValue, currentFunction_->returnType);
                inst->addOperand(merged);
                inst->semanticName    = sem.name;
                inst->rawSemanticName = sem.rawName;
                inst->bracketText     = sem.bracket;
                inst->semanticIndex   = sem.index;
                currentBlock_->addInstruction(std::move(inst));
                emitReturn(merged);
            }
            else if (!hasErrors())
            {
                error(decl->loc, "cannot merge the returns of entry '" + decl->name + "'");
            }
        }
    }

    // An `out` struct whose members are all stored as they are is a local
    // struct until the entry function ends (storeOutStructs).
    deferredOutStructs_.clear();
    const bool fragmentStage = module_->shaderStage == ShaderStage::Fragment;
    if (currentFunction_->isEntryPoint && (fragmentStage || module_->shaderStage == ShaderStage::Vertex))
        for (const auto& param : decl->parameters)
        {
            const std::function<bool(TypeNode*)> floats = [&](TypeNode* type) {
                for (const auto& field : *getStructFields(type))
                    if (getStructFields(field.type.get()) ? !floats(field.type.get())
                            : ((fragmentStage && getIRType(field.type.get()).isMatrix()) ||
                               (field.type->baseType != BaseType::Float && field.type->baseType != BaseType::Fixed &&
                                field.type->baseType != BaseType::Half)))
                        return false;
                return true;
            };
            if (!param || param->storage != StorageQualifier::Out) continue;
            if (!hasPlainLeaves(param->type.get()) || !floats(param->type.get()))
            {
                if (fragmentStage && getStructFields(param->type.get()))
                    error(param->loc, "`out` struct parameter '" + param->name + "' of a fragment entry has a member "
                          "that is an array, a matrix or not a float, half or fixed (fragment-out-struct), refusing "
                          "rather than dropping the write");
                continue;
            }
            deferredOutStructs_.insert(param.get());
            bindUndefinedLeaves(param->name, param->type.get());
        }

    if (!currentFunction_->isEntryPoint)
        for (const auto& param : decl->parameters)
            if (param && structArrayElement(param->type.get()))
            {
                declareStructElements(param.get(), param->type.get(), nullptr);
                // The caller's values are not known here, only their types.
                const std::function<void(TypeNode*, const std::string&)> undefined = [&](TypeNode* type, const std::string& path) {
                    for (const auto& field : *getStructFields(type))
                    {
                        const std::string name = path + "." + field.name;
                        const IRTypeInfo leaf = getIRType(field.type.get());
                        if (getStructFields(field.type.get()) && !field.type->isArray())
                            undefined(field.type.get(), name);
                        else if (!leaf.isArray())
                            nameToValue_[name] = emitInstruction(IROp::Undef, leaf, {}, param->loc);
                    }
                };
                for (const auto& element : structArrays_.at(param.get())) undefined(element->type.get(), element->name);
            }

    // Build function body
    if (decl->body && !mergedReturns)
    {
        buildBlockStmt(decl->body.get());
    }

    // An `out` parameter of an entry written under a branch (strip_branch
    // fs_multi: `color = ...` in every arm of nested ifs; the vertex
    // TangentNormalMapVp: `if (tangent.w) oNormal *= -1;`)
    // emitted its store inside each arm, and the flatten refuses an output
    // store a path can skip.  The parameter's name is joined at every merge
    // like a local's, so its final binding IS the output: when the body
    // ends in one block, with no return or discard anywhere, every store of
    // such an output that sits outside that block is replaced by one store
    // of the final value there.
    if (currentFunction_->isEntryPoint &&
        (module_->shaderStage == ShaderStage::Fragment || module_->shaderStage == ShaderStage::Vertex) &&
        !currentBlock_->hasTerminator())
    {
        bool returnsOrKills = false;
        for (const auto& bp : currentFunction_->blocks)
            if (bp)
                for (const auto& ip : bp->instructions)
                    if (ip && (ip->op == IROp::Return || ip->op == IROp::Discard)) returnsOrKills = true;
        if (!returnsOrKills)
            for (const auto& param : decl->parameters)
            {
                if (!param || (param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut))
                    continue;
                const bool defaultedOut = isDefaultedFragmentOutput(param.get());
                if (param->semantic.isEmpty() && !defaultedOut) continue;
                if (getStructFields(param->type.get()) || getIRType(param->type.get()).isArray()) continue;
                const std::string sem = defaultedOut ? std::string("COLOR") : param->semantic.name;
                const int semIndex = defaultedOut ? 0 : param->semantic.index;
                auto isStore = [&](const std::unique_ptr<IRInstruction>& ip) {
                    return ip && ip->op == IROp::StoreOutput && ip->semanticName == sem &&
                           ip->semanticIndex == semIndex && ip->fieldName.empty();
                };
                bool offBlock = false;
                for (const auto& bp : currentFunction_->blocks)
                    if (bp && bp.get() != currentBlock_)
                        for (const auto& ip : bp->instructions)
                            if (isStore(ip)) offBlock = true;
                const auto bound = nameToValue_.find(param->name);
                if (!offBlock || bound == nameToValue_.end()) continue;
                for (const auto& bp : currentFunction_->blocks)
                    if (bp)
                        bp->instructions.erase(std::remove_if(bp->instructions.begin(), bp->instructions.end(), isStore),
                                               bp->instructions.end());
                auto store = std::make_unique<IRInstruction>(IROp::StoreOutput, InvalidIRValue, getIRType(param->type.get()));
                store->addOperand(bound->second);
                store->semanticName = sem;
                store->rawSemanticName = defaultedOut ? std::string("COLOR") : param->semantic.rawName;
                store->bracketText = defaultedOut ? std::string() : param->semantic.bracket;
                store->semanticIndex = semIndex;
                store->inferredSemantic = param->semantic.inferred;
                currentBlock_->addInstruction(std::move(store));
            }
    }

    // Ensure function has a terminator
    if (!currentBlock_->hasTerminator())
    {
        storeOutStructs(decl->loc);
        if (currentFunction_->returnType.baseType == IRType::Void)
        {
            emitReturn(InvalidIRValue);
        }
        else
        {
            // Return undefined value (shouldn't happen in well-formed code)
            auto inst = std::make_unique<IRInstruction>(IROp::Undef,
                currentFunction_->allocateValueId(), currentFunction_->returnType);
            currentBlock_->addInstruction(std::move(inst));
            emitReturn(currentFunction_->nextValueId - 1);
        }
    }

    if (currentFunction_->isEntryPoint) computeClaimedImplicitInputs();
    implicitClaimRoots_.clear();

    // Clean up
    declToValue_.clear();
    nameToValue_.clear();
    undefinedFieldBases_.clear();
    implicitOutputIndex_.clear();
    nextProvisionalOutputIndex_ = 0;
    flattenedUniformStructParams_.clear();
    scope_.clear();   // every per-scope map, in one place (ScopeState)
    currentFunction_ = nullptr;
    currentFunctionDecl_ = nullptr;
    currentBlock_ = nullptr;
}

// t_8c4a982e: the implicit inputs the recorded claim roots depend on, found
// by walking operands backwards through the still-complete IR (no dead-code
// elimination has run yet).  A bare parameter is reached as its value id; a
// struct member as its inferred-semantic load.
void IRBuilder::computeClaimedImplicitInputs()
{
    if (implicitClaimRoots_.empty()) return;
    std::unordered_map<IRValueID, const IRInstruction*> def;
    for (const auto& block : currentFunction_->blocks)
        if (block)
            for (const auto& inst : block->instructions)
                if (inst && inst->result != InvalidIRValue) def[inst->result] = inst.get();
    std::unordered_map<IRValueID, std::string> params;
    for (const auto& p : currentFunction_->parameters)
        if (p.inferredSemantic) params[p.valueId] = p.name;
    std::unordered_set<IRValueID> seen;
    std::vector<IRValueID> work(implicitClaimRoots_.begin(), implicitClaimRoots_.end());
    while (!work.empty())
    {
        const IRValueID v = work.back(); work.pop_back();
        if (v == InvalidIRValue || !seen.insert(v).second) continue;
        const auto param = params.find(v);
        if (param != params.end()) currentFunction_->claimedImplicitInputs.insert(param->second);
        const auto it = def.find(v);
        if (it == def.end()) continue;
        const IRInstruction* inst = it->second;
        if ((inst->op == IROp::LoadAttribute || inst->op == IROp::LoadVarying) &&
            inst->inferredSemantic && !inst->fieldName.empty())
            currentFunction_->claimedImplicitInputs.insert(
                inst->structParamName.empty() ? inst->fieldName : inst->structParamName + "." + inst->fieldName);
        for (IRValueID op : inst->operands) work.push_back(op);
    }
}

// ============================================================================
// Statement Building
// ============================================================================

// Puts the element variables of local arrays of structs in the place of
// `z[1]` in one expression, for as long as this object lives.
static constexpr size_t kUnknownStructElement = static_cast<size_t>(-1);

class IRBuilder::StructElements
{
public:
    // `returned`: a helper's return value, whose names the call still reads.
    StructElements(IRBuilder& builder, std::unique_ptr<ExprNode>& expr, bool returned = false)
        : builder_(builder), whole_(expr.get()), returned_(returned)
    {
        visit(expr, true);
    }
    ~StructElements()
    {
        for (auto it = replaced_.rbegin(); it != replaced_.rend(); ++it)
        {
            builder_.elementOrigins_.erase(it->first->get());
            builder_.spentElements_.push_back(std::move(*it->first));
            *it->first = std::move(it->second);
        }
        const auto forget = [&](auto& names) {
            for (auto it = names.begin(); it != names.end(); )
                if (std::any_of(snapshots_.begin(), snapshots_.end(), [&](const std::string& name) {
                        return it->first.compare(0, name.size(), name) == 0; })) it = names.erase(it);
                else ++it;
        };
        if (snapshots_.empty() || returned_) return;
        forget(builder_.nameToValue_);
        forget(builder_.localArrayValues_);
    }
    StructElements(const StructElements&) = delete;
    StructElements& operator=(const StructElements&) = delete;

private:
    // `value`: the expression is read as a whole here; it is neither written
    // nor only the way to one of its members.
    void visit(std::unique_ptr<ExprNode>& slot, bool value)
    {
        if (!slot) return;
        const auto origin = builder_.elementOrigins_.find(slot.get());
        IndexExpr* element = origin != builder_.elementOrigins_.end() ? origin->second
            : slot->kind == ExprKind::Index ? static_cast<IndexExpr*>(slot.get()) : nullptr;
        if (auto* elements = element ? builder_.structElementsOf(element->array.get()) : nullptr)
        {
            size_t index = 0;
            if (!builder_.structElementIndex(element, whole_, elements->size(), index)) return;
            if (index == kUnknownStructElement)
            {
                // It reads as undefined, and a write leaves no element known.
                const auto* array = static_cast<const IdentifierExpr*>(element->array.get());
                if (writesTo(whole_, array->resolvedDecl))
                    for (const auto& one : *elements) builder_.forgetStructValues(one->name, one->type.get());
                VarDecl* unknown = builder_.declareUnknownElement((*elements)[0].get(), element->loc);
                snapshots_.push_back(unknown->name);
                auto name = builder_.structElementName(unknown, element->loc);
                builder_.elementOrigins_[name.get()] = element;
                replaced_.emplace_back(&slot, std::move(slot));
                slot = std::move(name);
                return;
            }
            auto name = builder_.structElementName((*elements)[index].get(), element->loc);
            builder_.elementOrigins_[name.get()] = element;
            replaced_.emplace_back(&slot, std::move(slot));
            slot = std::move(name);
            return;
        }
        if (value)
            if (auto snapshot = builder_.uniformStructSnapshot(slot.get(), whole_))
            {
                snapshots_.push_back(static_cast<IdentifierExpr*>(snapshot.get())->name);
                replaced_.emplace_back(&slot, std::move(slot));
                slot = std::move(snapshot);
                return;
            }
        switch (slot->kind)
        {
        case ExprKind::Binary:
            visit(static_cast<BinaryExpr*>(slot.get())->left,
                  !TypeOperations::isAssignmentOp(static_cast<BinaryExpr*>(slot.get())->op));
            visit(static_cast<BinaryExpr*>(slot.get())->right, true);
            break;
        case ExprKind::Unary: visit(static_cast<UnaryExpr*>(slot.get())->operand, true); break;
        case ExprKind::Call:
        {
            auto* call = static_cast<CallExpr*>(slot.get());
            const auto* callee = call->resolvedFunction && call->resolvedFunction->kind == DeclKind::Function
                ? static_cast<const FunctionDecl*>(call->resolvedFunction) : nullptr;
            for (size_t i = 0; i < call->arguments.size(); ++i)
            {
                const ParamDecl* param = callee && i < callee->parameters.size() ? callee->parameters[i].get() : nullptr;
                // A vertex program passes an element without arrays by itself.
                const bool direct = builder_.module_->shaderStage == ShaderStage::Vertex && param &&
                    (builder_.hasPlainLeaves(param->type.get()) || builder_.containsMatrixField(param->type.get()));
                visit(call->arguments[i], param && !direct && param->storage != StorageQualifier::Out &&
                                          param->storage != StorageQualifier::InOut);
            }
            break;
        }
        case ExprKind::MemberAccess: visit(static_cast<MemberAccessExpr*>(slot.get())->object, false); break;
        case ExprKind::Index:
            visit(static_cast<IndexExpr*>(slot.get())->array, false);
            visit(static_cast<IndexExpr*>(slot.get())->index, true);
            break;
        case ExprKind::Ternary:
            visit(static_cast<TernaryExpr*>(slot.get())->condition, true);
            visit(static_cast<TernaryExpr*>(slot.get())->thenExpr, true);
            visit(static_cast<TernaryExpr*>(slot.get())->elseExpr, true);
            break;
        case ExprKind::Cast: visit(static_cast<CastExpr*>(slot.get())->operand, true); break;
        case ExprKind::Constructor:
            for (auto& argument : static_cast<ConstructorExpr*>(slot.get())->arguments) visit(argument, true);
            break;
        default: break;
        }
    }

    IRBuilder& builder_;
    const ExprNode* whole_;
    bool returned_;
    std::vector<std::string> snapshots_;
    std::vector<std::pair<std::unique_ptr<ExprNode>*, std::unique_ptr<ExprNode>>> replaced_;
};

// The struct type of an array of structs, or null.
TypeNode* IRBuilder::structArrayElement(TypeNode* type)
{
    TypeNode* element = type && type->isArray() ? type->elementType.get() : nullptr;
    return element && !element->isArray() && getStructFields(element) ? element : nullptr;
}

void IRBuilder::makeStructElements(const DeclNode* declaration, TypeNode* type)
{
    auto& elements = structArrays_[declaration];
    if (!elements.empty()) return;
    for (int i = 0; i < type->arraySize; ++i)
        elements.push_back(std::make_unique<VarDecl>(declaration->loc, declaration->name + "#" + std::to_string(i),
                                                     type->elementType));
}

// A file-scope static array of structs: each element is a static struct with a
// start value of its own.  '$' cannot occur in a source name.
void IRBuilder::declareStaticStructArray(VarDecl& decl)
{
    makeStructElements(&decl, decl.type.get());
    auto* from = decl.initializer ? structElementsOf(decl.initializer.get()) : nullptr;
    auto* list = decl.initializer && decl.initializer->kind == ExprKind::Constructor
        ? &static_cast<ConstructorExpr*>(decl.initializer.get())->arguments : nullptr;
    auto& elements = structArrays_.at(&decl);
    // A uniform array has no elements of its own; g[0], g[1], .. are read.
    const auto* named = decl.initializer && !from && decl.initializer->kind == ExprKind::Identifier
        ? static_cast<const IdentifierExpr*>(decl.initializer.get()) : nullptr;
    TypeNode* whole = named ? named->resolvedType.get() : nullptr;
    if (whole && !structArrayElement(whole)) whole = nullptr;
    const size_t given = from ? from->size() : list ? list->size() : whole ? static_cast<size_t>(whole->arraySize) : 0;
    if (decl.initializer && given != elements.size())
    {
        error(decl.loc, "a static array of structs can only be initialized by another one or by a list of its "
                        "elements (local-struct-initializer)");
        return;
    }
    for (size_t i = 0; i < elements.size(); ++i)
    {
        VarDecl& element = *elements[i];
        element.name = "$" + element.name;
        element.storage = StorageQualifier::Static;
        element.isStatic = true;
        if (from) element.initializer = structElementName((*from)[i].get(), decl.loc);
        if (list) startValueSlots_[&element] = &(*list)[i];
        if (whole)
        {
            auto array = std::make_unique<IdentifierExpr>(decl.loc, named->name);
            array->resolvedDecl = named->resolvedDecl;
            array->resolvedType = named->resolvedType;
            auto index = std::make_unique<LiteralExpr>(decl.loc, static_cast<int64_t>(i));
            index->resolvedType = std::make_shared<TypeNode>();
            index->resolvedType->baseType = BaseType::Int;
            element.initializer = std::make_unique<IndexExpr>(decl.loc, std::move(array), std::move(index));
            element.initializer->resolvedType = element.type;
        }
        globalDeclarations_.insert(&element);
        staticStructs_[element.name] = element.type.get();
        IRGlobal global;
        global.name = element.name;
        global.type = getIRType(element.type.get());
        global.valueId = module_->allocateGlobalId();
        global.storage = StorageQualifier::Static;
        global.declaredStatic = true;
        module_->addGlobal(global);
        nameToValue_[element.name] = global.valueId;
        if (decl.initializer) runtimeStaticInits_.push_back(&element);
    }
}

// The start value of an element belongs to the list in the source, from which
// the program can be built again: the element has it only while it is built.
IRBuilder::BorrowedStartValue::BorrowedStartValue(IRBuilder& builder, VarDecl& element) : element_(element)
{
    const auto found = builder.startValueSlots_.find(&element);
    if (found == builder.startValueSlots_.end()) return;
    slot_ = found->second;
    element_.initializer = std::move(*slot_);
}

IRBuilder::BorrowedStartValue::~BorrowedStartValue()
{
    if (slot_) *slot_ = std::move(element_.initializer);
}

// The start value of a file-scope static, or none for a struct, whose members
// get theirs.
IRValueID IRBuilder::buildStartValue(VarDecl& decl)
{
    const StructElements elements(*this, decl.initializer);
    if (!getStructFields(decl.type.get()))
    {
        const auto target = structElementName(&decl, decl.loc);   // its name and type
        return coerceAssignmentValue(target.get(), buildExpr(decl.initializer.get()), decl.initializer.get());
    }
    buildStaticStruct(decl);
    return InvalidIRValue;
}

// The value for each member of a uniform struct in `value`, null for none.
std::vector<const ExprNode*> IRBuilder::memberDefaults(const ExprNode* value, const std::vector<StructField>& members,
                                                       const std::string& name)
{
    if (!value || scalarOfStructCast(value)) return std::vector<const ExprNode*>(members.size(), value);
    std::vector<const ExprNode*> defaults;
    if (value->kind == ExprKind::Constructor)
        for (const auto& argument : static_cast<const ConstructorExpr*>(value)->arguments)
            defaults.push_back(argument.get());
    if (defaults.size() != members.size())
        error(value->loc, "the default of uniform '" + name + "' is not a list of its members");
    defaults.resize(members.size());
    return defaults;
}

void IRBuilder::setUniformDefault(IRGlobal& global, TypeNode* type, const ExprNode* value)
{
    if (const ExprNode* all = scalarOfStructCast(value)) value = all;   // `S g = (S)0;`
    if (value && !evaluateConstInitializerTyped(value, type, global.initialValue, global.initialIntValues,
                                                module_.get(), true))
        error(value->loc, "the default of uniform '" + global.name + "' cannot be evaluated; "
                          "refusing rather than compiling it as zero");
}

void IRBuilder::declareStructElements(const DeclNode* declaration, TypeNode* type, ExprNode* initializer)
{
    makeStructElements(declaration, type);
    auto* from = initializer ? structElementsOf(initializer) : nullptr;
    auto* list = initializer && initializer->kind == ExprKind::Constructor
        ? &static_cast<ConstructorExpr*>(initializer)->arguments : nullptr;
    auto& elements = structArrays_.at(declaration);
    if (initializer && (from ? from->size() : list ? list->size() : 0) != elements.size())
    {
        error(declaration->loc, "a local array of structs can only be initialized by another one or by a list of its "
                                "elements (local-struct-array)");
        return;
    }
    for (size_t i = 0; i < elements.size(); ++i)
    {
        DeclStmt statement(declaration->loc, std::move(elements[i]));
        auto* element = static_cast<VarDecl*>(statement.declarations[0].get());
        if (from) element->initializer = structElementName((*from)[i].get(), declaration->loc);
        if (list) element->initializer = std::move((*list)[i]);
        buildDeclStmt(&statement);
        if (list) (*list)[i] = std::move(element->initializer);
        if (from) spentElements_.push_back(std::move(element->initializer));
        elements[i].reset(static_cast<VarDecl*>(statement.declarations[0].release()));
    }
}

// "z#" for the elements z#0, z#1, ... and "$g#" for those of a static g.
std::string IRBuilder::structElementPrefix(const std::vector<std::unique_ptr<VarDecl>>& elements)
{
    const std::string& first = elements.front()->name;
    return first.substr(0, first.rfind('#') + 1);
}

std::vector<std::unique_ptr<VarDecl>>* IRBuilder::structElementsOf(const ExprNode* expr)
{
    if (!expr || expr->kind != ExprKind::Identifier) return nullptr;
    const auto found = structArrays_.find(static_cast<const IdentifierExpr*>(expr)->resolvedDecl);
    return found == structArrays_.end() ? nullptr : &found->second;
}

std::unique_ptr<ExprNode> IRBuilder::structElementName(VarDecl* element, const SourceLocation& loc)
{
    auto name = std::make_unique<IdentifierExpr>(loc, element->name);
    name->resolvedDecl = element;
    name->resolvedType = element->type;
    return name;
}

// Whether a statement changes one of the variables, itself or in a function that
// it calls.  An omitted argument is the default of the declaration that the call
// resolved to, and is evaluated at every call.
bool IRBuilder::statementWrites(const ExprNode* whole, const std::set<const DeclNode*>& variables) const
{
    const auto writesAny = [&](const auto* node) {
        return std::any_of(variables.begin(), variables.end(),
                           [&](const DeclNode* one) { return one && writesTo(node, one); });
    };
    bool changes = writesAny(whole);
    std::set<const FunctionDecl*> seen;
    std::set<const ExprNode*> defaults;
    const std::function<void(const ExprNode&)> calls = [&](const ExprNode& part) {
        if (part.kind != ExprKind::Call) return;
        const auto& call = static_cast<const CallExpr&>(part);
        if (!call.resolvedFunction || call.resolvedFunction->kind != DeclKind::Function) return;
        const auto* callee = static_cast<const FunctionDecl*>(call.resolvedFunction);
        for (size_t i = call.arguments.size(); i < callee->parameters.size(); ++i)
        {
            const ExprNode* value = callee->parameters[i]->defaultValue.get();
            if (!value || !defaults.insert(value).second) continue;
            changes |= writesAny(value);
            walkExpressions(value, calls);
        }
        if (!callee->body)
            if (const FunctionDecl* definition = semantic_->definitionOf(callee)) callee = definition;
        if (!callee->body || !seen.insert(callee).second) return;
        changes |= writesAny(callee->body.get());
        walkExpressions(callee->body.get(), calls);
    };
    walkExpressions(whole, calls);
    return changes;
}

// An element of its own that stands for `z[i]` with an i that is not known.
VarDecl* IRBuilder::declareUnknownElement(const VarDecl* like, const SourceLocation& loc)
{
    DeclStmt statement(loc, std::make_unique<VarDecl>(
        loc, like->name + "?" + std::to_string(unknownElements_.size()) + "?", like->type));
    buildDeclStmt(&statement);
    unknownElements_.emplace_back(static_cast<VarDecl*>(statement.declarations[0].release()));
    forgetStructValues(unknownElements_.back()->name, like->type.get());
    return unknownElements_.back().get();
}

// Every member of the struct has a value that nothing is known about.  It counts
// as written: only the build at the call can say whether it was.
void IRBuilder::forgetStructValues(const std::string& name, TypeNode* type)
{
    for (const auto& field : *getStructFields(type))
    {
        const std::string member = name + "." + field.name;
        TypeNode* of = field.type.get();
        if (of->isSampler()) continue;
        if (getStructFields(of) && !of->isArray())
            forgetStructValues(member, of);
        else if (!of->isArray())
            nameToValue_[member] = emitInstruction(IROp::Undef, getIRType(of), {}, {});
        else if (const auto array = localArrayValues_.find(member); array != localArrayValues_.end())
            for (IRValueID& value : array->second)
            {
                TypeNode* element = of;
                while (element->isArray()) element = element->elementType.get();
                value = emitInstruction(IROp::Undef, getIRType(element), {}, {});
            }
    }
}

// Which element `z[i]` is.  It has to be known before the statement is built,
// so nothing in the statement may change it.
bool IRBuilder::structElementIndex(IndexExpr* expr, const ExprNode* whole, size_t count, size_t& index)
{
    std::set<const DeclNode*> used;
    walkExpressions(expr->index.get(), [&](const ExprNode& part) {
        if (part.kind == ExprKind::Identifier) used.insert(static_cast<const IdentifierExpr&>(part).resolvedDecl);
    });
    if (exprHasSideEffects(expr->index.get()) || statementWrites(whole, used))
    {
        error(expr->loc, "an index into a local array of structs that the same statement changes is not supported "
                         "(local-struct-array)");
        return false;
    }
    const IRValueID value = buildExpr(expr->index.get());
    if (hasErrors()) return false;
    int32_t known = -1;
    std::vector<float> number;
    bool constant = extractIntScalar(*currentFunction_, value, known);
    if (!constant && extractFloatComponents(*currentFunction_, value, number) && number.size() == 1 &&
        number[0] > -1.0f && number[0] < static_cast<float>(count))
    {
        constant = true;
        known = static_cast<int32_t>(number[0]);
    }
    if (constant && known >= 0 && static_cast<size_t>(known) < count)
    {
        index = static_cast<size_t>(known);
        return true;
    }
    // In the build of a helper alone an index can be a parameter; the build at
    // a call knows it.
    if (buildsHelperAlone())
    {
        index = kUnknownStructElement;
        return true;
    }
    error(expr->loc, constant ? "the index is outside the local array of structs (local-struct-array)"
                              : "a run-time index into a local array of structs is not supported (local-struct-array)");
    return false;
}

std::unique_ptr<ExprNode> IRBuilder::uniformStructSnapshot(ExprNode* source, const ExprNode* whole)
{
    TypeNode* type = source->resolvedType.get();
    TypeNode* element = structArrayElement(type);
    if (!element && (!type || type->isArray() || !getStructFields(type))) return nullptr;
    bool indexed = element != nullptr;
    const ExprNode* root = source;
    while (root && (root->kind == ExprKind::MemberAccess || root->kind == ExprKind::Index))
    {
        indexed |= root->kind == ExprKind::Index;
        root = root->kind == ExprKind::Index ? static_cast<const IndexExpr*>(root)->array.get()
                                             : static_cast<const MemberAccessExpr*>(root)->object.get();
    }
    // Structs with only plain members have names of their own to copy.
    if (!root || root->kind != ExprKind::Identifier || (!indexed && hasPlainLeaves(type))) return nullptr;
    const auto* identifier = static_cast<const IdentifierExpr*>(root);
    const DeclNode* declaration = identifier->resolvedDecl;
    const IRGlobal* global = module_->findGlobal(identifier->name);
    const bool fileScope = declaration && globalDeclarations_.count(declaration) && global &&
                           global->storage == StorageQualifier::Uniform;
    const bool ofEntry = declaration && declaration->kind == DeclKind::Parameter && currentFunction_->isEntryPoint &&
        currentFunctionDecl_ && static_cast<const ParamDecl*>(declaration)->storage == StorageQualifier::Uniform &&
        std::any_of(currentFunctionDecl_->parameters.begin(), currentFunctionDecl_->parameters.end(),
                    [&](const auto& own) { return own.get() == declaration; });
    if (!fileScope && !ofEntry) return nullptr;

    // Members that can be read one by one.
    const std::function<bool(TypeNode*)> readable = [&](TypeNode* t) {
        if (const auto* fields = t->isArray() ? nullptr : getStructFields(t))
            return std::all_of(fields->begin(), fields->end(), [&](const auto& field) { return readable(field.type.get()); });
        if (t->isSampler()) return false;
        return !t->isArray() || (t->elementType && !t->elementType->isArray() && !t->elementType->isSampler() &&
                                 !getStructFields(t->elementType.get()) && !getIRType(t->elementType.get()).isMatrix());
    };
    if (!readable(element ? element : type)) return nullptr;

    // It is read before the statement, which must change neither the uniform
    // nor a variable of an index.
    std::set<const DeclNode*> used{declaration};
    walkExpressions(source, [&](const ExprNode& part) {
        if (part.kind == ExprKind::Identifier) used.insert(static_cast<const IdentifierExpr&>(part).resolvedDecl);
    });
    if (statementWrites(whole, used)) return nullptr;

    const auto literal = [&](int64_t value) {
        auto number = std::make_unique<LiteralExpr>(source->loc, value);
        number->resolvedType = std::make_shared<TypeNode>();
        number->resolvedType->baseType = BaseType::Int;
        return number;
    };
    using Path = std::function<std::unique_ptr<ExprNode>()>;
    const auto indexedBy = [&](const Path& array, int64_t i, const std::shared_ptr<TypeNode>& of) {
        auto access = std::make_unique<IndexExpr>(source->loc, array(), literal(i));
        access->resolvedType = of;
        return access;
    };
    const std::function<std::unique_ptr<ExprNode>(const ExprNode*)> clone =
        [&](const ExprNode* expr) -> std::unique_ptr<ExprNode> {
        std::unique_ptr<ExprNode> copy;
        if (expr->kind == ExprKind::Identifier)
        {
            const auto* id = static_cast<const IdentifierExpr*>(expr);
            auto name = std::make_unique<IdentifierExpr>(id->loc, id->name);
            name->resolvedDecl = id->resolvedDecl;
            copy = std::move(name);
        }
        else if (expr->kind == ExprKind::MemberAccess)
        {
            const auto* member = static_cast<const MemberAccessExpr*>(expr);
            auto object = clone(member->object.get());
            if (!object || member->isSwizzle) return nullptr;
            copy = std::make_unique<MemberAccessExpr>(member->loc, std::move(object), member->member);
        }
        else if (expr->kind == ExprKind::Index)
        {
            const auto* index = static_cast<const IndexExpr*>(expr);
            auto array = clone(index->array.get());
            if (!array || exprHasSideEffects(index->index.get())) return nullptr;
            int32_t known = 0;
            std::unique_ptr<ExprNode> subscript;
            if (extractIntScalar(*currentFunction_, buildExpr(index->index.get()), known))
                subscript = literal(known);
            else if (index->index->kind == ExprKind::Identifier)
                subscript = clone(index->index.get());
            else
                return nullptr;
            copy = std::make_unique<IndexExpr>(index->loc, std::move(array), std::move(subscript));
        }
        if (copy) copy->resolvedType = expr->resolvedType;
        return copy;
    };
    std::shared_ptr<ExprNode> path = clone(source);
    if (!path || hasErrors()) return nullptr;

    const std::string name = "$uniform" + std::to_string(uniformSnapshots_.size()) + ":";
    uniformSnapshots_.push_back(std::make_unique<VarDecl>(source->loc, name, source->resolvedType));
    VarDecl* variable = uniformSnapshots_.back().get();
    const std::function<void(TypeNode*, const std::string&, const Path&)> read =
        [&](TypeNode* t, const std::string& key, const Path& access) {
            nameToValue_[key] = currentFunction_->allocateValueId();
            if (const auto* fields = t->isArray() ? nullptr : getStructFields(t))
                for (const auto& field : *fields)
                    read(field.type.get(), key + "." + field.name, [&]() -> std::unique_ptr<ExprNode> {
                        auto member = std::make_unique<MemberAccessExpr>(source->loc, access(), field.name);
                        member->resolvedType = field.type;
                        return member;
                    });
            else if (t->isArray())
            {
                std::vector<IRValueID> values;
                for (int i = 0; i < t->arraySize; ++i) values.push_back(buildExpr(indexedBy(access, i, t->elementType).get()));
                localArrayValues_[key] = std::move(values);
            }
            else
                nameToValue_[key] = buildExpr(access().get());
        };
    const Path whole_path = [&] { return clone(path.get()); };
    if (element)
    {
        makeStructElements(variable, type);
        nameToValue_[name] = currentFunction_->allocateValueId();
        for (int i = 0; i < type->arraySize; ++i)
            read(element, name + "#" + std::to_string(i), [&] { return indexedBy(whole_path, i, type->elementType); });
    }
    else
        read(type, name, whole_path);
    return structElementName(variable, source->loc);
}

// `y = z;` on whole arrays of structs.
bool IRBuilder::assignStructArray(ExprNode* expr)
{
    if (!expr || expr->kind != ExprKind::Binary || static_cast<BinaryExpr*>(expr)->op != BinaryOp::Assign) return false;
    auto* assignment = static_cast<BinaryExpr*>(expr);
    auto* to = structElementsOf(assignment->left.get());
    if (!to) return false;
    auto* from = structElementsOf(assignment->right.get());
    if (!from || from->size() != to->size())
    {
        error(expr->loc, "a local array of structs can only be assigned from another one (local-struct-array)");
        return true;
    }
    for (size_t i = 0; i < to->size() && !hasErrors(); ++i)
    {
        auto copy = std::make_unique<BinaryExpr>(expr->loc, BinaryOp::Assign,
                                                 structElementName((*to)[i].get(), expr->loc),
                                                 structElementName((*from)[i].get(), expr->loc));
        copy->resolvedType = (*to)[i]->type;
        ExprStmt statement(expr->loc, std::move(copy));
        buildExprStmt(&statement);
        spentElements_.push_back(std::move(statement.expr));
    }
    return true;
}

void IRBuilder::buildStmt(StmtNode* stmt)
{
    if (!stmt) return;
    std::unique_ptr<ExprNode> none;
    const StructElements elements(*this,
        stmt->kind == StmtKind::Expr ? static_cast<ExprStmt*>(stmt)->expr
        : stmt->kind == StmtKind::Return ? static_cast<ReturnStmt*>(stmt)->value
        : stmt->kind == StmtKind::If ? static_cast<IfStmt*>(stmt)->condition : none);
    if (stmt->kind == StmtKind::Expr && !structArrays_.empty() &&
        assignStructArray(static_cast<ExprStmt*>(stmt)->expr.get()))
        return;

    switch (stmt->kind)
    {
    case StmtKind::Empty:
        // The enclosing statement still builds its condition, side effects
        // and control-flow edges. Only the empty body has no instructions.
        break;
    case StmtKind::Block:
        buildBlockStmt(static_cast<BlockStmt*>(stmt));
        break;
    case StmtKind::If:
        buildIfStmt(static_cast<IfStmt*>(stmt));
        break;
    case StmtKind::For:
        buildForStmt(static_cast<ForStmt*>(stmt));
        break;
    case StmtKind::While:
        buildWhileStmt(static_cast<WhileStmt*>(stmt));
        break;
    case StmtKind::DoWhile:
        buildDoWhileStmt(static_cast<DoWhileStmt*>(stmt));
        break;
    case StmtKind::Switch:
        buildSwitchStmt(static_cast<SwitchStmt*>(stmt));
        break;
    case StmtKind::Return:
        buildReturnStmt(static_cast<ReturnStmt*>(stmt));
        break;
    case StmtKind::Break:
        buildBreakStmt(static_cast<BreakStmt*>(stmt));
        break;
    case StmtKind::Continue:
        buildContinueStmt(static_cast<ContinueStmt*>(stmt));
        break;
    case StmtKind::Discard:
        buildDiscardStmt(static_cast<DiscardStmt*>(stmt));
        break;
    case StmtKind::Expr:
        buildExprStmt(static_cast<ExprStmt*>(stmt));
        break;
    case StmtKind::Decl:
        buildDeclStmt(static_cast<DeclStmt*>(stmt));
        break;
    default:
        error("Unknown statement kind");
        break;
    }
}

namespace { bool stmtContainsBreakOrContinue(StmtNode* stmt); }

// Build `slot` as the exit flags of the innermost statically expanded loop
// allow (static-loop-early-exit): not at all when a flag is known set,
// directly when every flag is known clear, otherwise inside `if (!flag)`.
// The break flag guards a whole iteration; the rest of a block after a
// statement that may exit is guarded by the continue flag as well.  The
// statement is lent to the guard for the build and handed back, so the tree
// is unchanged for the next expansion of the same loop.
void IRBuilder::buildUnderExitFlags(std::unique_ptr<StmtNode>& slot, bool continueToo)
{
    const LoopContext ctx = loopStack_.top();
    std::vector<std::string> guards;
    for (const std::string* flag : {&ctx.breakFlag, continueToo ? &ctx.continueFlag : nullptr})
    {
        if (!flag || flag->empty()) continue;
        const auto bound = nameToValue_.find(*flag);
        if (bound == nameToValue_.end()) continue;
        const auto* constant = dynamic_cast<IRConstant*>(currentFunction_->getValue(bound->second));
        if (constant && std::holds_alternative<bool>(constant->value))
        {
            if (std::get<bool>(constant->value)) return;
            continue;
        }
        guards.push_back(*flag);
    }
    if (guards.empty())
    {
        buildStmt(slot.get());
        return;
    }
    const SourceLocation loc = slot->loc;
    auto boolType = std::make_shared<TypeNode>();
    boolType->baseType = BaseType::Bool;
    std::unique_ptr<StmtNode> wrapped = std::move(slot);
    for (auto guard = guards.rbegin(); guard != guards.rend(); ++guard)
    {
        auto flag = std::make_unique<IdentifierExpr>(loc, *guard);
        flag->resolvedType = boolType;
        auto clear = std::make_unique<UnaryExpr>(loc, UnaryOp::LogicalNot, std::move(flag));
        clear->resolvedType = boolType;
        wrapped = std::make_unique<IfStmt>(loc, std::move(clear), std::move(wrapped));
    }
    buildStmt(wrapped.get());
    for (size_t k = 0; k < guards.size(); ++k)
    {
        std::unique_ptr<StmtNode> inner = std::move(static_cast<IfStmt*>(wrapped.get())->thenBranch);
        wrapped = std::move(inner);
    }
    slot = std::move(wrapped);
}

void IRBuilder::buildBlockStmt(BlockStmt* stmt)
{
    // The fourth row of ScopeState's boundary table: a block's own
    // declarations end with it.  Snapshot first; the declared set fills as
    // the declarators are built (no pre-scan - see blockDeclared_).
    const ScopeState pre = scope_;
    blockDeclared_.emplace_back();
    for (size_t k = 0; k < stmt->statements.size(); ++k)
    {
        // A selected literal arm can return directly in the entry block.
        // Its suffix is unreachable, but block bindings still unwind below.
        // Built all the same, its output stores would replace the returned
        // ones.
        if (currentFunction_->isEntryPoint && currentBlock_->hasTerminator() &&
            currentBlock_->instructions.back()->op == IROp::Return)
            break;
        StmtNode* s = stmt->statements[k].get();
        buildStmt(s);
        // In a statically expanded loop a statement that may break or
        // continue leaves the rest of its block conditional on the exit
        // flags (static-loop-early-exit).  The rest is lent to a block of
        // its own for the build and handed back.
        if (!loopStack_.empty() && loopStack_.top().flagged &&
            k + 1 < stmt->statements.size() && stmtContainsBreakOrContinue(s))
        {
            auto rest = std::make_unique<BlockStmt>(stmt->statements[k + 1]->loc);
            for (size_t j = k + 1; j < stmt->statements.size(); ++j)
                rest->statements.push_back(std::move(stmt->statements[j]));
            std::unique_ptr<StmtNode> slot = std::move(rest);
            buildUnderExitFlags(slot, true);
            auto* lent = static_cast<BlockStmt*>(slot.get());
            for (size_t j = 0; j < lent->statements.size(); ++j)
                stmt->statements[k + 1 + j] = std::move(lent->statements[j]);
            break;
        }
    }
    const std::unordered_set<std::string> declared = std::move(blockDeclared_.back());
    blockDeclared_.pop_back();
    for (const auto& name : declared)
        exitBlockBinding(name, pre);
}

// Undo ONE name the block declared.  The pre-block binding of the name comes
// back (or the name is unbound); if the block's declaration is what moved a
// file-scope variable's binding into the stash, the global comes back OUT of
// the stash - its value as the block (or a helper the block called) left it -
// and the stash entry goes.  A stash entry that existed before the block
// belongs to an outer local or parameter and is left alone: restoring the
// outer binding is all the inner shadow's end means.
void IRBuilder::exitBlockBinding(const std::string& name, const ScopeState& pre)
{
    // A declared STRUCT owns qualified keys too ("s.f", "s.f.xyz", nested
    // "s.a.b"): buildDeclStmt seeds them and field assignment rebinds them,
    // so they end with the declaration exactly as the bare name does
    // (review - an inner `S s` left its s.f visible after the block,
    // and the return read 3p where the established compiler reads the outer p).
    const std::string prefix = name + ".", rows = name + "[";
    auto owned = [&](const std::string& key) {
        return key == name || key.compare(0, prefix.size(), prefix) == 0 ||
               key.compare(0, rows.size(), rows) == 0;
    };
    std::vector<std::string> keys;
    for (const auto& kv : nameToValue_) if (owned(kv.first)) keys.push_back(kv.first);
    for (const auto& kv : pre.names)   if (owned(kv.first)) keys.push_back(kv.first);
    for (const auto& key : keys)
    {
        auto it = pre.names.find(key);
        if (it != pre.names.end()) nameToValue_[key] = it->second;
        else nameToValue_.erase(key);
    }
    keys.clear();
    for (const auto& kv : localArrayValues_) if (owned(kv.first)) keys.push_back(kv.first);
    for (const auto& kv : pre.arrays)       if (owned(kv.first)) keys.push_back(kv.first);
    for (const auto& key : keys)
    {
        auto ait = pre.arrays.find(key);
        if (ait != pre.arrays.end()) localArrayValues_[key] = ait->second;
        else localArrayValues_.erase(key);
    }

    // UNSTASH every global key the declared name owns whose stash entry
    // this block created (a pre-existing entry belongs to an outer shadow
    // and keeps the value a helper gave it).
    keys.clear();
    for (const auto& kv : shadowedGlobals_)
        if (owned(kv.first) && !pre.shadowedGlobals.count(kv.first)) keys.push_back(kv.first);
    for (const auto& key : keys)
    {
        auto st = shadowedGlobals_.find(key);
        if (st->second != InvalidIRValue) nameToValue_[key] = st->second;
        else nameToValue_.erase(key);
        shadowedGlobals_.erase(st);
        auto sa = shadowedGlobalArrays_.find(key);
        if (sa != shadowedGlobalArrays_.end())
        {
            if (!sa->second.empty()) localArrayValues_[key] = sa->second;
            else localArrayValues_.erase(key);
            shadowedGlobalArrays_.erase(sa);
        }
    }
}

std::unordered_map<std::string, IRValueID> IRBuilder::ScopeState::fold() const
{
    std::unordered_map<std::string, IRValueID> keys = names;
    for (const auto& kv : arrays)
        for (size_t i = 0; i < kv.second.size(); ++i)
            if (kv.second[i] != InvalidIRValue)
                keys[kv.first + "[" + std::to_string(i) + "]"] = kv.second[i];
    for (const auto& kv : shadowedGlobals)
        if (kv.second != InvalidIRValue) keys[kv.first + "@"] = kv.second;
    for (const auto& kv : shadowedGlobalArrays)
        for (size_t i = 0; i < kv.second.size(); ++i)
            if (kv.second[i] != InvalidIRValue)
                keys[kv.first + "@[" + std::to_string(i) + "]"] = kv.second[i];
    return keys;
}

void IRBuilder::ScopeState::unfold(std::unordered_map<std::string, IRValueID>& joined)
{
    for (auto it = joined.begin(); it != joined.end(); )
    {
        const std::string& key = it->first;
        const size_t at = key.find('@');
        // The LAST bracket: a two-dimensional array's row is itself named
        // with one ("crd[1]", arrayStorageKey), so "crd[1][2]" is element 2.
        // A member of an element, "h[1].p", is a name of its own.
        const size_t br = key.empty() || key.back() != ']' ? std::string::npos : key.rfind('[');
        if (at != std::string::npos)
        {
            const std::string name = key.substr(0, at);
            if (key.size() == at + 1)
                shadowedGlobals[name] = it->second;
            else
            {
                const size_t idx = static_cast<size_t>(std::stoul(key.substr(at + 2)));
                auto& vec = shadowedGlobalArrays[name];
                if (vec.size() <= idx) vec.resize(idx + 1, InvalidIRValue);
                vec[idx] = it->second;
            }
            it = joined.erase(it);
            continue;
        }
        if (br != std::string::npos)
        {
            const std::string name = key.substr(0, br);
            const size_t idx = static_cast<size_t>(std::stoul(key.substr(br + 1)));
            auto& vec = arrays[name];
            if (vec.size() <= idx) vec.resize(idx + 1, InvalidIRValue);
            vec[idx] = it->second;
            it = joined.erase(it);
            continue;
        }
        names[key] = it->second;
        ++it;
    }
}

namespace {
bool extractFloatComponents(IRFunction& fn, IRValueID id, std::vector<float>& out);
bool extractIntegerScalar(IRFunction& fn, IRValueID id, uint32_t& rawBits, bool& isUnsigned);
}

void IRBuilder::buildIfStmt(IfStmt* stmt)
{
    // Macro debug switches commonly arrive as literal 0/1. Semantic analysis
    // has already checked both arms; building a dead return would leave a
    // spurious multi-exit CFG. Keep this slice to FP entry literals: no local,
    // uniform, side-effecting expression or reduced-precision guess is folded.
    if (module_->shaderStage == ShaderStage::Fragment &&
        currentFunction_->isEntryPoint && stmt->condition &&
        stmt->condition->kind == ExprKind::Literal)
    {
        if (const std::optional<bool> taken = constCondition(stmt->condition.get()))
        {
            buildStmt(*taken ? stmt->thenBranch.get() : stmt->elseBranch.get());
            return;
        }
    }
    const std::function<void()> thenArm = [&] { buildStmt(stmt->thenBranch.get()); };
    const std::function<void()> elseArm = [&] { buildStmt(stmt->elseBranch.get()); };
    buildConditional(stmt->condition.get(), stmt->loc, thenArm, stmt->elseBranch ? &elseArm : nullptr);
}

// The if/else join, with its arms supplied by the caller: buildIfStmt passes
// the two branch statements; an inlined helper whose return sits under a
// run-time condition passes "this arm, then the rest of the body"
// (runInlineStatements), so the same Select join merges its result.
void IRBuilder::buildConditional(ExprNode* condition, SourceLocation loc,
                                 const std::function<void()>& thenArm,
                                 const std::function<void()>* elseArm)
{
    // Evaluate condition
    IRValueID condValue = buildExpr(condition);
    condValue = normalizeCondition(condition, condValue);

    // A condition the builder has reduced to a constant takes one arm at
    // compile time, as the established compiler does: `static const float mode = 1;
    // if (mode > 0.5) ...` and `if (i == 1)` in an unrolled loop leave no
    // comparison and no predicated other arm there (measured), where ours
    // compared literals at run time and selected.  Folded here: a constant
    // bool, or one comparison of two scalar constants of the same kind
    // (float32 with float32, integer with integer), the cases constCondition
    // already treats as exact; a half operand or an int/float mix is left to
    // run time.  The condition's own instructions are then dead.
    const auto foldedCondition = [&](ExprNode* expr, IRValueID id) -> std::optional<bool> {
        IRValue* v = currentFunction_->getValue(id);
        if (auto* c = dynamic_cast<IRConstant*>(v))
        {
            if (c->type.isVector() || c->type.isMatrix()) return std::nullopt;
            if (std::holds_alternative<bool>(c->value)) return std::get<bool>(c->value);
            return std::nullopt;
        }
        // The comparison that produced the value, emitted into this block.
        const IRInstruction* cmp = nullptr;
        for (const auto& inst : currentBlock_->instructions)
            if (inst->result == id) cmp = inst.get();
        if (!cmp || cmp->operands.size() != 2 || cmp->resultType.isVector()) return std::nullopt;
        if (cmp->op != IROp::CmpEq && cmp->op != IROp::CmpNe && cmp->op != IROp::CmpLt &&
            cmp->op != IROp::CmpLe && cmp->op != IROp::CmpGt && cmp->op != IROp::CmpGe)
            return std::nullopt;
        // The source comparison's operand types: same category, not half or
        // fixed (constCondition's exactness rules).
        auto* bin = expr && expr->kind == ExprKind::Binary ? static_cast<BinaryExpr*>(expr) : nullptr;
        if (!bin || !bin->left || !bin->right || !bin->left->resolvedType || !bin->right->resolvedType)
            return std::nullopt;
        const auto category = [](BaseType t) {
            switch (t) {
            case BaseType::Float: return 2;
            case BaseType::Half: case BaseType::Fixed: return 3;
            case BaseType::Bool: return 0;
            default: return 1;
            }
        };
        const int lc = category(bin->left->resolvedType->baseType);
        const int rc = category(bin->right->resolvedType->baseType);
        if (lc != rc || lc == 3 || lc == 0) return std::nullopt;
        double a = 0.0, b = 0.0;
        if (lc == 2)
        {
            std::vector<float> x, y;
            if (!extractFloatComponents(*currentFunction_, cmp->operands[0], x) || x.size() != 1 ||
                !extractFloatComponents(*currentFunction_, cmp->operands[1], y) || y.size() != 1)
                return std::nullopt;
            a = x[0]; b = y[0];
        }
        else
        {
            uint32_t x = 0, y = 0;
            bool ux = false, uy = false;
            if (!extractIntegerScalar(*currentFunction_, cmp->operands[0], x, ux) ||
                !extractIntegerScalar(*currentFunction_, cmp->operands[1], y, uy) || ux != uy)
                return std::nullopt;
            a = ux ? static_cast<double>(x) : static_cast<double>(static_cast<int32_t>(x));
            b = uy ? static_cast<double>(y) : static_cast<double>(static_cast<int32_t>(y));
        }
        if (a != a || b != b) return std::nullopt;
        switch (cmp->op)
        {
        case IROp::CmpEq: return a == b;
        case IROp::CmpNe: return a != b;
        case IROp::CmpLt: return a < b;
        case IROp::CmpLe: return a <= b;
        case IROp::CmpGt: return a > b;
        default:          return a >= b;
        }
    };
    if (const std::optional<bool> taken = foldedCondition(condition, condValue))
    {
        if (*taken) thenArm();
        else if (elseArm) (*elseArm)();
        return;
    }

    // Inside a hardware loop region (FP-LOOP) the arms are built FLAT, one
    // after the other in the region's own block, and joined by the same
    // Selects as below: a region is straight-line, and the region's own
    // checks refuse an arm with an effect (a store, a discard, a return).
    const bool flat = hardwareLoopDepth_ > 0;

    // Create blocks
    IRBasicBlock* thenBlock = flat ? currentBlock_ : currentFunction_->createBlock(makeLabel("if.then"));
    IRBasicBlock* elseBlock = !elseArm ? nullptr : flat ? currentBlock_
        : currentFunction_->createBlock(makeLabel("if.else"));
    IRBasicBlock* mergeBlock = flat ? currentBlock_ : currentFunction_->createBlock(makeLabel("if.end"));

    // Emit conditional branch
    if (!flat)
        emitCondBranch(condValue, thenBlock, elseBlock ? elseBlock : mergeBlock);

    // Snapshot nameToValue_ before either branch runs so we can detect
    // which variables get redefined in then/else and insert merge-time
    // Selects.  Without this, code like `if (cond) c = c * tex;` leaves
    // nameToValue_["c"] pointing at the THEN-only SSA value, which is
    // undefined when the false branch is taken — invalid SSA.
    // ONE snapshot of the whole per-scope state (ScopeState, ir_builder.h -
    // the three-boundary table).  Names, array elements and the shadowed-
    // global stashes all join through the same Select path under their
    // fold() keys: a name is its own key, an element "a[i]", a stashed
    // global "G@", a stashed element "B@[i]".  History of the omissions
    // this replaces: local-array-conditional-store (arrays never joined), user-function-inlining review
    // (the stashes added and missed the same way).
    const ScopeState preIf = scope_;
    auto preIfMap = preIf.fold();

    // Build then block
    currentBlock_ = thenBlock;
    armConditions_.emplace_back(condValue, true);
    thenArm();
    armConditions_.pop_back();
    const bool thenTerminated = currentBlock_->hasTerminator();
    if (!thenTerminated && !flat)
    {
        emitBranch(mergeBlock);
    }
    auto postThenMap = scope_.fold();

    // Build else block
    bool elseTerminated = false;
    std::unordered_map<std::string, IRValueID> postElseMap;
    if (elseArm)
    {
        scope_ = preIf;  // restore before processing else
        currentBlock_ = elseBlock;
        armConditions_.emplace_back(condValue, false);
        (*elseArm)();
        armConditions_.pop_back();
        elseTerminated = currentBlock_->hasTerminator();
        if (!elseTerminated && !flat)
        {
            emitBranch(mergeBlock);
        }
        postElseMap = scope_.fold();
    }

    // Continue from merge block.  Insert Select(cond, thenVal, elseVal)
    // for each key that diverged.  When a branch terminated early
    // (return / break / continue inside the body), its map doesn't reach
    // the merge - fall back to the pre-if value for that side so the merge
    // keeps the not-terminated branch's update.
    currentBlock_ = mergeBlock;
    scope_ = preIf;
    nameToValue_ = preIfMap;   // the join works over the folded keys; unfold() puts them back

    // A file-scope value that no path bound before this if - a promoted
    // array element, or a stashed global the caller shadows - has no pre-if
    // SSA value: its pre-if value IS THE UNIFORM.  A branch that writes it
    // must select against that load, not take the written arm
    // unconditionally, so the load is materialised here at the merge
    // (value-correct; the established compiler may place its read elsewhere, so this
    // is a byte-identity question, not a correctness one).  A LOCAL element
    // with no pre-if value keeps the name-join rule: the other path is
    // undefined in Cg and the written arm is taken.  The loads take SSA ids
    // and those ids are the join's sort key, so they are allocated in
    // SORTED key order, never in a hash map's order (deterministic-join-order class).
    std::vector<std::string> unbound;
    // Of the key "h[1].p" the whole is the uniform, of "gs[1].q[0]" the part
    // before the last bracket, and of "B@[0]" the part before the mark.
    const auto uniformOf = [&](const std::string& key) -> std::string {
        const size_t at = key.find('@'), last = key.rfind('[');
        if (at != std::string::npos) return key.substr(0, at);
        if (last == std::string::npos || key.back() != ']') return key;
        return module_->findGlobal(key.substr(0, last)) ? key.substr(0, last) : key.substr(0, key.find('['));
    };
    const auto readsUniform = [&](IRValueID value, const IRGlobal& global) {
        if (value == global.valueId) return true;
        for (const auto& block : currentFunction_->blocks)
            for (const auto& instruction : block->instructions)
                if (instruction->result == value)
                    return instruction->op == IROp::LoadUniform && instruction->uniformSource == global.valueId;
        return false;
    };
    for (const auto* post : {&postThenMap, &postElseMap})
        for (const auto& kv : *post)
        {
            const std::string& key = kv.first;
            if (preIfMap.count(key)) continue;
            const size_t at = key.find('@'), br = key.find('[');
            IRGlobal* global = module_->findGlobal(uniformOf(key));
            if (!global) continue;                                             // a local array
            // A plain uniform, u or s.p, that the arm has only read is the same on both paths.
            if (at == std::string::npos && br == std::string::npos &&
                (global->storage != StorageQualifier::Uniform || isSamplerIRType(global->type.baseType) ||
                 readsUniform(kv.second, *global))) continue;
            if (at == std::string::npos && global->type.isArray() != (key.back() == ']')) continue;
            unbound.push_back(key);
        }
    std::sort(unbound.begin(), unbound.end());
    unbound.erase(std::unique(unbound.begin(), unbound.end()), unbound.end());
    for (const std::string& key : unbound)
    {
        const std::string base = uniformOf(key);
        const long index = key.back() == ']' ? std::stol(key.substr(key.rfind('[') + 1)) : -1L;
        IRGlobal* global = module_->findGlobal(base);
        IRTypeInfo ty = global->type;
        if (index >= 0) ty.arraySize = 0;
        const IRValueID loadId = currentFunction_->allocateValueId();
        auto load = std::make_unique<IRInstruction>(IROp::LoadUniform, loadId, ty);
        load->uniformSource = global->valueId;
        load->targetName = base;
        if (index >= 0)
        {
            load->componentIndex = static_cast<int>(index);
            load->arrayIndexKind = IRInstruction::ArrayIndexKind::Constant;
        }
        load->loc = loc;
        currentBlock_->addInstruction(std::move(load));
        preIfMap[key] = loadId;
        nameToValue_[key] = loadId;
    }

    // A varying struct member of the entry is bound lazily, at its first
    // use.  When an arm ASSIGNS it before any read (`if (c) v.x = 0.75;`),
    // the other side never bound it, yet its value there is the INPUT - not
    // undefined (review, join-input-write).  Load the input here at
    // the merge so the join selects against it.  A key every arm only READ
    // is left alone: both sides are the same input, and the join below
    // takes the load as it is.
    // True only for the load OF THIS KEY's input - the same parameter and
    // member - not any input load: `v.x = v.y` binds v.x to v.y's load,
    // and treating that as a read of v.x took y on the untouched side too
    // (review, join-other-input-write).
    auto isLoadOf = [&](IRValueID id, const std::string& key) {
        const size_t dot = key.find('.');
        if (dot == std::string::npos) return false;
        for (const auto& bp : currentFunction_->blocks)
            if (bp)
                for (const auto& ip : bp->instructions)
                    if (ip && ip->result == id)
                        return ip->op == IROp::LoadAttribute &&
                               ip->structParamName == key.substr(0, dot) &&
                               ip->fieldName == key.substr(dot + 1);
        return false;
    };
    std::vector<std::string> untouchedInputs;
    if (currentFunctionDecl_)
        for (const auto* post : {&postThenMap, &postElseMap})
            for (const auto& kv : *post)
            {
                const std::string& key = kv.first;
                if (preIfMap.count(key) || isLoadOf(kv.second, key)) continue;
                const size_t dot = key.find('.');
                // A nested member ("v.in.n") is an input of its own, so it
                // joins like a direct one.
                if (dot == std::string::npos || key.find_first_of("[@", dot + 1) != std::string::npos)
                    continue;
                untouchedInputs.push_back(key);
            }
    std::sort(untouchedInputs.begin(), untouchedInputs.end());
    untouchedInputs.erase(std::unique(untouchedInputs.begin(), untouchedInputs.end()),
                          untouchedInputs.end());
    for (const std::string& key : untouchedInputs)
    {
        const size_t dot = key.find('.');
        const std::string base = key.substr(0, dot);
        for (const auto& param : currentFunctionDecl_->parameters)
        {
            if (!param || param->name != base) continue;
            if (param->storage == StorageQualifier::Uniform ||
                param->storage == StorageQualifier::Out ||
                param->storage == StorageQualifier::InOut) break;
            const IRValueID loadId = currentFunction_->allocateValueId();
            if (emitInputMemberLoad(param.get(), key.substr(dot + 1), loadId))
            {
                preIfMap[key] = loadId;
                nameToValue_[key] = loadId;
            }
            break;
        }
    }


    auto valueOrPre = [&](const std::unordered_map<std::string, IRValueID>& m,
                          const std::string& name) -> IRValueID
    {
        auto it = m.find(name);
        if (it != m.end()) return it->second;
        auto pre = preIfMap.find(name);
        return (pre != preIfMap.end()) ? pre->second : InvalidIRValue;
    };

    auto getValueType = [&](IRValueID id) -> IRTypeInfo
    {
        if (id == InvalidIRValue) return IRTypeInfo::Void();
        // Constants live in the function's value map.
        if (IRValue* v = currentFunction_->getValue(id))
            return v->type;
        // Parameters do NOT: their ids are allocated and pushed onto
        // `parameters` only, so a merge whose arm is a raw input (`if
        // (c.x > k) r = c; else r = d;`) resolved to Void here, the
        // Select was typed Void, and the general path masked its write
        // to one lane and broadcast lane x into every channel
        // (vector-input-select-lanes, measured 2026-09-02 against the established compiler; the
        // default path happened not to read the width).  The comment
        // above used to claim this branch checked parameters; it never
        // had.
        for (const IRParameter& param : currentFunction_->parameters)
            if (param.valueId == id) return param.type;
        // Then walk instructions for a result match.
        for (const auto& bp : currentFunction_->blocks)
        {
            if (!bp) continue;
            for (const auto& ip : bp->instructions)
            {
                if (ip && ip->result == id) return ip->resultType;
            }
        }
        return IRTypeInfo::Void();
    };

    // A value nothing defines: no id at all, or a function-local id that is
    // not a constant, not a parameter and not an instruction's result (an
    // uninitialised local's declaration binds such an id).  File-scope ids
    // live above kGlobalIdBase and are always defined.
    auto isUndefinedValue = [&](IRValueID id) -> bool
    {
        if (id == InvalidIRValue) return true;
        if (id >= IRModule::kGlobalIdBase) return false;
        if (currentFunction_->getValue(id)) return false;
        for (const IRParameter& param : currentFunction_->parameters)
            if (param.valueId == id) return false;
        for (const auto& bp : currentFunction_->blocks)
        {
            if (!bp) continue;
            for (const auto& ip : bp->instructions)
                if (ip && ip->result == id) return false;
        }
        return true;
    };

    // Collect every name that appears in either post-map.
    //
    // THE ORDER OF THIS LOOP IS PART OF THE COMPILER'S OUTPUT.  It decides the
    // order the join's Select instructions are emitted in, which decides SSA
    // numbering, the virtual program, and register allocation.  Iterating an
    // unordered_set here made that order the standard library's string-hash
    // bucket order, so an MSVC-built compiler and a gcc-built compiler emitted
    // DIFFERENT PROGRAMS from the same source - measured on 2026-09-06, three
    // of 421 corpus shaders (deterministic-join-order).  Never iterate an unordered container
    // into emission.
    //
    // The key is the SMALLEST valid SSA id among a name's pre-if, then and else
    // values: the EARLIEST DEFINITION THAT REACHES THIS JOIN.  Ids are handed
    // out in source order, so this is declaration order: an uninitialised
    // local is still BOUND TO A VALUE at its declaration, so the
    // declaration's id is the smallest one reaching the join - measured,
    // by swapping two declarations and watching the emitted order follow.  It is deliberately NOT a literal declaration-order
    // counter: such a counter would have to be maintained at every site that
    // binds a name (seventeen of them here), and a site missed later would
    // silently reintroduce an arbitrary order for exactly one kind of variable.
    // This key reads only values the join already holds, so it cannot be
    // incomplete.  Do not "improve" it into a declaration counter.
    //
    // Not the then-value alone and not the else-value alone: a name assigned in
    // both arms has two ids, and keying on one arm lets the two arms order the
    // same pair of names oppositely.
    //
    // ONE CASE WHERE THIS IS NOT DECLARATION ORDER TO THE LETTER, so nobody
    // reads it as a promise it does not make: globals are allocated from a
    // separate id space above kGlobalIdBase, so a join over a file-scope global
    // and a local orders the LOCAL first whatever the source says.  Stable and
    // deterministic, which is the requirement here; just not literal source
    // order across that boundary.
    std::unordered_set<std::string> seen;
    for (const auto& kv : postThenMap) seen.insert(kv.first);
    for (const auto& kv : postElseMap) seen.insert(kv.first);

    struct JoinName
    {
        std::string name;
        IRValueID   thenVal;
        IRValueID   elseVal;
        IRValueID   key;
    };
    std::vector<JoinName> joinNames;
    joinNames.reserve(seen.size());

    for (const std::string& name : seen)
    {
        IRValueID preVal = InvalidIRValue;
        if (auto pre = preIfMap.find(name); pre != preIfMap.end())
            preVal = pre->second;

        IRValueID thenVal = thenTerminated ? preVal : valueOrPre(postThenMap, name);
        IRValueID elseVal;
        if (elseArm)
            elseVal = elseTerminated ? preVal : valueOrPre(postElseMap, name);
        else
            elseVal = preVal;

        if (thenVal == InvalidIRValue) thenVal = preVal;
        if (elseVal == InvalidIRValue) elseVal = preVal;

        IRValueID key = InvalidIRValue;
        for (IRValueID candidate : {preVal, thenVal, elseVal})
            if (candidate != InvalidIRValue &&
                (key == InvalidIRValue || candidate < key))
                key = candidate;
        if (key == InvalidIRValue)
        {
            // A name with no value on ANY path emits nothing and records
            // nothing - the loop below would take its thenVal == elseVal
            // branch and skip it.  This is not a broken invariant: an early
            // return leaves a joined name (output.color in
            // fp_cf_early_return_f) with no value reaching the join at all.
            // Measured: refusing here instead cost SEVEN corpus shaders.
            // It has no key because it has no definition, and it needs none,
            // because ordering only matters for names that emit a Select.
            continue;
        }
        joinNames.push_back({name, thenVal, elseVal, key});
    }

    // TIE-BREAK ON THE NAME, and it is not decoration.  SSA ids are unique per
    // VALUE, not per NAME: two names that alias the same pre-if value share a
    // minimum reaching id, so the key alone can tie.  A comparator that leaves
    // ties unordered would settle them by the order this vector was built in -
    // which came from an unordered_set - and the hole would survive the fix in
    // exactly the shape it is being closed in.  Names are unique within a join,
    // so (key, name) is a total order and the result cannot depend on input
    // order.
    std::sort(joinNames.begin(), joinNames.end(),
              [](const JoinName& a, const JoinName& b) {
                  if (a.key != b.key) return a.key < b.key;
                  return a.name < b.name;
              });

    for (const JoinName& joined : joinNames)
    {
        const std::string& name = joined.name;
        const IRValueID thenVal = joined.thenVal;
        const IRValueID elseVal = joined.elseVal;
        if (thenVal == elseVal)
        {
            // Both branches converge on the same SSA value (or only one
            // branch redefined and the other kept pre-if).  Just record
            // the final value — no Select needed.
            if (thenVal != InvalidIRValue)
                nameToValue_[name] = thenVal;
            continue;
        }

        // One side with no definition takes the other side, no Select - in
        // exactly two shapes, because a Select against nothing left an
        // operand the lowering could not resolve:
        //  - no binding at all (InvalidIRValue) where the other side is an
        //    input LOAD: a varying member first READ inside one arm
        //    (lanczos_horiz reads `vertex.one` only under an if).  It is the
        //    same input wherever it sits.  A member an arm ASSIGNED got its
        //    input loaded at the merge above, so it never reaches here.
        //  - a local declared without an initialiser (its declaration id,
        //    which nothing defines) that a path never writes: the xbr
        //    family's `pix1`/`blend1`.  Undefined in Cg; the established compiler reads
        //    whatever its register holds on that path (measured: an if /
        //    else-if writing `p` with no final else reads an unwritten r2
        //    where neither arm ran).  Taking the written arm is the existing
        //    rule for local elements above.
        // Anything else keeps the Select and its refusal.
        //
        // The uninitialised local does NOT take the written arm, though: the
        // pixel judge showed the xbr family (2xbr-lv3-pass0, xbr-lv3-pass0,
        // 2xbr-hybrid-v4-gamma) rendering wrong that way.  The established compiler's
        // unwritten register reads ZERO at run time (fragment temps start at
        // 0), so `blend1` on the no-branch path is 0 and `lerp(E, pix1, 0)`
        // is E; taking another arm's blend painted a blend the established compiler
        // never paints.  That side becomes a zero of the joined type, and the
        // Select below picks it.
        IRValueID joinThen = thenVal, joinElse = elseVal;
        {
            if (thenVal == InvalidIRValue && isLoadOf(elseVal, name)) { nameToValue_[name] = elseVal; continue; }
            if (elseVal == InvalidIRValue && isLoadOf(thenVal, name)) { nameToValue_[name] = thenVal; continue; }
            const auto zeroOf = [&](IRValueID like) {
                const IRTypeInfo t = getValueType(like);
                const int n = std::max(1, t.componentCount());
                return createConstant(t, std::vector<float>(static_cast<size_t>(n), 0.0f),
                                      std::vector<int64_t>(static_cast<size_t>(n), 0));
            };
            // Measured for FRAGMENT programs only (pixel judge).  A vertex
            // program keeps main's behaviour: the Select against nothing
            // stays, and the lowering refuses the unresolved operand.
            // Not inside a hardware loop: there the register holds the
            // PREVIOUS iteration's value, not zero, so the undefined side
            // stays undefined and the region refuses it by name.
            const bool fragment = module_->shaderStage == ShaderStage::Fragment && !flat;
            const bool thenUndef = fragment && thenVal != InvalidIRValue && isUndefinedValue(thenVal);
            const bool elseUndef = fragment && elseVal != InvalidIRValue && isUndefinedValue(elseVal);
            // A matrix that is not completely written yet is joined by elements.
            if (thenVal != InvalidIRValue && elseVal != InvalidIRValue)
            {
                const IRValueID byElements = joinPartlyWritten(condValue, thenVal, elseVal, fragment);
                if (byElements != InvalidIRValue) { nameToValue_[name] = byElements; continue; }
            }
            if (thenUndef && !isUndefinedValue(elseVal)) joinThen = zeroOf(elseVal);
            else if (elseUndef && !isUndefinedValue(thenVal)) joinElse = zeroOf(thenVal);
        }

        IRTypeInfo selType = getValueType(joinThen);
        if (selType.baseType == IRType::Void)
            selType = getValueType(joinElse);

        IRValueID selId = currentFunction_->allocateValueId();
        auto sel = std::make_unique<IRInstruction>(
            IROp::Select, selId, selType);
        sel->addOperand(condValue);
        sel->addOperand(joinThen);
        sel->addOperand(joinElse);
        currentBlock_->addInstruction(std::move(sel));
        nameToValue_[name] = selId;
    }

    // Put the joined values back where they live (fold/unfold, ScopeState).
    scope_.unfold(nameToValue_);
    // An array first written in an arm has only the elements up to the last
    // written one now: the others are the uniform's, and have their places.
    for (const std::string& key : unbound)
    {
        const bool shadowed = key.find('@') != std::string::npos;
        if (!shadowed && key.back() != ']') continue;
        const std::string base = uniformOf(key);
        const size_t size = static_cast<size_t>(std::max(module_->findGlobal(base)->type.arraySize, 0));
        if (shadowed && size)
        {
            auto& elements = scope_.shadowedGlobalArrays[base];
            if (elements.size() < size) elements.resize(size, InvalidIRValue);
        }
        else if (!shadowed && !preIf.arrays.count(base))
            localArrayValues_[base].resize(size, InvalidIRValue);
    }
}

namespace {

bool stmtContainsBreakOrContinue(StmtNode* stmt)
{
    if (!stmt) return false;
    switch (stmt->kind)
    {
    case StmtKind::Break:
    case StmtKind::Continue:
        return true;
    case StmtKind::Block: {
        auto* b = static_cast<BlockStmt*>(stmt);
        for (auto& s : b->statements)
            if (stmtContainsBreakOrContinue(s.get())) return true;
        return false;
    }
    case StmtKind::If: {
        auto* i = static_cast<IfStmt*>(stmt);
        return stmtContainsBreakOrContinue(i->thenBranch.get()) ||
               stmtContainsBreakOrContinue(i->elseBranch.get());
    }
    // Inner loops/switch shadow the enclosing loop's break/continue
    // targets, so anything found there does not escape.
    case StmtKind::For:
    case StmtKind::While:
    case StmtKind::DoWhile:
    case StmtKind::Switch:
        return false;
    default:
        return false;
    }
}

// The size of a loop body as the established compiler weighs it when it
// chooses between expanding a fixed-count loop and emitting a hardware loop
// (measured on fragment programs: a loop is expanded while
// trips * (cost + 1) <= 150).  One per operation - an arithmetic or
// comparison operator, a compound assignment, a swizzle, a conversion, an
// intrinsic call - with lerp counting four; names, literals and a plain
// assignment are free, and a helper call costs its body.  Constructors,
// ifs and nested loops are not measured and are estimated the same way, so
// a loop near the boundary may be chosen differently.
constexpr long kLoopCostCap = 1000000;

long loopStmtCost(const StmtNode* stmt, int depth);

long loopExprCost(const ExprNode* e, int depth)
{
    if (!e) return 0;
    if (depth > 32) return kLoopCostCap;
    long cost = 0;
    switch (e->kind)
    {
    case ExprKind::Binary: {
        auto* b = static_cast<const BinaryExpr*>(e);
        cost = (b->op == BinaryOp::Assign || b->op == BinaryOp::Comma) ? 0 : 1;
        cost += loopExprCost(b->left.get(), depth) + loopExprCost(b->right.get(), depth);
        break;
    }
    case ExprKind::Unary: {
        auto* u = static_cast<const UnaryExpr*>(e);
        const bool literal = u->operand && u->operand->kind == ExprKind::Literal;
        cost = (literal ? 0 : 1) + loopExprCost(u->operand.get(), depth);
        break;
    }
    case ExprKind::Call: {
        auto* c = static_cast<const CallExpr*>(e);
        for (const auto& arg : c->arguments) cost += loopExprCost(arg.get(), depth);
        const FunctionDecl* fn = c->resolvedFunction && c->resolvedFunction->kind == DeclKind::Function
            ? static_cast<const FunctionDecl*>(c->resolvedFunction) : nullptr;
        if (fn && fn->body) cost += loopStmtCost(fn->body.get(), depth + 1);
        else cost += c->functionName == "lerp" ? 4 : 1;
        break;
    }
    case ExprKind::MemberAccess: {
        auto* m = static_cast<const MemberAccessExpr*>(e);
        cost = ((m->isSwizzle || m->isMatrixSwizzle) ? 1 : 0) + loopExprCost(m->object.get(), depth);
        break;
    }
    case ExprKind::Index: {
        auto* i = static_cast<const IndexExpr*>(e);
        cost = 1 + loopExprCost(i->array.get(), depth) + loopExprCost(i->index.get(), depth);
        break;
    }
    case ExprKind::Ternary: {
        auto* t = static_cast<const TernaryExpr*>(e);
        cost = 1 + loopExprCost(t->condition.get(), depth) + loopExprCost(t->thenExpr.get(), depth) +
               loopExprCost(t->elseExpr.get(), depth);
        break;
    }
    case ExprKind::Cast:
        cost = 1 + loopExprCost(static_cast<const CastExpr*>(e)->operand.get(), depth);
        break;
    case ExprKind::Constructor: {
        bool built = false;
        for (const auto& arg : static_cast<const ConstructorExpr*>(e)->arguments) {
            cost += loopExprCost(arg.get(), depth);
            if (arg && arg->kind != ExprKind::Literal) built = true;
        }
        if (built) cost += 1;
        break;
    }
    default:
        break;
    }
    return std::min(cost, kLoopCostCap);
}

long loopStmtCost(const StmtNode* stmt, int depth)
{
    if (!stmt) return 0;
    long cost = 0;
    switch (stmt->kind)
    {
    case StmtKind::Expr:
        cost = loopExprCost(static_cast<const ExprStmt*>(stmt)->expr.get(), depth);
        break;
    case StmtKind::Decl:
        for (const auto& d : static_cast<const DeclStmt*>(stmt)->declarations)
            if (d && d->kind == DeclKind::Variable)
                cost += loopExprCost(static_cast<const VarDecl*>(d.get())->initializer.get(), depth);
        break;
    case StmtKind::Block:
        for (const auto& s : static_cast<const BlockStmt*>(stmt)->statements)
            cost += loopStmtCost(s.get(), depth);
        break;
    case StmtKind::If: {
        auto* i = static_cast<const IfStmt*>(stmt);
        cost = loopExprCost(i->condition.get(), depth) + loopStmtCost(i->thenBranch.get(), depth) +
               loopStmtCost(i->elseBranch.get(), depth);
        break;
    }
    case StmtKind::For: {
        auto* f = static_cast<const ForStmt*>(stmt);
        cost = loopStmtCost(f->init.get(), depth) + loopExprCost(f->condition.get(), depth) +
               loopExprCost(f->increment.get(), depth) + loopStmtCost(f->body.get(), depth);
        break;
    }
    case StmtKind::Return:
        cost = loopExprCost(static_cast<const ReturnStmt*>(stmt)->value.get(), depth);
        break;
    default:
        break;
    }
    return std::min(cost, kLoopCostCap);
}

// Whether an expression holds an index that is not a literal (`a[i]`,
// `m[i + 1]`).  A loop whose body indexes by its induction has to be
// expanded: only then is every index a constant.
bool exprHasComputedIndex(const ExprNode* e)
{
    if (!e) return false;
    switch (e->kind)
    {
    case ExprKind::Binary: {
        auto* b = static_cast<const BinaryExpr*>(e);
        return exprHasComputedIndex(b->left.get()) || exprHasComputedIndex(b->right.get());
    }
    case ExprKind::Unary:
        return exprHasComputedIndex(static_cast<const UnaryExpr*>(e)->operand.get());
    case ExprKind::Call:
        for (const auto& arg : static_cast<const CallExpr*>(e)->arguments)
            if (exprHasComputedIndex(arg.get())) return true;
        return false;
    case ExprKind::MemberAccess:
        return exprHasComputedIndex(static_cast<const MemberAccessExpr*>(e)->object.get());
    case ExprKind::Index: {
        auto* i = static_cast<const IndexExpr*>(e);
        return !i->index || i->index->kind != ExprKind::Literal || exprHasComputedIndex(i->array.get());
    }
    case ExprKind::Ternary: {
        auto* t = static_cast<const TernaryExpr*>(e);
        return exprHasComputedIndex(t->condition.get()) || exprHasComputedIndex(t->thenExpr.get()) ||
               exprHasComputedIndex(t->elseExpr.get());
    }
    case ExprKind::Cast:
        return exprHasComputedIndex(static_cast<const CastExpr*>(e)->operand.get());
    case ExprKind::Constructor:
        for (const auto& arg : static_cast<const ConstructorExpr*>(e)->arguments)
            if (exprHasComputedIndex(arg.get())) return true;
        return false;
    default:
        return false;
    }
}

bool stmtHasComputedIndex(const StmtNode* stmt)
{
    if (!stmt) return false;
    switch (stmt->kind)
    {
    case StmtKind::Expr:
        return exprHasComputedIndex(static_cast<const ExprStmt*>(stmt)->expr.get());
    case StmtKind::Decl:
        for (const auto& d : static_cast<const DeclStmt*>(stmt)->declarations)
            if (d && d->kind == DeclKind::Variable &&
                exprHasComputedIndex(static_cast<const VarDecl*>(d.get())->initializer.get()))
                return true;
        return false;
    case StmtKind::Block:
        for (const auto& s : static_cast<const BlockStmt*>(stmt)->statements)
            if (stmtHasComputedIndex(s.get())) return true;
        return false;
    case StmtKind::If: {
        auto* i = static_cast<const IfStmt*>(stmt);
        return exprHasComputedIndex(i->condition.get()) || stmtHasComputedIndex(i->thenBranch.get()) ||
               stmtHasComputedIndex(i->elseBranch.get());
    }
    case StmtKind::Return:
        return exprHasComputedIndex(static_cast<const ReturnStmt*>(stmt)->value.get());
    case StmtKind::Empty:
    case StmtKind::Break:
    case StmtKind::Continue:
    case StmtKind::Discard:
        return false;
    default:
        // A nested loop or switch is not walked: treat it as indexing.
        return true;
    }
}

// The body proof is keyed by resolved declaration, not spelling: an inner
// local named i must not invalidate a loop over an outer i.
// With `onWrite`, every assigned expression is handed to it instead and no
// dependency is looked up.  With `onRead`, every variable or member whose
// value is used is handed to that; the target of a plain `=` is not a use.
bool loopBodyChanges(StmtNode* body, const std::unordered_set<DeclNode*>& dependencies,
                     bool watchesGlobal, const std::function<void(ExprNode*)>& onWrite,
                     const std::function<void(ExprNode*)>& onRead)
{
    const auto namesMember = [](ExprNode* e) {
        while (e && e->kind == ExprKind::MemberAccess) e = static_cast<MemberAccessExpr*>(e)->object.get();
        return e && e->kind == ExprKind::Identifier;
    };
    auto writesDependency = [&](ExprNode* e) {
        if (onRead) return false;
        if (onWrite)
        {
            onWrite(e);
            return false;
        }
        while (e && (e->kind == ExprKind::MemberAccess || e->kind == ExprKind::Index))
            e = e->kind == ExprKind::MemberAccess
                ? static_cast<MemberAccessExpr*>(e)->object.get()
                : static_cast<IndexExpr*>(e)->array.get();
        return e && e->kind == ExprKind::Identifier &&
            dependencies.count(static_cast<IdentifierExpr*>(e)->resolvedDecl) != 0;
    };
    std::function<bool(ExprNode*)> expr;
    expr = [&](ExprNode* e) -> bool {
        if (!e) return false;
        switch (e->kind) {
        case ExprKind::Binary: {
            auto* b = static_cast<BinaryExpr*>(e);
            const bool assignment = TypeOperations::isAssignmentOp(b->op);
            if (onRead && b->op == BinaryOp::Assign && namesMember(b->left.get()))
                return expr(b->right.get());
            return (assignment && writesDependency(b->left.get())) ||
                expr(b->left.get()) || expr(b->right.get());
        }
        case ExprKind::Unary: {
            auto* u = static_cast<UnaryExpr*>(e);
            const bool changes = u->op == UnaryOp::PreIncrement || u->op == UnaryOp::PostIncrement ||
                u->op == UnaryOp::PreDecrement || u->op == UnaryOp::PostDecrement;
            return (changes && writesDependency(u->operand.get())) || expr(u->operand.get());
        }
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(e);
            if (c->resolvedFunction && c->resolvedFunction->kind == DeclKind::Function) {
                // A source callee can modify a watched global without an argument.
                if (watchesGlobal) return true;
                auto* f = static_cast<FunctionDecl*>(c->resolvedFunction);
                for (size_t i = 0; i < c->arguments.size() && i < f->parameters.size(); ++i)
                    if ((f->parameters[i]->storage == StorageQualifier::Out ||
                         f->parameters[i]->storage == StorageQualifier::InOut) &&
                        writesDependency(c->arguments[i].get())) return true;
            }
            // The supported ordinary math/texture builtins have no global side
            // effects. These output-argument forms must not bypass the proof.
            if (c->functionName == "sincos" || c->functionName == "modf" ||
                c->functionName == "frexp")
                for (const auto& a : c->arguments) if (writesDependency(a.get())) return true;
            for (const auto& a : c->arguments) if (expr(a.get())) return true;
            return false;
        }
        case ExprKind::Constructor:
            for (const auto& a : static_cast<ConstructorExpr*>(e)->arguments)
                if (expr(a.get())) return true;
            return false;
        case ExprKind::Cast: return expr(static_cast<CastExpr*>(e)->operand.get());
        case ExprKind::MemberAccess:
            if (onRead && namesMember(e))
            {
                onRead(e);
                return false;
            }
            return expr(static_cast<MemberAccessExpr*>(e)->object.get());
        case ExprKind::Index: {
            auto* i = static_cast<IndexExpr*>(e);
            return expr(i->array.get()) || expr(i->index.get());
        }
        case ExprKind::Ternary: {
            auto* t = static_cast<TernaryExpr*>(e);
            return expr(t->condition.get()) || expr(t->thenExpr.get()) || expr(t->elseExpr.get());
        }
        case ExprKind::Identifier:
            if (onRead) onRead(e);
            return false;
        case ExprKind::Literal:
        case ExprKind::Sizeof: return false;
        default: return true; // Unknown side effects: do not speculate.
        }
    };
    std::function<bool(StmtNode*)> stmt;
    stmt = [&](StmtNode* node) -> bool {
        if (!node) return false;
        switch (node->kind) {
        case StmtKind::Expr: return expr(static_cast<ExprStmt*>(node)->expr.get());
        case StmtKind::Decl:
            for (const auto& d : static_cast<DeclStmt*>(node)->declarations) {
                if (!d || d->kind != DeclKind::Variable) return true;
                if (expr(static_cast<VarDecl*>(d.get())->initializer.get())) return true;
            }
            return false;
        case StmtKind::Block:
            for (const auto& child : static_cast<BlockStmt*>(node)->statements)
                if (stmt(child.get())) return true;
            return false;
        case StmtKind::If: {
            auto* i = static_cast<IfStmt*>(node);
            return expr(i->condition.get()) || stmt(i->thenBranch.get()) || stmt(i->elseBranch.get());
        }
        case StmtKind::For: {
            auto* f = static_cast<ForStmt*>(node);
            return stmt(f->init.get()) || expr(f->condition.get()) ||
                expr(f->increment.get()) || stmt(f->body.get());
        }
        case StmtKind::While: {
            auto* w = static_cast<WhileStmt*>(node);
            return expr(w->condition.get()) || stmt(w->body.get());
        }
        case StmtKind::DoWhile: {
            auto* w = static_cast<DoWhileStmt*>(node);
            return stmt(w->body.get()) || expr(w->condition.get());
        }
        case StmtKind::Switch: {
            auto* sw = static_cast<SwitchStmt*>(node);
            return expr(sw->expr.get()) || stmt(sw->body.get());
        }
        case StmtKind::Case: return expr(static_cast<CaseStmt*>(node)->value.get());
        case StmtKind::Return: return expr(static_cast<ReturnStmt*>(node)->value.get());
        case StmtKind::Default:
        case StmtKind::Break:
        case StmtKind::Continue:
        case StmtKind::Discard:
        case StmtKind::Empty: return false;
        default: return true;
        }
    };
    return stmt(body);
}

}  // namespace

namespace
{
// A left-deep comma chain `(a, b), c`, in evaluation order.
void flattenComma(ExprNode* e, std::vector<ExprNode*>& out)
{
    if (e && e->kind == ExprKind::Binary && static_cast<BinaryExpr*>(e)->op == BinaryOp::Comma)
    {
        auto* b = static_cast<BinaryExpr*>(e);
        flattenComma(b->left.get(), out);
        flattenComma(b->right.get(), out);
        return;
    }
    out.push_back(e);
}

// Whether an expression mentions a declaration (by resolved declaration, or by
// name when unresolved).  A node kind this walker does not know counts as
// mentioning everything, so an unknown shape is never taken as independent.
bool exprMentions(const ExprNode* e, const DeclNode* decl, const std::string& name)
{
    if (!e) return false;
    switch (e->kind)
    {
    case ExprKind::Literal: return false;
    case ExprKind::Identifier:
    {
        const auto* id = static_cast<const IdentifierExpr*>(e);
        return (decl && id->resolvedDecl == decl) || id->name == name;
    }
    case ExprKind::Binary:
    {
        const auto* b = static_cast<const BinaryExpr*>(e);
        return exprMentions(b->left.get(), decl, name) || exprMentions(b->right.get(), decl, name);
    }
    case ExprKind::Unary:
        return exprMentions(static_cast<const UnaryExpr*>(e)->operand.get(), decl, name);
    case ExprKind::MemberAccess:
        return exprMentions(static_cast<const MemberAccessExpr*>(e)->object.get(), decl, name);
    case ExprKind::Index:
    {
        const auto* ix = static_cast<const IndexExpr*>(e);
        return exprMentions(ix->array.get(), decl, name) || exprMentions(ix->index.get(), decl, name);
    }
    case ExprKind::Cast:
        return exprMentions(static_cast<const CastExpr*>(e)->operand.get(), decl, name);
    case ExprKind::Call:
        for (const auto& a : static_cast<const CallExpr*>(e)->arguments)
            if (exprMentions(a.get(), decl, name)) return true;
        return false;
    case ExprKind::Constructor:
        for (const auto& a : static_cast<const ConstructorExpr*>(e)->arguments)
            if (exprMentions(a.get(), decl, name)) return true;
        return false;
    default:
        return true;
    }
}

// The name an extra for-clause part WRITES: `x = ...`, `x += ...`, `x++`.
// Nothing else is an admitted extra part.
bool extraPartTarget(ExprNode* op, const IdentifierExpr*& target)
{
    if (!op) return false;
    if (op->kind == ExprKind::Binary)
    {
        auto* b = static_cast<BinaryExpr*>(op);
        if (!TypeOperations::isAssignmentOp(b->op) || b->left->kind != ExprKind::Identifier) return false;
        target = static_cast<const IdentifierExpr*>(b->left.get());
        return true;
    }
    if (op->kind == ExprKind::Unary)
    {
        auto* u = static_cast<UnaryExpr*>(op);
        if (u->op != UnaryOp::PreIncrement && u->op != UnaryOp::PostIncrement &&
            u->op != UnaryOp::PreDecrement && u->op != UnaryOp::PostDecrement) return false;
        if (u->operand->kind != ExprKind::Identifier) return false;
        target = static_cast<const IdentifierExpr*>(u->operand.get());
        return true;
    }
    return false;
}

// Writes anywhere inside an expression: an extra part's own assignment counts
// one; a nested `j = (n = 4)`, `j = n++` or a call hides another the proof
// cannot see.
int writesIn(const ExprNode* e)
{
    if (!e) return 0;
    switch (e->kind)
    {
    case ExprKind::Binary:
    {
        const auto* b = static_cast<const BinaryExpr*>(e);
        return (TypeOperations::isAssignmentOp(b->op) ? 1 : 0) + writesIn(b->left.get()) + writesIn(b->right.get());
    }
    case ExprKind::Unary:
    {
        const auto* u = static_cast<const UnaryExpr*>(e);
        const bool steps = u->op == UnaryOp::PreIncrement || u->op == UnaryOp::PostIncrement ||
                           u->op == UnaryOp::PreDecrement || u->op == UnaryOp::PostDecrement;
        return (steps ? 1 : 0) + writesIn(u->operand.get());
    }
    case ExprKind::Call: return 99;
    case ExprKind::Ternary:
    {
        const auto* t = static_cast<const TernaryExpr*>(e);
        return writesIn(t->condition.get()) + writesIn(t->thenExpr.get()) + writesIn(t->elseExpr.get());
    }
    case ExprKind::Index:
    {
        const auto* ix = static_cast<const IndexExpr*>(e);
        return writesIn(ix->array.get()) + writesIn(ix->index.get());
    }
    case ExprKind::MemberAccess: return writesIn(static_cast<const MemberAccessExpr*>(e)->object.get());
    case ExprKind::Cast: return writesIn(static_cast<const CastExpr*>(e)->operand.get());
    case ExprKind::Constructor:
    {
        int n = 0;
        for (const auto& a : static_cast<const ConstructorExpr*>(e)->arguments) n += writesIn(a.get());
        return n;
    }
    default: return 0;
    }
}
} // namespace

bool IRBuilder::tryUnrollStaticFor(ForStmt* stmt)
{
    if (!stmt->init || !stmt->condition || !stmt->increment || !stmt->body)
        return false;

    std::unordered_set<DeclNode*> dependencies;
    bool watchesGlobal = false;
    bool unsignedInduction = false;
    DeclNode* induction = nullptr;
    // Read only constants already known at this point. Never build an expression
    // speculatively: failing recognition must leave the ordinary CFG path intact.
    std::function<bool(ExprNode*, int64_t&)> constant;
    constant = [&](ExprNode* e, int64_t& value) -> bool {
        if (!e) return false;
        // The initializer's IR payload may not carry a variable's declared
        // type. In particular, negating uint(1) is not signed -1.
        const IRTypeInfo scalarType = getExprType(e);
        if (!scalarType.isScalar() || (scalarType.baseType != IRType::Int32 &&
            scalarType.baseType != IRType::Float32 && scalarType.baseType != IRType::UInt32)) return false;
        double number;
        if (e->kind == ExprKind::Unary) {
            auto* u = static_cast<UnaryExpr*>(e);
            // Unsigned support is deliberately non-negating and non-wrapping.
            if (unsignedInduction || (scalarType.baseType == IRType::UInt32 && !isSmallInteger(e))) return false;
            if (u->op != UnaryOp::Negate) return false;
            if (!constant(u->operand.get(), value)) return false;
            // Integer simulation cannot retain a floating negative-zero sign.
            // It is observable in the body (e.g. division by the induction value).
            if (value == 0 && scalarType.baseType == IRType::Float32) return false;
            if (u->op == UnaryOp::Negate) value = -value;
            if (isSmallInteger(e)) value = cutToSmall(e->resolvedType->baseType, value);
            // `-(-2147483647 - 1)` is no value of int.
            if (scalarType.baseType == IRType::Int32 && (value < INT32_MIN || value > INT32_MAX)) return false;
            return true;
        }
        if (e->kind == ExprKind::Binary) {
            // `N - 3`, `(4 + K) - 3`, `2 * N`: whole-number arithmetic on
            // constants, as a bound written with macros comes out.  Only
            // integer expressions, so no rounding takes part, and only sums,
            // differences and products; the result must be a value of the
            // type, with no wrap on the way.
            auto* b = static_cast<BinaryExpr*>(e);
            if (scalarType.baseType == IRType::Float32) return false;
            if (b->op != BinaryOp::Add && b->op != BinaryOp::Sub && b->op != BinaryOp::Mul) return false;
            int64_t l, r;
            if (!constant(b->left.get(), l) || !constant(b->right.get(), r)) return false;
            const auto common = commonSmallType(b->left.get(), b->right.get());
            if (common) { l = cutToSmall(*common, l); r = cutToSmall(*common, r); }
            // A literal may be any 64-bit number: keep both operands where no
            // sum, difference or product of them can leave int64_t.
            const int64_t lim = int64_t(UINT32_MAX);
            if (l < -lim || l > lim || r < -lim || r > lim) return false;
            int64_t result;
            if (b->op == BinaryOp::Mul) {
                const uint64_t ml = l < 0 ? uint64_t(-l) : uint64_t(l);
                const uint64_t mr = r < 0 ? uint64_t(-r) : uint64_t(r);
                const uint64_t m = ml * mr;          // below 2^64: both are below 2^32
                if (m > uint64_t(lim)) return false; // more than any value of the type
                result = ((l < 0) != (r < 0)) ? -int64_t(m) : int64_t(m);
            } else {
                result = b->op == BinaryOp::Add ? l + r : l - r;
            }
            if (common) result = cutToSmall(*common, result);
            // First a value of the expression's own type (`2147483647 + 1` is
            // none of int, whatever the induction variable is), then one of
            // the induction variable's.
            const bool unsignedExpr = scalarType.baseType == IRType::UInt32;
            if (result < (unsignedExpr ? int64_t(0) : int64_t(INT32_MIN)) ||
                result > (unsignedExpr ? int64_t(UINT32_MAX) : int64_t(INT32_MAX))) return false;
            if (result < (unsignedInduction ? int64_t(0) : int64_t(INT32_MIN)) ||
                result > (unsignedInduction ? int64_t(UINT32_MAX) : int64_t(INT32_MAX))) return false;
            value = result;
            return true;
        }
        if (e->kind == ExprKind::Literal) {
            auto* l = static_cast<LiteralExpr*>(e);
            if (l->literalKind == LiteralExpr::LiteralKind::Int)
                number = static_cast<double>(std::get<int64_t>(l->value));
            else if (l->literalKind == LiteralExpr::LiteralKind::Float)
            {
                // The literal is a float: 16777217.0 is 16777216.
                number = static_cast<double>(static_cast<float>(std::get<double>(l->value)));
            }
            else return false;
        } else if (e->kind == ExprKind::Identifier) {
            auto* id = static_cast<IdentifierExpr*>(e);
            if (!id->resolvedDecl || id->resolvedDecl == induction) return false;
            auto it = nameToValue_.find(id->name);
            if (it != nameToValue_.end()) {
                auto* c = dynamic_cast<IRConstant*>(currentFunction_->getValue(it->second));
                if (!c || !c->type.isScalar()) return false;
                if (std::holds_alternative<int32_t>(c->value)) number = std::get<int32_t>(c->value);
                else if (std::holds_alternative<uint32_t>(c->value)) number = std::get<uint32_t>(c->value);
                else if (std::holds_alternative<float>(c->value)) number = std::get<float>(c->value);
                else return false;
            } else {
                // An absent local SSA binding is not permission to fall back by
                // spelling. Only this resolved file-scope declaration qualifies.
                if (!globalDeclarations_.count(id->resolvedDecl)) return false;
                const auto* g = module_->findGlobal(id->name);
                if (!g || g->storage != StorageQualifier::Const || !g->declaredStatic ||
                    !g->type.isScalar()) return false;
                if (scalarType.baseType == IRType::Int32 || scalarType.baseType == IRType::UInt32) {
                    if (g->initialIntValues.size() != 1) return false;
                    number = static_cast<double>(g->initialIntValues[0]);
                } else {
                    if (g->initialValue.size() != 1) return false;
                    number = g->initialValue[0];
                }
            }
            dependencies.insert(id->resolvedDecl);
            watchesGlobal |= module_->findGlobal(id->name) != nullptr;
        } else return false;
        if (!std::isfinite(number) || (number == 0 && std::signbit(number)) ||
            std::trunc(number) != number ||
            number < (unsignedInduction ? 0.0 : double(INT32_MIN)) ||
            number > (unsignedInduction ? double(UINT32_MAX) : double(INT32_MAX))) return false;
        value = static_cast<int64_t>(number);
        return true;
    };

    std::string varName;
    ExprNode* initial = nullptr;
    IRTypeInfo type;
    std::vector<ExprNode*> extraInits;
    ExprNode* chosenInit = nullptr;
    const bool declares = stmt->init->kind == StmtKind::Decl;
    if (declares) {
        auto* d = static_cast<DeclStmt*>(stmt->init.get());
        if (d->declarations.size() != 1 || !d->declarations[0] ||
            d->declarations[0]->kind != DeclKind::Variable) return false;
        auto* v = static_cast<VarDecl*>(d->declarations[0].get());
        varName = v->name; induction = v; initial = v->initializer.get();
        type = getIRType(v->type.get());
    } else if (stmt->init->kind == StmtKind::Expr) {
        // `for (i = 0, j = 2; ...)`: in a COMMA list the induction is the
        // operand the condition tests; the other operands run once with the
        // init (the established compiler accepts this, byte-identical to the statements
        // written out).  buildStmt(init) below builds every operand in order.
        auto* e = static_cast<ExprStmt*>(stmt->init.get())->expr.get();
        std::vector<ExprNode*> initOps;
        flattenComma(e, initOps);
        DeclNode* tested = nullptr;
        if (stmt->condition->kind == ExprKind::Binary) {
            auto* c = static_cast<BinaryExpr*>(stmt->condition.get());
            if (c->left && c->left->kind == ExprKind::Identifier)
                tested = static_cast<IdentifierExpr*>(c->left.get())->resolvedDecl;
        }
        BinaryExpr* chosen = nullptr;
        for (ExprNode* op : initOps) {
            if (!op || op->kind != ExprKind::Binary) continue;
            auto* b = static_cast<BinaryExpr*>(op);
            if (b->op != BinaryOp::Assign || b->left->kind != ExprKind::Identifier) continue;
            auto* id = static_cast<IdentifierExpr*>(b->left.get());
            if (initOps.size() == 1 || id->resolvedDecl == tested) { chosen = b; break; }
        }
        if (!chosen) return false;
        auto* id = static_cast<IdentifierExpr*>(chosen->left.get());
        varName = id->name; induction = id->resolvedDecl; initial = chosen->right.get();
        chosenInit = chosen;
        type = getExprType(id);
        for (ExprNode* op : initOps)
            if (op != chosen) extraInits.push_back(op);
    } else return false;
    if (!induction || !type.isScalar() ||
        (type.baseType != IRType::Int32 && type.baseType != IRType::Float32 &&
         type.baseType != IRType::UInt32)) return false;
    const BaseType declared = declares ? static_cast<VarDecl*>(induction)->type->baseType
        : static_cast<BinaryExpr*>(chosenInit)->left->resolvedType->baseType;
    // An unsigned short or char counts as an int next to an int.
    unsignedInduction = type.baseType == IRType::UInt32 && !isSmallInteger(declared);
    const bool floating = type.baseType == IRType::Float32;
    auto isInduction = [&](ExprNode* e) {
        return e && e->kind == ExprKind::Identifier &&
            static_cast<IdentifierExpr*>(e)->resolvedDecl == induction;
    };
    int64_t first, bound, step;
    if (!constant(initial, first)) return false;
    // for (char i = 257; ...) starts at 1.
    const auto asDeclared = [&](int64_t value, bool fromFloat = false) -> int64_t {
        ConstEvalScalar cut;
        const ConstEvalScalar number = fromFloat ? ConstEvalScalar::fromFloat(static_cast<double>(value))
                                                 : ConstEvalScalar::fromInt(value);
        if (!isSmallInteger(declared) || !convertScalar(number, declared, cut)) return value;
        return cut.kind == ConstEvalScalar::Kind::UInt ? static_cast<int64_t>(cut.u) : static_cast<int64_t>(cut.i);
    };
    first = asDeclared(first, getExprType(initial).baseType == IRType::Float32);
    if (stmt->condition->kind != ExprKind::Binary) return false;
    auto* cond = static_cast<BinaryExpr*>(stmt->condition.get());
    const BinaryOp cmp = cond->op;
    if (cmp != BinaryOp::Less && cmp != BinaryOp::LessEqual && cmp != BinaryOp::Greater &&
        cmp != BinaryOp::GreaterEqual && cmp != BinaryOp::Equal && cmp != BinaryOp::NotEqual) return false;
    if (!isInduction(cond->left.get()) || !constant(cond->right.get(), bound)) return false;
    // `i++, j--`: the operand stepping the induction is the step; the others
    // run after every iteration's body.
    std::vector<ExprNode*> incOps;
    flattenComma(stmt->increment.get(), incOps);
    std::vector<ExprNode*> extraIncrements;
    ExprNode* inc = nullptr;
    for (ExprNode* op : incOps) {
        bool steps = false;
        if (op && op->kind == ExprKind::Unary)
            steps = isInduction(static_cast<UnaryExpr*>(op)->operand.get());
        else if (op && op->kind == ExprKind::Binary)
            steps = isInduction(static_cast<BinaryExpr*>(op)->left.get());
        if (steps && !inc) inc = op;
        else extraIncrements.push_back(op);
    }
    if (!inc) return false;
    // THE SPLIT IS TAKEN ONLY WHEN THE EXTRA PARTS ARE INDEPENDENT of the
    // proof: the trip count is simulated from the induction's start, step and
    // bound before any extra part runs, and the extra increments run after
    // each body with the induction still at that iteration's value.  So an
    // extra part must be a plain write to one other name that neither the
    // induction, the bound, the start nor the step mentions.  A part that
    // fails is refused BY NAME: the established compiler accepts these loops, and the
    // ordinary path could only refuse them later without saying why.
    auto independent = [&](ExprNode* op) -> bool {
        const IdentifierExpr* target = nullptr;
        const auto refuse = [&](const std::string& why) {
            error(stmt->loc, "for-clause comma part " + why +
                             "; static expansion refused (the loop's start, step and bound are "
                             "read before any extra part runs)");
            return false;
        };
        if (!extraPartTarget(op, target))
            return refuse("is not a plain write to one name");
        if (writesIn(op) != 1)
            return refuse("'" + target->name + " = ...' contains a nested write or a call");
        if (isInduction(const_cast<IdentifierExpr*>(target)) || exprMentions(op, induction, varName))
            return refuse("'" + target->name + "' mentions the induction '" + varName + "'");
        if (exprMentions(cond->right.get(), target->resolvedDecl, target->name))
            return refuse("writes '" + target->name + "', which the bound reads");
        if (exprMentions(initial, target->resolvedDecl, target->name))
            return refuse("writes '" + target->name + "', which the induction's start reads");
        if (inc->kind == ExprKind::Binary &&
            exprMentions(static_cast<BinaryExpr*>(inc)->right.get(), target->resolvedDecl, target->name))
            return refuse("writes '" + target->name + "', which the step reads");
        return true;
    };
    for (ExprNode* op : extraInits)
        if (!independent(op)) return false;
    for (ExprNode* op : extraIncrements)
        if (!independent(op)) return false;
    if (inc->kind == ExprKind::Unary) {
        auto* u = static_cast<UnaryExpr*>(inc);
        if (!isInduction(u->operand.get())) return false;
        if (u->op == UnaryOp::PreIncrement || u->op == UnaryOp::PostIncrement) step = 1;
        else if (u->op == UnaryOp::PreDecrement || u->op == UnaryOp::PostDecrement) step = -1;
        else return false;
    } else if (inc->kind == ExprKind::Binary) {
        auto* b = static_cast<BinaryExpr*>(inc);
        if (!isInduction(b->left.get()) || !constant(b->right.get(), step)) return false;
        if (b->op == BinaryOp::SubAssign) step = -step;
        else if (b->op != BinaryOp::AddAssign) return false;
    } else return false;
    if (step == 0) return false;
    // A break or continue of THIS loop is expanded with the loop: each sets
    // a flag, and what it skips is built under that flag
    // (static-loop-early-exit).  The induction's value after a break is the
    // breaking iteration's, which the expansion does not carry, so the loop
    // must declare its own induction; a comma increment would need the
    // guard too and keeps the other paths.
    const bool earlyExit = stmtContainsBreakOrContinue(stmt->body.get());
    if (earlyExit && (!declares || !extraIncrements.empty())) return false;
    // A fragment entry loop closed by one `if (c) break;` already becomes a
    // hardware loop, the shape the established compiler emits for it
    // (tryBuildHardwareLoop); that path keeps it.
    if (earlyExit && inlineStack_.empty() && module_->shaderStage == ShaderStage::Fragment &&
        stmt->body->kind == StmtKind::Block)
    {
        const auto& body = static_cast<BlockStmt*>(stmt->body.get())->statements;
        bool tailOnly = !body.empty() && body.back() && body.back()->kind == StmtKind::If;
        if (tailOnly)
        {
            const auto* last = static_cast<IfStmt*>(body.back().get());
            const StmtNode* then = last->thenBranch.get();
            if (then && then->kind == StmtKind::Block)
            {
                const auto& inner = static_cast<const BlockStmt*>(then)->statements;
                then = inner.size() == 1 ? inner[0].get() : nullptr;
            }
            tailOnly = !last->elseBranch && then && then->kind == StmtKind::Break;
        }
        for (size_t k = 0; tailOnly && k + 1 < body.size(); ++k)
            if (stmtContainsBreakOrContinue(body[k].get())) tailOnly = false;
        if (tailOnly) return false;
    }
    dependencies.insert(induction);
    // A global induction target can also be changed by an otherwise unrelated call.
    watchesGlobal |= !declares && module_->findGlobal(varName) != nullptr;
    if (loopBodyChanges(stmt->body.get(), dependencies, watchesGlobal)) return false;

    const bool floatComparison = floating || getExprType(cond->right.get()).baseType == IRType::Float32;
    auto exact = [&](int64_t value) {
        return value >= (unsignedInduction ? int64_t(0) : int64_t(INT32_MIN)) &&
            value <= (unsignedInduction ? int64_t(UINT32_MAX) : int64_t(INT32_MAX)) &&
            (!floatComparison || static_cast<double>(static_cast<float>(value)) == static_cast<double>(value));
    };
    if (!exact(first) || !exact(bound) || (floating && !exact(step))) return false;
    // An int below zero is a large number next to an unsigned bound.
    const bool unsignedComparison = unsignedInduction || (!floatComparison &&
        getExprType(cond->right.get()).baseType == IRType::UInt32 && !isSmallInteger(cond->right.get()));
    const auto common = commonSmallType(cond->left.get(), cond->right.get());
    if (common) bound = cutToSmall(*common, bound);
    auto test = [&](int64_t value) {
        value = common ? cutToSmall(*common, value) : unsignedComparison ? wrapInteger(value, true) : value;
        switch (cmp) {
        case BinaryOp::Less: return value < bound;
        case BinaryOp::LessEqual: return value <= bound;
        case BinaryOp::Greater: return value > bound;
        case BinaryOp::GreaterEqual: return value >= bound;
        case BinaryOp::Equal: return value == bound;
        case BinaryOp::NotEqual: return value != bound;
        default: return false;
        }
    };
    // OUR resource bound, not the established compiler's body/type-dependent
    // unroll heuristic (hardware-loop-selection). Complete the proof before emitting IR.
    constexpr size_t kMaxUnroll = 64;
    std::vector<int64_t> iterations;
    int64_t final = first;
    while (test(final)) {
        if (iterations.size() == kMaxUnroll) {
            error(stmt->loc, "static loop expansion exceeds 64 iterations; hardware-loop lowering required (static-loop-expansion)");
            return true;
        }
        iterations.push_back(final);
        final += step; // 32-bit operands, so the int64 simulation cannot overflow.
        // Descending unsigned loops are valid until a simulated value underflows.
        if (!exact(final) || asDeclared(final) != final) return false;
    }

    // A large fixed-count fragment loop stays a loop (static-loop-regions):
    // the established compiler expands one only while trips * (body + 1) is
    // at most 150 and emits LOOP {trips, 0, 1} past that, and expanding a
    // noise octave loop costs its whole body once per trip.  The loop may
    // open with one `if (c) break;` and have no other exit.  A loop the
    // hardware path does not take is expanded as before.
    if (keepStaticLoops_ && module_->shaderStage == ShaderStage::Fragment && hardwareLoopDepth_ == 0 &&
        currentFunction_ && currentFunction_->isEntryPoint && declares && extraIncrements.empty() &&
        iterations.size() >= 2)
    {
        IfStmt* headBreak = nullptr;
        bool admitted = !earlyExit;
        if (earlyExit && stmt->body->kind == StmtKind::Block)
        {
            const auto& body = static_cast<BlockStmt*>(stmt->body.get())->statements;
            if (!body.empty() && body.front() && body.front()->kind == StmtKind::If)
            {
                auto* head = static_cast<IfStmt*>(body.front().get());
                const StmtNode* then = head->thenBranch.get();
                if (then && then->kind == StmtKind::Block)
                {
                    const auto& inner = static_cast<const BlockStmt*>(then)->statements;
                    then = inner.size() == 1 ? inner[0].get() : nullptr;
                }
                if (!head->elseBranch && head->condition && then && then->kind == StmtKind::Break)
                    headBreak = head;
            }
            admitted = headBreak != nullptr;
            for (size_t k = 1; admitted && k < body.size(); ++k)
                if (stmtContainsBreakOrContinue(body[k].get())) admitted = false;
        }
        const long cost = loopStmtCost(stmt->body.get(), 0);
        // Indexing by the induction needs the expansion's constant indices.
        if (admitted && stmtHasComputedIndex(stmt->body.get())) admitted = false;
        if (admitted && static_cast<long>(iterations.size()) * (cost + 1) > 150)
        {
            const StaticLoopPlan plan{static_cast<int>(iterations.size()), headBreak};
            if (tryBuildHardwareLoop(stmt, &plan))
            {
                ++staticLoopsKept_;
                return true;
            }
        }
    }

    const ScopeState pre = scope_;
    // The for initializer has its own lexical scope, rather than declaring its
    // name in the enclosing block's declaration set.
    blockDeclared_.emplace_back();
    buildStmt(stmt->init.get());
    auto bind = [&](int64_t value) {
        nameToValue_[varName] = floating ? createConstant(static_cast<float>(value))
            : type.baseType == IRType::UInt32 ? createConstant(static_cast<uint32_t>(value))
                                : createConstant(static_cast<int32_t>(value));
    };
    LoopContext exits{nullptr, nullptr};
    if (earlyExit) {
        const std::string serial = std::to_string(earlyExitCounter_++);
        exits.flagged = true;
        exits.breakFlag = "$break" + serial;
        exits.continueFlag = "$continue" + serial;
        nameToValue_[exits.breakFlag] = createConstant(false);
        loopStack_.push(exits);
    }
    for (int64_t value : iterations) {
        bind(value);
        if (earlyExit) {
            nameToValue_[exits.continueFlag] = createConstant(false);
            buildUnderExitFlags(stmt->body, false);
        }
        else buildStmt(stmt->body.get());
        if (currentBlock_->hasTerminator()) break;
        for (ExprNode* extra : extraIncrements)
            buildExpr(extra);
    }
    if (earlyExit) {
        loopStack_.pop();
        nameToValue_.erase(exits.breakFlag);
        nameToValue_.erase(exits.continueFlag);
    }
    if (!currentBlock_->hasTerminator()) bind(final);
    blockDeclared_.pop_back();
    if (declares) exitBlockBinding(varName, pre);
    return true;
}

// FP-LOOP slice 1 (fp-loop-design.md R2, review R1/R2): a fragment `for` the
// expansion above could not prove becomes a hardware loop REGION in the
// current block - LOOP {255, 0, 1} with the source's condition tested at
// the head of every iteration and a BRK when it fails, the shape the
// established compiler emits for a run-time bound (measured).  Admitted only in the
// canonical shape: `for (i = a | T i = a; i <op> b; ++i | i++ | --i | i--
// | i += c | i -= c)` whose body is straight-line (no if, no nested
// unexpanded loop, no break / continue / return / discard) and writes no
// output, global, out parameter or array element.  Everything else keeps
// the refusal it had.  Every variable the body writes and reads before
// writing in an iteration is carried (LoopCarry .. LoopLatch .. LoopOut);
// one the body writes but never reads first is local to the iteration, and
// reading it after the loop is refused rather than guessed.
bool IRBuilder::tryBuildHardwareLoop(ForStmt* stmt, const StaticLoopPlan* plan)
{
    // Only into the entry (an inlined helper builds there too); a helper's
    // own standalone IR function is never lowered and keeps its old path.
    // VP-CF S3 (VP-CF-DESIGN.md R2): a vertex program takes the same region,
    // lowered to a branch loop (BRA to the exit when the test fails, BRA back
    // at the end) instead of LOOP/BRK.  Its bound has no trip cap.
    const bool vertexLoop = module_->shaderStage == ShaderStage::Vertex;
    if ((module_->shaderStage != ShaderStage::Fragment && !vertexLoop) || hardwareLoopDepth_ > 0 ||
        !currentFunction_ || !currentFunction_->isEntryPoint ||
        !stmt->init || !stmt->condition || !stmt->increment || !stmt->body)
        return false;
    // One `if (c) break;` may close the body (VolumeTextureShaderFp): at that
    // point every carry already holds this iteration's final value, so the
    // exit state IS the latch state - the carries (all but the induction)
    // are written back, then BRK, then the increment.  Any other break or
    // continue keeps the refusal (no predicated exit snapshot yet).
    IfStmt* tailBreak = nullptr;
    if (!plan && stmt->body->kind == StmtKind::Block) {
        auto* blk = static_cast<BlockStmt*>(stmt->body.get());
        if (!blk->statements.empty() && blk->statements.back() &&
            blk->statements.back()->kind == StmtKind::If) {
            auto* last = static_cast<IfStmt*>(blk->statements.back().get());
            StmtNode* then = last->thenBranch.get();
            if (then && then->kind == StmtKind::Block) {
                auto* tb = static_cast<BlockStmt*>(then);
                then = tb->statements.size() == 1 ? tb->statements[0].get() : nullptr;
            }
            if (!last->elseBranch && then && then->kind == StmtKind::Break && last->condition)
                tailBreak = last;
        }
        if (tailBreak)
            for (size_t k = 0; k + 1 < blk->statements.size(); ++k)
                if (stmtContainsBreakOrContinue(blk->statements[k].get())) return false;
    }
    if (!plan && !tailBreak && stmtContainsBreakOrContinue(stmt->body.get()))
        return false;
    if (vertexLoop && tailBreak)
        return false;

    // The induction variable, from the init.
    std::string varName;
    DeclNode* induction = nullptr;
    const bool declares = stmt->init->kind == StmtKind::Decl;
    if (declares) {
        auto* d = static_cast<DeclStmt*>(stmt->init.get());
        if (d->declarations.size() != 1 || !d->declarations[0] ||
            d->declarations[0]->kind != DeclKind::Variable) return false;
        auto* v = static_cast<VarDecl*>(d->declarations[0].get());
        if (!v->initializer) return false;
        varName = v->name; induction = v;
    } else if (stmt->init->kind == StmtKind::Expr) {
        auto* e = static_cast<ExprStmt*>(stmt->init.get())->expr.get();
        if (!e || e->kind != ExprKind::Binary) return false;
        auto* b = static_cast<BinaryExpr*>(e);
        if (b->op != BinaryOp::Assign || b->left->kind != ExprKind::Identifier) return false;
        auto* id = static_cast<IdentifierExpr*>(b->left.get());
        varName = id->name; induction = id->resolvedDecl;
    } else return false;
    if (!induction) return false;
    auto isInduction = [&](ExprNode* e) {
        return e && e->kind == ExprKind::Identifier &&
            static_cast<IdentifierExpr*>(e)->resolvedDecl == induction;
    };
    if (stmt->condition->kind != ExprKind::Binary) return false;
    {
        auto* cond = static_cast<BinaryExpr*>(stmt->condition.get());
        if ((cond->op != BinaryOp::Less && cond->op != BinaryOp::LessEqual &&
             cond->op != BinaryOp::Greater && cond->op != BinaryOp::GreaterEqual) ||
            !isInduction(cond->left.get()))
            return false;
        const IRTypeInfo t = getExprType(cond->left.get());
        if (!t.isScalar() || (t.baseType != IRType::Float32 && t.baseType != IRType::Int32))
            return false;
    }
    {
        auto* inc = stmt->increment.get();
        if (inc->kind == ExprKind::Unary) {
            auto* u = static_cast<UnaryExpr*>(inc);
            if (!isInduction(u->operand.get()) ||
                (u->op != UnaryOp::PreIncrement && u->op != UnaryOp::PostIncrement &&
                 u->op != UnaryOp::PreDecrement && u->op != UnaryOp::PostDecrement))
                return false;
        } else if (inc->kind == ExprKind::Binary) {
            auto* b = static_cast<BinaryExpr*>(inc);
            if (!isInduction(b->left.get()) ||
                (b->op != BinaryOp::AddAssign && b->op != BinaryOp::SubAssign) ||
                !b->right || b->right->kind != ExprKind::Literal)
                return false;
        } else return false;
    }

    // `j < q[i]`: a local array has no element for a run-time index, and in
    // here every local, i as well, is a value of the loop.  Such a loop is
    // worked out round by round.
    if (!plan)
    {
        std::function<bool(const ExprNode*)> readsLocal = [&](const ExprNode* e) -> bool {
            if (!e) return false;
            switch (e->kind)
            {
            case ExprKind::Identifier: return nameToValue_.count(static_cast<const IdentifierExpr*>(e)->name) != 0;
            case ExprKind::Unary: return readsLocal(static_cast<const UnaryExpr*>(e)->operand.get());
            case ExprKind::Cast: return readsLocal(static_cast<const CastExpr*>(e)->operand.get());
            case ExprKind::MemberAccess: return readsLocal(static_cast<const MemberAccessExpr*>(e)->object.get());
            case ExprKind::Binary: return readsLocal(static_cast<const BinaryExpr*>(e)->left.get()) ||
                                          readsLocal(static_cast<const BinaryExpr*>(e)->right.get());
            case ExprKind::Index: return readsLocal(static_cast<const IndexExpr*>(e)->array.get()) ||
                                         readsLocal(static_cast<const IndexExpr*>(e)->index.get());
            default: return false;
            }
        };
        std::function<bool(const ExprNode*)> choosesElement = [&](const ExprNode* e) -> bool {
            if (!e) return false;
            switch (e->kind)
            {
            case ExprKind::Unary: return choosesElement(static_cast<const UnaryExpr*>(e)->operand.get());
            case ExprKind::Cast: return choosesElement(static_cast<const CastExpr*>(e)->operand.get());
            case ExprKind::Binary: return choosesElement(static_cast<const BinaryExpr*>(e)->left.get()) ||
                                          choosesElement(static_cast<const BinaryExpr*>(e)->right.get());
            case ExprKind::Index:
            {
                const auto* element = static_cast<const IndexExpr*>(e);
                std::string key;
                return getExprType(element->array.get()).isArray() && storageKey(element->array.get(), key) &&
                       localArrayValues_.count(key) && readsLocal(element->index.get());
            }
            default: return false;
            }
        };
        if (choosesElement(static_cast<BinaryExpr*>(stmt->condition.get())->right.get())) return false;
    }

    auto refuse = [&](const std::string& why) {
        error(stmt->loc, "hardware loop: " + why + "; refusing (fp-loop slice 1)");
        return true;
    };

    // What a value is: its type, or nothing when nothing defines it (an
    // uninitialised local's declaration id).
    auto valueType = [&](IRValueID id, IRTypeInfo& out) -> bool {
        if (id == InvalidIRValue) return false;
        if (IRValue* v = currentFunction_->getValue(id)) { out = v->type; return true; }
        for (const IRParameter& param : currentFunction_->parameters)
            if (param.valueId == id) { out = param.type; return true; }
        if (id >= IRModule::kGlobalIdBase) return false;
        for (const auto& bp : currentFunction_->blocks)
            if (bp)
                for (const auto& ip : bp->instructions)
                    if (ip && ip->result == id) { out = ip->resultType; return true; }
        return false;
    };
    auto carryable = [](const IRTypeInfo& t) {
        return !t.isMatrix() && !t.isArray() && !isSamplerIRType(t.baseType) &&
               t.baseType != IRType::Void && t.baseType != IRType::Ptr &&
               t.componentCount() >= 1 && t.componentCount() <= 4;
    };

    blockDeclared_.emplace_back();
    const ScopeState outer = scope_;
    buildStmt(stmt->init.get());
    if (hasErrors()) { blockDeclared_.pop_back(); return true; }

    // The hardware compares floats, and there an int below zero is less than
    // any unsigned bound.  With constants the int is converted first, so such
    // a loop is worked out round by round.
    if (auto* cond = static_cast<BinaryExpr*>(stmt->condition.get());
        !plan && getExprType(cond->left.get()).baseType == IRType::Int32 &&
        getExprType(cond->right.get()).baseType == IRType::UInt32 && comparesUnsigned(cond))
    {
        const auto start = nameToValue_.find(varName);
        const auto* first = start == nameToValue_.end() ? nullptr
            : dynamic_cast<const IRConstant*>(currentFunction_->getValue(start->second));
        const auto* number = first ? std::get_if<int32_t>(&first->value) : nullptr;
        // Building the bound here must not have an effect of its own.
        std::function<bool(const ExprNode*)> plain = [&](const ExprNode* e) -> bool {
            if (!e) return false;
            switch (e->kind)
            {
            case ExprKind::Literal: case ExprKind::Identifier: return true;
            case ExprKind::Cast: return plain(static_cast<const CastExpr*>(e)->operand.get());
            case ExprKind::MemberAccess: return plain(static_cast<const MemberAccessExpr*>(e)->object.get());
            case ExprKind::Unary: {
                const auto* u = static_cast<const UnaryExpr*>(e);
                return u->op == UnaryOp::Negate && plain(u->operand.get());
            }
            case ExprKind::Binary: {
                const auto* b = static_cast<const BinaryExpr*>(e);
                return (b->op == BinaryOp::Add || b->op == BinaryOp::Sub || b->op == BinaryOp::Mul ||
                        b->op == BinaryOp::Div || b->op == BinaryOp::Mod) &&
                       plain(b->left.get()) && plain(b->right.get());
            }
            default: return false;
            }
        };
        if (number && *number < 0 && plain(cond->right.get()) &&
            dynamic_cast<const IRConstant*>(currentFunction_->getValue(buildExpr(cond->right.get()))))
        {
            const bool expanded = tryExpandConstantLoop(nullptr, stmt->condition.get(), stmt->increment.get(),
                                                        stmt->body.get(), true);
            blockDeclared_.pop_back();
            if (declares) exitBlockBinding(varName, outer);
            return expanded || refuse("an int below zero next to an unsigned bound");
        }
    }

    IRBasicBlock* const block = currentBlock_;
    const size_t blockCount = currentFunction_->blocks.size();

    // A variable that the body writes and that has the value of a uniform so
    // far, `float4 x = s.p;` or the uniform itself, gets a load of its own.
    std::vector<ExprNode*> written;
    loopBodyChanges(stmt->body.get(), {}, false, [&](ExprNode* e) { written.push_back(e); });
    for (ExprNode* e : written)
    {
        while (e && ((e->kind == ExprKind::MemberAccess && static_cast<MemberAccessExpr*>(e)->isSwizzle) ||
                     (e->kind == ExprKind::Index && !getExprType(static_cast<IndexExpr*>(e)->array.get()).isArray())))
            e = e->kind == ExprKind::Index ? static_cast<IndexExpr*>(e)->array.get()
                                           : static_cast<MemberAccessExpr*>(e)->object.get();
        std::string key;
        if (!e || !storageKey(e, key)) continue;
        const IRGlobal* uniform = nullptr;
        if (const auto bound = nameToValue_.find(key); bound != nameToValue_.end())
        {
            for (const auto& global : module_->globals)
                if (global.valueId == bound->second) uniform = &global;
        }
        else
        {
            const ExprNode* root = e;
            while (root->kind == ExprKind::MemberAccess || root->kind == ExprKind::Index)
                root = root->kind == ExprKind::Index ? static_cast<const IndexExpr*>(root)->array.get()
                                                     : static_cast<const MemberAccessExpr*>(root)->object.get();
            if (root->kind == ExprKind::Identifier &&
                globalDeclarations_.count(static_cast<const IdentifierExpr*>(root)->resolvedDecl))
                uniform = module_->findGlobal(key);
        }
        if (!uniform || uniform->storage != StorageQualifier::Uniform || !carryable(uniform->type)) continue;
        auto load = std::make_unique<IRInstruction>(IROp::LoadUniform, currentFunction_->allocateValueId(), uniform->type);
        load->uniformSource = uniform->valueId;
        load->targetName = uniform->name;
        load->loc = stmt->loc;
        nameToValue_[key] = load->result;
        block->addInstruction(std::move(load));
    }

    // A struct input member is bound at its first use.  One the body writes
    // must be bound BEFORE the loop: it needs a carry to keep the write past
    // the iteration, and it holds the input when no iteration runs.
    std::vector<ExprNode*> writtenMembers;
    loopBodyChanges(stmt->body.get(), {}, false, [&](ExprNode* e) {
        while (e && e->kind == ExprKind::MemberAccess && static_cast<MemberAccessExpr*>(e)->isSwizzle)
            e = static_cast<MemberAccessExpr*>(e)->object.get();
        if (!e || e->kind != ExprKind::MemberAccess) return;
        ExprNode* root = e;
        while (root && root->kind == ExprKind::MemberAccess)
            root = static_cast<MemberAccessExpr*>(root)->object.get();
        if (!root || root->kind != ExprKind::Identifier) return;
        const DeclNode* declaration = static_cast<IdentifierExpr*>(root)->resolvedDecl;
        if (!declaration || declaration->kind != DeclKind::Parameter) return;
        const auto* param = static_cast<const ParamDecl*>(declaration);
        if (param->storage == StorageQualifier::Out || valueStructParams_.count(param) ||
            !getStructFields(param->type.get())) return;
        const IRTypeInfo type = getExprType(e);
        if (type.isVector() || type.isScalar()) writtenMembers.push_back(e);
    });
    // One the entry never reads stays unbound: its carry would keep a dead
    // computation in the loop.
    std::vector<std::string> reads;
    const bool unknownReads = writtenMembers.empty() || !inlineStack_.empty() || !currentFunctionDecl_ ||
        loopBodyChanges(currentFunctionDecl_->body.get(), {}, false, nullptr, [&](ExprNode* e) {
            std::string path;
            while (e->kind == ExprKind::MemberAccess)
            {
                auto* access = static_cast<MemberAccessExpr*>(e);
                if (!access->isSwizzle) path = "." + access->member + path;
                e = access->object.get();
            }
            reads.push_back(static_cast<IdentifierExpr*>(e)->name + path + ".");
        });
    for (ExprNode* member : writtenMembers)
    {
        std::string key;
        if (!storageKey(member, key) || nameToValue_.count(key)) continue;
        const std::string path = key + ".";
        if (unknownReads || std::any_of(reads.begin(), reads.end(), [&](const std::string& read) {
                const size_t n = std::min(read.size(), path.size());
                return read.compare(0, n, path, 0, n) == 0;
            }))
            buildExpr(member);
    }
    if (hasErrors()) { blockDeclared_.pop_back(); return true; }
    const ScopeState pre = scope_;

    // Provisional carries: every carryable bound name.  The ones the body
    // never writes are folded back to their value below.
    struct Carry { std::string name; IRValueID init; IRValueID carry; IRTypeInfo type; };
    std::vector<Carry> carries;
    const size_t carryStart = block->instructions.size();
    std::vector<std::string> names;
    for (const auto& kv : nameToValue_) names.push_back(kv.first);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        const IRValueID v = nameToValue_[name];
        IRTypeInfo t;
        if (loopPoison_.count(v) || !valueType(v, t) || !carryable(t)) continue;
        const IRValueID c = currentFunction_->allocateValueId();
        auto inst = std::make_unique<IRInstruction>(IROp::LoopCarry, c, t);
        inst->addOperand(v);
        block->addInstruction(std::move(inst));
        carries.push_back({name, v, c, t});
        nameToValue_[name] = c;
    }
    const size_t beginIndex = block->instructions.size();
    {
        auto begin = std::make_unique<IRInstruction>(IROp::LoopBegin, InvalidIRValue, IRTypeInfo::Void());
        begin->componentIndex = plan ? plan->trips : 255;
        block->addInstruction(std::move(begin));
    }
    ++hardwareLoopDepth_;
    // The source's own test, before any arm guard joins it: the header
    // checks below judge this compare.
    IRValueID sourceTest = InvalidIRValue;
    if (plan) {
        // The count is the proven trip count, so no header test runs.  A
        // leading `if (c) break;` is the BRK at the head of the iteration:
        // nothing of this iteration is written yet, so the carries hold the
        // previous iteration's values - the state the break leaves.
        if (plan->headBreak) {
            const auto beforeCondition = scope_.fold();
            IRValueID cond = buildExpr(plan->headBreak->condition.get());
            cond = normalizeCondition(plan->headBreak->condition.get(), cond);
            if (hasErrors() || scope_.fold() != beforeCondition) {
                --hardwareLoopDepth_;
                blockDeclared_.pop_back();
                return hasErrors() ? true : refuse("the break condition assigns a variable");
            }
            auto brk = std::make_unique<IRInstruction>(IROp::LoopBreakIf, InvalidIRValue, IRTypeInfo::Void());
            brk->addOperand(cond);
            brk->guardIsNegated = false;  // break where the source condition is TRUE
            block->addInstruction(std::move(brk));
        }
    } else {
        const auto beforeCondition = scope_.fold();
        IRValueID cond = buildExpr(stmt->condition.get());
        cond = normalizeCondition(stmt->condition.get(), cond);
        // The exit test runs before any carry is written back, so a
        // condition that assigns (`i < (n = n - 1)`) would leave the exit
        // without that write: refused (review, LOOP1).
        if (scope_.fold() != beforeCondition) {
            --hardwareLoopDepth_;
            blockDeclared_.pop_back();
            return refuse("the loop condition assigns a variable");
        }
        // A vertex loop under a run-time if runs only where its arms are
        // taken: the arm conditions (defined before the loop) join the test.
        sourceTest = cond;
        if (vertexLoop && !armConditions_.empty()) {
            IRValueID taken = InvalidIRValue;
            for (const auto& [armCond, polarity] : armConditions_) {
                IRValueID term = polarity ? armCond
                    : emitUnaryOp(IROp::LogicalNot, IRTypeInfo::Bool(), armCond, stmt->loc);
                taken = taken == InvalidIRValue ? term
                    : emitInstruction(IROp::LogicalAnd, IRTypeInfo::Bool(), {taken, term}, stmt->loc);
            }
            cond = emitInstruction(IROp::LogicalAnd, IRTypeInfo::Bool(), {cond, taken}, stmt->loc);
        }
        auto brk = std::make_unique<IRInstruction>(IROp::LoopBreakIf, InvalidIRValue, IRTypeInfo::Void());
        brk->addOperand(cond);
        brk->guardIsNegated = true;   // break where the source condition is FALSE
        block->addInstruction(std::move(brk));
    }
    IRValueID tailBreakCond = InvalidIRValue;
    IRValueID inductionAtBreak = InvalidIRValue;
    size_t tailBreakIndex = 0;
    if (plan && plan->headBreak) {
        // The body without its leading break, in the body's own scope.
        auto& statements = static_cast<BlockStmt*>(stmt->body.get())->statements;
        std::unique_ptr<StmtNode> head = std::move(statements.front());
        statements.erase(statements.begin());
        buildStmt(stmt->body.get());
        statements.insert(statements.begin(), std::move(head));
    } else if (!tailBreak) {
        buildStmt(stmt->body.get());
    } else {
        auto* blk = static_cast<BlockStmt*>(stmt->body.get());
        const ScopeState preBody = scope_;
        blockDeclared_.emplace_back();
        for (size_t k = 0; k + 1 < blk->statements.size() && !hasErrors(); ++k)
            buildStmt(blk->statements[k].get());
        bool assigns = false;
        if (!hasErrors() && currentBlock_ == block) {
            const auto beforeBreak = scope_.fold();
            tailBreakCond = buildExpr(tailBreak->condition.get());
            tailBreakCond = normalizeCondition(tailBreak->condition.get(), tailBreakCond);
            assigns = scope_.fold() != beforeBreak;
            tailBreakIndex = block->instructions.size();
        }
        const std::unordered_set<std::string> declared = std::move(blockDeclared_.back());
        blockDeclared_.pop_back();
        for (const auto& n : declared)
            exitBlockBinding(n, preBody);
        const auto ib = nameToValue_.find(varName);
        inductionAtBreak = ib == nameToValue_.end() ? InvalidIRValue : ib->second;
        if (assigns) {
            --hardwareLoopDepth_;
            blockDeclared_.pop_back();
            return refuse("the break condition assigns a variable");
        }
    }
    if (!hasErrors() && currentBlock_ == block && !block->hasTerminator()) {
        // With a proven count the induction only matters where the body
        // reads it: unread, its step is not built and its carry folds away.
        // A read is an operand of a region instruction, or another name the
        // body bound to the induction (`last = i;` builds no instruction and
        // carries the value out of the loop).
        bool inductionRead = !plan;
        if (plan) {
            const auto bound = nameToValue_.find(varName);
            const IRValueID carried = bound == nameToValue_.end() ? InvalidIRValue : bound->second;
            for (size_t i = beginIndex; i < block->instructions.size() && !inductionRead; ++i)
                for (IRValueID op : block->instructions[i]->operands)
                    if (op == carried) { inductionRead = true; break; }
            for (const auto& kv : nameToValue_)
                if (kv.first != varName && kv.second == carried) inductionRead = true;
        }
        if (inductionRead) buildExpr(stmt->increment.get());
    }
    --hardwareLoopDepth_;
    if (hasErrors()) { blockDeclared_.pop_back(); return true; }
    // Effects the region may not have - named first, also in any block the
    // body created, so a discard under an if is refused as a discard.
    std::vector<const IRInstruction*> regionInsts;
    for (size_t i = beginIndex; i < block->instructions.size(); ++i)
        regionInsts.push_back(block->instructions[i].get());
    for (size_t b = blockCount; b < currentFunction_->blocks.size(); ++b)
        if (currentFunction_->blocks[b])
            for (const auto& ip : currentFunction_->blocks[b]->instructions)
                regionInsts.push_back(ip.get());
    for (const IRInstruction* inst : regionInsts) {
        if (inst->op == IROp::Discard || inst->op == IROp::Return ||
            inst->op == IROp::StoreOutput || inst->op == IROp::StoreVarying || inst->op == IROp::Store) {
            blockDeclared_.pop_back();
            return refuse(std::string("the loop body contains '") + irOpToString(inst->op) + "'");
        }
    }
    if (currentBlock_ != block || currentFunction_->blocks.size() != blockCount ||
        block->hasTerminator()) {
        blockDeclared_.pop_back();
        return refuse("the loop body has control flow (an if, a return or a call that branches)");
    }

    for (size_t i = beginIndex; i < block->instructions.size(); ++i) {
        const IRInstruction* inst = block->instructions[i].get();
        switch (inst->op) {
        case IROp::StoreOutput: case IROp::StoreVarying: case IROp::Store:
        case IROp::Discard: case IROp::Return: case IROp::Call: case IROp::Phi:
        case IROp::Branch: case IROp::CondBranch: case IROp::LoopCarry:
        case IROp::LoopBegin: case IROp::LoopLatch: case IROp::LoopEnd: case IROp::LoopOut:
            if (i == beginIndex && inst->op == IROp::LoopBegin) break;
            blockDeclared_.pop_back();
            return refuse(std::string("the loop body contains '") + irOpToString(inst->op) +
                          (inst->targetName.empty() ? "" : " " + inst->targetName) + "'");
        default: break;
        }
    }
    if (scope_.arrays != pre.arrays || scope_.shadowedGlobals != pre.shadowedGlobals ||
        scope_.shadowedGlobalArrays != pre.shadowedGlobalArrays) {
        blockDeclared_.pop_back();
        return refuse("the loop body writes an array element or a file-scope variable");
    }
    auto usedInRegion = [&](IRValueID v) {
        for (size_t i = beginIndex; i < block->instructions.size(); ++i)
            for (IRValueID op : block->instructions[i]->operands)
                if (op == v) return true;
        return false;
    };
    auto replaceInRegion = [&](IRValueID from, IRValueID to) {
        for (size_t i = beginIndex; i < block->instructions.size(); ++i)
            for (IRValueID& op : block->instructions[i]->operands)
                if (op == from) op = to;
    };
    auto writable = [&](const std::string& name) -> std::string {
        const std::string base = name.substr(0, name.find_first_of(".["));
        if (module_->findGlobal(base)) return "a file-scope variable";
        const FunctionDecl* fn = !inlineStack_.empty() ? inlineStack_.back() : currentFunctionDecl_;
        if (fn)
            for (const auto& param : fn->parameters)
                if (param && param->name == base &&
                    (param->storage == StorageQualifier::Out || param->storage == StorageQualifier::InOut))
                    return "an out parameter";
        return "";
    };

    // Names the body bound that were not carried: new names, and names whose
    // pre-loop value nothing defines.  Local to an iteration when the region
    // never reads the pre-loop value; else refused.
    std::vector<std::string> iterationLocal;
    // A uniform member READ in the body (`material.Ks` as a helper argument)
    // leaves a cached binding of its own load: not a write.  So does a struct
    // input member the body only reads.  Such names are
    // dropped after the loop, so a later read loads the uniform again.
    auto isReadCache = [&](const std::string& name, IRValueID v) {
        for (size_t i = beginIndex; i < block->instructions.size(); ++i) {
            const IRInstruction* ip = block->instructions[i].get();
            if (ip->result == v)
                return (ip->op == IROp::LoadUniform && ip->targetName == name) ||
                       (ip->op == IROp::LoadAttribute && !ip->structParamName.empty() &&
                        ip->structParamName + "." + ip->fieldName == name);
        }
        return false;
    };
    std::vector<std::string> readCaches;
    for (const auto& kv : nameToValue_) {
        const auto preIt = pre.names.find(kv.first);
        const bool carried = std::any_of(carries.begin(), carries.end(),
            [&](const Carry& c) { return c.name == kv.first; });
        if (carried || (preIt != pre.names.end() && preIt->second == kv.second)) continue;
        if (preIt == pre.names.end() && isReadCache(kv.first, kv.second)) {
            readCaches.push_back(kv.first);
            continue;
        }
        const std::string what = writable(kv.first);
        if (!what.empty()) {
            blockDeclared_.pop_back();
            return refuse("the loop body writes " + what + " ('" + kv.first + "')");
        }
        if (preIt != pre.names.end() && usedInRegion(preIt->second)) {
            blockDeclared_.pop_back();
            return refuse("'" + kv.first + "' is read in the loop before it is assigned and has no initialiser");
        }
        iterationLocal.push_back(kv.first);
    }

    // Pass 1: the carries the body leaves alone fold back to their value.
    // Every reference to a folded carry - region operands, every name bound
    // to it (`a = b;` binds a to b's carry), every other carry's next value -
    // is canonicalised to that value BEFORE any definition is removed
    // (review, LOOP3).
    std::unordered_map<IRValueID, IRValueID> folded;
    for (const Carry& c : carries) {
        const auto it = nameToValue_.find(c.name);
        const IRValueID next = it == nameToValue_.end() ? InvalidIRValue : it->second;
        if (next == c.carry || next == InvalidIRValue) folded[c.carry] = c.init;
    }
    for (const auto& [carry, init] : folded) replaceInRegion(carry, init);
    if (const auto f = folded.find(tailBreakCond); f != folded.end())
        tailBreakCond = f->second;   // review TAIL3
    for (auto& kv : nameToValue_) {
        const auto f = folded.find(kv.second);
        if (f != folded.end()) kv.second = f->second;
    }

    // Pass 2: keep the rest.
    std::vector<IRValueID> latch;
    std::vector<Carry> kept;
    for (const Carry& c : carries) {
        if (folded.count(c.carry)) continue;
        const IRValueID next = nameToValue_.at(c.name);
        // A file-scope variable with a carry is one like any other.
        const std::string what = writable(c.name);
        if (!what.empty() && !module_->findGlobal(c.name.substr(0, c.name.find_first_of(".[")))) {
            blockDeclared_.pop_back();
            return refuse("the loop body writes " + what + " ('" + c.name + "')");
        }
        // A variable with a value before the loop stays carried even when
        // every iteration writes it before reading it: after the loop it
        // holds the last iteration's value, or its old value when the loop
        // ran no iteration (`a = t / i;` then `return a;`).
        if (c.type.baseType == IRType::Float16 || c.type.elementType == IRType::Float16) {
            blockDeclared_.pop_back();
            return refuse("'" + c.name + "' is a half-precision loop-carried variable");
        }
        IRTypeInfo nt;
        if (!valueType(next, nt) || nt.componentCount() != c.type.componentCount()) {
            blockDeclared_.pop_back();
            return refuse("'" + c.name + "' changes width inside the loop");
        }
        latch.push_back(c.carry);
        latch.push_back(next);
        kept.push_back(c);
    }
    // A CONSTANT trip count is known here: a constant start and a constant
    // bound with the literal step.  LOOP {255} cuts a longer loop short (the
    // established compiler nests a second LOOP for it, not implemented), so more than
    // 255 iterations is refused; a body that also writes the induction makes
    // the count unknowable from the header, refused too when the bound is
    // constant (review, constant fractional 300 / .5).  A planned loop's
    // count is proven by the expansion's own simulation, and its body does
    // not write the induction (loopBodyChanges).
    if (!plan) {
        // Each of start and bound is CONSTANT (evaluated here), RUN-TIME (it
        // reads an input, a uniform, a texture, a carry: the measured
        // LOOP {255} shape) or UNKNOWN (built only from constants through an
        // operation this evaluator does not model).  UNKNOWN is refused: a
        // constant expression the guard cannot evaluate must not reach
        // LOOP {255} unchecked (`i < abs(-300.0)`, review LOOP4).
        enum class Kind { Constant, Runtime, Unknown };
        std::unordered_map<IRValueID, const IRInstruction*> defs;
        for (const auto& bp : currentFunction_->blocks)
            if (bp)
                for (const auto& ip : bp->instructions)
                    if (ip && ip->result != InvalidIRValue) defs[ip->result] = ip.get();
        // Memoised per IR id: a shared constant DAG (`min(k, k)` repeated)
        // would otherwise be walked once per path - exponential work
        // (review LOOP5-DAG).  Each id is classified once.
        std::unordered_map<IRValueID, std::pair<Kind, double>> memo;
        std::function<Kind(IRValueID, double&, int)> classifyOnce;
        auto classify = [&](IRValueID id, double& out, int depth) -> Kind {
            const auto hit = memo.find(id);
            if (hit != memo.end()) { out = hit->second.second; return hit->second.first; }
            double v = 0;
            const Kind k = classifyOnce(id, v, depth);
            memo.emplace(id, std::make_pair(k, v));
            out = v;
            return k;
        };
        classifyOnce = [&](IRValueID id, double& out, int depth) -> Kind {
            if (depth > 64) return Kind::Unknown;
            if (const auto* k = dynamic_cast<const IRConstant*>(currentFunction_->getValue(id))) {
                if (std::holds_alternative<float>(k->value)) { out = std::get<float>(k->value); return Kind::Constant; }
                if (std::holds_alternative<int32_t>(k->value)) { out = std::get<int32_t>(k->value); return Kind::Constant; }
                if (const auto* u = std::get_if<uint32_t>(&k->value); u && *u <= INT32_MAX) { out = *u; return Kind::Constant; }
                // `-1u` and other large bounds are not modelled here, so unknown.
                return Kind::Unknown;
            }
            if (id >= IRModule::kGlobalIdBase) return Kind::Runtime;
            for (const IRParameter& param : currentFunction_->parameters)
                if (param.valueId == id) return Kind::Runtime;
            const auto d = defs.find(id);
            if (d == defs.end()) return Kind::Unknown;
            const IRInstruction* inst = d->second;
            switch (inst->op) {
            case IROp::LoadAttribute: case IROp::LoadUniform: case IROp::LoadVarying:
            case IROp::LoopCarry: case IROp::LoopOut:
            case IROp::TexSample: case IROp::TexSampleLod: case IROp::TexSampleGrad:
            case IROp::TexSampleProj: case IROp::TexSampleBias: case IROp::TexFetch:
                return Kind::Runtime;
            default: break;
            }
            std::vector<double> v(inst->operands.size());
            bool unknown = false;
            for (size_t i = 0; i < inst->operands.size(); ++i) {
                const Kind k = classify(inst->operands[i], v[i], depth + 1);
                if (k == Kind::Runtime) return Kind::Runtime;
                if (k == Kind::Unknown) unknown = true;
            }
            if (unknown || !inst->resultType.isScalar() || inst->resultType.baseType == IRType::UInt32)
                return Kind::Unknown;
            const bool f = inst->resultType.baseType == IRType::Float32;
            auto round = [&](double x) { return f ? static_cast<double>(static_cast<float>(x)) : x; };
            const size_t n = v.size();
            switch (inst->op) {
            case IROp::Neg: if (n != 1) return Kind::Unknown; out = round(-v[0]); return Kind::Constant;
            case IROp::Abs: if (n != 1) return Kind::Unknown; out = round(std::fabs(v[0])); return Kind::Constant;
            case IROp::Floor: if (n != 1) return Kind::Unknown; out = round(std::floor(v[0])); return Kind::Constant;
            case IROp::Ceil: if (n != 1) return Kind::Unknown; out = round(std::ceil(v[0])); return Kind::Constant;
            case IROp::IntToFloat: if (n != 1) return Kind::Unknown; out = round(v[0]); return Kind::Constant;
            case IROp::FloatToInt: if (n != 1) return Kind::Unknown; out = std::trunc(v[0]); return Kind::Constant;
            case IROp::Add: if (n != 2) return Kind::Unknown; out = round(v[0] + v[1]); return Kind::Constant;
            case IROp::Sub: if (n != 2) return Kind::Unknown; out = round(v[0] - v[1]); return Kind::Constant;
            case IROp::Mul: if (n != 2) return Kind::Unknown; out = round(v[0] * v[1]); return Kind::Constant;
            case IROp::Min: if (n != 2) return Kind::Unknown; out = round(std::min(v[0], v[1])); return Kind::Constant;
            case IROp::Max: if (n != 2) return Kind::Unknown; out = round(std::max(v[0], v[1])); return Kind::Constant;
            case IROp::Div:
                if (n != 2 || v[1] == 0) return Kind::Unknown;
                out = f ? round(v[0] / v[1]) : std::trunc(v[0] / v[1]);
                return Kind::Constant;
            default: return Kind::Unknown;
            }
        };
        const Carry* ind = nullptr;
        for (const Carry& c : kept) if (c.name == varName) ind = &c;
        const IRInstruction* test = nullptr;
        for (size_t i = beginIndex; i < block->instructions.size(); ++i)
            if (block->instructions[i]->op == IROp::LoopBreakIf) { test = block->instructions[i].get(); break; }
        const IRInstruction* cmp = nullptr;
        if (test && !test->operands.empty()) {
            const auto d = defs.find(sourceTest != InvalidIRValue ? sourceTest : test->operands[0]);
            if (d != defs.end()) cmp = d->second;
        }
        // The test must read the induction carry, directly or through one
        // type conversion; anything else is not the admitted header.
        auto readsCarry = [&](IRValueID id) {
            if (!ind) return false;
            if (id == ind->carry) return true;
            const auto d = defs.find(id);
            return d != defs.end() && (d->second->op == IROp::IntToFloat || d->second->op == IROp::FloatToInt) &&
                   d->second->operands.size() == 1 && d->second->operands[0] == ind->carry;
        };
        const bool knownCompare = cmp && cmp->operands.size() == 2 &&
            (cmp->op == IROp::CmpLt || cmp->op == IROp::CmpLe || cmp->op == IROp::CmpGt || cmp->op == IROp::CmpGe);
        if (!ind || !knownCompare || !readsCarry(cmp->operands[0])) {
            blockDeclared_.pop_back();
            return refuse("the loop test is not the induction compared with its bound");
        }
        double start = 0, bound = 0;
        const Kind startKind = classify(ind->init, start, 0);
        const Kind boundKind = classify(cmp->operands[1], bound, 0);
        // UNKNOWN stays refused for a vertex loop too: a start or bound this
        // evaluator cannot model (an unsigned wrap, `-1u`) is not lowered
        // on a guess, whatever the trip cap.
        if (startKind == Kind::Unknown || boundKind == Kind::Unknown) {
            blockDeclared_.pop_back();
            return refuse("a loop start or bound built from constants that is not evaluated");
        }
        // Not expanded above, because the bound is a call or an array element.
        if (auto* source = static_cast<BinaryExpr*>(stmt->condition.get());
            startKind == Kind::Constant && start < 0 && boundKind == Kind::Constant &&
            getExprType(source->left.get()).baseType == IRType::Int32 &&
            getExprType(source->right.get()).baseType == IRType::UInt32 && comparesUnsigned(source)) {
            blockDeclared_.pop_back();
            return refuse("an int below zero next to an unsigned bound");
        }
        // A vertex branch loop has no trip cap, but its induction must still
        // advance only by the header's step (VP1: no other write to it).
        if ((startKind == Kind::Constant && boundKind == Kind::Constant) || vertexLoop)
        {
            double step = 1;
            auto* inc = stmt->increment.get();
            if (inc->kind == ExprKind::Unary) {
                const auto op = static_cast<UnaryExpr*>(inc)->op;
                step = (op == UnaryOp::PreDecrement || op == UnaryOp::PostDecrement) ? -1 : 1;
            } else {
                auto* b = static_cast<BinaryExpr*>(inc);
                auto* lit = static_cast<LiteralExpr*>(b->right.get());
                step = lit->literalKind == LiteralExpr::LiteralKind::Int
                    ? static_cast<double>(std::get<int64_t>(lit->value))
                    : lit->literalKind == LiteralExpr::LiteralKind::Float ? std::get<double>(lit->value) : 0.0;
                if (b->op == BinaryOp::SubAssign) step = -step;
            }
            // The induction's next value must be exactly carry +/- step.
            const IRValueID next = nameToValue_.at(ind->name);
            const auto nd = defs.find(next);
            const IRInstruction* nextDef = nd == defs.end() ? nullptr : nd->second;
            const bool plainStep = nextDef && (nextDef->op == IROp::Add || nextDef->op == IROp::Sub) &&
                nextDef->operands.size() == 2 && nextDef->operands[0] == ind->carry;
            if (!plainStep) {
                blockDeclared_.pop_back();
                return refuse(vertexLoop ? "a vertex loop whose body writes its induction variable"
                                         : "a constant-bound loop whose body writes its induction variable");
            }
            const bool floating = ind->type.baseType == IRType::Float32;
            auto holds = [&](double x) {
                switch (cmp->op) {
                case IROp::CmpLt: return x < bound;
                case IROp::CmpLe: return x <= bound;
                case IROp::CmpGt: return x > bound;
                default: return x >= bound;
                }
            };
            // A vertex loop that counts away from its bound would never end.  Below zero
            // next to an unsigned bound it goes on with the signed number, as the
            // established compiler does (for (i = 5; i >= 0u; --i) runs 6 rounds).
            const bool below = cmp->op == IROp::CmpLt || cmp->op == IROp::CmpLe;
            if (startKind == Kind::Constant && boundKind == Kind::Constant && holds(start) &&
                (below ? step <= 0 : step >= 0) && !stmtContainsBreakOrContinue(stmt->body.get())) {
                blockDeclared_.pop_back();
                return refuse("a loop that counts away from its bound");
            }
            double v = floating ? static_cast<float>(start) : start;
            int trips = 0;
            while (!vertexLoop && trips <= 255 && holds(v)) {
                v = floating ? static_cast<double>(static_cast<float>(v + step)) : v + step;
                ++trips;
            }
            if (trips > 255) {
                blockDeclared_.pop_back();
                return refuse("a constant-bound loop of more than 255 iterations (the nested hardware loop is not implemented)");
            }
        }
    }
    // Drop THIS loop's folded carry definitions - only its own provisional
    // ids, never an earlier loop's carries in the same block (review:
    // review, LOOP2).
    {
        auto& insts = block->instructions;
        const auto first = insts.begin() + static_cast<std::ptrdiff_t>(carryStart);
        const auto last = insts.begin() + static_cast<std::ptrdiff_t>(beginIndex);
        const auto keepEnd = std::remove_if(first, last, [&](const std::unique_ptr<IRInstruction>& ip) {
            return ip->op == IROp::LoopCarry && folded.count(ip->result);
        });
        const size_t removed = static_cast<size_t>(last - keepEnd);
        insts.erase(keepEnd, last);
        if (tailBreak) tailBreakIndex -= removed;
    }
    // The tail break: every carry but the induction is written back, then
    // BRK where the condition holds; the induction alone is written back by
    // the final latch, after the increment.
    if (tailBreak) {
        // TAIL2 (review): a body that writes the induction would need
        // that write in the break snapshot and an increment that reads it
        // past the latch.  Refused for this slice.
        const Carry* indCarry = nullptr;
        for (const Carry& kc : kept) if (kc.name == varName) indCarry = &kc;
        if (!indCarry || inductionAtBreak != indCarry->carry) {
            blockDeclared_.pop_back();
            return refuse("a loop with a closing break whose body writes its induction variable");
        }
        std::vector<IRValueID> beforeBreak, induction;
        for (size_t k = 0; k + 1 < latch.size(); k += 2) {
            const Carry* c = nullptr;
            for (const Carry& kc : kept) if (kc.carry == latch[k]) c = &kc;
            auto& dst = (c && c->name == varName) ? induction : beforeBreak;
            dst.push_back(latch[k]);
            dst.push_back(latch[k + 1]);
        }
        latch = induction;
        auto first = std::make_unique<IRInstruction>(IROp::LoopLatch, InvalidIRValue, IRTypeInfo::Void());
        first->operands = beforeBreak;
        // TAIL1 (review): the guard is FROZEN into a fresh value before
        // the latch.  The condition may BE a carry (`if (a) break;` after
        // `a = b`) or read one through a lane alias, and the latch rewrites
        // carry registers before the BRK reads its guard.
        const IRValueID frozen = currentFunction_->allocateValueId();
        auto freeze = std::make_unique<IRInstruction>(IROp::CmpNe, frozen, IRTypeInfo::Bool());
        freeze->addOperand(tailBreakCond);
        freeze->addOperand(createConstant(0.0f));
        auto brk = std::make_unique<IRInstruction>(IROp::LoopBreakIf, InvalidIRValue, IRTypeInfo::Void());
        brk->addOperand(frozen);
        brk->guardIsNegated = false;   // break where the source condition is TRUE
        auto& insts = block->instructions;
        insts.insert(insts.begin() + static_cast<std::ptrdiff_t>(tailBreakIndex), std::move(brk));
        insts.insert(insts.begin() + static_cast<std::ptrdiff_t>(tailBreakIndex), std::move(first));
        insts.insert(insts.begin() + static_cast<std::ptrdiff_t>(tailBreakIndex), std::move(freeze));
    }
    auto latchInst = std::make_unique<IRInstruction>(IROp::LoopLatch, InvalidIRValue, IRTypeInfo::Void());
    latchInst->operands = latch;
    block->addInstruction(std::move(latchInst));
    block->addInstruction(std::make_unique<IRInstruction>(IROp::LoopEnd, InvalidIRValue, IRTypeInfo::Void()));
    for (const Carry& c : kept) {
        const IRValueID out = currentFunction_->allocateValueId();
        auto o = std::make_unique<IRInstruction>(IROp::LoopOut, out, c.type);
        o->addOperand(c.carry);
        block->addInstruction(std::move(o));
        nameToValue_[c.name] = out;
    }
    for (const std::string& name : iterationLocal) {
        const IRValueID poison = currentFunction_->allocateValueId();
        loopPoison_.insert(poison);
        nameToValue_[name] = poison;
    }
    for (const std::string& name : readCaches)
        nameToValue_.erase(name);
    blockDeclared_.pop_back();
    if (declares) exitBlockBinding(varName, outer);
    return true;
}

// The loops the prover above does not recognise (a half counter, `i = i + 2`,
// `for (; i < 3; ...)`, `while`, `do`, two counters): built round by round for
// as long as the condition folds to a constant.  Without that the caller goes
// on to the control-flow graph, whose back edge the lowering refuses, so a
// round built here for nothing never reaches a container.
bool IRBuilder::tryExpandConstantLoop(StmtNode* init, ExprNode* condition, ExprNode* increment,
                                      StmtNode* body, bool testFirst)
{
    if (constantLoopFailed_ || !condition || !body || !currentFunction_ || !currentFunction_->isEntryPoint ||
        hardwareLoopDepth_ > 0 || currentBlock_->hasTerminator() || stmtContainsBreakOrContinue(body))
        return false;
    // A fixed counter saturates below 2 in the established compiler; the
    // folded float does not.
    std::function<bool(const ExprNode*)> mentionsFixed = [&](const ExprNode* e) -> bool {
        if (!e) return false;
        switch (e->kind)
        {
        case ExprKind::Identifier: {
            const DeclNode* d = static_cast<const IdentifierExpr*>(e)->resolvedDecl;
            const auto* v = d && d->kind == DeclKind::Variable ? static_cast<const VarDecl*>(d) : nullptr;
            return v && v->type && v->type->baseType == BaseType::Fixed;
        }
        case ExprKind::Unary: return mentionsFixed(static_cast<const UnaryExpr*>(e)->operand.get());
        case ExprKind::Binary: return mentionsFixed(static_cast<const BinaryExpr*>(e)->left.get()) ||
                                      mentionsFixed(static_cast<const BinaryExpr*>(e)->right.get());
        case ExprKind::Cast: return mentionsFixed(static_cast<const CastExpr*>(e)->operand.get());
        case ExprKind::Index:
            return !e->resolvedType || e->resolvedType->baseType == BaseType::Fixed ||
                   mentionsFixed(static_cast<const IndexExpr*>(e)->index.get());
        case ExprKind::Literal: return false;
        default: return true;   // only plain conditions are expanded
        }
    };
    if (mentionsFixed(condition)) return false;

    // The value of the condition this round, or nothing when an operand is not
    // a constant.  Every operand is built once, so its writes happen once.
    const auto number = [&](IRValueID id, double& out, bool& isFloat) {
        const auto* c = dynamic_cast<const IRConstant*>(currentFunction_->getValue(id));
        if (!c || !c->type.isScalar()) return false;
        isFloat = false;
        if (const auto* f = std::get_if<float>(&c->value)) { out = *f; isFloat = true; }
        else if (const auto* i = std::get_if<int32_t>(&c->value)) out = *i;
        else if (const auto* u = std::get_if<uint32_t>(&c->value)) out = *u;
        else if (const auto* b = std::get_if<bool>(&c->value)) out = *b ? 1 : 0;
        else return false;
        return std::isfinite(out);
    };
    const ScopeState pre = scope_;
    // A half counter with a constant step.  The number of rounds is a quotient,
    // each part of it a half, and not what the rounded counter would give:
    // from 0.5 to below 1.5 in steps of 0.1 are 10 rounds, although the counter
    // is 1.498 after the tenth (measured on 149 loops).  The bound is a half as
    // well, 0.7f too.
    struct HalfCounter { IRValueID left, right; double leftValue, rightValue, step; int tests, rounds; };
    std::unordered_map<const BinaryExpr*, HalfCounter> halfCounters;
    const auto halfCounterTest = [&](const BinaryExpr* e, IRValueID left, IRValueID right, double& l,
                                     double& r) -> std::optional<bool> {
        const auto isHalfVariable = [](const ExprNode* side) {
            return side->kind == ExprKind::Identifier && side->resolvedType &&
                   side->resolvedType->baseType == BaseType::Half;
        };
        const auto half = [](double value) { return static_cast<double>(halfValue(static_cast<float>(value))); };
        if (e->op == BinaryOp::Equal || e->op == BinaryOp::NotEqual ||
            (!isHalfVariable(e->left.get()) && !isHalfVariable(e->right.get())))
            return std::nullopt;
        const auto [at, first] = halfCounters.try_emplace(e);
        HalfCounter& counter = at->second;
        if (first)
        {
            // The half variable can be the bound of a float counter.  Then
            // nothing is rounded.
            const auto stepped = [&](const ExprNode* side) {
                if (!isHalfVariable(side)) return false;
                const DeclNode* variable = static_cast<const IdentifierExpr*>(side)->resolvedDecl;
                return writesTo(increment, variable) || writesTo(body, variable);
            };
            if (!stepped(e->left.get()) && !stepped(e->right.get()))
            {
                counter.tests = -1;
                return std::nullopt;
            }
            l = half(l);
            r = half(r);
            counter = {left, right, l, r, 0, 0, 0};
            if (testFirst) return std::nullopt;
            // do: the first round is behind, count from the value before it.
            const auto before = [&](const ExprNode* side, IRValueID& id, double& value) {
                if (side->kind != ExprKind::Identifier) return;
                const auto at = pre.names.find(static_cast<const IdentifierExpr*>(side)->name);
                bool isFloat = false;
                double was = 0;
                if (at == pre.names.end() || !number(at->second, was, isFloat)) return;
                id = at->second;
                value = half(was);
            };
            before(e->left.get(), counter.left, counter.leftValue);
            before(e->right.get(), counter.right, counter.rightValue);
        }
        if (counter.tests < 0) return std::nullopt;     // no constant step
        const auto step = [&](IRValueID now, IRValueID before) {
            const auto sum = halfSums_.find(now);
            if (sum == halfSums_.end()) return 0.0;
            if (sum->second.left == before) return sum->second.difference ? -sum->second.rightValue : sum->second.rightValue;
            return sum->second.right == before && !sum->second.difference ? sum->second.leftValue : 0.0;
        };
        const double leftStep = step(left, counter.left), rightStep = step(right, counter.right);
        const bool onLeft = leftStep != 0;
        const double moved = onLeft ? leftStep : rightStep;
        const double start = onLeft ? counter.leftValue : counter.rightValue;
        const double bound = onLeft ? counter.rightValue : counter.leftValue;
        const bool upward = (e->op == BinaryOp::Less || e->op == BinaryOp::LessEqual) == onLeft;
        const bool counted = (leftStep != 0) != (rightStep != 0) && half(onLeft ? r : l) == bound &&
                             (moved > 0) == upward && (counter.tests == 0 || counter.step == moved);
        if (!counted)
        {
            counter.tests = -1;
            return std::nullopt;
        }
        if (counter.tests == 0)
        {
            const double quotient = std::ceil(half(half(bound - start) / moved));
            if (!(quotient >= 0 && quotient < 65536)) { counter.tests = -1; return std::nullopt; }
            counter.step = moved;
            counter.rounds = static_cast<int>(quotient);
            const bool inclusive = e->op == BinaryOp::LessEqual || e->op == BinaryOp::GreaterEqual;
            if (inclusive && half(start + half(moved * quotient)) == bound) ++counter.rounds;
        }
        counter.left = left;
        counter.right = right;
        return ++counter.tests < counter.rounds;
    };
    std::function<std::optional<bool>(ExprNode*)> evaluate = [&](ExprNode* e) -> std::optional<bool> {
        if (e->kind == ExprKind::Unary && static_cast<UnaryExpr*>(e)->op == UnaryOp::LogicalNot)
        {
            const auto v = evaluate(static_cast<UnaryExpr*>(e)->operand.get());
            return v ? std::optional<bool>(!*v) : std::nullopt;
        }
        double l = 0, r = 0;
        bool lf = false, rf = false;
        auto* b = e->kind == ExprKind::Binary ? static_cast<BinaryExpr*>(e) : nullptr;
        if (b && (b->op == BinaryOp::LogicalAnd || b->op == BinaryOp::LogicalOr))
        {
            const auto x = evaluate(b->left.get()), y = evaluate(b->right.get());
            if (!x || !y) return std::nullopt;
            return b->op == BinaryOp::LogicalAnd ? *x && *y : *x || *y;
        }
        if (b && (b->op == BinaryOp::Less || b->op == BinaryOp::LessEqual || b->op == BinaryOp::Greater ||
                  b->op == BinaryOp::GreaterEqual || b->op == BinaryOp::Equal || b->op == BinaryOp::NotEqual))
        {
            const IRValueID left = buildExpr(b->left.get());
            const bool known = number(left, l, lf);
            const IRValueID right = buildExpr(b->right.get());
            if (!number(right, r, rf) || !known) return std::nullopt;
            if (const auto again = halfCounterTest(b, left, right, l, r)) return *again;
            // The declared types decide: an int is converted to unsigned next to
            // an unsigned int.  With a float, the values compare as they are: a
            // whole number in a float is exact, 16777217 is not 16777216.
            const IRType lt = getExprType(b->left.get()).baseType, rt = getExprType(b->right.get()).baseType;
            const auto isFloat = [](IRType t) { return t == IRType::Float32 || t == IRType::Float16; };
            const auto natural = [](IRType t, const std::unique_ptr<ExprNode>& side) { return t == IRType::UInt32 && !isSmallInteger(side.get()); };
            if (const auto common = commonSmallType(b->left.get(), b->right.get()); common && !lf && !rf)
            {
                l = static_cast<double>(cutToSmall(*common, static_cast<int64_t>(l)));
                r = static_cast<double>(cutToSmall(*common, static_cast<int64_t>(r)));
            }
            else if (!lf && !rf && !isFloat(lt) && !isFloat(rt) && (natural(lt, b->left) || natural(rt, b->right)))
            {
                l = static_cast<uint32_t>(static_cast<int64_t>(l));
                r = static_cast<uint32_t>(static_cast<int64_t>(r));
            }
            switch (b->op)
            {
            case BinaryOp::Less:         return l < r;
            case BinaryOp::LessEqual:    return l <= r;
            case BinaryOp::Greater:      return l > r;
            case BinaryOp::GreaterEqual: return l >= r;
            case BinaryOp::Equal:        return l == r;
            default:                     return l != r;
            }
        }
        if (!number(buildExpr(e), l, lf)) return std::nullopt;
        return l != 0;
    };

    blockDeclared_.emplace_back();
    std::vector<std::string> declared;
    if (init)
    {
        if (init->kind == StmtKind::Decl)
            for (const auto& d : static_cast<DeclStmt*>(init)->declarations)
                if (d) declared.push_back(d->name);
        buildStmt(init);
    }
    constexpr int kMaxRounds = 64;
    bool proven = false;
    ++constantLoopDepth_;
    for (int round = 0; !hasErrors(); ++round)
    {
        if (testFirst || round > 0)
        {
            const std::optional<bool> again = evaluate(condition);
            if (!again) break;
            if (!*again) { proven = true; break; }
        }
        if (round == kMaxRounds) break;
        buildStmt(body);
        if (currentBlock_->hasTerminator()) { proven = true; break; }
        if (increment) buildExpr(increment);
    }
    --constantLoopDepth_;
    blockDeclared_.pop_back();
    for (const std::string& name : declared)
        exitBlockBinding(name, pre);
    constantLoopFailed_ = !proven;
    return proven;
}

void IRBuilder::buildForStmt(ForStmt* stmt)
{
    // Proven static loops expand within our resource bound. The established compiler's
    // choice between expansion and a hardware loop also depends on body cost;
    // we preserve values without claiming the same instruction shape.
    if (tryUnrollStaticFor(stmt)) return;
    if (tryBuildHardwareLoop(stmt)) return;
    if (tryExpandConstantLoop(stmt->init.get(), stmt->condition.get(), stmt->increment.get(),
                              stmt->body.get(), true)) return;

    // Inlining supports proven expansion only. Falling through to a CFG here
    // would admit loop-carried bindings the inliner cannot yet preserve.
    if (!inlineStack_.empty()) {
        error(stmt->loc, "cannot inline user function '" + inlineStack_.back()->name +
              "': unproven for-loop; hardware-loop lowering required (static-loop-expansion)");
        return;
    }

    // Build initializer
    if (stmt->init)
    {
        buildStmt(stmt->init.get());
    }

    // Create blocks
    IRBasicBlock* condBlock = currentFunction_->createBlock(makeLabel("for.cond"));
    IRBasicBlock* bodyBlock = currentFunction_->createBlock(makeLabel("for.body"));
    IRBasicBlock* incBlock = currentFunction_->createBlock(makeLabel("for.inc"));
    IRBasicBlock* endBlock = currentFunction_->createBlock(makeLabel("for.end"));

    // Push loop context
    loopStack_.push({incBlock, endBlock});

    // Jump to condition
    emitBranch(condBlock);

    // Build condition
    currentBlock_ = condBlock;
    if (stmt->condition)
    {
        IRValueID condValue = buildExpr(stmt->condition.get());
        condValue = normalizeCondition(stmt->condition.get(), condValue);
        emitCondBranch(condValue, bodyBlock, endBlock);
    }
    else
    {
        // No condition = infinite loop
        emitBranch(bodyBlock);
    }

    // Build body
    currentBlock_ = bodyBlock;
    buildStmt(stmt->body.get());
    if (!currentBlock_->hasTerminator())
    {
        emitBranch(incBlock);
    }

    // Build increment
    currentBlock_ = incBlock;
    if (stmt->increment)
    {
        buildExpr(stmt->increment.get());
    }
    emitBranch(condBlock);

    // Pop loop context
    loopStack_.pop();

    // Continue from end block
    currentBlock_ = endBlock;
}

void IRBuilder::buildWhileStmt(WhileStmt* stmt)
{
    if (tryExpandConstantLoop(nullptr, stmt->condition.get(), nullptr, stmt->body.get(), true)) return;
    if (!inlineStack_.empty()) {
        error(stmt->loc, "cannot inline user function '" + inlineStack_.back()->name +
              "': a loop whose condition is not a constant (static-loop-expansion)");
        return;
    }

    // Create blocks
    IRBasicBlock* condBlock = currentFunction_->createBlock(makeLabel("while.cond"));
    IRBasicBlock* bodyBlock = currentFunction_->createBlock(makeLabel("while.body"));
    IRBasicBlock* endBlock = currentFunction_->createBlock(makeLabel("while.end"));

    // Push loop context
    loopStack_.push({condBlock, endBlock});

    // Jump to condition
    emitBranch(condBlock);

    // Build condition
    currentBlock_ = condBlock;
    IRValueID condValue = buildExpr(stmt->condition.get());
    condValue = normalizeCondition(stmt->condition.get(), condValue);
    emitCondBranch(condValue, bodyBlock, endBlock);

    // Build body
    currentBlock_ = bodyBlock;
    buildStmt(stmt->body.get());
    if (!currentBlock_->hasTerminator())
    {
        emitBranch(condBlock);
    }

    // Pop loop context
    loopStack_.pop();

    // Continue from end block
    currentBlock_ = endBlock;
}

void IRBuilder::buildDoWhileStmt(DoWhileStmt* stmt)
{
    if (tryExpandConstantLoop(nullptr, stmt->condition.get(), nullptr, stmt->body.get(), false)) return;
    if (!inlineStack_.empty()) {
        error(stmt->loc, "cannot inline user function '" + inlineStack_.back()->name +
              "': a loop whose condition is not a constant (static-loop-expansion)");
        return;
    }

    // Create blocks
    IRBasicBlock* bodyBlock = currentFunction_->createBlock(makeLabel("dowhile.body"));
    IRBasicBlock* condBlock = currentFunction_->createBlock(makeLabel("dowhile.cond"));
    IRBasicBlock* endBlock = currentFunction_->createBlock(makeLabel("dowhile.end"));

    // Push loop context
    loopStack_.push({condBlock, endBlock});

    // Jump to body
    emitBranch(bodyBlock);

    // Build body
    currentBlock_ = bodyBlock;
    buildStmt(stmt->body.get());
    if (!currentBlock_->hasTerminator())
    {
        emitBranch(condBlock);
    }

    // Build condition
    currentBlock_ = condBlock;
    IRValueID condValue = buildExpr(stmt->condition.get());
    condValue = normalizeCondition(stmt->condition.get(), condValue);
    emitCondBranch(condValue, bodyBlock, endBlock);

    // Pop loop context
    loopStack_.pop();

    // Continue from end block
    currentBlock_ = endBlock;
}

void IRBuilder::buildSwitchStmt(SwitchStmt* stmt)
{
    // Switch statements in shaders are relatively rare and complex to lower properly.
    // For now, we emit the switch expression and body as-is, treating it like a block.
    // TODO: Implement proper switch lowering with case value matching

    IRValueID switchValue = buildExpr(stmt->expr.get());
    (void)switchValue;  // Value would be used for case matching

    IRBasicBlock* endBlock = currentFunction_->createBlock(makeLabel("switch.end"));

    // Push loop context (for break)
    loopStack_.push({nullptr, endBlock});

    // For now, just build the body block directly
    // This won't handle case labels correctly, but allows basic compilation
    if (stmt->body)
    {
        buildBlockStmt(stmt->body.get());
    }

    // Pop loop context
    loopStack_.pop();

    // Branch to end if not already terminated
    if (!currentBlock_->hasTerminator())
    {
        emitBranch(endBlock);
    }

    // Continue from end block
    currentBlock_ = endBlock;
}

// Canonicalise a CONFIRMED vector-swizzle component to its xyzw spelling so
// `.rgb` and `.xyz` (and `.stp`) compose the SAME nameToValue_ key: a field
// written under one spelling and read or overwritten under another sees one
// key, and the map holds the last write by construction, using whatever
// branch/inline snapshot machinery the map already has (the branch control
// proves that path rather than assuming it).  Call this ONLY for a confirmed
// swizzle (MemberAccessExpr::isSwizzle); a real struct field named "rgb" or
// "a" keeps its own key, so two members never merge (struct-member-lvalue-swizzle).
//
// Only the LOWERCASE rgba/stpq spellings are mapped - the ones the established compiler
// treats as equivalent to xyzw (measured: it accepts .rgb and .xyz alike).
// An UPPERCASE output swizzle (.XYZ) is left unchanged: the established compiler rejects
// it with C1048 "invalid character in swizzle", and our compiler also refuses
// it, unchanged by this slice; that our validator accepts the uppercase
// spelling at all is a separate upstream divergence (uppercase-swizzle-acceptance).
static std::string canonicalizeSwizzleKey(const std::string& member)
{
    std::string out;
    out.reserve(member.size());
    for (char c : member)
    {
        switch (c)
        {
            case 'r': case 's': out += 'x'; break;
            case 'g': case 't': out += 'y'; break;
            case 'b': case 'p': out += 'z'; break;
            case 'a': case 'q': out += 'w'; break;
            default:            out += c;   break; // x/y/z/w and uppercase kept
        }
    }
    return out;
}

void IRBuilder::buildReturnStmt(ReturnStmt* stmt)
{
    if (stmt->value)
    {
        // For struct returns of a local variable (`return OUT;` where
        // `OUT` is a stack-temp struct populated by member assignments),
        // the StoreOutput emits are deferred to here so the outputs
        // land in struct-field declaration order — matching the
        // established compiler's parameter-table ordering.  Source
        // statement order would otherwise leak through and reorder
        // the synthetic output entries.
        TypeNode* structType = nullptr;
        std::string baseName;
        if (stmt->value->kind == ExprKind::Identifier)
        {
            auto* retIdent = static_cast<IdentifierExpr*>(stmt->value.get());
            if (retIdent->resolvedDecl &&
                retIdent->resolvedDecl->kind == DeclKind::Variable)
            {
                auto* vd = static_cast<VarDecl*>(retIdent->resolvedDecl);
                if (vd->type && vd->type->baseType == BaseType::Struct)
                {
                    structType = vd->type.get();
                    baseName   = retIdent->name;
                }
            }
        }

        // An entry point that returns a struct through a user-function call
        // (`return shade(v);`) has no local to read the fields from.  The
        // call is given a destination name exactly as a struct local's
        // initialiser is (`Out r = shade(v); return r;`), and the fields the
        // inliner installs under it are stored like any returned local's.
        // Without this the entry point stored no output at all and still
        // compiled: the program never wrote its colour.
        const bool entryStructReturn = !structType && currentFunctionDecl_ &&
            currentFunction_->isEntryPoint && inlineStack_.empty() &&
            currentFunctionDecl_->returnType &&
            getStructFields(currentFunctionDecl_->returnType.get()) != nullptr;
        const CallExpr* returnedCall = entryStructReturn && stmt->value->kind == ExprKind::Call
            ? static_cast<const CallExpr*>(stmt->value.get()) : nullptr;
        static const char* const kEntryReturnName = "$entry.return";
        if (returnedCall)
            structReturnDest_[returnedCall] = kEntryReturnName;

        IRValueID retValue = buildExpr(stmt->value.get());
        if (returnedCall)
        {
            const bool installed = structReturnInstalled_.count(returnedCall) != 0;
            structReturnDest_.erase(returnedCall);
            structReturnInstalled_.erase(returnedCall);
            if (installed)
            {
                structType = currentFunctionDecl_->returnType.get();
                baseName   = kEntryReturnName;
            }
        }
        if (entryStructReturn && !structType)
        {
            // Any other struct-valued return expression (a call whose result
            // the inliner could not hand over, a constructor, a ternary):
            // refuse instead of emitting a program with no outputs.
            error(stmt->loc, "entry-struct-return: the entry point returns a struct that is not a "
                             "local variable or a single user-function result; assign it to a local "
                             "and return the local");
            return;
        }
        if (currentFunctionDecl_)
            retValue = narrowToScalar(currentFunctionDecl_->returnType.get(), stmt->value.get(), retValue);
        // `return (int)a.x;` as a float4: the number is in one lane only.  A
        // constant fills them all as it is.
        if (const IRTypeInfo from = getExprType(stmt->value.get()), to = currentFunction_->returnType;
            retValue != InvalidIRValue && currentFunction_->isEntryPoint && inlineStack_.empty() && from.isScalar() &&
            (from.baseType == IRType::Int32 || from.baseType == IRType::UInt32) && to.isVector() && !to.isArray() &&
            !dynamic_cast<IRConstant*>(currentFunction_->getValue(retValue)))
            retValue = emitScalarVectorBroadcast(from, to, retValue, stmt->loc);

        // Non-struct return with a semantic on the return type itself
        // (e.g. `float4 main(...) : COLOR { return color; }`) — emit a
        // StoreOutput keyed off the function's return semantic.  The
        // entry-point parameter path covers the `out`-keyword shape;
        // this covers the value-return shape.
        if (!structType && currentFunctionDecl_ &&
            !currentFunctionDecl_->returnSemantic.isEmpty() &&
            currentFunction_->isEntryPoint)
        {
            const Semantic& sem = currentFunctionDecl_->returnSemantic;
            auto inst = std::make_unique<IRInstruction>(IROp::StoreOutput,
                InvalidIRValue, currentFunction_->returnType);
            inst->addOperand(retValue);
            inst->semanticName    = sem.name;
            inst->rawSemanticName = sem.rawName;
            inst->bracketText     = sem.bracket;
            inst->semanticIndex   = sem.index;
            currentBlock_->addInstruction(std::move(inst));
        }

        if (structType)
        {
            auto emitStructOutputs = [&](auto& self,
                                         const std::string& keyPrefix,
                                         const std::string& pathPrefix,
                                         TypeNode* sType) -> void {
                const std::vector<StructField>* fields = getStructFields(sType);
                if (!fields) return;

                for (const auto& field : *fields)
                {
                    const std::string fieldKey = keyPrefix + "." + field.name;
                    const std::string fieldPath = pathPrefix.empty() ? field.name : (pathPrefix + "." + field.name);

                    Semantic sem = field.semantic;
                    if (sem.isEmpty())
                    {
                        if (field.type && field.type->baseType == BaseType::Struct)
                        {
                            self(self, fieldKey, fieldPath, field.type.get());
                            continue;
                        }
                        if (!currentFunction_->isEntryPoint || !field.type) continue;
                        // A semantic-less member is still an output: a
                        // written one takes the lowest TEXCOORD (vertex) or
                        // COLOR (fragment) index no member claims explicitly,
                        // in declaration order; an unwritten one is declared
                        // with no resource and takes no index (measured: a,
                        // b:TEXCOORD1, c, d unwritten, e -> TEXCOORD0, 1, 2,
                        // none, 3; x, c:COLOR0, y unwritten, z:COLOR1, w ->
                        // COLOR2, 0, none, 1, 3).  These stores were dropped,
                        // so the program never wrote the varying the next
                        // stage reads.
                        const bool vertex = module_->shaderStage == ShaderStage::Vertex;
                        const IRTypeInfo memberType = getIRType(field.type.get());
                        bool written = false;
                        if (auto w = nameToValue_.find(fieldKey); w != nameToValue_.end())
                            written = !undefinedFieldBases_.count(w->second);
                        const std::string partPrefix = fieldKey + ".";
                        for (const auto& kv : nameToValue_)
                            if (kv.first.compare(0, partPrefix.size(), partPrefix) == 0) written = true;
                        if (memberType.isArray() || (memberType.isMatrix() && !vertex))
                        {
                            if (written)
                                error(stmt->loc, "output member '" + fieldPath + "' has no semantic and is an "
                                      "array or matrix; implicit output binding is not implemented for it "
                                      "(implicit-output-binding), refusing rather than dropping the write");
                            continue;
                        }
                        if (!written)
                        {
                            // Declared only as a direct member of the returned
                            // struct; an unwritten one inside a nested struct
                            // has no record (measured: main.i.untouched_leaf).
                            if (!pathPrefix.empty()) continue;
                            const bool known = std::any_of(
                                currentFunction_->unwrittenImplicitOutputs.begin(),
                                currentFunction_->unwrittenImplicitOutputs.end(),
                                [&](const IRParameter& o) { return o.name == fieldPath; });
                            if (!known)
                            {
                                IRParameter declared{};
                                declared.name = fieldPath;
                                declared.type = memberType;
                                declared.storage = StorageQualifier::Out;
                                currentFunction_->unwrittenImplicitOutputs.push_back(declared);
                            }
                            continue;
                        }
                        const char* family = vertex ? "TEXCOORD" : "COLOR";
                        auto slot = implicitOutputIndex_.find(fieldPath);
                        if (slot == implicitOutputIndex_.end())
                        {
                            std::set<int> claimed;
                            for (const auto& output : currentFunction_->returnOutputs)
                            {
                                std::string s = output.semanticName;
                                std::transform(s.begin(), s.end(), s.begin(),
                                    [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                                if (vertex ? (s == "TEXCOORD" || s == "TEX") : (s == "COLOR" || s == "COL"))
                                {
                                    const int count = (output.type.isMatrix() && !output.type.isArray())
                                        ? std::max(1, output.type.matrixRows) : 1;
                                    for (int k = 0; k < count; ++k) claimed.insert(output.semanticIndex + k);
                                }
                            }
                            // An explicit out/inout ENTRY PARAMETER claims its
                            // index too, members of an out struct included
                            // (measured: `out float4 explicitTc : TEXCOORD0`
                            // moves a semantic-less returned member to TEXCOORD1;
                            // they collided on TEXCOORD0 - review).
                            // An array claims every element's index (measured:
                            // out float4 t[2] : TEXCOORD0 holds 0 and 1, and the
                            // member goes to TEXCOORD2 - review).
                            const auto claimSemantic = [&](const Semantic& s, TypeNode* t) {
                                if (s.isEmpty()) return;
                                std::string u = s.name;
                                std::transform(u.begin(), u.end(), u.begin(),
                                    [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                                if (!(vertex ? (u == "TEXCOORD" || u == "TEX") : (u == "COLOR" || u == "COL")))
                                    return;
                                const IRTypeInfo claimedType = t ? getIRType(t) : IRTypeInfo{};
                                const int count = (claimedType.isMatrix() && !claimedType.isArray())
                                    ? std::max(1, claimedType.matrixRows)
                                    : (claimedType.isArray() && !claimedType.isMatrix() ? claimedType.arraySize : 1);
                                for (int k = 0; k < count; ++k) claimed.insert(s.index + k);
                            };
                            const auto claimMembers = [&](auto& self, TypeNode* t) -> void {
                                if (const auto* members = getStructFields(t))
                                    for (const auto& m : *members)
                                    {
                                        claimSemantic(m.semantic, m.type.get());
                                        if (m.semantic.isEmpty()) self(self, m.type.get());
                                    }
                            };
                            if (currentFunctionDecl_)
                                for (const auto& param : currentFunctionDecl_->parameters)
                                {
                                    if (!param || (param->storage != StorageQualifier::Out &&
                                                   param->storage != StorageQualifier::InOut)) continue;
                                    claimSemantic(param->semantic, param->type.get());
                                    if (param->semantic.isEmpty()) claimMembers(claimMembers, param->type.get());
                                }
                            const IRTypeInfo fieldIRType = field.type ? getIRType(field.type.get()) : IRTypeInfo{};
                            if (fieldIRType.isArray() || (fieldIRType.isMatrix() && !vertex))
                            {
                                error(stmt->loc, "output '" + fieldPath + "' has no semantic and is an array or matrix; implicit output "
                                      "binding is not implemented for it (implicit-output-binding), refusing rather than dropping the write");
                                continue;
                            }
                            const int count = fieldIRType.isMatrix() ? std::max(1, fieldIRType.matrixRows) : 1;
                            for (const auto& kv : implicitOutputIndex_)
                                for (int k = 0; k < kv.second.second; ++k)
                                    claimed.insert(kv.second.first + k);
                            int next = nextProvisionalOutputIndex_;
                            while ([&] {
                                for (int k = 0; k < count; ++k)
                                    if (claimed.count(next + k)) return true;
                                return false;
                            }()) ++next;
                            for (int k = 0; k < count; ++k) claimed.insert(next + k);
                            nextProvisionalOutputIndex_ = next + count;
                            slot = implicitOutputIndex_.emplace(fieldPath, std::make_pair(next, count)).first;
                        }
                        sem.name = family;
                        sem.index = slot->second.first;
                        sem.rawName = family + std::to_string(slot->second.first);
                        sem.inferred = true;
                    }

                    if (field.type && field.type->baseType == BaseType::Struct)
                    {
                        continue;
                    }

                    // Each written element owns one output semantic. The
                    // declaration records remain present for unwritten
                    // elements, but there is no write and no invented zero.
                    if (field.type && getIRType(field.type.get()).isArray() &&
                        localArrayValues_.count(fieldKey))
                    {
                        const auto& elements = localArrayValues_.at(fieldKey);
                        IRTypeInfo elementType = getIRType(field.type.get());
                        if (elementType.isMatrix())
                        {
                            error(stmt->loc, "matrix-array output emission is not supported (member-array-storage)");
                            continue;
                        }
                        elementType.arraySize = 0;
                        for (size_t i = 0; i < elements.size(); ++i)
                        {
                            if (elements[i] == InvalidIRValue) continue;
                            auto output = std::make_unique<IRInstruction>(IROp::StoreOutput,
                                InvalidIRValue, elementType);
                            output->addOperand(elements[i]);
                            output->semanticName = field.semantic.name;
                            output->rawSemanticName = field.semantic.rawName;
                            output->bracketText = field.semantic.bracket;
                            output->inferredSemantic = field.semantic.inferred;
                            output->semanticIndex = field.semantic.index + static_cast<int>(i);
                            output->fieldName = fieldPath + "[" + std::to_string(i) + "]";
                            currentBlock_->addInstruction(std::move(output));
                        }
                        continue;
                    }

                    auto it = nameToValue_.find(fieldKey);
                    IRValueID fieldValue = InvalidIRValue;
                    if (it != nameToValue_.end())
                    {
                        fieldValue = it->second;
                        // Declaring a field makes it an lvalue, not an output
                        // write. Only an assignment replaces its undefined base.
                        if (undefinedFieldBases_.count(fieldValue)) continue;
                        std::fprintf(stderr,
                                     "[ir_builder] return field %s direct -> %%%u\n",
                                     fieldKey.c_str(),
                                     static_cast<unsigned>(fieldValue));
                    }
                    else
                    {
                        // Split struct-member writes such as
                        // `OUT.color.xyz = ...; OUT.color.w = 1;` keep
                        // their fully-qualified partial keys in
                        // `nameToValue_`.  Recompose the parent field
                        // here so `return OUT;` still emits a real
                        // StoreOutput for the whole struct member.
                        //
                        // We only need the vec4 case today; the
                        // ShadowMapping fragment shader writes
                        // `OUT.color.xyz` + `OUT.color.w`.
                        if (field.type && field.type->baseType == BaseType::Float &&
                            field.type->vectorSize == 4)
                        {
                            auto xyzIt = nameToValue_.find(fieldKey + ".xyz");
                            auto wIt   = nameToValue_.find(fieldKey + ".w");
                            if (xyzIt != nameToValue_.end() &&
                                wIt != nameToValue_.end())
                            {
                                IRValueID xyzValue = xyzIt->second;
                                if (auto aliasIt = identityPrefixSwizzleBase_.find(xyzValue);
                                    aliasIt != identityPrefixSwizzleBase_.end())
                                {
                                    std::fprintf(stderr,
                                                 "[ir_builder] unwrap %s.xyz alias %%%u -> %%%u\n",
                                                 fieldKey.c_str(),
                                                 static_cast<unsigned>(xyzValue),
                                                 static_cast<unsigned>(aliasIt->second));
                                    xyzValue = aliasIt->second;
                                }
                                IRTypeInfo fieldTy = getIRType(field.type.get());
                                // Keep the contiguous xyz producer as the
                                // base vector and layer the w=1 override as a
                                // single VecInsert.  This preserves the
                                // producer chain that the NV40 emitter can
                                // lower byte-exactly (`mul` → `mov w=1`),
                                // instead of forcing a synthetic vec
                                // reconstruction that later falls back to
                                // zero-fill on the shader backend.
                                auto inst = std::make_unique<IRInstruction>(
                                    IROp::VecInsert,
                                    currentFunction_->allocateValueId(),
                                    fieldTy);
                                inst->addOperand(xyzValue);
                                inst->addOperand(wIt->second);
                                inst->componentIndex = 3;
                                currentBlock_->addInstruction(std::move(inst));
                                fieldValue = currentFunction_->nextValueId - 1;
                            }
                        }
                    }
                    if (fieldValue == InvalidIRValue) continue;

                    // Stash the field's source type on the StoreOutput
                    // (in `resultType`) so the container emit can size
                    // the synthetic output param entry correctly — e.g.
                    // a `float2 texCoord : TEXCOORD0;` field gets a
                    // float2-typed param slot, not a float4.
                    IRTypeInfo fieldTy = getIRType(field.type.get());
                    auto inst = std::make_unique<IRInstruction>(IROp::StoreOutput,
                        InvalidIRValue, fieldTy);
                    inst->addOperand(fieldValue);
                    inst->semanticName    = sem.name;
                    inst->rawSemanticName = sem.rawName;
                    inst->bracketText     = sem.bracket;
                    inst->inferredSemantic = sem.inferred;
                    inst->semanticIndex   = sem.index;
                    inst->fieldName       = fieldPath;
                    currentBlock_->addInstruction(std::move(inst));
                }
            };

            emitStructOutputs(emitStructOutputs, baseName, "", structType);
            if (currentFunction_->isEntryPoint && module_->shaderStage == ShaderStage::Vertex &&
                std::any_of(currentFunction_->returnOutputs.begin(), currentFunction_->returnOutputs.end(),
                    [](const IRParameter& p) { return p.name.find('[') != std::string::npos; }))
            {
                bool positionWritten = false;
                for (const auto& block : currentFunction_->blocks)
                    for (const auto& instruction : block->instructions)
                        if (instruction->op == IROp::StoreOutput)
                        {
                            std::string semantic = instruction->semanticName;
                            std::transform(semantic.begin(), semantic.end(), semantic.begin(),
                                [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                            if (semantic == "POSITION" || semantic == "HPOS") positionWritten = true;
                        }
                if (!positionWritten)
                    error(stmt->loc, "C6014: output array program does not write required HPOS");
            }
        }

        storeOutStructs(stmt->loc);
        emitReturn(retValue);
    }
    else
    {
        storeOutStructs(stmt->loc);
        emitReturn(InvalidIRValue);
    }
}

void IRBuilder::buildBreakStmt(BreakStmt* stmt)
{
    if (loopStack_.empty())
    {
        error(stmt->loc, "break statement outside of loop");
        return;
    }
    if (loopStack_.top().flagged)
    {
        nameToValue_[loopStack_.top().breakFlag] = createConstant(true);
        return;
    }

    emitBranch(loopStack_.top().breakTarget);
}

void IRBuilder::buildContinueStmt(ContinueStmt* stmt)
{
    if (!loopStack_.empty() && loopStack_.top().flagged)
    {
        nameToValue_[loopStack_.top().continueFlag] = createConstant(true);
        return;
    }
    if (loopStack_.empty() || !loopStack_.top().continueTarget)
    {
        error(stmt->loc, "continue statement outside of loop");
        return;
    }

    emitBranch(loopStack_.top().continueTarget);
}

void IRBuilder::buildDiscardStmt(DiscardStmt* stmt)
{
    auto inst = std::make_unique<IRInstruction>(IROp::Discard, InvalidIRValue, IRTypeInfo::Void());
    currentBlock_->addInstruction(std::move(inst));
}

void IRBuilder::buildExprStmt(ExprStmt* stmt)
{
    if (stmt->expr)
    {
        const ExprNode* outer = statementExpr_;
        statementExpr_ = stmt->expr.get();
        buildExpr(stmt->expr.get());
        statementExpr_ = outer;
    }
}

// A name the current function binds (a local, or a parameter) that is also
// a file-scope variable: the global's own binding moves aside into the
// stash so an inlined helper can still reach the GLOBAL by that name.
// Captured ONCE: a second binding of the same name (a nested declaration
// inside an inlined helper) must not replace the global's binding with the
// outer one's (review, nested_local_shadow).  InvalidIRValue / an
// empty vector means "shadowed, never assigned": the helper's read then
// falls through to the global load.
void IRBuilder::stashShadowedGlobal(const std::string& name)
{
    if (name.empty()) return;
    // A global STRUCT is flattened into globals named by its qualified keys
    // ("s.f"), and a local `S s` shadows every one of them: each key the
    // declared name owns gets its own stash entry, keyed by that qualified
    // name, so a helper's write to the real global field is routed to the
    // stash and comes back out at block exit (review - the bare-name
    // stash never fired for a struct, findGlobal("s") being null, and the
    // helper's write was restored away).
    const std::string prefix = name + ".";
    auto stashKey = [&](const std::string& key)
    {
        if (shadowedGlobals_.count(key)) return;   // captured ONCE
        auto prior = nameToValue_.find(key);
        shadowedGlobals_[key] =
            prior != nameToValue_.end() ? prior->second : InvalidIRValue;
        auto priorArr = localArrayValues_.find(key);
        shadowedGlobalArrays_[key] =
            priorArr != localArrayValues_.end() ? priorArr->second : std::vector<IRValueID>{};
    };
    for (const auto& g : module_->globals)
        if (g.name == name || g.name.compare(0, prefix.size(), prefix) == 0 ||
            g.name.compare(0, name.size() + 1, name + "[") == 0)   // "h[1].p" of an array of structs
            stashKey(g.name);
    if (const auto fileScope = staticStructs_.find(name); fileScope != staticStructs_.end())
    {
        const std::function<void(TypeNode*, const std::string&)> leaves = [&](TypeNode* type, const std::string& path) {
            for (const auto& field : *getStructFields(type))
                if (getStructFields(field.type.get())) leaves(field.type.get(), path + field.name + ".");
                else stashKey(path + field.name);
        };
        leaves(fileScope->second, prefix);
    }
}

// The members of the file-scope `static` structs at the start of the program,
// before any start value is computed: a function called for one can already
// write a component or an element of another.  A struct that a parameter of the
// entry function hides has its members in the stash.
void IRBuilder::bindStaticStructs()
{
    for (const auto& [name, type] : staticStructs_)
    {
        const auto names = nameToValue_;
        bindUndefinedLeaves(name, type);
        const auto bound = std::exchange(nameToValue_, names);
        for (const auto& [key, value] : bound)
        {
            const auto before = names.find(key);
            if (before != names.end() && before->second == value) continue;
            const auto hidden = shadowedGlobals_.find(key);
            (hidden != shadowedGlobals_.end() ? hidden->second : nameToValue_[key]) = value;
        }
        const std::function<void(TypeNode*, const std::string&)> arrays = [&](TypeNode* of, const std::string& path) {
            for (const auto& field : *getStructFields(of))
            {
                const std::string key = path + "." + field.name;
                if (getStructFields(field.type.get()))
                {
                    arrays(field.type.get(), key);
                    continue;
                }
                if (!field.type->isArray() || field.type->arraySize <= 0) continue;
                const auto hidden = shadowedGlobalArrays_.find(key);
                (hidden != shadowedGlobalArrays_.end() ? hidden->second : localArrayValues_[key])
                    .assign(static_cast<size_t>(field.type->arraySize), InvalidIRValue);
            }
        };
        arrays(type, name);
    }
}

// `(S)0`: the scalar that every member of the struct takes.
const ExprNode* IRBuilder::scalarOfStructCast(const ExprNode* value)
{
    if (!value || value->kind != ExprKind::Cast) return nullptr;
    const auto* cast = static_cast<const CastExpr*>(value);
    return getStructFields(cast->targetType.get()) && getExprType(cast->operand.get()).isScalar()
        ? cast->operand.get() : nullptr;
}

// The start value of a file-scope `static` struct, in the names of the file.
void IRBuilder::buildStaticStruct(VarDecl& decl)
{
    TypeNode* type = decl.type.get();
    if (decl.initializer->kind == ExprKind::Constructor)
    {
        buildLocalStructInitializer(decl.name, type, decl.initializer.get());
        return;
    }
    if (const ExprNode* all = scalarOfStructCast(decl.initializer.get()))
    {
        const std::function<bool(TypeNode*, const std::string&)> fill = [&](TypeNode* of, const std::string& path) {
            for (const auto& field : *getStructFields(of))
            {
                const std::string name = path + "." + field.name;
                if (getStructFields(field.type.get()))
                {
                    if (!fill(field.type.get(), name)) return false;
                    continue;
                }
                std::vector<float> lanes;
                std::vector<int64_t> intLanes;
                if (!evaluateConstInitializerTyped(all, field.type.get(), lanes, intLanes, module_.get(), true))
                    return false;
                const IRValueID leaf = materialiseInitialiser(getIRType(field.type.get()), lanes, intLanes);
                if (leaf == InvalidIRValue) return false;
                nameToValue_[name] = leaf;
            }
            return true;
        };
        if (hasPlainLeaves(type) && fill(type, decl.name)) return;
    }
    const bool copied = decl.initializer->kind == ExprKind::Identifier ||
                        decl.initializer->kind == ExprKind::MemberAccess || decl.initializer->kind == ExprKind::Call;
    StructLeafBindings leaves;
    if (copied && hasPlainLeaves(type) && readStructLeaves(type, decl.initializer.get(), leaves))
    {
        if (!hasErrors()) installStructLeaves(decl.name, type, leaves);
        return;
    }
    error(decl.loc, "the value of static '" + decl.name + "' is not supported (local-struct-initializer)");
}

// A file-scope variable, or a member of one.  The members of a `uniform`
// struct are globals themselves; those of a `static` struct are only known by
// the struct's name, so a helper's write to one was dropped at its end.
bool IRBuilder::isFileScopeName(const std::string& key) const
{
    return module_->findGlobal(key) != nullptr || staticStructs_.count(key.substr(0, key.find('.'))) != 0;
}

// The same for an array, or an array member of a file-scope struct.
bool IRBuilder::isFileScopeArray(const std::string& key) const
{
    const IRGlobal* global = module_->findGlobal(key);
    return global ? global->type.isArray() : isFileScopeName(key);
}

void IRBuilder::buildDeclStmt(DeclStmt* stmt)
{
    // Every declarator in the statement, in source order, so `float a, b;`
    // builds both and an initialiser list `float a = x, b = y;` evaluates
    // them left to right (multiple-declarators).
    for (const auto& declaration : stmt->declarations)
    {
    if (!declaration) continue;

    if (declaration->kind == DeclKind::Variable)
    {
        auto* varDecl = static_cast<VarDecl*>(declaration.get());
        const StructElements structElements(*this, varDecl->initializer);

        // A local that shadows a file-scope variable takes the name; the
        // global's own binding (if the program assigned it) moves aside so
        // an inlined helper can still reach it by name.
        stashShadowedGlobal(varDecl->name);
        if (!blockDeclared_.empty())
            blockDeclared_.back().insert(varDecl->name);   // undone at this block's exit
        // Allocate a value for the variable
        IRValueID varId = currentFunction_->allocateValueId();
        declToValue_[varDecl] = varId;
        nameToValue_[varDecl->name] = varId;
        IRTypeInfo varType = getIRType(varDecl->type.get());
        if (structArrayElement(varDecl->type.get()))
        {
            declareStructElements(varDecl, varDecl->type.get(), varDecl->initializer.get());
            continue;
        }
        if (varType.isArray() && varType.arraySize > 0)
            localArrayValues_[varDecl->name].assign(
                static_cast<size_t>(varType.arraySize), InvalidIRValue);
        // A two-dimensional local array: one tracked row per outer index,
        // "name[i]" (arrayStorageKey).  Deeper nesting stays a named gap.
        if (varDecl->type && varDecl->type->isArray() && varDecl->type->elementType &&
            varDecl->type->elementType->isArray())
        {
            const TypeNode* row = varDecl->type->elementType.get();
            if (row->elementType && row->elementType->isArray())
            {
                error(varDecl->loc, "an array of more than two dimensions is not supported (member-array-storage)");
                continue;
            }
            for (int i = 0; i < varDecl->type->arraySize; ++i)
                localArrayValues_[varDecl->name + "[" + std::to_string(i) + "]"].assign(
                    static_cast<size_t>(row->arraySize), InvalidIRValue);
        }

        // A STRUCT INITIALISED FROM A SCALAR - `OUT o = (OUT)0;` - fills
        // every leaf with that scalar.  It is how the platform ABI's own
        // shaders clear an output struct, and semantic analysis used to
        // refuse it outright ("cannot cast from 'int' to 'struct'").
        //
        // Expanded HERE rather than in buildCastExpr because a struct is not
        // a value in this builder: its fields are bound by name, exactly as
        // an uninitialised struct's vector leaves are bound below.  Binding
        // the leaves is what lets a later `o.c.xy = p.xy` build the ordinary
        // VecInsert chain on top of the zero rather than on nothing.
        //
        // The zeros ARE emitted.  The established compiler drops the ones that no later
        // write touches - `float4 z = (float4)0; z.xy = p.xy;` compiles to a
        // single MOV of the xy lanes there - but that is only sound if an
        // unwritten register reads as zero, and RPCS3's zero-initialisation
        // of every fragment local (FragmentProgramDecompiler AddReg) cannot
        // tell a hardware guarantee from an emulator convenience; a physical
        // register reused after another value's live range holds that value
        // either way (review, 2026-09-07).  So: correct now, shorter later.
        if (varDecl->initializer && getStructFields(varDecl->type.get()) &&
            varDecl->initializer->kind == ExprKind::Cast)
        {
            auto* cast = static_cast<CastExpr*>(varDecl->initializer.get());
            const IRTypeInfo operandType = getExprType(cast->operand.get());
            // The cast's target IS this struct - `OUT o = (OUT)0` - rather
            // than a struct-typed expression cast to something else; there
            // is no IRType for a struct, so the AST node is what says so.
            const bool castsToThisStruct =
                cast->targetType && varDecl->type &&
                cast->targetType->baseType == BaseType::Struct &&
                cast->targetType->structName == varDecl->type->structName;
            // A DEFENSIVE BACKSTOP.  The unsigned source is refused in
            // semantic analysis, where the type still says UInt - review
            // measured ScalarKind UInt reaching analyzeCastExpr, correcting
            // my earlier belief that the unsignedness was lost by then.  This
            // check is what catches a source that arrives here typed
            // otherwise; `static const unsigned int U = 2147483648; S s =
            // (S)U;` read +2147483648 where the established compiler reads
            // -2147483648, and the signedness conversion belongs with the
            // typed evaluator.
            if (castsToThisStruct && operandType.isScalar() &&
                operandType.baseType == IRType::UInt32)
            {
                error(varDecl->loc,
                      "cannot fill a struct from an unsigned value: the "
                      "signed conversion of the leaf is not implemented");
                continue;
            }
            if (castsToThisStruct && operandType.isScalar())
            {
                const IRValueID scalar = buildExpr(cast->operand.get());
                std::unordered_map<int, IRValueID> convertedScalar;

                // One converted scalar per element type, then one splat per
                // leaf width: a struct of four float4 fields costs one
                // conversion, not four.
                auto leafValue = [&](const IRTypeInfo& leafType) -> IRValueID {
                    const IRType elem = leafType.isVector()
                        ? leafType.elementType : leafType.baseType;
                    auto it = convertedScalar.find(static_cast<int>(elem));
                    IRValueID converted;
                    if (it != convertedScalar.end()) {
                        converted = it->second;
                    } else {
                        converted = scalar;
                        IRTypeInfo scalarTarget = leafType;
                        scalarTarget.baseType = elem;
                        scalarTarget.vectorSize = 1;
                        scalarTarget.matrixRows = 0;
                        scalarTarget.matrixCols = 0;
                        const IRType from = operandType.baseType;
                        IROp conv = IROp::Bitcast;
                        if ((from == IRType::Int32 || from == IRType::UInt32 ||
                             from == IRType::Bool) &&
                            (elem == IRType::Float32 || elem == IRType::Float16))
                            conv = IROp::IntToFloat;
                        else if (from == IRType::Float32 && elem == IRType::Float16)
                            conv = IROp::FloatToHalf;
                        else if (from == IRType::Float16 && elem == IRType::Float32)
                            conv = IROp::HalfToFloat;
                        else if ((from == IRType::Float32 || from == IRType::Float16) &&
                                 (elem == IRType::Int32 || elem == IRType::UInt32))
                            conv = IROp::FloatToInt;
                        if (conv != IROp::Bitcast) {
                            if (IRValueID folded = tryFoldUnaryOp(conv, scalarTarget, converted);
                                folded != InvalidIRValue)
                                converted = folded;
                            else
                                converted = emitUnaryOp(conv, scalarTarget, converted);
                        }
                        convertedScalar[static_cast<int>(elem)] = converted;
                    }
                    if (leafType.componentCount() <= 1)
                        return converted;
                    if (IRValueID folded = tryFoldVecConstruct(leafType,
                            std::vector<IRValueID>(
                                static_cast<size_t>(leafType.componentCount()), converted),
                            std::nullopt);
                        folded != InvalidIRValue)
                        return folded;
                    auto splat = std::make_unique<IRInstruction>(IROp::VecConstruct,
                        currentFunction_->allocateValueId(), leafType);
                    for (int i = 0; i < leafType.componentCount(); ++i)
                        splat->addOperand(converted);
                    currentBlock_->addInstruction(std::move(splat));
                    return currentFunction_->nextValueId - 1;
                };

                auto bindLeaves = [&](auto& self, const std::string& prefix,
                                      TypeNode* typeNode) -> void {
                    const auto* leaves = getStructFields(typeNode);
                    if (!leaves) return;
                    for (const auto& field : *leaves) {
                        if (!field.type) continue;
                        const std::string name = prefix + "." + field.name;
                        if (field.type->baseType == BaseType::Struct) {
                            self(self, name, field.type.get());
                            continue;
                        }
                        nameToValue_[name] = leafValue(getIRType(field.type.get()));
                    }
                };
                bindLeaves(bindLeaves, varDecl->name, varDecl->type.get());
                continue;
            }
        }

        // A local ARRAY from a brace list or an array constructor - `float
        // m[9] = {0, ...}`, `float o[5] = float[](0.0, 1.0, ...)` - fills its
        // elements in order (measured: both accepted by the established compiler).  Each
        // element is built and converted to the element type; a shape that
        // does not match the element refuses by name.
        if (varDecl->initializer && varDecl->initializer->kind == ExprKind::Constructor)
        {
            const IRTypeInfo declaredType = getIRType(varDecl->type.get());
            auto* ctor = static_cast<ConstructorExpr*>(varDecl->initializer.get());
            TypeNode* element = varDecl->type->elementType.get();
            if (declaredType.isArray() && declaredType.arraySize > 0 && element && !getStructFields(element))
            {
                // Stored after the last value is built: a value may read or
                // write the array itself.
                std::vector<std::pair<std::string, std::vector<IRValueID>>> built;
                const auto fill = [&](const std::string& key, std::vector<IRValueID> values) {
                    if (!values.empty()) built.emplace_back(key, std::move(values));
                };
                const auto rowKey = [&](size_t i) { return varDecl->name + "[" + std::to_string(i) + "]"; };
                const bool rows = !ctor->arguments.empty() && ctor->arguments[0]->resolvedType &&
                                  ctor->arguments[0]->resolvedType->isArray();
                if (!element->isArray())
                    fill(varDecl->name, buildArrayElements(*varDecl, element, declaredType.arraySize, *ctor));
                else if (rows)
                    for (size_t i = 0; i < ctor->arguments.size(); ++i)
                        fill(rowKey(i), buildArrayElements(*varDecl, element->elementType.get(), element->arraySize,
                                                           static_cast<ConstructorExpr&>(*ctor->arguments[i])));
                else
                {
                    const auto all = buildArrayElements(*varDecl, element->elementType.get(),
                                                        declaredType.arraySize * element->arraySize, *ctor);
                    const size_t width = static_cast<size_t>(element->arraySize);
                    for (size_t i = 0; (i + 1) * width <= all.size(); ++i)
                        fill(rowKey(i), {all.begin() + static_cast<std::ptrdiff_t>(i * width),
                                         all.begin() + static_cast<std::ptrdiff_t>((i + 1) * width)});
                }
                for (auto& [key, values] : built) localArrayValues_[key] = std::move(values);
                continue;
            }
        }
        // `float r[2] = s;`
        if (varDecl->initializer && varDecl->type->isArray() && varDecl->initializer->resolvedType &&
            varDecl->initializer->resolvedType->isArray() && varDecl->initializer->kind != ExprKind::Constructor)
        {
            auto name = std::make_unique<IdentifierExpr>(varDecl->loc, varDecl->name);
            name->resolvedDecl = varDecl;
            name->resolvedType = varDecl->type;
            std::unique_ptr<ExprNode> target = std::move(name);
            copyArrayValue(target, varDecl->initializer);
            continue;
        }

        if (varDecl->initializer && getStructFields(varDecl->type.get()) &&
            (varDecl->initializer->kind == ExprKind::Constructor ||
             (module_->shaderStage == ShaderStage::Vertex &&
              (containsMatrixField(varDecl->type.get()) || uniformStructSourceRoot(varDecl->initializer.get())))))
        {
            buildLocalStructInitializer(varDecl->name, varDecl->type.get(), varDecl->initializer.get());
            continue;
        }

        // `K l = i.k;` and `I l = i;`: every member is copied now.  Left to
        // its first read, a component written before that read was lost, and
        // a member of a nested struct had no value at all.
        if (varDecl->initializer && hasPlainLeaves(varDecl->type.get()) &&
            (varDecl->initializer->kind == ExprKind::Identifier ||
             varDecl->initializer->kind == ExprKind::MemberAccess))
        {
            StructLeafBindings leaves;
            if (readStructLeaves(varDecl->type.get(), varDecl->initializer.get(), leaves) && !hasErrors())
            {
                installStructLeaves(varDecl->name, varDecl->type.get(), leaves);
                continue;
            }
            if (hasErrors()) continue;
        }

        // If there's an initializer, evaluate it
        if (varDecl->initializer)
        {
            // A struct local initialised from a user-function call
            // (`Plan q = compute(...)`) is populated by the inliner.  The
            // inliner carries the callee's tracked fields back under the
            // CALLER's destination and records the call as installed when
            // the install is safe; buildDeclStmt then skips the
            // caller-side copy.  The destination is keyed by the EXACT
            // CallExpr being evaluated, so a nested inliner - a helper
            // called from a body, or a call acting as an ARGUMENT (`compute`
            // in `Plan q = wrap(compute(t))`, inlined while wrap's argument
            // is built, ahead of wrap's own frame) - looks up its own
            // pointer and finds nothing, and can never claim `q`.  (A
            // single global name would let that nested inliner run first,
            // consume the name, and install ITS returned struct's storage
            // onto the caller's `q` - a silent wrong value.)  For a
            // non-call initialiser (`float p;`, `Plan q = otherStruct;`)
            // there is no CallExpr to key, so no claim appears and the
            // copy below runs as before.
            const auto* init = varDecl->initializer.get();
            const bool structInit = getStructFields(varDecl->type.get()) != nullptr;
            const bool isCall = init->kind == ExprKind::Call;
            if (structInit && isCall)
                structReturnDest_[static_cast<const CallExpr*>(init)] = varDecl->name;
            IRValueID initValue = buildExpr(varDecl->initializer.get());
            const bool installedStructReturn = isCall &&
                structReturnInstalled_.count(static_cast<const CallExpr*>(init)) != 0;
            if (isCall)
            {
                structReturnDest_.erase(static_cast<const CallExpr*>(init));
                structReturnInstalled_.erase(static_cast<const CallExpr*>(init));
            }
            if (!installedStructReturn)
                copyArrayAggregate(varDecl->name, varDecl->initializer.get(), varDecl->type.get());
            const IRTypeInfo declaredType = getIRType(varDecl->type.get());
            const IRTypeInfo initType = getExprType(varDecl->initializer.get());
            if (const IRValueID known = initType.isMatrix() ? initValue
                    : foldNarrowConstantConversion(varDecl->type.get(), initValue, varDecl->initializer.get()); known != initValue)
                initValue = known;
            else if (initType.isMatrix() && !declaredType.isMatrix() &&
                (declaredType.isScalar() || declaredType.isVector()))
                initValue = emitMatrixComponents(initType, declaredType, initValue, varDecl->loc);
            else if (declaredType.isMatrix() &&
                (declaredType.elementType == IRType::Float32 || declaredType.elementType == IRType::Float16) &&
                initType.isScalar() && initType.arraySize == 0)
                initValue = emitScalarMatrixBroadcast(initType, declaredType, initValue, varDecl->loc);
            else if (declaredType.arraySize == 0 && !declaredType.isMatrix() &&
                initType.arraySize == 0 && !initType.isMatrix() &&
                (declaredType.isVector() ? declaredType.elementType : declaredType.baseType) == IRType::Bool)
            {
                if (initType.isVector() && initType.componentCount() > declaredType.componentCount())
                    initValue = emitVectorNarrowing(initType, declaredType, initValue, varDecl->loc);
                else
                    initValue = emitNumericToBool(initType, declaredType, initValue, varDecl->loc);
            }
            else if (initValue != InvalidIRValue && declaredType.arraySize == 0 && declaredType.isVector() &&
                     initType.arraySize == 0 && initType.isScalar())
            {
                // A scalar initializer broadcasts to the declared vector just
                // like its explicit constructor. Build the initializer once;
                // all lanes share that value, including side effects.
                initValue = emitScalarVectorBroadcast(initType, declaredType, initValue,
                    varDecl->loc, varDecl->type->baseType);
            }
            else if (declaredType.arraySize == 0 && !declaredType.isMatrix() && declaredType.isVector() &&
                     initType.isVector() && initType.arraySize == 0 && !initType.isMatrix() &&
                     initType.componentCount() > declaredType.componentCount())
            {
                // float2 a = t.zyx keeps the leading lanes (t.zy), as an
                // assignment already does (measured).
                initValue = emitVectorNarrowing(initType, declaredType, initValue, varDecl->loc);
            }
            else if (declaredType.arraySize == 0 && !declaredType.isMatrix() && !declaredType.isVector() &&
                     declaredType.baseType != IRType::Void && getStructFields(varDecl->type.get()) == nullptr &&
                     initType.isVector() && initType.arraySize == 0 && !initType.isMatrix())
            {
                initValue = emitScalarNarrowing(initType, declaredType, initValue, varDecl->loc);
            }
            initValue = convertToInteger(declaredType, initValue, varDecl->loc, holdsFloats(getExprType(varDecl->initializer.get())));
            // For now, just use the initializer value as the variable value
            nameToValue_[varDecl->name] = initValue;
            declToValue_[varDecl] = initValue;
            // A struct copied whole from a named struct (`V l = i;`) takes
            // the members that source has bound so far: a write made to the
            // source before the copy is part of the copied value
            // (struct-value-argument).  Unbound members stay lazy.
            std::string copiedFrom;
            if (structInit && !isCall && storageKey(varDecl->initializer.get(), copiedFrom) &&
                copiedFrom != varDecl->name)
            {
                const std::string from = copiedFrom + ".";
                std::vector<std::pair<std::string, IRValueID>> members;
                for (const auto& entry : nameToValue_)
                    if (entry.first.compare(0, from.size(), from) == 0)
                        members.emplace_back(varDecl->name + "." + entry.first.substr(from.size()), entry.second);
                for (const auto& member : members) nameToValue_[member.first] = member.second;
            }
        }
        else if (getStructFields(varDecl->type.get()))
        {
            // An uninitialised vector field is a local vector lvalue too.
            // Bind its undefined base at declaration, before either arm of
            // a branch snapshots the map. Swizzle assignment can then build
            // the ordinary VecInsert chain in source order, including
            // overlapping/reordered writes and rgba/stpq aliases. No value
            // or instruction defines this base: unwritten lanes stay absent.
            // Return reads the whole field binding rather than guessing its
            // value from a particular pair of partial-name keys (.xyz/.w).
            auto bindStructBases = [&](auto& self, const std::string& prefix, TypeNode* typeNode) -> void {
                if (const auto* fields = getStructFields(typeNode))
                {
                    for (const auto& field : *fields)
                    {
                        const std::string fieldName = prefix + "." + field.name;
                        if (field.type && getIRType(field.type.get()).isArray())
                        {
                            const auto type = getIRType(field.type.get());
                            localArrayValues_[fieldName].assign(
                                static_cast<size_t>(type.arraySize), InvalidIRValue);
                        }
                        else if (field.type && field.type->vectorSize > 1)
                        {
                            const IRValueID base = currentFunction_->allocateValueId();
                            nameToValue_[fieldName] = base;
                            undefinedFieldBases_.insert(base);
                        }
                        else if (field.type && field.type->baseType == BaseType::Struct)
                        {
                            self(self, fieldName, field.type.get());
                        }
                    }
                }
            };
            bindStructBases(bindStructBases, varDecl->name, varDecl->type.get());
        }
        // An array member's values are in localArrayValues_, and its name gets a
        // value of its own, like a plain local array's.  Without one, s.q stood
        // for the uniform array it hides and a helper given s.q read that.
        const auto bindArrays = [&](auto& self, const std::string& prefix, TypeNode* type) -> void {
            if (const auto* fields = getStructFields(type))
                for (const auto& field : *fields) {
                    const std::string member = prefix + "." + field.name;
                    if (field.type && getIRType(field.type.get()).isArray())
                        nameToValue_[member] = currentFunction_->allocateValueId();
                    else if (field.type)
                        self(self, member, field.type.get());
                }
        };
        if (varDecl->type && !varDecl->type->isArray())
            bindArrays(bindArrays, varDecl->name, varDecl->type.get());
    }
    }
}

// ============================================================================
// Expression Building
// ============================================================================

IRValueID IRBuilder::buildExpr(ExprNode* expr)
{
    if (!expr) return InvalidIRValue;

    switch (expr->kind)
    {
    case ExprKind::Literal:
        return buildLiteralExpr(static_cast<LiteralExpr*>(expr));
    case ExprKind::Identifier:
        return buildIdentifierExpr(static_cast<IdentifierExpr*>(expr));
    case ExprKind::Binary:
        return buildBinaryExpr(static_cast<BinaryExpr*>(expr));
    case ExprKind::Unary:
        return buildUnaryExpr(static_cast<UnaryExpr*>(expr));
    case ExprKind::Call:
        return buildCallExpr(static_cast<CallExpr*>(expr));
    case ExprKind::MemberAccess:
        return buildMemberAccessExpr(static_cast<MemberAccessExpr*>(expr));
    case ExprKind::Index:
        return buildIndexExpr(static_cast<IndexExpr*>(expr));
    case ExprKind::Ternary:
        return buildTernaryExpr(static_cast<TernaryExpr*>(expr));
    case ExprKind::Cast:
        return buildCastExpr(static_cast<CastExpr*>(expr));
    case ExprKind::Constructor:
        return buildConstructorExpr(static_cast<ConstructorExpr*>(expr));
    default:
        error(expr->loc, "Unknown expression kind");
        return InvalidIRValue;
    }
}

IRValueID IRBuilder::buildLiteralExpr(LiteralExpr* expr)
{
    switch (expr->literalKind)
    {
    case LiteralExpr::LiteralKind::Int:
        if (expr->suffix == "u") return createConstant(static_cast<uint32_t>(std::get<int64_t>(expr->value)));
        return createConstant(static_cast<int32_t>(std::get<int64_t>(expr->value)));
    case LiteralExpr::LiteralKind::Float:
        return createConstant(static_cast<float>(std::get<double>(expr->value)));
    case LiteralExpr::LiteralKind::Bool:
        return createConstant(std::get<bool>(expr->value));
    default:
        error(expr->loc, "Unknown literal kind");
        return InvalidIRValue;
    }
}

// A file-scope initialiser recorded on a global, as a typed IRConstant in
// the current function: a const's every read, and a mutable static's value
// at entry.  InvalidIRValue when there is nothing to build.
IRValueID IRBuilder::materialiseInitialiser(const IRTypeInfo& type,
                                            const std::vector<float>& values,
                                            const std::vector<int64_t>& intValues)
{
    if (intValues.size() == 1)
    {
        const int64_t raw = intValues[0];
        switch (type.baseType)
        {
        case IRType::Bool:
            return createConstant(raw != 0);
        case IRType::Int32:
            return createConstant(static_cast<int32_t>(raw));
        case IRType::UInt32:
            return createConstant(static_cast<uint32_t>(raw));
        default:
            break;
        }
    }
    if (values.empty()) return InvalidIRValue;
    if (values.size() == 1)
    {
        const float raw = values[0];
        switch (type.baseType)
        {
        case IRType::Bool:
            return createConstant(raw != 0.0f);
        case IRType::Int32:
            return createConstant(static_cast<int32_t>(raw));
        case IRType::UInt32:
            return createConstant(static_cast<uint32_t>(raw));
        default:
            return createConstant(type, raw);
        }
    }
    return createConstant(type, values, intValues);
}

// `r = s;` and `float r[2] = s;` for arrays, and for rows of arrays of arrays:
// one read and one write for each element, all reads first.  There is no IR
// value for an array; without this the assignment had no effect.
bool IRBuilder::copyArrayValue(std::unique_ptr<ExprNode>& target, std::unique_ptr<ExprNode>& source)
{
    const auto named = [](const ExprNode* e) {
        while (e && (e->kind == ExprKind::Index || (e->kind == ExprKind::MemberAccess &&
                                                    !static_cast<const MemberAccessExpr*>(e)->isSwizzle)))
            e = e->kind == ExprKind::Index ? static_cast<const IndexExpr*>(e)->array.get()
                                           : static_cast<const MemberAccessExpr*>(e)->object.get();
        return e && e->kind == ExprKind::Identifier;
    };
    KeptStructCalls kept(*this);
    ExprNode* const call = kept.memberOf(source.get());
    if (!named(target.get()) || exprHasSideEffects(target.get()) ||
        (!call && (!named(source.get()) || exprHasSideEffects(source.get()))))
    {
        error(target->loc, "an array can only be copied from and to a named array or row "
                           "without side effects in its index (array-value-copy)");
        return false;
    }
    const TypeNode* a = target->resolvedType.get();
    const TypeNode* b = source->resolvedType.get();
    for (; a && a->isArray() && b && b->isArray() && a->arraySize == b->arraySize;
         a = a->elementType.get(), b = b->elementType.get()) {}
    if (!a || !b || a->isArray() || b->isArray() || a->baseType != b->baseType || a->vectorSize != b->vectorSize ||
        a->matrixRows != b->matrixRows || a->matrixCols != b->matrixCols || getStructFields(const_cast<TypeNode*>(a)))
    {
        error(target->loc, "an array can only be copied to an array of the same sizes and type with "
                           "numeric elements (array-value-copy)");
        return false;
    }

    std::string row;
    if (buildsHelperAlone() && target->kind == ExprKind::Index && !storageKey(target.get(), row))
    {
        forgetRows(target.get());
        return true;
    }

    if (call) kept.build(call);
    // Calls `use` with an expression for each element of `array` in turn.
    const auto eachElement = [](auto& self, std::unique_ptr<ExprNode>& array, const auto& use) -> void {
        const std::shared_ptr<TypeNode> type = array->resolvedType;
        for (int i = 0; i < type->arraySize; ++i)
        {
            auto number = std::make_unique<LiteralExpr>(array->loc, static_cast<int64_t>(i));
            number->resolvedType = TypeNode::makeInt();
            const SourceLocation loc = array->loc;
            auto index = std::make_unique<IndexExpr>(loc, std::move(array), std::move(number));
            index->resolvedType = type->elementType;
            IndexExpr* element = index.get();
            std::unique_ptr<ExprNode> holder = std::move(index);
            if (type->elementType->isArray()) self(self, holder, use);
            else use(static_cast<IndexExpr*>(element), i);
            array = std::move(static_cast<IndexExpr*>(holder.get())->array);
        }
    };
    // The tracked value of an element, or null if the array is not a tracked one.
    const auto tracked = [&](IndexExpr* element, int i) -> IRValueID* {
        std::string key;
        if (aliasesUniformArray(element->array.get()) || !storageKey(element->array.get(), key)) return nullptr;
        const auto found = localArrayValues_.find(key);
        return found != localArrayValues_.end() && static_cast<size_t>(i) < found->second.size() &&
               !module_->findGlobal(key) ? &found->second[static_cast<size_t>(i)] : nullptr;
    };

    // An element that has no value yet has none in the copy either.
    const size_t before = errors_.size();
    std::vector<IRValueID> values;
    eachElement(eachElement, source, [&](IndexExpr* element, int i) {
        const IRValueID* slot = tracked(element, i);
        values.push_back(slot && *slot == InvalidIRValue ? InvalidIRValue : buildExpr(element));
    });
    if (errors_.size() != before) return false;
    size_t next = 0;
    eachElement(eachElement, target, [&](IndexExpr* element, int i) {
        const IRValueID value = values[next++];
        if (value != InvalidIRValue) buildAssignment(element, value);
        else if (IRValueID* slot = tracked(element, i)) *slot = InvalidIRValue;
        else error(element->loc, "an array with an element that has no value can only be copied to a local "
                                 "array (array-value-copy)");
    });
    return errors_.size() == before;
}

// The elements of a local array of `size` elements, or of one row of an array of
// arrays, from a brace list or an array constructor; empty after an error.
std::vector<IRValueID> IRBuilder::buildArrayElements(const VarDecl& decl, TypeNode* element, int size,
                                                     ConstructorExpr& ctor)
{
    IRTypeInfo elementType = getIRType(element);
    elementType.arraySize = 0;
    // A FLATTENED list fills the elements lane by lane: `float2
    // o[4] = {x0, y0, x1, y1, ...}`, or mixed `{float2(1,2), 3, 4}`
    // (measured: the established compiler accepts both with warning C1058).
    // Every argument splits into scalar lanes, each converted to
    // the element's scalar type; the lanes regroup into elements.
    const int width = elementType.isVector() ? elementType.vectorSize : 1;
    if (ctor.arguments.size() != static_cast<size_t>(size) &&
        !elementType.isMatrix())
    {
        IRTypeInfo laneTarget = elementType;
        laneTarget.baseType = elementType.isVector() ? elementType.elementType : elementType.baseType;
        laneTarget.elementType = laneTarget.baseType;
        laneTarget.vectorSize = 1;
        std::vector<IRValueID> lanes;
        bool flat = true;
        for (const auto& arg : ctor.arguments)
        {
            IRTypeInfo argType = getExprType(arg.get());
            if (argType.isMatrix() || argType.arraySize != 0) { flat = false; break; }
            const IRValueID v = convertComponents(element->baseType, argType,
                                                  buildExpr(arg.get()), arg->loc);
            if (v == InvalidIRValue) { flat = false; break; }
            if (argType.isVector())
            {
                IRTypeInfo laneType = argType;
                laneType.baseType = argType.elementType;
                laneType.vectorSize = 1;
                for (int j = 0; j < argType.vectorSize; ++j)
                {
                    const IRValueID lane = emitInstruction(IROp::VecExtract, laneType,
                        {v, createConstant(static_cast<int32_t>(j))}, arg->loc);
                    lanes.push_back(emitScalarConversion(laneType, laneTarget, lane, arg->loc));
                }
            }
            else
                lanes.push_back(emitScalarConversion(argType, laneTarget, v, arg->loc));
        }
        if (flat && lanes.size() == static_cast<size_t>(size * width))
        {
            std::vector<IRValueID> slots(static_cast<size_t>(size), InvalidIRValue);
            for (int e = 0; e < size; ++e)
            {
                if (width == 1) { slots[static_cast<size_t>(e)] = lanes[static_cast<size_t>(e)]; continue; }
                std::vector<IRValueID> parts(lanes.begin() + e * width, lanes.begin() + (e + 1) * width);
                // One constant, as float2(1, 2) is; component by component it took more instructions.
                const IRValueID whole = tryFoldVecConstruct(elementType, parts);
                slots[static_cast<size_t>(e)] = whole != InvalidIRValue ? whole
                    : emitInstruction(IROp::VecConstruct, elementType, parts, decl.loc);
            }
            return slots;
        }
    }
    if (ctor.arguments.size() != static_cast<size_t>(size))
    {
        error(decl.loc, "array initialiser for '" + decl.name + "' has " +
              std::to_string(ctor.arguments.size()) + " elements for " +
              std::to_string(size) + " (local-array-initialiser)");
        return {};
    }
    std::vector<IRValueID> slots(static_cast<size_t>(size), InvalidIRValue);
    bool ok = true;
    for (size_t i = 0; i < ctor.arguments.size() && ok; ++i)
    {
        IRTypeInfo argType = getExprType(ctor.arguments[i].get());
        IRValueID v = convertComponents(element->baseType, argType,
                                        buildExpr(ctor.arguments[i].get()), ctor.arguments[i]->loc);
        const bool scalars = !elementType.isVector() && !elementType.isMatrix() &&
                             !argType.isVector() && !argType.isMatrix() && argType.arraySize == 0;
        // Matrix elements already have ordinary by-value IR storage
        // (as for a[0] = m). Preserve the built value and its shape;
        // do not flatten rows or re-evaluate a brace constructor.
        // Check source types too: fixed is erased to Float32 in IR.
        const auto& sourceType = ctor.arguments[i]->resolvedType;
        const TypeNode* targetType = element;
        const bool sameMatrix = sourceType && targetType &&
            sourceType->baseType == targetType->baseType &&
            (targetType->baseType == BaseType::Float || targetType->baseType == BaseType::Half) &&
            elementType.isMatrix() && argType.isMatrix() &&
            argType.elementType == elementType.elementType && argType.arraySize == 0 &&
            argType.matrixRows == elementType.matrixRows &&
            argType.matrixCols == elementType.matrixCols;
        if (scalars)
            v = emitScalarConversion(argType, elementType, v, ctor.arguments[i]->loc);
        else if (sameMatrix)
        {
            // No conversion: retain the same-shape matrix snapshot.
        }
        else if (argType.vectorSize != elementType.vectorSize || argType.isMatrix() ||
                 elementType.isMatrix() || argType.arraySize != 0)
        {
            error(ctor.arguments[i]->loc, "array initialiser element " + std::to_string(i) +
                  " of '" + decl.name + "' does not match the element type (local-array-initialiser)");
            ok = false;
        }
        slots[i] = v;
    }
    return ok ? slots : std::vector<IRValueID>{};
}

// Element `index` of a static const file-scope array, folded from the
// initialiser recorded on the global; InvalidIRValue when the initialiser
// does not cover it.
IRValueID IRBuilder::foldStaticConstArrayElement(const IRGlobal& global, int index)
{
    IRTypeInfo element = global.type;
    element.arraySize = 0;
    const size_t width = static_cast<size_t>(element.componentCount());
    const size_t at = static_cast<size_t>(index) * width;
    std::vector<float> lanes;
    std::vector<int64_t> intLanes;
    if (at + width <= global.initialValue.size())
        lanes.assign(global.initialValue.begin() + at, global.initialValue.begin() + at + width);
    if (at + width <= global.initialIntValues.size())
        intLanes.assign(global.initialIntValues.begin() + at, global.initialIntValues.begin() + at + width);
    if (lanes.empty() && intLanes.empty()) return InvalidIRValue;
    return materialiseInitialiser(element, lanes, intLanes);
}

IRValueID IRBuilder::buildIdentifierExpr(IdentifierExpr* expr)
{
    // Look up in local names first
    auto it = nameToValue_.find(expr->name);
    if (it != nameToValue_.end())
    {
        if (loopPoison_.count(it->second))
        {
            error(expr->loc, "'" + expr->name + "' was assigned inside a hardware loop and is not "
                  "carried out of it; reading it after the loop is refused (fp-loop slice 1)");
            return InvalidIRValue;
        }
        return it->second;
    }

    // Look up in globals
    IRGlobal* global = module_->findGlobal(expr->name);
    if (global)
    {
        // A file-scope const folds to its initialiser here, where
        // currentFunction_ exists to own the IRConstant.  This is the
        // established compiler site for the same reason the uniform case is: the
        // global itself is not an SSA value.
        if (global->storage == StorageQualifier::Const &&
            (!global->initialValue.empty() || !global->initialIntValues.empty()))
        {
            const IRValueID folded = materialiseInitialiser(global->type, global->initialValue,
                                                            global->initialIntValues);
            if (folded != InvalidIRValue) return folded;
        }

        // Emit load from global
        auto inst = std::make_unique<IRInstruction>(IROp::LoadUniform,
            currentFunction_->allocateValueId(), global->type);
        inst->targetName = global->name;  // Use targetName for uniform name
        inst->uniformSource = global->valueId;
        currentBlock_->addInstruction(std::move(inst));
        return currentFunction_->nextValueId - 1;
    }

    if (flattenedUniformStructParams_.count(expr->name))
    {
        error(expr->loc, "uniform struct entry parameter '" + expr->name +
              "' is flattened into its members; using it as a whole value (a call "
              "argument, a return) is not supported (uniform-struct-entry-parameter)");
        return InvalidIRValue;
    }
    error(expr->loc, "Unknown identifier: " + expr->name);
    return InvalidIRValue;
}

// Constant-folding helpers.  Inputs are SSA value ids; outputs are
// fresh IRConstant ids when folding succeeds (or InvalidIRValue when
// it doesn't).  Folding handles float scalars + float vectors today —
// FragmentProgram.cg's `const float3 freq = 2.0 * 3.14159 / wave;`
// chain stays in the IRConstant domain throughout, so the back-end
// never sees the divide / multiply on a runtime value.

namespace {
// Extract the float components from an IRConstant.  For scalars,
// returns a single-element vector; for vec types, returns the
// stored components.  Returns false for non-constant or non-float
// types (bool / int / etc. — outside scope today).
bool extractFloatComponents(IRFunction& fn, IRValueID id,
                            std::vector<float>& out)
{
    IRValue* v = fn.getValue(id);
    if (!v) return false;
    auto* c = dynamic_cast<IRConstant*>(v);
    if (!c) return false;
    if (std::holds_alternative<float>(c->value))
    {
        out = { std::get<float>(c->value) };
        return true;
    }
    if (std::holds_alternative<std::vector<float>>(c->value))
    {
        out = std::get<std::vector<float>>(c->value);
        return true;
    }
    return false;
}

bool extractIntegerScalar(IRFunction& fn, IRValueID id, uint32_t& rawBits, bool& isUnsigned)
{
    IRValue* v = fn.getValue(id);
    auto* c = v ? dynamic_cast<IRConstant*>(v) : nullptr;
    if (!c) return false;
    isUnsigned = (c->type.baseType == IRType::UInt32);
    if (std::holds_alternative<int32_t>(c->value))
    {
        rawBits = static_cast<uint32_t>(std::get<int32_t>(c->value));
        return true;
    }
    if (std::holds_alternative<uint32_t>(c->value))
    {
        rawBits = std::get<uint32_t>(c->value);
        isUnsigned = true;
        return true;
    }
    if (std::holds_alternative<bool>(c->value))
    {
        rawBits = std::get<bool>(c->value) ? 1 : 0;
        return true;
    }
    return false;
}

bool extractIntScalar(IRFunction& fn, IRValueID id, int32_t& out)
{
    uint32_t raw = 0;
    bool isUnsigned = false;
    if (extractIntegerScalar(fn, id, raw, isUnsigned))
    {
        out = static_cast<int32_t>(raw);
        return true;
    }
    return false;
}

// Broadcast a 1-component vector to N components by repeating the
// scalar.  No-op when src.size() == n.  Returns false on length
// mismatch (e.g. mixing vec3 + vec4 with no obvious broadcast).
bool broadcastTo(std::vector<float>& v, size_t n)
{
    if (v.size() == n) return true;
    if (v.size() == 1)
    {
        v.resize(n, v[0]);
        return true;
    }
    return false;
}
}  // namespace

IRValueID IRBuilder::tryFoldBinaryOp(IROp op, const IRTypeInfo& resultType,
                                      IRValueID lhs, IRValueID rhs)
{
    uint32_t rawA = 0, rawB = 0;
    bool isUnsignedA = false, isUnsignedB = false;
    const bool integers = extractIntegerScalar(*currentFunction_, lhs, rawA, isUnsignedA) &&
        extractIntegerScalar(*currentFunction_, rhs, rawB, isUnsignedB);
    // `float k = 5;` keeps the literal's integer, so `k / 2` arrives here with
    // two integers and a float result: it is 2.5 and not 2.  The integers stay
    // exact until the one rounding of the result: 16777217 - 16777216 is 1.
    // 0 / 0 is 0, as in the float fold; another division by 0 is not folded.
    if (integers && (resultType.baseType == IRType::Float32 || resultType.baseType == IRType::Float16) &&
        (op == IROp::Add || op == IROp::Sub || op == IROp::Mul || (op == IROp::Div && (rawB != 0 || rawA == 0))))
    {
        const auto value = [](uint32_t raw, bool isUnsigned) {
            return isUnsigned ? static_cast<double>(raw) : static_cast<double>(static_cast<int32_t>(raw));
        };
        const double x = value(rawA, isUnsignedA), y = value(rawB, isUnsignedB);
        const double exact = op == IROp::Add ? x + y : op == IROp::Sub ? x - y
                           : op == IROp::Mul ? x * y : y == 0 ? 0.0 : x / y;
        // The zero of a half has no sign: half 0 / int -2 is +0, float 0 / -2 is -0.
        if (resultType.baseType == IRType::Float16 && exact == 0) return createConstant(resultType, 0.0f);
        return createConstant(resultType, static_cast<float>(exact));
    }
    if (integers)
    {
        const bool isUnsigned = isUnsignedA || isUnsignedB || resultType.baseType == IRType::UInt32;
        if (isUnsigned)
        {
            const uint32_t ua = rawA;
            const uint32_t ub = rawB;
            uint32_t ur = 0;
            bool valid = true;
            switch (op)
            {
            case IROp::Add: ur = ua + ub; break;
            case IROp::Sub: ur = ua - ub; break;
            case IROp::Mul: ur = ua * ub; break;
            case IROp::Div:
                if (ub == 0) return InvalidIRValue;
                ur = ua / ub;
                break;
            case IROp::Mod:
                if (ub == 0) return InvalidIRValue;
                ur = ua % ub;
                break;
            case IROp::And: ur = ua & ub; break;
            case IROp::Or:  ur = ua | ub; break;
            case IROp::Xor: ur = ua ^ ub; break;
            case IROp::Shl: ur = ua << (ub & 31); break;
            case IROp::Shr:
                if (resultType.baseType == IRType::Int32)   // -8 >> 1u is -4
                {
                    ur = static_cast<uint32_t>(static_cast<int32_t>(ua) >> (ub & 31));
                    break;
                }
                [[fallthrough]];
            case IROp::UShr: ur = ua >> (ub & 31); break;
            default: valid = false; break;
            }
            if (valid)
            {
                if (resultType.baseType == IRType::Int32)
                    return createConstant(static_cast<int32_t>(ur));
                if (resultType.baseType == IRType::Bool)
                    return createConstant(ur != 0);
                if (resultType.baseType == IRType::Float32 || resultType.baseType == IRType::Float16)
                    return createConstant(resultType, static_cast<float>(ur));
                return createConstant(ur);
            }
        }
        else
        {
            const int32_t ia = static_cast<int32_t>(rawA);
            const int32_t ib = static_cast<int32_t>(rawB);
            int32_t r = 0;
            bool valid = true;
            switch (op)
            {
            case IROp::Add: r = static_cast<int32_t>(static_cast<uint32_t>(ia) + static_cast<uint32_t>(ib)); break;
            case IROp::Sub: r = static_cast<int32_t>(static_cast<uint32_t>(ia) - static_cast<uint32_t>(ib)); break;
            case IROp::Mul: r = static_cast<int32_t>(static_cast<uint32_t>(ia) * static_cast<uint32_t>(ib)); break;
            case IROp::Div:
                if (ib == 0 || (ia == INT32_MIN && ib == -1)) return InvalidIRValue;
                r = ia / ib;
                break;
            case IROp::Mod:
                if (ib == 0 || (ia == INT32_MIN && ib == -1)) return InvalidIRValue;
                r = ia % ib;
                break;
            case IROp::And: r = ia & ib; break;
            case IROp::Or:  r = ia | ib; break;
            case IROp::Xor: r = ia ^ ib; break;
            case IROp::Shl:
                r = static_cast<int32_t>(static_cast<uint32_t>(ia) << (ib & 31));
                break;
            case IROp::Shr:
                r = ia >> (ib & 31);
                break;
            case IROp::UShr:
                r = static_cast<int32_t>(static_cast<uint32_t>(ia) >> (ib & 31));
                break;
            default:
                valid = false;
                break;
            }
            if (valid)
            {
                if (resultType.baseType == IRType::UInt32)
                    return createConstant(static_cast<uint32_t>(r));
                // true + true is 2 and false - true is -1.  A bool constant
                // cannot hold that, so the program computes it.
                if (resultType.baseType == IRType::Bool && r != 0 && r != 1)
                    return InvalidIRValue;
                if (resultType.baseType == IRType::Bool)
                    return createConstant(r != 0);
                if (resultType.baseType == IRType::Float32 || resultType.baseType == IRType::Float16)
                    return createConstant(resultType, static_cast<float>(r));
                return createConstant(r);
            }
        }
    }

    // A float constant with an INTEGER constant (`1.8556f * 255 / 224`): the
    // integer is promoted to float, exactly as the runtime conversion would,
    // and the operation folds.  Two integers never reach here (handled above
    // as integer arithmetic), and a bool is not promoted.
    const bool floatResult =
        resultType.baseType == IRType::Float32 || resultType.baseType == IRType::Float16 ||
        resultType.elementType == IRType::Float32 || resultType.elementType == IRType::Float16;
    const auto floatOperand = [&](IRValueID id, std::vector<float>& out) {
        if (extractFloatComponents(*currentFunction_, id, out)) return true;
        auto* c = dynamic_cast<IRConstant*>(currentFunction_->getValue(id));
        if (!c) return false;
        // An int next to an int vector, whose lanes are held as floats.
        if (const auto* i = std::get_if<int32_t>(&c->value);
            i && resultType.isVector() && resultType.elementType == IRType::Int32 && std::abs(int64_t(*i)) <= 16777216)
        {
            out = { static_cast<float>(*i) };
            return true;
        }
        if (!floatResult) return false;
        if (std::holds_alternative<int32_t>(c->value)) {
            out = { static_cast<float>(std::get<int32_t>(c->value)) };
            return true;
        }
        if (std::holds_alternative<uint32_t>(c->value)) {
            out = { static_cast<float>(std::get<uint32_t>(c->value)) };
            return true;
        }
        return false;
    };
    std::vector<float> a, b;
    if (!floatOperand(lhs, a)) return InvalidIRValue;
    if (!floatOperand(rhs, b)) return InvalidIRValue;

    // Both operands are float constants.  Broadcasting scalar to vector
    // allows `vec4 * scalar`, `scalar + vec2`, etc., without emitting
    // runtime math for values already known at compile time.
    const size_t n = std::max(a.size(), b.size());
    if (!broadcastTo(a, n) || !broadcastTo(b, n))
        return InvalidIRValue;

    // A CONSTANT DIVISION BY ZERO IS NOT ONE CASE BUT THREE, and the
    // established compiler distinguishes them (zero-division-constant-fold, measured on the established compiler by
    // reading every instruction and every const block of its container):
    //
    //   every denominator non-zero            fold per lane, like any op
    //   every denominator zero AND every       fold each lane to its
    //     numerator zero                       NUMERATOR, sign preserved
    //   anything else                          DO NOT FOLD - the established compiler
    //                                          emits a runtime reciprocal
    //
    // 0/0 folding to the NUMERATOR rather than to +0 is measured, not
    // assumed: -0.0/0.0 gives -0.0 and 0.0/-0.0 gives +0.0.  (At vector
    // width the +0 and -0 lanes are then merged by the const-block packing
    // rule, since they compare equal - that is literal-vector-dedup-swizzle's job, not this
    // one's.)
    //
    // The third case is why this cannot be "drop the guard": the established compiler
    // leaves x/0 as a runtime RCP, and it leaves a MIXED denominator vector
    // alone even when every zero-denominator lane has a zero numerator -
    // float4(0,0,2,3) / float4(0,0,2,1) is emitted as RCP/MUL, not folded.
    if (op == IROp::Div)
    {
        bool everyDenominatorZero = true;
        bool everyZeroDenominatorHasZeroNumerator = true;
        bool anyDenominatorZero = false;
        for (size_t i = 0; i < n; ++i)
        {
            if (b[i] == 0.0f)
            {
                anyDenominatorZero = true;
                if (a[i] != 0.0f) everyZeroDenominatorHasZeroNumerator = false;
            }
            else
            {
                everyDenominatorZero = false;
            }
        }
        if (anyDenominatorZero &&
            !(everyDenominatorZero && everyZeroDenominatorHasZeroNumerator))
        {
            return InvalidIRValue;
        }
    }

    std::vector<float> r(n, 0.0f);
    for (size_t i = 0; i < n; ++i)
    {
        switch (op)
        {
        case IROp::Add: r[i] = a[i] + b[i]; break;
        case IROp::Sub: r[i] = a[i] - b[i]; break;
        case IROp::Mul: r[i] = a[i] * b[i]; break;
        case IROp::Div:
            // Reaching here with a zero denominator means the whole
            // expression is 0/0 in every lane, checked above; the result is
            // the numerator itself so that -0 survives as -0.
            if (b[i] == 0.0f) { r[i] = a[i]; break; }
            r[i] = a[i] / b[i];
            // int vectors are held as floats here; their quotient is cut
            // toward zero like a scalar one (+ 0: an int has no -0).
            if (resultType.elementType == IRType::Int32 || resultType.elementType == IRType::UInt32)
                r[i] = static_cast<float>(std::trunc(static_cast<double>(a[i]) / b[i])) + 0.0f;
            break;
        case IROp::Min: r[i] = constantMin(a[i], b[i]); break;
        case IROp::Max: r[i] = constantMax(a[i], b[i]); break;
        default: return InvalidIRValue;
        }
    }

    // Materialise the folded value as a fresh IRConstant.  Scalar
    // results stay as a single float; vector results carry the full
    // component list.
    if (n == 1)
        return createConstant(r[0]);
    return createConstant(resultType, r);
}

IRValueID IRBuilder::tryFoldUnaryOp(IROp op, const IRTypeInfo& resultType,
                                     IRValueID operand)
{
    uint32_t rawA = 0;
    bool isUnsignedA = false;
    if (extractIntegerScalar(*currentFunction_, operand, rawA, isUnsignedA))
    {
        if (op == IROp::Not)
        {
            if (isUnsignedA || resultType.baseType == IRType::UInt32)
                return createConstant(~rawA);
            return createConstant(static_cast<int32_t>(~rawA));
        }
        if (op == IROp::Neg)
        {
            if (isUnsignedA || resultType.baseType == IRType::UInt32)
                return createConstant(static_cast<uint32_t>(-static_cast<int64_t>(rawA)));
            return createConstant(static_cast<int32_t>(-rawA));
        }
        if (op == IROp::IntToFloat)
        {
            if (isUnsignedA)
                return createConstant(resultType, static_cast<float>(rawA));
            else
                return createConstant(resultType, static_cast<float>(static_cast<int32_t>(rawA)));
        }
    }

    std::vector<float> a;
    if (!extractFloatComponents(*currentFunction_, operand, a)) return InvalidIRValue;
    if (op == IROp::FloatToInt)
    {
        if (a.size() == 1)
        {
            if (resultType.baseType == IRType::Bool)
                return createConstant(a[0] != 0.0f);
            if (resultType.baseType == IRType::UInt32) return createConstant(lowWord(a[0]));
            if (std::isnan(a[0]) || std::isinf(a[0]) || a[0] < -2147483648.0f || a[0] >= 2147483648.0f)
                return createConstant(static_cast<int32_t>(-2147483648LL));
            return createConstant(static_cast<int32_t>(a[0]));
        }
        return InvalidIRValue;
    }
    std::vector<float> r(a.size(), 0.0f);
    for (size_t i = 0; i < a.size(); ++i)
    {
        switch (op)
        {
        case IROp::Neg:  r[i] = -a[i]; break;
        case IROp::Abs:  r[i] = std::fabs(a[i]); break;
        case IROp::Sqrt:
            if (a[i] < 0.0f) return InvalidIRValue;  // leave NaN to runtime
            r[i] = std::sqrt(a[i]); break;
        case IROp::RSqrt:
            if (a[i] <= 0.0f) return InvalidIRValue;
            r[i] = 1.0f / std::sqrt(a[i]); break;
        case IROp::Floor: r[i] = std::floor(a[i]); break;
        case IROp::Ceil:  r[i] = std::ceil(a[i]); break;
        case IROp::HalfToFloat:
        case IROp::FloatToHalf:
            r[i] = IRUtils::roundToHalf(a[i]);
            break;
        default: return InvalidIRValue;
        }
    }
    if (a.size() == 1)
        return createConstant(resultType, r[0]);
    return createConstant(resultType, r);
}

IRValueID IRBuilder::tryFoldVecConstruct(const IRTypeInfo& resultType,
                                          const std::vector<IRValueID>& args,
                                          std::optional<BaseType> baseTypeOverride)
{
    const bool floatResult = resultType.elementType == IRType::Float32 ||
                             resultType.elementType == IRType::Float16;
    const bool intResult = resultType.elementType == IRType::Int32 ||
                           resultType.elementType == IRType::UInt32 ||
                           resultType.elementType == IRType::Bool;
    if (!floatResult && !intResult)
        return InvalidIRValue;

    BaseType targetBase = BaseType::Float;
    if (baseTypeOverride.has_value())
    {
        targetBase = *baseTypeOverride;
    }
    else
    {
        switch (resultType.elementType)
        {
        case IRType::Bool:    targetBase = BaseType::Bool; break;
        case IRType::Int32:   targetBase = BaseType::Int; break;
        case IRType::UInt32:  targetBase = BaseType::UInt; break;
        case IRType::Float16: targetBase = BaseType::Half; break;
        case IRType::Float32: targetBase = BaseType::Float; break;
        default: return InvalidIRValue;
        }
    }

    auto extractScalars = [&](IRValueID id, std::vector<ConstEvalScalar>& out) -> bool
    {
        IRValue* v = currentFunction_->getValue(id);
        auto* c = v ? dynamic_cast<IRConstant*>(v) : nullptr;
        if (!c) return false;

        if (std::holds_alternative<int32_t>(c->value))
        {
            out.push_back(ConstEvalScalar::fromInt(std::get<int32_t>(c->value)));
            return true;
        }
        if (std::holds_alternative<uint32_t>(c->value))
        {
            out.push_back(ConstEvalScalar::fromUInt(std::get<uint32_t>(c->value)));
            return true;
        }
        if (std::holds_alternative<bool>(c->value))
        {
            out.push_back(ConstEvalScalar::fromBool(std::get<bool>(c->value)));
            return true;
        }
        if (std::holds_alternative<float>(c->value))
        {
            out.push_back(ConstEvalScalar::fromFloat(std::get<float>(c->value)));
            return true;
        }
        if (std::holds_alternative<std::vector<float>>(c->value))
        {
            const auto& vf = std::get<std::vector<float>>(c->value);
            for (size_t i = 0; i < vf.size(); ++i)
            {
                if (!c->intValues.empty() && i < c->intValues.size())
                {
                    if (c->type.elementType == IRType::Int32)
                        out.push_back(ConstEvalScalar::fromInt(c->intValues[i]));
                    else if (c->type.elementType == IRType::UInt32)
                        out.push_back(ConstEvalScalar::fromUInt(static_cast<uint64_t>(c->intValues[i])));
                    else if (c->type.elementType == IRType::Bool)
                        out.push_back(ConstEvalScalar::fromBool(c->intValues[i] != 0));
                    else
                        out.push_back(ConstEvalScalar::fromFloat(vf[i]));
                }
                else
                {
                    out.push_back(ConstEvalScalar::fromFloat(vf[i]));
                }
            }
            return true;
        }
        return false;
    };

    std::vector<ConstEvalScalar> rawComponents;
    for (IRValueID a : args)
    {
        if (!extractScalars(a, rawComponents))
            return InvalidIRValue;
    }

    if (rawComponents.size() == 1 && resultType.vectorSize > 1)
    {
        broadcastFirst(rawComponents, static_cast<size_t>(resultType.vectorSize));
    }
    if (rawComponents.size() != static_cast<size_t>(resultType.vectorSize))
        return InvalidIRValue;

    std::vector<float> all;
    std::vector<int64_t> allInts;
    all.reserve(rawComponents.size());

    const bool isIntOrBoolTarget = (targetBase == BaseType::Int ||
                                    targetBase == BaseType::UInt ||
                                    targetBase == BaseType::Bool ||
                                    targetBase == BaseType::Short ||
                                    targetBase == BaseType::UShort ||
                                    targetBase == BaseType::Char ||
                                    targetBase == BaseType::UChar);
    if (isIntOrBoolTarget)
        allInts.reserve(rawComponents.size());

    for (const auto& raw : rawComponents)
    {
        ConstEvalScalar converted;
        if (!convertScalar(raw, targetBase, converted))
            return InvalidIRValue;
        all.push_back(static_cast<float>(converted.asDouble()));
        if (isIntOrBoolTarget)
            allInts.push_back(converted.asInt64());
    }

    return createConstant(resultType, all, allInts);
}

IRValueID IRBuilder::buildBinaryExpr(BinaryExpr* expr)
{
    // `a, b`: evaluate a for its effects, then the value is b.
    if (expr->op == BinaryOp::Comma)
    {
        buildExpr(expr->left.get());
        return buildExpr(expr->right.get());
    }

    // Handle assignment specially
    if (TypeOperations::isAssignmentOp(expr->op))
    {
        if (expr->op == BinaryOp::Assign && expr->right->kind == ExprKind::Constructor &&
            getStructFields(expr->left->resolvedType.get()))
        {
            // A constructor supplies leaf bindings, not a whole-struct SSA value.
            // Collect its complete RHS before replacing any destination leaf.
            std::string destination;
            ExprNode* root = expr->left.get();
            while (root && root->kind == ExprKind::MemberAccess)
                root = static_cast<MemberAccessExpr*>(root)->object.get();
            auto* identifier = root && root->kind == ExprKind::Identifier
                ? static_cast<IdentifierExpr*>(root) : nullptr;
            const DeclNode* declaration = identifier ? identifier->resolvedDecl : nullptr;
            // A file-scope `static` struct is a variable like a local one.
            bool supportedDestination = declaration && declaration->kind == DeclKind::Variable &&
                                        (!globalDeclarations_.count(declaration) || staticStructs_.count(declaration->name));
            if (declaration && declaration->kind == DeclKind::Parameter)
            {
                // The entry's outputs, and any parameter of an inlined function.
                const auto* parameter = static_cast<const ParamDecl*>(declaration);
                const bool ofEntry = currentFunction_->isEntryPoint && currentFunctionDecl_ &&
                    std::any_of(currentFunctionDecl_->parameters.begin(), currentFunctionDecl_->parameters.end(),
                        [&](const auto& own) { return own.get() == parameter; });
                supportedDestination = parameter->storage != StorageQualifier::Uniform &&
                    (!ofEntry || parameter->storage == StorageQualifier::Out ||
                     parameter->storage == StorageQualifier::InOut);
            }
            if (expr != statementExpr_ || !supportedDestination || !storageKey(expr->left.get(), destination))
            {
                error(expr->loc, "struct constructor assignment requires a named variable, parameter or entry output "
                                 "and a statement of its own (struct-constructor-assignment)");
                return InvalidIRValue;
            }
            if (buildLocalStructInitializer(destination, expr->left->resolvedType.get(), expr->right.get(), true))
                emitEntryStructOutputs(expr->left.get());
            return InvalidIRValue;
        }
        // `G = IN` where IN is a flattened uniform struct entry parameter:
        // IN has no whole-struct value, so copy its member bindings onto
        // G's member keys (libretro: `IN_global = IN;` and helpers that
        // read IN_global.texture_size).  A chain `H = (G = IN)` copies to
        // every destination.  The source members are SNAPSHOT before any
        // destination is cleared, so `IN = IN` (or an overlapping path)
        // cannot erase what it copies (review); each destination's
        // old members are dropped so an absent source member cannot leave
        // an older value behind.
        if (expr->op == BinaryOp::Assign)
        {
            std::vector<ExprNode*> destinations{expr->left.get()};
            ExprNode* source = expr->right.get();
            while (source && source->kind == ExprKind::Binary &&
                   static_cast<BinaryExpr*>(source)->op == BinaryOp::Assign)
            {
                destinations.push_back(static_cast<BinaryExpr*>(source)->left.get());
                source = static_cast<BinaryExpr*>(source)->right.get();
            }
            if (source && source->kind == ExprKind::Identifier &&
                flattenedUniformStructParams_.count(static_cast<IdentifierExpr*>(source)->name) &&
                !nameToValue_.count(static_cast<IdentifierExpr*>(source)->name))
            {
                const std::string from = static_cast<IdentifierExpr*>(source)->name;
                // The copy produces no value: used as one (f(G = IN), (G = IN).a)
                // it would read nothing, so it refuses by name instead.
                if (expr != statementExpr_)
                {
                    error(expr->loc, "a copy of uniform struct entry parameter '" + from +
                          "' is only supported as a statement, not used as a value "
                          "(uniform-struct-entry-parameter)");
                    return InvalidIRValue;
                }
                std::vector<std::pair<std::string, IRValueID>> members;
                for (const auto& entry : nameToValue_)
                    if (entry.first.compare(0, from.size() + 1, from + ".") == 0)
                        members.emplace_back(entry.first.substr(from.size()), entry.second);
                for (ExprNode* destination : destinations)
                {
                    std::string to;
                    if (!storageKey(destination, to))
                    {
                        error(expr->loc, "a uniform struct entry parameter can only be copied into a "
                                         "named struct variable (uniform-struct-entry-parameter)");
                        return InvalidIRValue;
                    }
                    for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
                        if (it->first.compare(0, to.size() + 1, to + ".") == 0) it = nameToValue_.erase(it);
                        else ++it;
                    for (const auto& member : members) nameToValue_[to + member.first] = member.second;
                }
                return InvalidIRValue;
            }
        }
        if (expr->op == BinaryOp::Assign && assignStructValue(expr)) return InvalidIRValue;
        if (expr->op == BinaryOp::Assign && expr->left->resolvedType && expr->left->resolvedType->isArray())
        {
            copyArrayValue(expr->left, expr->right);
            return InvalidIRValue;
        }
        KeptStructCalls kept(*this);
        IRValueID rhsValue = expr->op == BinaryOp::Assign && KeptStructCalls::returnsStruct(*this, expr->right.get())
            ? kept.build(expr->right.get()) : buildExpr(expr->right.get());

        if (expr->op == BinaryOp::Assign)
        {
            std::string destination;
            if (storageKey(expr->left.get(), destination))
                copyArrayAggregate(destination, expr->right.get(), expr->left->resolvedType.get());
        }

        // For compound assignments, compute the new value
        if (expr->op != BinaryOp::Assign)
        {
            // Resolve an array lvalue once. Reading and then rebuilding its
            // selector for the write would execute a[k++] twice.
            std::string arrayKey;
            int32_t arrayIndex = 0;
            const bool arrayTarget = expr->left->kind == ExprKind::Index &&
                getExprType(static_cast<IndexExpr*>(expr->left.get())->array.get()).isArray();
            if (arrayTarget && !resolveTrackedArrayElement(
                    static_cast<IndexExpr*>(expr->left.get()), arrayKey, arrayIndex))
                return InvalidIRValue;
            IRValueID lhsValue = arrayTarget
                ? readTrackedArrayElement(static_cast<IndexExpr*>(expr->left.get()), arrayKey, arrayIndex)
                : buildExpr(expr->left.get());
            IROp op;
            switch (expr->op)
            {
            case BinaryOp::AddAssign: op = IROp::Add; break;
            case BinaryOp::SubAssign: op = IROp::Sub; break;
            case BinaryOp::MulAssign: op = IROp::Mul; break;
            case BinaryOp::DivAssign: op = IROp::Div; break;
            case BinaryOp::ModAssign: op = IROp::Mod; break;
            case BinaryOp::AndAssign: op = IROp::And; break;
            case BinaryOp::OrAssign: op = IROp::Or; break;
            case BinaryOp::XorAssign: op = IROp::Xor; break;
            case BinaryOp::ShiftLeftAssign: op = IROp::Shl; break;
            case BinaryOp::ShiftRightAssign: op = IROp::Shr; break;
            default: op = IROp::Add; break;
            }
            // a op= v with a scalar a and a vector v is a op v.x, computed in
            // the COMMON type of a and v's elements (float over half over int)
            // and only then converted to a's (measured: int a = 3;
            // a *= float2(1.5, 9) is 4; float a = .5; a *= int2(3, 9) is 1.5;
            // float a = 1.000244140625; a *= half2(1, 2) keeps the float a;
            // half a *= float2 multiplies in float - review).
            bool narrowedCompound = false;
            rhsValue = knownToNarrow(expr->right.get(), expr->left.get(), rhsValue);
            if (isNarrowExpr(expr->left.get()))
            {
                const BaseType left = expr->left->resolvedType->baseType;
                const TypeNode* right = expr->right->resolvedType.get();
                const bool wide = right && (right->baseType == BaseType::Float ||
                                            (right->baseType == BaseType::Half && left == BaseType::Fixed));
                if (const IRValueID folded = foldNarrowArithmetic(
                        op, left, getExprType(expr->left.get()), lhsValue, rhsValue, !wide);
                    folded != InvalidIRValue)
                {
                    rhsValue = folded;
                    narrowedCompound = true;
                }
            }
            const bool bits = isBitOp(op);
            if (const IRValueID known = bits ? foldBitOperation(op, expr->left->resolvedType.get(), expr, lhsValue, rhsValue)
                                             : InvalidIRValue; known != InvalidIRValue)
            {
                rhsValue = known;
                narrowedCompound = true;
            }
            // unsigned char2 k = 255; k += 1; is a sum of constants too.
            if (!narrowedCompound && expr->left->resolvedType && isSmallInteger(expr->left->resolvedType->baseType) &&
                !holdsFloats(getExprType(expr->right.get())))
                if (const IRValueID small = foldSmallIntegers(op, getExprType(expr->left.get()), lhsValue, rhsValue);
                    small != InvalidIRValue)
                {
                    rhsValue = small;
                    narrowedCompound = true;
                }
            // int k = -7; k /= 2u; divides as unsigned int and stores an int.
            // A scalar takes the first number of a vector.
            if (const IRTypeInfo right = getExprType(expr->right.get()); !narrowedCompound && !bits && !holdsFloats(right))
            {
                // A small type divides in the common type, next to an int as an int.
                IRTypeInfo operation = getExprType(expr->left.get());
                IRValueID left = lhsValue, number = rhsValue;
                const bool natural = (right.isVector() ? right.elementType : right.baseType) == IRType::UInt32 &&
                                     !isSmallInteger(expr->right.get());
                const auto common = commonSmallType(expr->left.get(), expr->right.get());
                if (common)
                {
                    left = constantAsSmall(expr->left.get(), *common, left);
                    number = constantAsSmall(expr->right.get(), *common, number);
                }
                if (isSmallInteger(expr->left.get()))
                    (operation.isVector() ? operation.elementType : operation.baseType) =
                        natural || (common && isUnsignedSmall(*common)) ? IRType::UInt32 : IRType::Int32;
                if (const IRValueID known = foldIntegerNumbers(op, operation, left, number, natural); known != InvalidIRValue)
                {
                    rhsValue = known;
                    narrowedCompound = true;
                }
            }
            if (!narrowedCompound)
            {
                const IRTypeInfo leftType = getExprType(expr->left.get());
                const IRTypeInfo rightType = getExprType(expr->right.get());
                if (!leftType.isVector() && !leftType.isMatrix() && leftType.arraySize == 0 &&
                    rightType.isVector() && !rightType.isMatrix() && rightType.arraySize == 0)
                {
                    IRTypeInfo laneType = leftType;
                    laneType.baseType = rightType.elementType;
                    const IRValueID lane = emitInstruction(IROp::VecExtract, laneType,
                        {rhsValue, createConstant(static_cast<int32_t>(0))}, expr->loc);
                    if (laneType.baseType == leftType.baseType)
                    {
                        rhsValue = emitBinaryOp(op, leftType, lhsValue, lane, expr->loc);
                    }
                    else
                    {
                        // Raise both to the common type, operate there, convert to a's.
                        const auto rank = [](IRType t) {
                            return t == IRType::Float32 ? 2 : t == IRType::Float16 ? 1 : 0;
                        };
                        const IRTypeInfo& common =
                            rank(laneType.baseType) >= rank(leftType.baseType) ? laneType : leftType;
                        const IRValueID wideLhs = emitScalarConversion(leftType, common, lhsValue, expr->loc);
                        const IRValueID wideLane = emitScalarConversion(laneType, common, lane, expr->loc);
                        const IRValueID wide = emitBinaryOp(op, common, wideLhs, wideLane, expr->loc);
                        // The store makes a number 0 or 1 for a bool.
                        rhsValue = leftType.baseType == IRType::Bool
                            ? wide : emitScalarConversion(common, leftType, wide, expr->loc);
                    }
                    narrowedCompound = true;
                }
            }
            const IRTypeInfo compoundType = getExprType(expr->left.get());
            const IRTypeInfo rhsType = getExprType(expr->right.get());
            if (compoundType.isMatrix() && !compoundType.isArray() &&
                compoundType.elementType == IRType::Float32 && rhsType.isScalar() &&
                (op == IROp::Add || op == IROp::Sub || op == IROp::Mul || op == IROp::Div))
            {
                rhsValue = prepareFloatMatrixScalar(rhsType, rhsValue, expr->loc);
                if (rhsValue == InvalidIRValue) return rhsValue;
            }
            if (!narrowedCompound)
            {
                // `int k; k += t.x;` adds in the float type and converts the
                // sum: the store below cuts it (measured).  A bool with a
                // number adds in the number's type and the store makes it 0
                // or 1; bool += bool stays 2 (measured).
                IRTypeInfo operation = compoundType;
                const auto element = [](IRTypeInfo& t) -> IRType& { return t.isVector() ? t.elementType : t.baseType; };
                IRTypeInfo right = rhsType;
                const bool floatRight = element(right) == IRType::Float32 || element(right) == IRType::Float16;
                const bool intRight = element(right) == IRType::Int32 || element(right) == IRType::UInt32;
                if (!operation.isMatrix() && !right.isMatrix() &&
                    (((element(operation) == IRType::Int32 || element(operation) == IRType::UInt32) && floatRight) ||
                     (element(operation) == IRType::Bool && (floatRight || intRight))))
                    element(operation) = element(right);
                // The counter of a loop that is expanded round by round stays
                // a constant (tryExpandConstantLoop), and so does an int, as
                // after `i = i + 1`.
                const bool integers = !operation.isMatrix() && operation.arraySize == 0 &&
                    (element(operation) == IRType::Int32 || element(operation) == IRType::UInt32);
                const IRValueID folded = integers || (constantLoopDepth_ > 0 && operation.isScalar())
                    ? tryFoldBinaryOp(op, operation, lhsValue, rhsValue) : InvalidIRValue;
                rhsValue = folded != InvalidIRValue ? folded : emitBinaryOp(op, operation, lhsValue, rhsValue, expr->loc);
            }
            if (arrayTarget)
            {
                rhsValue = coerceAssignmentValue(expr->left.get(), rhsValue);
                writeTrackedArrayElement(static_cast<IndexExpr*>(expr->left.get()), arrayKey, arrayIndex, rhsValue);
                return rhsValue;
            }
        }

        if (expr->op == BinaryOp::Assign)
        {
            const IRTypeInfo targetType = getExprType(expr->left.get());
            const IRTypeInfo sourceType = getExprType(expr->right.get());
            if (targetType.isMatrix() && sourceType.isScalar() &&
                (targetType.elementType == IRType::Float32 || targetType.elementType == IRType::Float16))
            {
                // Preserve the RHS declared type: inferring it from the
                // current binding alone can hide an untruncated int local.
                rhsValue = emitScalarMatrixBroadcast(sourceType, targetType, rhsValue, expr->loc);
                if (rhsValue == InvalidIRValue) return rhsValue;
            }
        }
        return buildAssignment(expr->left.get(), rhsValue, expr->op == BinaryOp::Assign ? expr->right.get() : nullptr);
    }

    // Regular binary expression
    const bool logical = expr->op == BinaryOp::LogicalAnd || expr->op == BinaryOp::LogicalOr;
    // Only a SCALAR && / || short-circuits; on vectors Cg evaluates both
    // operands component-wise, so the right side is not a short-circuit RHS
    // (measured: the established compiler accepts (t > 0.1) && (sqrt(t) < 0.8) on float4).
    const bool shortCircuit = logical && getExprType(expr).isScalar();
    IRValueID leftValue = buildExpr(expr->left.get());
    if (logical)
        leftValue = normalizeCondition(expr->left.get(), leftValue);
    if (shortCircuit)
        ++shortCircuitRhsDepth_;
    IRValueID rightValue = buildExpr(expr->right.get());
    if (logical)
    {
        // The comparison belongs to the RHS as well. Preserve its existing
        // short-circuit provenance and never evaluate either expression twice.
        rightValue = normalizeCondition(expr->right.get(), rightValue);
    }
    if (shortCircuit)
        --shortCircuitRhsDepth_;

    if (!logical && !TypeOperations::isBitwiseOp(expr->op))
    {
        leftValue = knownToNarrow(expr->left.get(), expr->right.get(), leftValue);
        rightValue = knownToNarrow(expr->right.get(), expr->left.get(), rightValue);
    }

    IROp op = binaryOpToIROp(expr->op);
    IRTypeInfo resultType = getExprType(expr);

    // An int is converted to unsigned next to an unsigned int: -1 is not less
    // than 1u.  Only constants: a run-time value stays the float it is on the
    // hardware, as the established compiler has it (measured).
    if (op == IROp::CmpEq || op == IROp::CmpNe || op == IROp::CmpLt || op == IROp::CmpLe ||
        op == IROp::CmpGt || op == IROp::CmpGe)
    {
        const auto element = [](const IRTypeInfo& t) { return t.isVector() ? t.elementType : t.baseType; };
        IRType l = element(getExprType(expr->left.get())), r = element(getExprType(expr->right.get()));
        // An unsigned short or char is compared as an int: -8 < (unsigned short)1.
        const auto promote = [&](const ExprNode* side, IRType& type, IRValueID& value) {
            if (!side->resolvedType || !isSmallInteger(side->resolvedType->baseType)) return;
            type = IRType::Int32;
            const auto* number = dynamic_cast<const IRConstant*>(currentFunction_->getValue(value));
            if (number && std::holds_alternative<uint32_t>(number->value))
                value = createConstant(static_cast<int32_t>(std::get<uint32_t>(number->value)));
        };
        if (const auto common = commonSmallType(expr->left.get(), expr->right.get()))
        {
            leftValue = constantAsSmall(expr->left.get(), *common, leftValue);
            rightValue = constantAsSmall(expr->right.get(), *common, rightValue);
            l = r = isUnsignedSmall(*common) ? IRType::UInt32 : IRType::Int32;
        }
        else
        {
            promote(expr->left.get(), l, leftValue);
            promote(expr->right.get(), r, rightValue);
        }
        // Two constants are compared here, as whole numbers: 4294967295 and
        // 4294967294 are the same float.
        if (const IRValueID known = compareIntegerConstants(op, resultType, l, r, leftValue, rightValue);
            known != InvalidIRValue)
            return known;
        // 2x < 2 compares two fixed numbers, both 1.99902.
        if (std::vector<double> lanes; comparesAsFixed(expr) &&
            numberLanes(leftValue, lanes) && numberLanes(rightValue, lanes))
        {
            leftValue = constantToFixed(leftValue);
            rightValue = constantToFixed(rightValue);
        }
        if (l == IRType::Int32 && r == IRType::UInt32) leftValue = constantToUnsigned(leftValue);
        if (l == IRType::UInt32 && r == IRType::Int32) rightValue = constantToUnsigned(rightValue);
    }
    if (isBitOp(op))
        if (const IRValueID folded = foldBitOperation(op, expr->resolvedType.get(), expr, leftValue, rightValue);
            folded != InvalidIRValue)
            return folded;
    // Two shorts give a short: (short)16384 + (short)16384 is -32768.
    const bool arithmetic = op == IROp::Add || op == IROp::Sub || op == IROp::Mul || op == IROp::Div || op == IROp::Mod;
    if (const auto common = arithmetic ? commonSmallType(expr->left.get(), expr->right.get()) : std::nullopt)
    {
        leftValue = constantAsSmall(expr->left.get(), *common, leftValue);
        rightValue = constantAsSmall(expr->right.get(), *common, rightValue);
    }
    const auto cutSmall = [&](IRValueID number) {
        return arithmetic && expr->resolvedType && isSmallInteger(expr->resolvedType->baseType)
            ? smallIntegerConstant(expr->resolvedType.get(), number, false) : number;
    };
    if (const IRValueID folded = foldIntegerNumbers(op, resultType, leftValue, rightValue);
        folded != InvalidIRValue)
        return cutSmall(folded);
    if ((resultType.isVector() ? resultType.elementType : resultType.baseType) == IRType::UInt32)
    {
        // k / -1 divides by 4294967295.  k + -1 stays k - 1, which is what
        // the sum is at 32 bits.
        if (op == IROp::Div || op == IROp::Mod)
        {
            leftValue = constantToUnsigned(leftValue);
            rightValue = constantToUnsigned(rightValue);
        }
    }

    if (resultType.isMatrix() && !resultType.isArray() &&
        resultType.elementType == IRType::Float32 &&
        (op == IROp::Add || op == IROp::Sub || op == IROp::Mul || op == IROp::Div))
    {
        const IRTypeInfo leftType = getExprType(expr->left.get());
        const IRTypeInfo rightType = getExprType(expr->right.get());
        if (leftType.isScalar())
            leftValue = prepareFloatMatrixScalar(leftType, leftValue, expr->loc);
        if (rightType.isScalar())
            rightValue = prepareFloatMatrixScalar(rightType, rightValue, expr->loc);
        if (leftValue == InvalidIRValue || rightValue == InvalidIRValue)
            return InvalidIRValue;
    }

    if (isNarrowExpr(expr))
        if (const IRValueID folded = foldNarrowArithmetic(op, expr->resolvedType->baseType, resultType, leftValue, rightValue);
            folded != InvalidIRValue)
            return folded;

    if (IRValueID folded = tryFoldBinaryOp(op, resultType, leftValue, rightValue);
        folded != InvalidIRValue)
    {
        return cutSmall(folded);
    }

    return emitBinaryOp(op, resultType, leftValue, rightValue, expr->loc);
}

static bool isLargeInteger(int64_t number);

IRValueID IRBuilder::buildUnaryExpr(UnaryExpr* expr)
{
    const bool increments = expr->op == UnaryOp::PreIncrement || expr->op == UnaryOp::PreDecrement ||
        expr->op == UnaryOp::PostIncrement || expr->op == UnaryOp::PostDecrement;
    const bool arrayOperand = increments && expr->operand->kind == ExprKind::Index &&
        getExprType(static_cast<IndexExpr*>(expr->operand.get())->array.get()).isArray();
    std::string arrayKey;
    int32_t arrayIndex = 0;
    if (arrayOperand && !resolveTrackedArrayElement(
            static_cast<IndexExpr*>(expr->operand.get()), arrayKey, arrayIndex))
        return InvalidIRValue;
    IRValueID operandValue = arrayOperand
        ? readTrackedArrayElement(static_cast<IndexExpr*>(expr->operand.get()), arrayKey, arrayIndex)
        : buildExpr(expr->operand.get());
    if (expr->op == UnaryOp::LogicalNot)
        operandValue = normalizeCondition(expr->operand.get(), operandValue);

    // Handle increment/decrement specially
    if (expr->op == UnaryOp::PreIncrement || expr->op == UnaryOp::PreDecrement ||
        expr->op == UnaryOp::PostIncrement || expr->op == UnaryOp::PostDecrement)
    {
        IRTypeInfo type = getExprType(expr->operand.get());
        IRValueID one = type.baseType == IRType::Int32 ? createConstant(int32_t(1)) :
            type.baseType == IRType::UInt32 ? createConstant(uint32_t(1)) : createConstant(1.0f);

        IROp op = (expr->op == UnaryOp::PreIncrement || expr->op == UnaryOp::PostIncrement)
            ? IROp::Add : IROp::Sub;

        IRValueID newValue = isNarrowExpr(expr->operand.get())
            ? foldNarrowArithmetic(op, expr->operand->resolvedType->baseType, type, operandValue, one) : InvalidIRValue;
        if (newValue == InvalidIRValue)
            newValue = foldIntegerNumbers(op, type, operandValue, one);
        if (newValue == InvalidIRValue)
            newValue = tryFoldBinaryOp(op, type, operandValue, one);
        if (newValue == InvalidIRValue)
            newValue = emitBinaryOp(op, type, operandValue, one);
        // ++k is the number that k gets: -128 after a char 127.
        if (expr->operand->resolvedType && isSmallInteger(expr->operand->resolvedType->baseType))
            newValue = coerceAssignmentValue(expr->operand.get(), newValue);

        // Store back
        if (arrayOperand)
            writeTrackedArrayElement(static_cast<IndexExpr*>(expr->operand.get()), arrayKey, arrayIndex,
                                     coerceAssignmentValue(expr->operand.get(), newValue));
        else
            buildAssignment(expr->operand.get(), newValue);

        // Return old or new value based on pre/post
        if (expr->op == UnaryOp::PostIncrement || expr->op == UnaryOp::PostDecrement)
        {
            return operandValue;
        }
        return newValue;
    }

    IROp op = unaryOpToIROp(expr->op);
    IRTypeInfo resultType = getExprType(expr);

    // -true is a constant, but -bool2(true, false) is a run-time value: next
    // to an unsigned int its -1 stays -1 (measured, also through a variable).
    const IRTypeInfo operandType = getExprType(expr->operand.get());
    if (op == IROp::Neg && operandType.isVector() && operandType.elementType == IRType::Bool)
        return emitUnaryOp(op, resultType, operandValue, expr->loc);

    // -(-2x) is the largest fixed, not 2.
    if (std::vector<double> lanes; op == IROp::Neg && isFixedExpr(expr) && numberLanes(operandValue, lanes))
        operandValue = constantToFixed(operandValue);
    // float f = 16777217; keeps the whole number, but -f is a float: it is
    // rounded, an unsigned number does not wrap, and -f of 0 is -0.0 for a
    // float, not for a half (measured).
    if (uint32_t raw = 0; op == IROp::Neg && resultType.isScalar() && resultType.arraySize == 0 &&
                          (resultType.baseType == IRType::Float32 || resultType.baseType == IRType::Float16))
    {
        bool isUnsigned = false;
        if (extractIntegerScalar(*currentFunction_, operandValue, raw, isUnsigned))
        {
            const int64_t number = isUnsigned ? static_cast<int64_t>(raw) : static_cast<int32_t>(raw);
            if (isLargeInteger(number) || (number == 0 ? resultType.baseType == IRType::Float32 : isUnsigned))
                return foldNarrowConstantConversion(expr->resolvedType.get(),
                                                    createConstant(resultType, -static_cast<float>(number)));
        }
    }
    IRValueID folded = InvalidIRValue;
    if (op == IROp::Neg)
        folded = foldIntegerNumbers(op, resultType, InvalidIRValue, operandValue);
    if (folded == InvalidIRValue) folded = tryFoldUnaryOp(op, resultType, operandValue);
    if (folded != InvalidIRValue)
    {
        // -(unsigned short)5 stays one: 65531.
        if (op != IROp::LogicalNot && expr->resolvedType && isSmallInteger(expr->resolvedType->baseType))
            return smallIntegerConstant(expr->resolvedType.get(), folded, false);
        return op == IROp::Neg ? foldNarrowConstantConversion(expr->resolvedType.get(), folded) : folded;
    }

    return emitUnaryOp(op, resultType, operandValue, expr->loc);
}

// Standard-library functions the established compiler implements as inlined source
// (measured, t_8c4a982e: an input flowing into one claims an implicit
// TEXCOORD even when the result is dead).  The hardware primitives - abs,
// dot, floor, frac, saturate, min, max, pow, ddx, ddy, the tex* fetches,
// sincos and the pack functions - do NOT claim and are absent here.
static bool claimsLikeInlinedCall(const std::string& name)
{
    static const std::unordered_set<std::string> names = {
        "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sinh", "cosh", "tanh",
        "exp", "exp2", "log", "log2", "log10",
        "sqrt", "rsqrt", "length", "distance", "normalize", "cross", "reflect", "refract",
        "faceforward",
        "clamp", "lerp", "step", "smoothstep", "ceil", "round", "sign", "degrees", "radians",
        "fmod", "modf", "frexp", "ldexp", "isfinite", "isinf", "isnan",
        "mul", "determinant", "transpose", "all", "any",
        "lit", "unpack_2half", "unpack_4byte", "unpack_4ubyte",
    };
    return names.count(name) != 0;
}

IRValueID IRBuilder::buildCallExpr(CallExpr* expr)
{
    const IRValueID result = buildCallExprImpl(expr);
    // A builtin call by a claiming name: its result is a claim root.  User
    // functions record their roots at each return (runInlineStatements).
    const bool userFunction = expr->resolvedFunction &&
                              expr->resolvedFunction->kind == DeclKind::Function &&
                              !static_cast<const FunctionDecl*>(expr->resolvedFunction)->isIntrinsic;
    if (result != InvalidIRValue && !userFunction && currentFunction_ &&
        currentFunction_->isEntryPoint && claimsLikeInlinedCall(expr->functionName))
        implicitClaimRoots_.push_back(result);
    return result;
}

// A builtin's argument as a value of `type`, a float or half scalar or vector:
// an int constant becomes a float one and a scalar is repeated in every lane.
IRValueID IRBuilder::floatArgument(ExprNode* argument, const IRTypeInfo& type)
{
    IRValueID value = buildExpr(argument);
    if (value == InvalidIRValue) return value;
    const IRTypeInfo from = getExprType(argument);
    IRTypeInfo scalar = type;
    if (type.isVector())
    {
        scalar.baseType = type.elementType;
        scalar.vectorSize = 1;
    }
    uint32_t raw = 0;
    bool isUnsigned = false;
    if (from.isScalar() && extractIntegerScalar(*currentFunction_, value, raw, isUnsigned))
        value = createConstant(scalar, isUnsigned ? static_cast<float>(raw)
                                                  : static_cast<float>(static_cast<int32_t>(raw)));
    if (!type.isVector() || from.isVector()) return value;
    std::vector<float> lane;
    if (extractFloatComponents(*currentFunction_, value, lane) && lane.size() == 1)
        return createConstant(type, std::vector<float>(static_cast<size_t>(type.vectorSize), lane[0]));
    return emitInstruction(IROp::VecConstruct, type,
                           std::vector<IRValueID>(static_cast<size_t>(type.vectorSize), value), argument->loc);
}

// Chooses the elements a call writes to, before it writes any.  A written
// element always has a constant index; a literal stands in for the expression
// until `fixed` ends, so that an index with an effect is built once.
bool IRBuilder::fixTargetIndices(ExprNode* target, const std::string& function, FixedIndices& fixed)
{
    std::vector<IndexExpr*> elements;
    while (target && (target->kind == ExprKind::MemberAccess || target->kind == ExprKind::Index))
    {
        if (target->kind == ExprKind::MemberAccess)
        {
            target = static_cast<MemberAccessExpr*>(target)->object.get();
            continue;
        }
        elements.push_back(static_cast<IndexExpr*>(target));
        target = elements.back()->array.get();
    }
    // q[i++][i++] counts the element first, then the component.
    for (auto it = elements.rbegin(); it != elements.rend(); ++it)
    {
        IndexExpr* element = *it;
        if (!element->index || element->index->kind == ExprKind::Literal) continue;
        const IRValueID index = buildExpr(element->index.get());
        int32_t number = 0;
        std::vector<float> real;
        if (!extractIntScalar(*currentFunction_, index, number))
        {
            if (!extractFloatComponents(*currentFunction_, index, real) || real.size() != 1 ||
                !(std::fabs(real[0]) < 65536.0f))
            {
                if (buildsHelperAlone()) continue;
                // Refused here: the first write could make it constant.
                error(element->loc, "an element written by " + function + " needs a constant index");
                return false;
            }
            number = static_cast<int32_t>(real[0]);
        }
        auto literal = std::make_unique<LiteralExpr>(element->index->loc, static_cast<int64_t>(number));
        literal->resolvedType = TypeNode::makeInt();
        fixed.saved.emplace_back(&element->index, std::move(element->index));
        element->index = std::move(literal);
    }
    return true;
}

// sinh, cosh, tanh, ldexp, frexp and sincos, from their definitions.  Returns
// nothing for any other function.
std::optional<IRValueID> IRBuilder::buildExponentialCall(CallExpr* expr)
{
    const std::string& name = expr->functionName;
    const bool hyperbolic = name == "sinh" || name == "cosh" || name == "tanh";
    const size_t arity = hyperbolic ? 1 : name == "ldexp" || name == "frexp" ? 2 : name == "sincos" ? 3 : 0;
    if (arity == 0 || expr->arguments.size() != arity) return std::nullopt;

    const SourceLocation& loc = expr->loc;
    // sincos returns nothing; its outputs have the type of the version taken.
    const IRTypeInfo type = getExprType(name == "sincos" ? expr->arguments[1].get() : static_cast<ExprNode*>(expr));
    const size_t lanes = static_cast<size_t>(std::max(1, type.vectorSize));
    const auto constant = [&](float v) {
        return lanes == 1 ? createConstant(type, v) : createConstant(type, std::vector<float>(lanes, v));
    };
    const auto one = [&](IROp op, IRValueID a) { return emitInstruction(op, type, {a}, loc); };
    const auto two = [&](IROp op, IRValueID a, IRValueID b) { return emitBinaryOp(op, type, a, b, loc); };

    const IRValueID x = floatArgument(expr->arguments[0].get(), type);
    if (x == InvalidIRValue) return InvalidIRValue;
    std::vector<float> literal;
    const bool isLiteral = extractFloatComponents(*currentFunction_, x, literal) && literal.size() == lanes &&
        std::all_of(literal.begin(), literal.end(), [](float v) { return std::isfinite(v); });
    // The value of a function of a literal, if every lane is finite.
    const auto fold = [&](const std::function<double(double, size_t)>& f) -> std::optional<IRValueID> {
        std::vector<float> values;
        for (size_t l = 0; isLiteral && l < lanes; ++l)
        {
            const float v = static_cast<float>(f(literal[l], l));
            if (!std::isfinite(v)) return std::nullopt;
            values.push_back(v);
        }
        if (values.empty()) return std::nullopt;
        return lanes == 1 ? createConstant(type, values[0]) : createConstant(type, values);
    };

    if (name == "sincos")
    {
        auto s = fold([](double v, size_t) { return std::sin(v); });
        auto c = fold([](double v, size_t) { return std::cos(v); });
        const IRValueID sine = s ? *s : one(IROp::Sin, x), cosine = c ? *c : one(IROp::Cos, x);
        // Both targets are chosen before either is written: in
        // sincos(x, v, q[(int)v]) the index is the old v.
        FixedIndices fixed;
        for (size_t i = 1; i <= 2; ++i)
            if (!fixTargetIndices(expr->arguments[i].get(), "sincos", fixed)) return InvalidIRValue;
        buildAssignment(expr->arguments[1].get(), sine);
        buildAssignment(expr->arguments[2].get(), cosine);
        return InvalidIRValue;
    }
    if (name == "ldexp")
    {
        const IRValueID n = floatArgument(expr->arguments[1].get(), type);
        if (n == InvalidIRValue) return InvalidIRValue;
        std::vector<float> power;
        if (!extractFloatComponents(*currentFunction_, n, power) || power.size() != lanes)
            return two(IROp::Mul, x, one(IROp::Exp2, n));
        if (const auto value = fold([&](double v, size_t l) { return v * std::exp2(static_cast<double>(power[l])); }))
            return *value;
        for (float& p : power) p = std::exp2(p);
        if (!std::all_of(power.begin(), power.end(), [](float v) { return std::isfinite(v); }))
            return two(IROp::Mul, x, one(IROp::Exp2, n));
        return two(IROp::Mul, x, lanes == 1 ? createConstant(type, power[0]) : createConstant(type, power));
    }
    if (name == "frexp")
    {
        // x = m * 2^e with 0.5 <= |m| < 1; both are 0 for x = 0.  Not exact for
        // numbers below the smallest normal one.
        const auto exponentOf = [](double v) { int e = 0; std::frexp(v, &e); return e; };
        auto e = fold([&](double v, size_t) { return static_cast<double>(exponentOf(v)); });
        auto m = fold([](double v, size_t) { int unused = 0; return std::frexp(v, &unused); });
        if (!e || !m)
        {
            IRTypeInfo boolType = type;
            if (type.isVector()) boolType.elementType = IRType::Bool;
            else boolType = IRTypeInfo::Bool();
            // The logarithm gets the smallest number for 0, so no
            // infinity appears: 0 times that finite scale is 0, and only the
            // exponent has to be selected.  Computed as float, because the
            // scale of a small half is above the largest half.
            IRTypeInfo real = type;
            (type.isVector() ? real.elementType : real.baseType) = IRType::Float32;
            const auto realConstant = [&](float v) {
                return lanes == 1 ? createConstant(real, v) : createConstant(real, std::vector<float>(lanes, v));
            };
            const auto realOp = [&](IROp op, std::vector<IRValueID> args) { return emitInstruction(op, real, args, loc); };
            // The maximum of a half runs in half precision: 2^-24 is the smallest.
            const bool isHalf = (type.isVector() ? type.elementType : type.baseType) == IRType::Float16;
            const float smallest = isHalf ? 1.0f / 16777216.0f : std::numeric_limits<float>::min();
            const IRValueID size = realOp(IROp::Max,
                {realOp(IROp::Abs, {x}), realConstant(smallest)});
            const IRValueID exponent = realOp(IROp::Add,
                {realOp(IROp::Floor, {realOp(IROp::Log2, {size})}), realConstant(1.0f)});
            const IRValueID mantissa = realOp(IROp::Mul, {x, realOp(IROp::Exp2, {realOp(IROp::Neg, {exponent})})});
            // Just below a power of two the logarithm rounds up to its whole
            // number, which leaves a mantissa just below 0.5.
            const IRValueID low = emitBinaryOp(IROp::CmpLt, boolType,
                realOp(IROp::Abs, {mantissa}), realConstant(0.5f), loc);
            const IRValueID isZero = emitBinaryOp(IROp::CmpEq, boolType, x, constant(0.0f), loc);
            const IRValueID corrected = realOp(IROp::Select,
                {low, realOp(IROp::Sub, {exponent, realConstant(1.0f)}), exponent});
            e = emitInstruction(IROp::Select, type, {isZero, constant(0.0f), corrected}, loc);
            m = emitInstruction(IROp::Select, type, {low, realOp(IROp::Add, {mantissa, mantissa}), mantissa}, loc);
        }
        buildAssignment(expr->arguments[1].get(), *e);
        return *m;
    }
    if (const auto value = fold([&](double v, size_t) {
            return name == "sinh" ? std::sinh(v) : name == "cosh" ? std::cosh(v) : std::tanh(v); }))
        return *value;
    // tanh as 1 - 2 / (exp(2x) + 1) reaches 1 and -1 for large x; a quotient
    // of two exponentials would be inf / inf there.
    if (name == "tanh")
        return two(IROp::Sub, constant(1.0f), two(IROp::Div, constant(2.0f),
            two(IROp::Add, one(IROp::Exp, two(IROp::Mul, x, constant(2.0f))), constant(1.0f))));
    // Half of an exponential as 2^(x * log2(e) - 1): it does not overflow
    // already at 89, only in the last steps below the largest float, and there
    // is no product with 0.5.
    // The exponentials are float for a half too; they can be above 65504.
    IRTypeInfo real = type;
    (type.isVector() ? real.elementType : real.baseType) = IRType::Float32;
    const auto step = [&](IROp op, std::vector<IRValueID> args) { return emitInstruction(op, real, args, loc); };
    const auto number = [&](float v) {
        return lanes == 1 ? createConstant(real, v) : createConstant(real, std::vector<float>(lanes, v));
    };
    const IRValueID power = step(IROp::Mul, {x, number(1.44269504f)});
    const IRValueID up = step(IROp::Exp2, {step(IROp::Sub, {power, number(1.0f)})});
    const IRValueID down = step(IROp::Exp2, {step(IROp::Sub, {step(IROp::Neg, {power}), number(1.0f)})});
    return two(name == "sinh" ? IROp::Sub : IROp::Add, up, down);
}

IRValueID IRBuilder::buildCallExprImpl(CallExpr* expr)
{
    // modf(x, out ip), measured on the established compiler (FLR, then a predicated
    // correction on x < 0): fl = floor(x); f = x - fl; ip = fl - and where
    // x < 0, ip = fl + 1 and f = f - 1.  That is the usual split for every
    // negative non-integer, and the established compiler's own result at a negative
    // integer: modf(-2) is f = -1, ip = -1.  The second argument is a
    // destination, never read (the semantic pass checked it is an lvalue of
    // x's type).
    if (expr->functionName == "modf" && expr->resolvedFunction == nullptr &&
        expr->arguments.size() == 2)
    {
        const IRTypeInfo resultType = getExprType(expr);
        const IRValueID x = floatArgument(expr->arguments[0].get(), resultType);
        if (x == InvalidIRValue) return InvalidIRValue;
        const IRValueID fl = emitInstruction(IROp::Floor, resultType, {x}, expr->loc);
        const IRValueID fr = emitBinaryOp(IROp::Sub, resultType, x, fl, expr->loc);
        // createConstant(type, scalar) fills lane x only; build every lane.
        const size_t lanes = static_cast<size_t>(std::max(1, resultType.vectorSize));
        const IRValueID one = createConstant(resultType, std::vector<float>(lanes, 1.0f));
        IRTypeInfo boolType = resultType;
        if (resultType.isVector()) boolType.elementType = IRType::Bool;
        else boolType = IRTypeInfo::Bool();
        const IRValueID negative = emitBinaryOp(IROp::CmpLt, boolType, x,
                                                createConstant(resultType, std::vector<float>(lanes, 0.0f)), expr->loc);
        const IRValueID ip = emitInstruction(IROp::Select, resultType,
            {negative, emitBinaryOp(IROp::Add, resultType, fl, one, expr->loc), fl}, expr->loc);
        const IRValueID f = emitInstruction(IROp::Select, resultType,
            {negative, emitBinaryOp(IROp::Sub, resultType, fr, one, expr->loc), fr}, expr->loc);
        buildAssignment(expr->arguments[1].get(), ip);
        return f;
    }

    if (expr->resolvedFunction == nullptr)
        if (const auto value = buildExponentialCall(expr)) return *value;

    // isnan / isinf / isfinite(x), per component, by their definitions:
    //   isnan(x)    = x != x
    //   isinf(x)    = 2x == x && x != 0      (only 0 and +-inf satisfy 2x == x)
    //   isfinite(x) = x == x && (2x != x || x == 0)
    // which is what the established compiler computes (measured: SNE/SEQ
    // against x and 2x, combined in half registers).  A user function of
    // one of these names is called as written.
    {
        const std::string& fn = expr->functionName;
        const bool userFn = expr->resolvedFunction &&
            expr->resolvedFunction->kind == DeclKind::Function &&
            !static_cast<const FunctionDecl*>(expr->resolvedFunction)->isIntrinsic;
        if ((fn == "isnan" || fn == "isinf" || fn == "isfinite") && !userFn &&
            expr->arguments.size() == 1)
        {
            const IRTypeInfo boolType = getExprType(expr);
            const IRTypeInfo argType = getExprType(expr->arguments[0].get());
            const IRValueID x = buildExpr(expr->arguments[0].get());
            if (x == InvalidIRValue) return InvalidIRValue;
            if (fn == "isnan")
                return emitBinaryOp(IROp::CmpNe, boolType, x, x, expr->loc);
            const size_t lanes = static_cast<size_t>(std::max(1, argType.vectorSize));
            const IRValueID two = createConstant(argType, std::vector<float>(lanes, 2.0f));
            const IRValueID zero = createConstant(argType, std::vector<float>(lanes, 0.0f));
            const IRValueID x2 = emitBinaryOp(IROp::Mul, argType, x, two, expr->loc);
            if (fn == "isinf")
                return emitBinaryOp(IROp::LogicalAnd, boolType,
                    emitBinaryOp(IROp::CmpEq, boolType, x2, x, expr->loc),
                    emitBinaryOp(IROp::CmpNe, boolType, x, zero, expr->loc), expr->loc);
            return emitBinaryOp(IROp::LogicalAnd, boolType,
                emitBinaryOp(IROp::CmpEq, boolType, x, x, expr->loc),
                emitBinaryOp(IROp::LogicalOr, boolType,
                    emitBinaryOp(IROp::CmpNe, boolType, x2, x, expr->loc),
                    emitBinaryOp(IROp::CmpEq, boolType, x, zero, expr->loc), expr->loc),
                expr->loc);
        }
    }

    // fwidth(x), measured on the established compiler: DDX, DDY, then one MAX
    // of the two magnitudes - the larger of |ddx(x)| and |ddy(x)|, not their
    // sum.  A user function of that name is called as written.
    {
        const bool userFwidth = expr->resolvedFunction &&
            expr->resolvedFunction->kind == DeclKind::Function &&
            !static_cast<const FunctionDecl*>(expr->resolvedFunction)->isIntrinsic;
        if (expr->functionName == "fwidth" && !userFwidth && expr->arguments.size() == 1)
        {
            const IRTypeInfo resultType = getExprType(expr);
            const IRValueID x = buildExpr(expr->arguments[0].get());
            if (x == InvalidIRValue) return InvalidIRValue;
            const IRValueID dx = emitInstruction(IROp::Ddx, resultType, {x}, expr->loc);
            const IRValueID dy = emitInstruction(IROp::Ddy, resultType, {x}, expr->loc);
            const IRValueID ax = emitInstruction(IROp::Abs, resultType, {dx}, expr->loc);
            const IRValueID ay = emitInstruction(IROp::Abs, resultType, {dy}, expr->loc);
            return emitInstruction(IROp::Max, resultType, {ax, ay}, expr->loc);
        }
    }

    // Check for built-in function
    auto builtinOp = builtinToIROp(expr->functionName);
    // tex2D(s, coord, ddx, ddy) is its own operation: as a plain sample its
    // derivatives would be computed and read by nothing.
    if (builtinOp && *builtinOp == IROp::TexSample && expr->arguments.size() == 4)
        builtinOp = IROp::TexSampleGrad;

    // Build arguments.  An argument bound to a user function's `out`
    // parameter is a destination only: it is never read (the caller's
    // `float4 adjx;` is typically uninitialised), so no value is built for
    // it; the inliner assigns the helper's final value back to it.
    const auto* calleeDecl =
        (expr->resolvedFunction && expr->resolvedFunction->kind == DeclKind::Function)
            ? static_cast<const FunctionDecl*>(expr->resolvedFunction) : nullptr;
    std::vector<IRValueID> argValues;
    std::vector<StructLeafBindings> structArguments(expr->arguments.size());
    std::vector<bool> captureStructArgument(expr->arguments.size(), false);
    std::vector<IRValueID> savedStructIndex(expr->arguments.size(), InvalidIRValue);
    FixedIndices fixedTargets;
    KeptStructCalls kept(*this);
    for (size_t i = 0; i < expr->arguments.size(); ++i)
    {
        if (calleeDecl && i < calleeDecl->parameters.size() &&
            (calleeDecl->parameters[i]->storage == StorageQualifier::Out ||
             calleeDecl->parameters[i]->storage == StorageQualifier::InOut) &&
            !fixTargetIndices(expr->arguments[i].get(), "'" + expr->functionName + "'", fixedTargets))
            return InvalidIRValue;
        if (calleeDecl && i < calleeDecl->parameters.size() &&
            calleeDecl->parameters[i]->storage == StorageQualifier::Out)
        {
            argValues.push_back(InvalidIRValue);
            continue;
        }
        // A flattened uniform struct parameter passed whole has no value:
        // the inliner binds the callee's parameter to its members instead.
        if (flattenedStructArgument(expr, i))
        {
            argValues.push_back(InvalidIRValue);
            continue;
        }
        // A uniform struct has leaf values, not a whole-struct SSA
        // operand. Defer named leaf capture until every argument has been
        // evaluated, but before any callee parameter is installed.
        // Capture is a vertex rule.  A fragment argument's leaves are renamed
        // to the parameter by the inliner instead (struct-value-argument):
        // renaming carries a leaf of any type, where capture converts each
        // leaf and admits only float and int kinds.
        if (calleeDecl &&
            (currentFunction_->isEntryPoint || !inlineStack_.empty()) &&
            i < calleeDecl->parameters.size()) {
            const auto* param = calleeDecl->parameters[i].get();
            auto* argument = expr->arguments[i].get();
            const bool vertex = module_->shaderStage == ShaderStage::Vertex;
            // A vertex helper never loads an attribute through its own
            // parameter (struct-argument-binding), so the entry's struct
            // input passed whole was refused unless the entry had already
            // read every member.  Load the unread leaves here, as the
            // entry's own reads; the capture below then binds them.
            if (vertex && inlineStack_.empty() && argument->kind == ExprKind::Identifier &&
                param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut &&
                getStructFields(param->type.get()) && !containsMatrixField(param->type.get())) {
                const auto* id = static_cast<IdentifierExpr*>(argument);
                const auto* entry = id->resolvedDecl && id->resolvedDecl->kind == DeclKind::Parameter
                    ? static_cast<const ParamDecl*>(id->resolvedDecl) : nullptr;
                const auto plain = [&](const auto& self, TypeNode* t) -> bool {
                    if (!t || t->isArray() || t->isSampler()) return false;
                    const auto* fields = getStructFields(t);
                    if (!fields) return true;
                    for (const auto& field : *fields)
                        if (!self(self, field.type.get())) return false;
                    return !fields->empty();
                };
                const auto load = [&](const auto& self, TypeNode* t, const std::string& path) -> void {
                    if (const auto* fields = getStructFields(t)) {
                        for (const auto& field : *fields)
                            self(self, field.type.get(), path.empty() ? field.name : path + "." + field.name);
                        return;
                    }
                    const std::string key = id->name + "." + path;
                    if (nameToValue_.count(key)) return;
                    const IRValueID loaded = currentFunction_->allocateValueId();
                    if (emitInputMemberLoad(entry, path, loaded)) nameToValue_[key] = loaded;
                };
                if (entry && entry->storage != StorageQualifier::Uniform &&
                    entry->storage != StorageQualifier::Out && entry->storage != StorageQualifier::InOut &&
                    plain(plain, entry->type.get()))
                    load(load, entry->type.get(), "");
            }
            if (param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut &&
                getStructFields(param->type.get()) &&
                vertex && (containsMatrixField(param->type.get()) || uniformStructSourceRoot(argument) ||
                           hasBoundStructLeaves(param->type.get(), argument))) {
                captureStructArgument[i] = true;
                // Side-effect-free selections see completed-argument state.
                // An effectful index instead executes once, in argument order,
                // and every leaf must retain its returned index value.
                if (!containsMatrixField(param->type.get()) && argument->kind == ExprKind::Index &&
                    uniformStructSourceRoot(argument)) {
                    auto* indexed = static_cast<IndexExpr*>(argument);
                    const auto effect = structIndexEffect(indexed->index.get());
                    if (effect == StructIndexEffect::Unknown) {
                        error(argument->loc, "uniform struct argument index has unclassified effects (struct-argument-index-effects)");
                        return InvalidIRValue;
                    }
                    if (effect == StructIndexEffect::Writes) {
                        savedStructIndex[i] = buildExpr(indexed->index.get());
                        if (savedStructIndex[i] == InvalidIRValue) return InvalidIRValue;
                    }
                }
                argValues.push_back(InvalidIRValue);
                continue;
            }
        }
        // g(h(s)): g's parameter is bound to the members of the struct that h
        // returns like to those of a variable.
        if (calleeDecl && i < calleeDecl->parameters.size() && KeptStructCalls::returnsStruct(*this, expr->arguments[i].get()))
        {
            argValues.push_back(kept.build(expr->arguments[i].get()));
            continue;
        }
        // g(h(s).q): the array member of the result, likewise.
        ExprNode* const call = kept.memberOf(expr->arguments[i].get());
        if (call && calleeDecl && getExprType(expr->arguments[i].get()).isArray())
        {
            argValues.push_back(kept.build(call));
            continue;
        }
        argValues.push_back(buildExpr(expr->arguments[i].get()));
    }

    // AN OMITTED ARGUMENT IS THE DEFAULT EXPRESSION, BUILT HERE AT THE CALL
    // SITE (function-visibility).  Measured against the established compiler: `shade(t)` where
    // `float k = 0.5` produces a container BYTE-IDENTICAL to `shade(t, 0.5)`
    // written out, so the default is a call-site substitution and not a
    // property of the callee's body.
    //
    // IT IS THE EXPRESSION, NOT A FOLDED CONSTANT.  `uniform float g; float4
    // shade(float4 c, float k = g)` is accepted by the established compiler and its
    // container carries `g` as a real uniform record - shade(t) is
    // byte-identical to shade(t, g).  So this builds the default the same way
    // it builds any other argument; evaluating it to a constant would be
    // correct on every literal default and wrong on that one.
    //
    // A DEFAULT EXPRESSION BINDS ITS NAMES AT ITS DECLARATION, NOT AT THE CALL.
    // It is materialised here, so the instructions land in the caller's block -
    // but name resolution must not see the caller's locals.  Measured (review,
    // function-visibility review):
    //
    //     uniform float g = 2;
    //     float4 shade(float4 t, float k = g) { return t * k; }
    //     ... main declares a LOCAL float g = 7, then calls shade(t)
    //
    // the established compiler reads the GLOBAL 2 - byte-identical to passing the saved
    // global explicitly - and we read the local 7.  A WRONG VALUE, silently.
    //
    // An earlier revision of this comment argued the caller's scope was safe
    // "because a default may not name another parameter of its own function
    // (C1102)".  That reasons about the wrong shadowing source entirely:
    // excluding the callee's PARAMETERS says nothing about the caller's LOCALS,
    // and buildIdentifierExpr consults nameToValue_ before the global lookup.
    //
    // So the default is built under a scope holding file-scope bindings ONLY.
    // A global the caller shadows is restored from the stash that
    // stashShadowedGlobal (inline-entry-parameter-scope) already keeps for exactly this shape -
    // an inlined helper naming a shadowed global reads the global - rather than
    // inventing a second mechanism for the same question.  A stash entry of
    // InvalidIRValue means "shadowed, never assigned", and leaving that name
    // unbound is what makes buildIdentifierExpr fall through to the global
    // load; that is also how a shadowed UNIFORM resolves, since uniforms are
    // deliberately kept out of nameToValue_.
    if (expr->resolvedFunction && expr->resolvedFunction->kind == DeclKind::Function)
    {
        auto* decl = static_cast<FunctionDecl*>(expr->resolvedFunction);
        if (argValues.size() < decl->parameters.size() &&
            decl->parameters[argValues.size()] &&
            decl->parameters[argValues.size()]->defaultValue)
        {
            ScopeState callerScope = scope_;
            scope_.names.clear();
            scope_.arrays.clear();
            scope_.shadowedGlobals.clear();
            scope_.shadowedGlobalArrays.clear();
            for (const auto& g : module_->globals)
            {
                auto stashed = callerScope.shadowedGlobals.find(g.name);
                if (stashed != callerScope.shadowedGlobals.end())
                {
                    if (stashed->second != InvalidIRValue)
                        scope_.names[g.name] = stashed->second;
                }
                else if (auto it = callerScope.names.find(g.name);
                         it != callerScope.names.end())
                {
                    scope_.names[g.name] = it->second;
                }

                auto stashedArr = callerScope.shadowedGlobalArrays.find(g.name);
                if (stashedArr != callerScope.shadowedGlobalArrays.end())
                {
                    if (!stashedArr->second.empty())
                        scope_.arrays[g.name] = stashedArr->second;
                }
                else if (auto ia = callerScope.arrays.find(g.name);
                         ia != callerScope.arrays.end())
                {
                    scope_.arrays[g.name] = ia->second;
                }
            }

            for (size_t i = argValues.size(); i < decl->parameters.size(); ++i)
            {
                const auto& param = decl->parameters[i];
                if (!param || !param->defaultValue) break;   // leave the arity
                                                            // error to the caller
                argValues.push_back(buildExpr(param->defaultValue.get()));
            }

            // RESTORING THE CALLER'S SCOPE MUST NOT UNDO THE DEFAULT'S WRITES.
            // The default is built under a file-scope-only scope so it cannot
            // READ a caller local; but anything it writes to a GLOBAL is a
            // real side effect that the caller can observe on the next line.
            // Dropping it wholesale left `static float G; float bump(){G=2;}
            // ... outer(x, k = bump()) ... return r + G;` reading the old G -
            // the established compiler makes that form byte-identical to passing bump()
            // explicitly (found in review; on this base it surfaces as a
            // refusal, "ldunif of 'G' has no registered uniform source",
            // because the binding vanished rather than going stale).
            //
            // So: take the caller's scope back, then carry the global
            // bindings FORWARD from the default's scope - into the caller's
            // stash where the caller shadows that global, and into its names
            // where it does not.
            ScopeState afterDefault = scope_;
            scope_ = callerScope;
            for (const auto& g : module_->globals)
            {
                auto produced = afterDefault.names.find(g.name);
                if (produced == afterDefault.names.end()) continue;
                auto stashed = scope_.shadowedGlobals.find(g.name);
                if (stashed != scope_.shadowedGlobals.end())
                    stashed->second = produced->second;
                else
                    scope_.names[g.name] = produced->second;
            }
            for (const auto& g : module_->globals)
            {
                auto produced = afterDefault.arrays.find(g.name);
                if (produced == afterDefault.arrays.end()) continue;
                auto stashed = scope_.shadowedGlobalArrays.find(g.name);
                if (stashed != scope_.shadowedGlobalArrays.end())
                    stashed->second = produced->second;
                else
                    scope_.arrays[g.name] = produced->second;
            }
        }
    }

    IRTypeInfo resultType = getExprType(expr);

    if (expr->resolvedFunction == nullptr &&
        (expr->functionName == "fract" || expr->functionName == "mod" || expr->functionName == "mix"))
    {
        // Only semantic-admitted extension builtins reach this path. Arguments
        // have already been evaluated once; no AST expression is rebuilt here.
        const IRType element = resultType.isVector() ? resultType.elementType : resultType.baseType;
        const int width = resultType.isVector() ? resultType.vectorSize : 1;
        const auto scalarType = [](IRType element) {
            IRTypeInfo type = element == IRType::Float16 ? IRTypeInfo::Half() : IRTypeInfo::Float();
            // Match fromCgType: precision marking also reads elementType for
            // scalar values, while the convenience Half() defaults it to float.
            type.elementType = element;
            return type;
        };
        const auto converted = [&](size_t index) {
            IRValueID value = argValues[index];
            const IRTypeInfo from = getExprType(expr->arguments[index].get());
            const IRType fromElement = from.isVector() ? from.elementType : from.baseType;
            IRTypeInfo target = from.isVector() ? resultType : scalarType(element);
            if (fromElement != element)
            {
                IROp op = IROp::Bitcast;
                if (fromElement == IRType::Int32 || fromElement == IRType::UInt32 || fromElement == IRType::Bool)
                    op = IROp::IntToFloat;
                else if (fromElement == IRType::Float16 && element == IRType::Float32)
                    op = IROp::HalfToFloat;
                else if (fromElement == IRType::Float32 && element == IRType::Float16)
                    op = IROp::FloatToHalf;
                IRValueID folded = tryFoldUnaryOp(op, target, value);
                value = folded != InvalidIRValue ? folded : emitInstruction(op, target, {value}, expr->loc);
            }
            if (!from.isVector() && width > 1)
            {
                std::vector<IRValueID> lanes(static_cast<size_t>(width), value);
                IRValueID folded = tryFoldVecConstruct(resultType, lanes);
                value = folded != InvalidIRValue ? folded : emitInstruction(IROp::VecConstruct, resultType, lanes, expr->loc);
            }
            return value;
        };
        const IRValueID a = converted(0);
        if (expr->functionName == "fract")
            return emitInstruction(IROp::Frac, resultType, {a}, expr->loc);
        const IRValueID b = converted(1);
        if (expr->functionName == "mod")
        {
            const IRValueID q = emitBinaryOp(IROp::Div, resultType, a, b, expr->loc);
            const IRValueID floor = emitInstruction(IROp::Floor, resultType, {q}, expr->loc);
            const IRValueID product = emitBinaryOp(IROp::Mul, resultType, b, floor, expr->loc);
            return emitBinaryOp(IROp::Sub, resultType, a, product, expr->loc);
        }
        const IRTypeInfo selector = getExprType(expr->arguments[2].get());
        const IRType selectorElement = selector.isVector() ? selector.elementType : selector.baseType;
        if (selectorElement != IRType::Bool)
            return emitInstruction(IROp::Lerp, resultType, {a, b, converted(2)}, expr->loc);
        if (!selector.isVector())
            return emitInstruction(IROp::Select, resultType, {argValues[2], b, a}, expr->loc);

        // A bool vector selects each lane, including inactive non-finite
        // operands. Scalar selects use the existing atomic VP predication
        // path; arithmetic blending would evaluate 0*Inf and change results.
        const IRTypeInfo laneType = scalarType(element);
        std::vector<IRValueID> lanes;
        for (int lane = 0; lane < width; ++lane)
        {
            const IRValueID k = createConstant(static_cast<int32_t>(lane));
            const IRValueID cond = emitInstruction(IROp::VecExtract, IRTypeInfo::Bool(), {argValues[2], k}, expr->loc);
            const IRValueID x = emitInstruction(IROp::VecExtract, laneType, {a, k}, expr->loc);
            const IRValueID y = emitInstruction(IROp::VecExtract, laneType, {b, k}, expr->loc);
            lanes.push_back(emitInstruction(IROp::Select, laneType, {cond, y, x}, expr->loc));
        }
        return emitInstruction(IROp::VecConstruct, resultType, lanes, expr->loc);
    }

    if (expr->functionName == "determinant" && expr->resolvedFunction == nullptr &&
        argValues.size() == 1)
    {
        const IRTypeInfo inputType = getExprType(expr->arguments[0].get());
        const TypeNode* sourceType = expr->arguments[0]->resolvedType.get();
        const IRType element = inputType.isMatrix() || inputType.isVector()
            ? inputType.elementType : inputType.baseType;
        const bool numericBase = sourceType &&
            (sourceType->baseType == BaseType::Float ||
             sourceType->baseType == BaseType::Half ||
             sourceType->baseType == BaseType::Fixed ||
             sourceType->baseType == BaseType::Int ||
             sourceType->baseType == BaseType::UInt);
        const bool supportedElem =
            element == IRType::Float32 || element == IRType::Float16 ||
            element == IRType::Int32 || element == IRType::UInt32;
        if (!numericBase || !supportedElem || inputType.isArray() ||
            (!inputType.isScalar() && !inputType.isVector() && !inputType.isMatrix()))
        {
            error(expr->loc, "determinant requires a numeric scalar, vector or matrix (determinant-source-type)");
            return InvalidIRValue;
        }
        const IRTypeInfo scalar = IRTypeInfo::Float();
        auto toFloat = [&](IRValueID val) -> IRValueID {
            if (element == IRType::Float32) return val;
            const IROp conv = (element == IRType::Float16) ? IROp::HalfToFloat : IROp::IntToFloat;
            IRValueID folded = tryFoldUnaryOp(conv, scalar, val);
            return folded != InvalidIRValue ? folded : emitInstruction(conv, scalar, {val}, expr->loc);
        };
        if (inputType.isScalar()) return toFloat(argValues[0]);
        IRTypeInfo elemScalar;
        elemScalar.baseType = element;
        elemScalar.elementType = element;
        elemScalar.vectorSize = 1;
        if (inputType.isVector())
        {
            const IRValueID lane0 = emitInstruction(IROp::VecExtract, elemScalar,
                {argValues[0], createConstant(int32_t{0})}, expr->loc);
            return toFloat(lane0);
        }

        const int n = std::min(inputType.matrixRows, inputType.matrixCols);
        if (n < 1 || n > 4)
        {
            error(expr->loc, "determinant matrix dimensions must be in 1..4");
            return InvalidIRValue;
        }
        IRTypeInfo rowType = elemScalar;
        if (inputType.matrixCols > 1)
        {
            rowType.baseType = inputType.matrixCols == 2 ? IRType::Vec2 :
                inputType.matrixCols == 3 ? IRType::Vec3 : IRType::Vec4;
            rowType.vectorSize = inputType.matrixCols;
            rowType.elementType = element;
        }
        std::vector<std::vector<IRValueID>> cells(n, std::vector<IRValueID>(n));
        for (int row = 0; row < n; ++row)
        {
            const IRValueID rowValue = emitInstruction(IROp::VecExtract, rowType,
                {argValues[0], createConstant(static_cast<int32_t>(row))}, expr->loc);
            for (int col = 0; col < n; ++col)
            {
                const IRValueID rawCell = inputType.matrixCols == 1 ? rowValue :
                    emitInstruction(IROp::VecExtract, elemScalar,
                        {rowValue, createConstant(static_cast<int32_t>(col))}, expr->loc);
                cells[row][col] = toFloat(rawCell);
            }
        }
        // Laplace expansion over already evaluated components. The scalar
        // operations use the ordinary FP/VP arithmetic lowering and register
        // allocator; no matrix operand is re-evaluated for a minor.
        std::function<IRValueID(int, const std::vector<int>&)> minor;
        minor = [&](int row, const std::vector<int>& cols) -> IRValueID {
            if (cols.size() == 1) return cells[row][cols.front()];
            IRValueID sum = InvalidIRValue;
            for (size_t i = 0; i < cols.size(); ++i)
            {
                std::vector<int> rest = cols;
                rest.erase(rest.begin() + i);
                const IRValueID product = emitBinaryOp(IROp::Mul, scalar,
                    cells[row][cols[i]], minor(row + 1, rest), expr->loc);
                sum = sum == InvalidIRValue ? product :
                    emitBinaryOp(i % 2 ? IROp::Sub : IROp::Add, scalar, sum, product, expr->loc);
            }
            return sum;
        };
        std::vector<int> cols;
        for (int col = 0; col < n; ++col) cols.push_back(col);
        return minor(0, cols);
    }

    // any(v) ORs and all(v) ANDs the lanes' truth (a numeric lane is true
    // for either sign of nonzero).  Measured on the established compiler: all(t.xy)
    // is SNE per lane then a product into the condition register.
    const bool reduceAll = expr->functionName == "all";
    if ((expr->functionName == "any" || reduceAll) && expr->resolvedFunction == nullptr &&
        argValues.size() == 1)
    {
        // Arguments were evaluated once above. Reduce that value, never the
        // argument AST: any(v++) must update v once regardless of its width.
        const IRTypeInfo argumentType = getExprType(expr->arguments[0].get());
        if (argumentType.isArray() ||
            (!argumentType.isScalar() && !argumentType.isVector()))
            return emitCall(expr->functionName, resultType, argValues);
        IRTypeInfo laneType = argumentType;
        if (argumentType.isVector())
        {
            laneType.baseType = argumentType.elementType;
            laneType.vectorSize = 1;
        }
        std::vector<float> constantLanes;
        const bool constantVector = argumentType.isVector() &&
            extractFloatComponents(*currentFunction_, argValues[0], constantLanes) &&
            constantLanes.size() == static_cast<size_t>(argumentType.vectorSize);
        const auto* constant = dynamic_cast<const IRConstant*>(
            currentFunction_->getValue(argValues[0]));
        IRValueID reduced = InvalidIRValue;
        for (int lane = 0; lane < argumentType.vectorSize; ++lane)
        {
            IRValueID value = argValues[0];
            if (constantVector && constant &&
                constant->intValues.size() == constantLanes.size())
            {
                const int64_t raw = constant->intValues[lane];
                switch (laneType.baseType)
                {
                case IRType::Int32: value = createConstant(static_cast<int32_t>(raw)); break;
                case IRType::UInt32: value = createConstant(static_cast<uint32_t>(raw)); break;
                case IRType::Bool: value = createConstant(raw != 0); break;
                default: value = createConstant(laneType, constantLanes[lane]); break;
                }
            }
            else if (constantVector &&
                (laneType.baseType == IRType::Float32 || laneType.baseType == IRType::Float16))
                value = createConstant(laneType, constantLanes[lane]);
            else if (argumentType.isVector())
                value = emitInstruction(IROp::VecExtract, laneType,
                    {value, createConstant(static_cast<int32_t>(lane))}, expr->loc);
            // Bool lanes are already normalized. Numeric lanes are true for
            // either sign of nonzero, not just for positive values.
            if (laneType.baseType != IRType::Bool)
            {
                const IRValueID zero = laneType.baseType == IRType::Int32
                    ? createConstant(int32_t{0})
                    : laneType.baseType == IRType::UInt32
                        ? createConstant(uint32_t{0})
                        : createConstant(laneType, 0.0f);
                value = emitBinaryOp(IROp::CmpNe, IRTypeInfo::Bool(), value, zero, expr->loc);
            }
            reduced = reduced == InvalidIRValue ? value
                : emitBinaryOp(reduceAll ? IROp::LogicalAnd : IROp::LogicalOr,
                               IRTypeInfo::Bool(), reduced, value, expr->loc);
        }
        return reduced;
    }

    // fmod(a, b): the remainder with the sign of a.  The established compiler lowers it
    // as r = frac(|a / b|) * |b|, then -r where a < 0 (measured, both
    // profiles: RCP+MUL or DIV, FRC |q|, MUL by |b|, a predicated negate on
    // a's sign).  Expanded here into those operations, lane by lane through
    // the ordinary vector paths.  Operands of differing width keep the call
    // (refused by name downstream) rather than guessing a promotion.
    if (expr->functionName == "fmod" && expr->resolvedFunction == nullptr &&
        argValues.size() == 2)
    {
        const IRTypeInfo ta = getExprType(expr->arguments[0].get());
        const IRTypeInfo tb = getExprType(expr->arguments[1].get());
        const bool floating = (resultType.isVector() ? resultType.elementType : resultType.baseType) == IRType::Float32 ||
                              (resultType.isVector() ? resultType.elementType : resultType.baseType) == IRType::Float16;
        // A scalar operand broadcasts (measured: fmod(a, b.x) and fmod(a.x, b)
        // are accepted); two vectors of different widths keep the call.
        const auto fits = [&](const IRTypeInfo& t) {
            return t.vectorSize == resultType.vectorSize || (t.vectorSize == 1 && !t.isMatrix());
        };
        if (floating && !resultType.isMatrix() && !resultType.isArray() && fits(ta) && fits(tb))
        {
            // Literal operands fold, as the established compiler folds them (fragment,
            // 64/64 random lanes): q = f32(x / y), then frac(|q|) * |y| with
            // the sign of x - the same steps as the run-time expansion below.
            if (module_->shaderStage == ShaderStage::Fragment &&
                (resultType.isVector() ? resultType.elementType : resultType.baseType) == IRType::Float32)
            {
                const size_t width = resultType.isVector() ? static_cast<size_t>(resultType.vectorSize) : 1;
                std::vector<float> xa, ya;
                if (extractFloatComponents(*currentFunction_, argValues[0], xa) &&
                    extractFloatComponents(*currentFunction_, argValues[1], ya) &&
                    (xa.size() == width || xa.size() == 1) && (ya.size() == width || ya.size() == 1))
                {
                    if (xa.size() == 1) xa.assign(width, xa[0]);
                    if (ya.size() == 1) ya.assign(width, ya[0]);
                    std::vector<float> folded(width);
                    bool ok = true;
                    for (size_t l = 0; l < width && ok; ++l)
                    {
                        if (ya[l] == 0.0f || !std::isfinite(xa[l]) || !std::isfinite(ya[l])) { ok = false; break; }
                        volatile float q = xa[l] / ya[l];
                        const float aq = std::fabs(q);
                        const float f = aq - std::floor(aq);
                        volatile float r = f * std::fabs(ya[l]);
                        folded[l] = xa[l] < 0.0f ? -r : r;
                    }
                    if (ok)
                        return width == 1 ? createConstant(resultType, folded[0]) : createConstant(resultType, folded);
                }
            }
            const auto splat = [&](IRValueID v, const IRTypeInfo& t) {
                if (!resultType.isVector() || t.vectorSize == resultType.vectorSize) return v;
                std::vector<IRValueID> lanes(static_cast<size_t>(resultType.vectorSize), v);
                return emitInstruction(IROp::VecConstruct, resultType, lanes, expr->loc);
            };
            const IRValueID a = splat(argValues[0], ta), b = splat(argValues[1], tb);
            const IRValueID q = emitBinaryOp(IROp::Div, resultType, a, b, expr->loc);
            const IRValueID aq = emitInstruction(IROp::Abs, resultType, {q}, expr->loc);
            const IRValueID f = emitInstruction(IROp::Frac, resultType, {aq}, expr->loc);
            const IRValueID ab = emitInstruction(IROp::Abs, resultType, {b}, expr->loc);
            const IRValueID r = emitBinaryOp(IROp::Mul, resultType, f, ab, expr->loc);
            const IRValueID nr = emitInstruction(IROp::Neg, resultType, {r}, expr->loc);
            IRTypeInfo boolType = resultType;
            if (resultType.isVector()) boolType.elementType = IRType::Bool;
            else boolType = IRTypeInfo::Bool();
            const IRValueID negative = emitBinaryOp(IROp::CmpLt, boolType, a,
                                                    createConstant(resultType, 0.0f), expr->loc);
            return emitInstruction(IROp::Select, resultType, {negative, nr, r}, expr->loc);
        }
    }

    if (auto scale = angleConversionScale(expr->functionName);
        scale && argValues.size() == 1 && expr->resolvedFunction == nullptr)
    {
        // resolvedFunction == nullptr here means the registered-builtin path;
        // source declarations shadow it via SymbolTable's overload tie-break.
        IRValueID scaleValue = createConstant(*scale);
        return emitBinaryOp(IROp::Mul, resultType, argValues[0], scaleValue);
    }


    if (builtinOp && expr->resolvedFunction == nullptr)
    {
        // A scalar in place of a vector argument repeats in every lane, as
        // the swizzle .xx or .xxx does (measured: the same microcode).
        const auto repeatLane = [&](size_t index, int width) {
            const IRTypeInfo from = getExprType(expr->arguments[index].get());
            IRValueID value = argValues[index];
            IRType element = from.baseType;
            if (element == IRType::Int32 || element == IRType::UInt32 || element == IRType::Bool)
            {
                value = emitInstruction(IROp::IntToFloat, IRTypeInfo::Float(), {value}, expr->loc);
                element = IRType::Float32;
            }
            IRTypeInfo type;
            type.baseType = width == 2 ? IRType::Vec2 : IRType::Vec3;
            type.vectorSize = width;
            type.elementType = element;
            argValues[index] = emitInstruction(IROp::VecShuffle, type, {value}, expr->loc);
            currentBlock_->instructions.back()->swizzleMask = IRUtils::encodeSwizzle(width == 2 ? "xx" : "xxx");
        };
        const std::string& callee = expr->functionName;
        const auto endsWith = [&](const char* tail) {
            const size_t n = std::strlen(tail);
            return callee.size() >= n && callee.compare(callee.size() - n, n, tail) == 0;
        };
        if (argValues.size() == 2 && getExprType(expr->arguments[1].get()).isScalar())
        {
            if (endsWith("tex2D") || endsWith("texRECT")) repeatLane(1, 2);
            else if (endsWith("tex2Dproj") || endsWith("texRECTproj")) repeatLane(1, 3);
        }
        if (callee == "refract" && argValues.size() == 3 && resultType.vectorSize == 3 &&
            getExprType(expr->arguments[0].get()).isScalar() && getExprType(expr->arguments[1].get()).isScalar())
        {
            repeatLane(0, 3);
            repeatLane(1, 3);
        }
        if ((expr->functionName == "texDepth2D" ||
             expr->functionName == "texDepth2D_precise") && argValues.size() == 2)
        {
            // packed-depth-decode: these intrinsics decode packed RGB depth. Keep
            // the factor as a patchable uniform with its compiled default,
            // not a literal that the runtime cannot replace.
            const bool precise = expr->functionName == "texDepth2D_precise";
            const std::string factorName = precise ? "_depth_factor_precise" : "_depth_factor";
            auto* factor = module_->findGlobal(factorName);
            const bool generated = std::find(depthDecodeUniforms_.begin(),
                depthDecodeUniforms_.end(), factorName) != depthDecodeUniforms_.end();
            bool parameterCollision = false;
            for (const auto& parameter : currentFunction_->parameters)
                parameterCollision |= parameter.name == factorName;
            if ((factor && !generated) || parameterCollision)
            {
                error(expr->loc, "depth decode parameter '" + factorName +
                    "' conflicts with a source declaration; refusing ambiguous binding (packed-depth-decode)");
                return InvalidIRValue;
            }
            if (!factor)
            {
                IRGlobal global;
                global.name = factorName;
                global.type = IRTypeInfo::Float3();
                global.valueId = module_->allocateGlobalId();
                global.storage = StorageQualifier::Uniform;
                global.initialValue = precise
                    ? std::vector<float>{0.003906250465661287f, 0.000015258790881489404f, 0.00000005960465188081798f}
                    : std::vector<float>{0.99609375f, 0.0038909912109375f, 0.000015199184417724609375f};
                module_->addGlobal(global);
                depthDecodeUniforms_.push_back(factorName);
            }
            const auto vectorType = IRTypeInfo::Float3();
            IRValueID sampled = emitInstruction(IROp::TexSample, vectorType, argValues);
            if (precise)
            {
                // Reconstruct integer channel values before applying the
                // precise scale; normalized channels alone are insufficient.
                sampled = emitBinaryOp(IROp::Mul, vectorType, sampled, createConstant(255.0f));
                sampled = emitBinaryOp(IROp::Add, vectorType, sampled, createConstant(0.5f));
                sampled = emitUnaryOp(IROp::Floor, vectorType, sampled);
            }
            const IRValueID factorId = currentFunction_->allocateValueId();
            auto load = std::make_unique<IRInstruction>(IROp::LoadUniform, factorId, vectorType);
            load->targetName = factorName;
            if (const auto* global = module_->findGlobal(factorName))
                load->uniformSource = global->valueId;
            currentBlock_->addInstruction(std::move(load));
            return emitBinaryOp(IROp::Dot, resultType, sampled, factorId);
        }
        // Special handling for 'mul' - determine correct operation based on argument types
        if (expr->functionName == "mul" && expr->arguments.size() == 2)
        {
            IRTypeInfo arg0Type = getExprType(expr->arguments[0].get());
            IRTypeInfo arg1Type = getExprType(expr->arguments[1].get());

            bool arg0IsMatrix = arg0Type.isMatrix();
            bool arg1IsMatrix = arg1Type.isMatrix();
            bool arg0IsVector = arg0Type.isVector();
            bool arg1IsVector = arg1Type.isVector();

            IROp mulOp = IROp::MatVecMul;  // Default

            if (arg0IsMatrix && arg1IsMatrix)
            {
                // Matrix * Matrix
                mulOp = IROp::MatMul;
            }
            else if (arg0IsMatrix && arg1IsVector)
            {
                // Matrix * Vector
                mulOp = IROp::MatVecMul;
            }
            else if (arg0IsVector && arg1IsMatrix)
            {
                // Vector * Matrix
                mulOp = IROp::VecMatMul;
            }

            return emitInstruction(mulOp, resultType, argValues);
        }

        // Literal sqrt / sin / cos / tan, the same rounding in both profiles
        // (FP measured 2026-10-13 on 64 random lanes each: sqrt is
        // 1 / f32(1 / sqrt(x)), tan is f32(sin) / f32(cos)).  The fragment
        // The established compiler folds trig arguments of any finite size and leaves a
        // sqrt of x <= 0 at run time (RSQ + DIV), so a fragment vector with
        // such a lane, or a non-finite argument, is not folded here.
        const bool trig = *builtinOp == IROp::Sin || *builtinOp == IROp::Cos ||
                          *builtinOp == IROp::Tan;
        const bool fragmentStage = module_->shaderStage == ShaderStage::Fragment;
        bool fragmentFoldable = fragmentStage;
        if (fragmentStage && argValues.size() == 1 && (trig || *builtinOp == IROp::Sqrt))
        {
            std::vector<float> probe;
            if (!extractFloatComponents(*currentFunction_, argValues[0], probe) || probe.empty())
                fragmentFoldable = false;
            for (float value : probe)
                if (!std::isfinite(value) || (*builtinOp == IROp::Sqrt && value <= 0.0f))
                    fragmentFoldable = false;
            if (fragmentFoldable && (resultType.isVector() ? resultType.elementType : resultType.baseType) == IRType::Float16)
                fragmentFoldable = false;
        }
        if ((module_->shaderStage == ShaderStage::Vertex || fragmentFoldable) && argValues.size() == 1 &&
            (trig || *builtinOp == IROp::Sqrt) &&
            (resultType.isScalar() || resultType.isVector()))
        {
            std::vector<float> values;
            bool constant = extractFloatComponents(*currentFunction_, argValues[0], values);
            if (!constant)
            {
                // Overload resolution permits numeric arguments without an IR
                // cast. Integer/bool literals must use the same fold and bound.
                uint32_t raw = 0;
                bool isUnsigned = false;
                if (extractIntegerScalar(*currentFunction_, argValues[0], raw, isUnsigned))
                {
                    values = {isUnsigned ? static_cast<float>(raw)
                                         : static_cast<float>(static_cast<int32_t>(raw))};
                    constant = true;
                }
            }
            if (constant && !values.empty())
            {
                for (float value : values)
                {
                    if (!fragmentStage && (!std::isfinite(value) || (trig && std::fabs(value) > 65536.0f)))
                    {
                        error(expr->loc, "our VP constant trig reduction bound is finite |x| <= 65536; "
                            "nonfinite constant math is also unsupported (constant-math-range)");
                        return InvalidIRValue;
                    }
                }
                std::vector<float> folded;
                std::vector<IRValueID> lanes;
                const IRType element = resultType.isVector() ? resultType.elementType : resultType.baseType;
                const IRTypeInfo scalarType = element == IRType::Float16 ? IRTypeInfo::Half() : IRTypeInfo::Float();
                bool allConstant = true;
                for (float value : values)
                {
                    if (*builtinOp == IROp::Sqrt && value <= 0.0f)
                    {
                        // Reference VP leaves these lanes as RSQ + RCP, even
                        // when adjacent positive lanes fold to constants.
                        allConstant = false;
                        folded.push_back(0.0f);
                        lanes.push_back(emitInstruction(IROp::Sqrt, scalarType,
                            {createConstant(scalarType, value)}));
                        continue;
                    }
                    float result = 0.0f;
                    const double input = static_cast<double>(value);
                    if (*builtinOp == IROp::Sqrt)
                    {
                        const float reciprocalSqrt = static_cast<float>(1.0 / std::sqrt(input));
                        result = static_cast<float>(1.0 / static_cast<double>(reciprocalSqrt));
                    }
                    else if (*builtinOp == IROp::Sin)
                        result = static_cast<float>(std::sin(input));
                    else if (*builtinOp == IROp::Cos)
                        result = static_cast<float>(std::cos(input));
                    else
                    {
                        const float sine = static_cast<float>(std::sin(input));
                        const float cosine = static_cast<float>(std::cos(input));
                        result = static_cast<float>(static_cast<double>(sine) / static_cast<double>(cosine));
                    }
                    folded.push_back(result);
                    lanes.push_back(createConstant(scalarType, result));
                }
                if (allConstant)
                    return folded.size() == 1 ? createConstant(resultType, folded[0]) : createConstant(resultType, folded);
                return lanes.size() == 1 ? lanes[0] : emitInstruction(IROp::VecConstruct, resultType, lanes);
            }
        }

        // Literal rsqrt / exp2 / log2 / frac, measured on 64 random inputs
        // each plus edges in BOTH profiles (VP first, FP 2026-10-12): the
        // double-precision result rounded once to binary32 (subnormal results
        // kept).  rsqrt and log2 of x <= 0 and an exp2 that overflows stay
        // run-time instructions, as the established compiler leaves them; then nothing
        // in the vector is folded here.
        if ((module_->shaderStage == ShaderStage::Vertex ||
             module_->shaderStage == ShaderStage::Fragment) && argValues.size() == 1 &&
            (*builtinOp == IROp::RSqrt || *builtinOp == IROp::Exp2 ||
             *builtinOp == IROp::Log2 || *builtinOp == IROp::Frac) &&
            (resultType.isScalar() || resultType.isVector()))
        {
            std::vector<float> values;
            if (extractFloatComponents(*currentFunction_, argValues[0], values) && !values.empty())
            {
                std::vector<float> folded;
                for (float value : values)
                {
                    if (!std::isfinite(value)) break;
                    const double x = static_cast<double>(value);
                    double r = 0.0;
                    if (*builtinOp == IROp::RSqrt) { if (x <= 0.0) break; r = 1.0 / std::sqrt(x); }
                    else if (*builtinOp == IROp::Log2) { if (x <= 0.0) break; r = std::log2(x); }
                    else if (*builtinOp == IROp::Exp2) r = std::exp2(x);
                    else r = x - std::floor(x);
                    const float result = static_cast<float>(r);
                    if (!std::isfinite(result)) break;
                    folded.push_back(result);
                }
                if (folded.size() == values.size())
                {
                    const IRType element = resultType.isVector() ? resultType.elementType : resultType.baseType;
                    if (element != IRType::Float16)
                        return folded.size() == 1 ? createConstant(resultType, folded[0])
                                                  : createConstant(resultType, folded);
                }
            }
        }

        // Literal exp / log / log10 fold exactly as their run-time lowerings
        // compute (lowerExpLog): measured on 64 random lanes each in BOTH
        // profiles, every lane bit-identical to
        //   exp(x)   = exp2 fold of f32(x * 0x3fb8aa3a)
        //   log(x)   = f32(f32(log2(x)) * 0x3f317218)
        //   log10(x) = f32(f32(log2(x)) * 0x3e9a209b)
        // where the exp2 / log2 folds are the ones above (the double result
        // rounded once; subnormal results kept, exp(-90) is 0x0008ec2c).
        // Correctly rounded exp misses by 1-35 ulp: the established compiler's log2(e)
        // is one ulp below float32's.  An exp whose exp2 overflows keeps the
        // folded product and leaves EX2 to run time, as the established compiler does
        // (exp(89.0) is EX2 of 128.4); log of x <= 0 stays fully run time.
        if ((module_->shaderStage == ShaderStage::Vertex ||
             module_->shaderStage == ShaderStage::Fragment) && argValues.size() == 1 &&
            (*builtinOp == IROp::Exp || *builtinOp == IROp::Log || *builtinOp == IROp::Log10) &&
            (resultType.isScalar() || resultType.isVector()) &&
            (resultType.isVector() ? resultType.elementType : resultType.baseType) != IRType::Float16)
        {
            constexpr double kLog2E = 1.4426949024200439453125;      // 0x3fb8aa3a
            constexpr double kLn2 = 0.693147182464599609375;         // 0x3f317218
            constexpr double kInvLog2Of10 = 0.3010300099849700927734375;  // 0x3e9a209b
            std::vector<float> values;
            if (extractFloatComponents(*currentFunction_, argValues[0], values) && !values.empty())
            {
                std::vector<float> scaled, folded;
                bool allFinite = true;
                for (float value : values)
                {
                    if (!std::isfinite(value)) { allFinite = false; break; }
                    if (*builtinOp == IROp::Exp)
                    {
                        // One rounding each: the product of two binary32
                        // values is exact in double.
                        const float y = static_cast<float>(static_cast<double>(value) * kLog2E);
                        if (!std::isfinite(y)) { allFinite = false; break; }
                        scaled.push_back(y);
                        const float r = static_cast<float>(std::exp2(static_cast<double>(y)));
                        if (std::isfinite(r)) folded.push_back(r);
                    }
                    else
                    {
                        if (value <= 0.0f) { allFinite = false; break; }
                        const float l2 = static_cast<float>(std::log2(static_cast<double>(value)));
                        const double k = *builtinOp == IROp::Log ? kLn2 : kInvLog2Of10;
                        folded.push_back(static_cast<float>(static_cast<double>(l2) * k));
                    }
                }
                if (allFinite && folded.size() == values.size())
                    return folded.size() == 1 ? createConstant(resultType, folded[0])
                                              : createConstant(resultType, folded);
                if (allFinite && *builtinOp == IROp::Exp && scaled.size() == values.size())
                {
                    const IRValueID y = scaled.size() == 1 ? createConstant(resultType, scaled[0])
                                                           : createConstant(resultType, scaled);
                    return emitInstruction(IROp::Exp2, resultType, {y});
                }
            }
        }

        // Component-wise builtins of literals, folded in both profiles as the
        // established compiler folds them (fragment measured 2026-10-13: every one of
        // these is a constant there, ours were run-time instructions):
        //   abs / max / min / clamp / saturate / floor / ceil / trunc / sign /
        //   step      exact (an abs of a literal was a |c| source modifier,
        //             which stopped every fold after it: abs(k) + 2.0);
        //   round     floor(f32(x + 0.5)) (64/64 lanes: -2.5 -> -2, 2.5 -> 3);
        //   smoothstep t = saturate(f32(f32(x - e0) / f32(e1 - e0))), then
        //             f32(f32(t * t) * f32(3 - f32(2 * t))) (64/64 lanes).
        // A scalar argument broadcasts.  pow is not folded: no binary32 model
        // measured matches the established compiler's folded pow on more than 46/64.
        if ((module_->shaderStage == ShaderStage::Vertex ||
             module_->shaderStage == ShaderStage::Fragment) &&
            (*builtinOp == IROp::Max || *builtinOp == IROp::Min || *builtinOp == IROp::Clamp ||
             *builtinOp == IROp::Saturate || *builtinOp == IROp::Floor || *builtinOp == IROp::Ceil ||
             *builtinOp == IROp::Trunc || *builtinOp == IROp::Sign || *builtinOp == IROp::Round ||
             *builtinOp == IROp::Step || *builtinOp == IROp::SmoothStep || *builtinOp == IROp::Abs) &&
            (resultType.isScalar() || resultType.isVector()) &&
            (resultType.isVector() ? resultType.elementType : resultType.baseType) == IRType::Float32)
        {
            const size_t width = resultType.isVector() ? static_cast<size_t>(resultType.vectorSize) : 1;
            std::vector<std::vector<float>> args(argValues.size());
            bool constant = !argValues.empty();
            for (size_t i = 0; i < argValues.size() && constant; ++i)
            {
                // An integer literal argument of the float overload
                // (clamp(0, 0.5, 1.5)) converts as IntToFloat folds it.
                uint32_t rawBits = 0;
                bool isUnsigned = false;
                if (!extractFloatComponents(*currentFunction_, argValues[i], args[i]) &&
                    extractIntegerScalar(*currentFunction_, argValues[i], rawBits, isUnsigned))
                    args[i] = { isUnsigned ? static_cast<float>(rawBits)
                                           : static_cast<float>(static_cast<int32_t>(rawBits)) };
                constant = !args[i].empty() &&
                           (args[i].size() == width || args[i].size() == 1);
                if (constant && args[i].size() == 1 && width > 1)
                    args[i].assign(width, args[i][0]);
                for (float x : args[i])
                    if (!std::isfinite(x)) constant = false;
            }
            const size_t arity = (*builtinOp == IROp::Max || *builtinOp == IROp::Min ||
                                  *builtinOp == IROp::Step) ? 2
                               : (*builtinOp == IROp::Clamp || *builtinOp == IROp::SmoothStep) ? 3 : 1;
            // round and smoothstep round per step; only the fragment rule is
            // measured, so a vertex program keeps them at run time.
            if (module_->shaderStage == ShaderStage::Vertex &&
                (*builtinOp == IROp::Round || *builtinOp == IROp::SmoothStep))
                constant = false;
            if (constant && args.size() == arity)
            {
                const auto r32 = [](double v) { volatile float r = static_cast<float>(v); return static_cast<float>(r); };
                std::vector<float> folded(width);
                bool ok = true;
                for (size_t l = 0; l < width && ok; ++l)
                {
                    const float x = args[0][l];
                    switch (*builtinOp)
                    {
                    case IROp::Abs:      folded[l] = std::fabs(x); break;
                    case IROp::Max:      folded[l] = constantMax(x, args[1][l]); break;
                    case IROp::Min:      folded[l] = constantMin(x, args[1][l]); break;
                    // Reversed bounds give the lower one.  Of two equal zeros
                    // std::min and std::max keep the first, as measured; fmin
                    // and fmax leave the sign open.
                    case IROp::Clamp:    folded[l] = std::max(args[1][l], std::min(x, args[2][l])); break;
                    case IROp::Saturate: folded[l] = std::fmin(std::fmax(x, 0.0f), 1.0f); break;
                    case IROp::Floor:    folded[l] = std::floor(x); break;
                    case IROp::Ceil:     folded[l] = std::ceil(x); break;
                    case IROp::Trunc:    folded[l] = std::trunc(x); break;
                    case IROp::Sign:     folded[l] = x > 0.0f ? 1.0f : x < 0.0f ? -1.0f : 0.0f; break;
                    case IROp::Round:    folded[l] = std::floor(r32(static_cast<double>(x) + 0.5)); break;
                    case IROp::Step:     folded[l] = args[1][l] >= x ? 1.0f : 0.0f; break;
                    case IROp::SmoothStep:
                    {
                        const float span = r32(static_cast<double>(args[1][l]) - x);
                        if (span == 0.0f) { ok = false; break; }
                        float t = r32(static_cast<double>(r32(static_cast<double>(args[2][l]) - x)) / span);
                        t = std::fmin(std::fmax(t, 0.0f), 1.0f);
                        const float tt = r32(static_cast<double>(t) * t);
                        const float k = r32(3.0 - static_cast<double>(r32(2.0 * static_cast<double>(t))));
                        folded[l] = r32(static_cast<double>(tt) * k);
                        break;
                    }
                    default: ok = false; break;
                    }
                }
                if (ok)
                    return width == 1 ? createConstant(resultType, folded[0]) : createConstant(resultType, folded);
            }
        }

        // Dot / length / normalize / lerp of literals, measured on 48-64
        // random inputs each in BOTH profiles (VP first, FP 2026-10-12; every
        // other order or precision misses some):
        //   dot       binary32 sum of the rounded products, left to right;
        //   length    1 / f32(1 / sqrt(dot)), the RSQ-then-RCP rule of sqrt;
        //   normalize each lane times f32(1 / sqrt(dot));
        //   lerp      a + f32(t * f32(b - a)).
        // A zero or negative dot (length, normalize) is left to run time.
        if ((module_->shaderStage == ShaderStage::Vertex ||
             module_->shaderStage == ShaderStage::Fragment) &&
            (*builtinOp == IROp::Dot || *builtinOp == IROp::Length ||
             *builtinOp == IROp::Normalize || *builtinOp == IROp::Lerp) &&
            (resultType.isScalar() || resultType.isVector()) &&
            (resultType.isVector() ? resultType.elementType : resultType.baseType) != IRType::Float16)
        {
            // Each product and sum is rounded on its own: a host compiler may
            // otherwise contract `s + a * b` into a fused multiply-add (GCC's
            // default on an FMA target), a different binary32 result.
            const auto r32 = [](double v) { volatile float r = static_cast<float>(v); return static_cast<float>(r); };
            const auto vpDot = [&](const std::vector<float>& x, const std::vector<float>& y) {
                float sum = r32(static_cast<double>(x[0]) * y[0]);
                for (size_t i = 1; i < x.size(); ++i)
                    sum = r32(static_cast<double>(sum) + r32(static_cast<double>(x[i]) * y[i]));
                return sum;
            };
            std::vector<std::vector<float>> args(argValues.size());
            bool constant = !argValues.empty();
            for (size_t i = 0; i < argValues.size() && constant; ++i)
                constant = extractFloatComponents(*currentFunction_, argValues[i], args[i]) &&
                           !args[i].empty() && args[i].size() <= 4;
            std::vector<float> folded;
            if (constant && *builtinOp == IROp::Dot && args.size() == 2 &&
                args[0].size() == args[1].size() && args[0].size() >= 2)
                folded = {vpDot(args[0], args[1])};
            else if (constant && (*builtinOp == IROp::Length || *builtinOp == IROp::Normalize) &&
                     args.size() == 1 && args[0].size() >= 2)
            {
                const float d = vpDot(args[0], args[0]);
                if (std::isfinite(d) && d > 0.0f)
                {
                    const float rsq = r32(1.0 / std::sqrt(static_cast<double>(d)));
                    if (*builtinOp == IROp::Length)
                        folded = {r32(1.0 / static_cast<double>(rsq))};
                    else
                        for (float x : args[0]) folded.push_back(r32(static_cast<double>(x) * rsq));
                }
            }
            else if (constant && *builtinOp == IROp::Lerp && args.size() == 3)
            {
                const size_t n = std::max({args[0].size(), args[1].size(), args[2].size()});
                const auto lane = [&](const std::vector<float>& v, size_t i) { return v.size() == 1 ? v[0] : v[i]; };
                bool shapes = true;
                for (const auto& v : args) shapes = shapes && (v.size() == 1 || v.size() == n);
                for (size_t i = 0; shapes && i < n; ++i)
                {
                    const float a0 = lane(args[0], i), b0 = lane(args[1], i), t = lane(args[2], i);
                    const float diff = r32(static_cast<double>(b0) - a0);
                    const float scaled = r32(static_cast<double>(t) * diff);
                    folded.push_back(r32(static_cast<double>(a0) + scaled));
                }
            }
            const size_t width = resultType.isVector() ? static_cast<size_t>(resultType.vectorSize) : 1;
            bool finite = !folded.empty() && folded.size() == width;
            for (float v : folded) finite = finite && std::isfinite(v);
            if (finite)
                return folded.size() == 1 ? createConstant(resultType, folded[0])
                                          : createConstant(resultType, folded);
        }

        // dot of two scalars is their product (measured: dot(x - .5, x - .5)
        // at x = .1 is .16); the DP lowerings take vector operands only.
        if (*builtinOp == IROp::Dot && argValues.size() == 2 && expr->arguments.size() == 2 &&
            getExprType(expr->arguments[0].get()).isScalar() &&
            getExprType(expr->arguments[1].get()).isScalar())
            return emitBinaryOp(IROp::Mul, resultType, argValues[0], argValues[1], expr->loc);
        if (auto tex = lookupTypedTexture(expr->functionName);
            tex && tex->fpOnly && module_->shaderStage == ShaderStage::Vertex)
        {
            error(expr->loc, "error C1115: '" + expr->functionName + "' is only supported in fragment shaders");
            return InvalidIRValue;
        }
        // Emit built-in operation
        const IRValueID built = emitInstruction(*builtinOp, resultType, argValues);
        if (currentBlock_ && !currentBlock_->instructions.empty() &&
            currentBlock_->instructions.back()->result == built) {
            if (*builtinOp == IROp::Normalize && expr->arguments.size() == 1) {
                const IRTypeInfo argType = getExprType(expr->arguments[0].get());
                currentBlock_->instructions.back()->halfArgument =
                    (argType.isVector() ? argType.elementType : argType.baseType) == IRType::Float16;
            }
            if (auto tex = lookupTypedTexture(expr->functionName); tex && tex->fixedPrecision) {
                currentBlock_->instructions.back()->texFixedResult = true;
            }
        }
        return built;
    }

    if (expr->resolvedFunction &&
        (currentFunction_->isEntryPoint || !inlineStack_.empty()) &&
        expr->resolvedFunction->kind == DeclKind::Function)
    {
        // A later argument may write a member of an earlier named struct.
        // Copy the completed-argument state, as for by-value arrays. Only
        // side-effect-free member paths are admitted by this capture path.
        for (size_t i = 0; i < captureStructArgument.size(); ++i) {
            if (!captureStructArgument[i]) continue;
            auto* source = expr->arguments[i].get();
            auto* type = calleeDecl->parameters[i]->type.get();
            if (!containsMatrixField(type) && source->kind == ExprKind::Index &&
                uniformStructSourceRoot(source)) {
                auto* indexed = static_cast<IndexExpr*>(source);
                const auto index = savedStructIndex[i] == InvalidIRValue
                    ? buildExpr(indexed->index.get()) : savedStructIndex[i];
                if (index == InvalidIRValue ||
                    !captureUniformStructElement(type, indexed, index, structArguments[i])) {
                    error(source->loc, "unsupported uniform struct element argument (struct-uniform-argument)");
                    return InvalidIRValue;
                }
                continue;
            }
            if ((source->kind != ExprKind::Identifier && source->kind != ExprKind::MemberAccess &&
                 source->kind != ExprKind::Index) ||
                !buildLocalStructInitializer("", calleeDecl->parameters[i]->type.get(), source,
                                             false, &structArguments[i])) {
                error(source->loc, containsMatrixField(type)
                    ? "unsupported by-value matrix struct argument (struct-matrix-argument)"
                    : "unsupported by-value uniform struct argument (struct-uniform-argument)");
                return InvalidIRValue;
            }
        }
        IRValueID inlined = InvalidIRValue;
        if (inlineUserFunctionCall(expr, argValues, inlined, structArguments))
            return inlined;
        return InvalidIRValue;
    }

    // User function call.  A non-inlined call can only occur in a standalone
    // helper body (not built as an entry, and not inlined into one): such a
    // body is never executed, so its out/inout arguments are destinations
    // that receive no value from the real call.  Bind each such argument
    // to a typed undefined value so the body stays well-typed - reading one
    // must not hand a dangling, untyped value id to an assignment whose type
    // lookup would come back Void (member-array-storage).  This mirrors
    // copyArrayAggregate, which already bails early for a standalone helper
    // body; the guard in the back-end is left intact.
    if (calleeDecl)
    {
        for (size_t i = 0; i < calleeDecl->parameters.size() && i < expr->arguments.size(); ++i)
        {
            const ParamDecl* param = calleeDecl->parameters[i].get();
            if (!param ||
                (param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut))
                continue;
            ExprNode* arg = expr->arguments[i].get();
            if (!arg || arg->kind != ExprKind::Identifier) continue;
            const std::string name = static_cast<IdentifierExpr*>(arg)->name;
            const auto paramType = getIRType(param->type.get());
            const IRValueID undef = emitInstruction(IROp::Undef, paramType, {}, arg->loc);
            nameToValue_[name] = undef;
        }
    }

    return emitCall(expr->functionName, resultType, argValues);
}



// Calls that return a struct and are not the value of a variable: the members
// of the result are kept under a name of their own as long as this lives.
bool IRBuilder::KeptStructCalls::returnsStruct(IRBuilder& builder, const ExprNode* expr)
{
    if (!expr || expr->kind != ExprKind::Call) return false;
    const DeclNode* function = static_cast<const CallExpr*>(expr)->resolvedFunction;
    return function && function->kind == DeclKind::Function &&
           builder.getStructFields(static_cast<const FunctionDecl*>(function)->returnType.get());
}

// The call in `f(x).s.q`, or null if `expr` is not a member of a call's result.
ExprNode* IRBuilder::KeptStructCalls::memberOf(ExprNode* expr) const
{
    if (!expr || expr->kind != ExprKind::MemberAccess) return nullptr;
    while (expr && expr->kind == ExprKind::MemberAccess) expr = static_cast<MemberAccessExpr*>(expr)->object.get();
    return returnsStruct(builder_, expr) ? expr : nullptr;
}

IRValueID IRBuilder::KeptStructCalls::build(ExprNode* expr)
{
    auto* call = static_cast<CallExpr*>(expr);
    // '$' cannot occur in a source name.
    const std::string name = "$call.value." + std::to_string(++builder_.structReturnSerial_);
    builder_.structReturnDest_[call] = name;
    const IRValueID value = builder_.buildExpr(call);
    builder_.structReturnDest_.erase(call);
    if (builder_.structReturnInstalled_.erase(call))
    {
        builder_.structCallNames_[call] = name;
        calls_.emplace_back(call, name);
    }
    return value;
}

IRBuilder::KeptStructCalls::~KeptStructCalls()
{
    for (const auto& kept : calls_)
    {
        const std::string& name = kept.second;
        builder_.structCallNames_.erase(kept.first);
        const auto drop = [&name](auto& names) {
            for (auto it = names.begin(); it != names.end();)
                if (it->first == name || it->first.compare(0, name.size() + 1, name + ".") == 0) it = names.erase(it);
                else ++it;
        };
        drop(builder_.nameToValue_);
        drop(builder_.localArrayValues_);
    }
}

bool IRBuilder::flattenedStructArgument(const CallExpr* call, size_t i)
{
    if (!call->resolvedFunction || call->resolvedFunction->kind != DeclKind::Function) return false;
    const auto* callee = static_cast<const FunctionDecl*>(call->resolvedFunction);
    if (i >= callee->parameters.size() || i >= call->arguments.size()) return false;
    const ParamDecl* param = callee->parameters[i].get();
    if (!param || param->storage == StorageQualifier::Out ||
        param->storage == StorageQualifier::InOut || !getStructFields(param->type.get()))
        return false;
    const ExprNode* argument = call->arguments[i].get();
    if (!argument || argument->kind != ExprKind::Identifier) return false;
    const std::string& name = static_cast<const IdentifierExpr*>(argument)->name;
    return flattenedUniformStructParams_.count(name) && !nameToValue_.count(name);
}

namespace { bool arrayStorageKey(ExprNode* expr, std::string& key,
                             const std::function<bool(ExprNode*, int64_t&)>* rowIndex); }

bool IRBuilder::inlineUserFunctionCall(CallExpr* expr,
                                       const std::vector<IRValueID>& args,
                                       IRValueID& result,
                                       const std::vector<StructLeafBindings>& structArguments)
{
    result = InvalidIRValue;

    auto* callee = static_cast<FunctionDecl*>(expr->resolvedFunction);
    if (callee->isPrototype() || !callee->body)
    {
        // The body with the prototype's own signature, not another overload's.
        if (FunctionDecl* definition = semantic_->definitionOf(callee))
            callee = definition;
    }
    const std::string& name = callee->name;

    constexpr size_t kMaxInlineDepth = 16;
    for (FunctionDecl* active : inlineStack_)
    {
        if (active == callee)
        {
            error(expr->loc, "recursive user function call involving '" + name + "'");
            return false;
        }
    }
    if (inlineStack_.size() >= kMaxInlineDepth)
    {
        error(expr->loc, "user function inline depth exceeded at '" + name + "'");
        return false;
    }

    if (callee->isPrototype() || !callee->body)
    {
        error(expr->loc, "cannot inline user function '" + name + "': no function body");
        return false;
    }
    if (args.size() != callee->parameters.size())
    {
        error(expr->loc, "cannot inline user function '" + name + "': argument count mismatch");
        return false;
    }
    // out / inout parameters are copy-out: after the body the parameter's
    // final value is assigned to the caller's argument (Cg copy-in/copy-out).
    // The copies are made left to right, so when two arguments name the same
    // variable the last parameter's value remains, as in the established
    // compiler (two(x, x) with a = 1, b = 2 leaves x = 2).  Supported for a
    // scalar/vector/matrix parameter whose argument is a variable, a member
    // or an element of one; anything else is refused by name.
    // A two-dimensional array PARAMETER: its rows ("a[i]", storageKey) are
    // not bound by the parameter binding below, so a caller row of the same
    // name would stay in scope (review, array2d_param_shadow).  Refused.
    for (const auto& param : callee->parameters)
        if (param && param->type && param->type->isArray() && param->type->elementType &&
            param->type->elementType->isArray())
        {
            error(expr->loc, "cannot inline user function '" + name + "': the two-dimensional array parameter '" +
                             param->name + "' is not supported (member-array-storage)");
            return false;
        }
    std::vector<size_t> copyOut;
    std::vector<std::pair<size_t, std::string>> arrayCopyOut;   // (parameter, caller array key)
    // The parameter, and what its members' names begin with here and there.
    struct StructCopy { size_t parameter; std::string from, to; };
    std::vector<StructCopy> structCopyOut;
    for (size_t i = 0; i < callee->parameters.size(); ++i)
    {
        const ParamDecl* param = callee->parameters[i].get();
        if (param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut)
            continue;
        const IRTypeInfo pt = getIRType(param->type.get());
        const ExprNode* arg = i < expr->arguments.size() ? expr->arguments[i].get() : nullptr;
        if (arg && getExprType(expr->arguments[i].get()).isMatrix() && !pt.isMatrix())
        {
            error(arg->loc, "matrix component conversion for out/inout parameters is not supported");
            return false;
        }
        const ExprNode* root = arg;
        while (root && (root->kind == ExprKind::MemberAccess || root->kind == ExprKind::Index))
            root = root->kind == ExprKind::Index ? static_cast<const IndexExpr*>(root)->array.get()
                                                 : static_cast<const MemberAccessExpr*>(root)->object.get();
        const bool lvalue = root && root->kind == ExprKind::Identifier;
        // An ARRAY whose argument is a caller-local array (2xbrz's
        // `ScalePixel(blend, k, dst)` with `inout float3 dst[4]`) or an array
        // member of a local struct: the elements were copied in by the
        // parameter binding below; the helper's final elements are copied
        // back after the body.  A file-scope array stays refused.
        std::string arrayKey;
        if (pt.isArray() && !param->name.empty() && lvalue && !getStructFields(param->type.get()) &&
            storageKey(const_cast<ExprNode*>(arg), arrayKey) && localArrayValues_.count(arrayKey) &&
            !(module_->findGlobal(arrayKey) &&
              globalDeclarations_.count(static_cast<const IdentifierExpr*>(root)->resolvedDecl)) &&
            static_cast<int>(localArrayValues_.at(arrayKey).size()) == pt.arraySize)
        {
            arrayCopyOut.emplace_back(i, arrayKey);
            continue;
        }
        // A STRUCT is its members under the parameter's name, copied in like
        // those of a by-value struct and back after the body.
        std::string structKey;
        if (!pt.isArray() && getStructFields(param->type.get()) && !param->name.empty() && lvalue &&
            !flattenedUniformStructParams_.count(static_cast<const IdentifierExpr*>(root)->name) &&
            storageKey(const_cast<ExprNode*>(arg), structKey))
        {
            const IRGlobal* global = module_->findGlobal(static_cast<const IdentifierExpr*>(root)->name);
            const auto* declaration = static_cast<const IdentifierExpr*>(root)->resolvedDecl;
            const bool uniform = declaration && declaration->kind == DeclKind::Parameter
                ? static_cast<const ParamDecl*>(declaration)->storage == StorageQualifier::Uniform
                : global && global->storage == StorageQualifier::Uniform &&
                      !nameToValue_.count(static_cast<const IdentifierExpr*>(root)->name);
            const bool plain = hasPlainLeaves(param->type.get());
            if (!uniform || plain)
            {
                // Members that still are the entry's inputs or a uniform's
                // are read here, where the argument names the caller's.
                StructLeafBindings leaves;
                if (plain && readStructLeaves(param->type.get(), const_cast<ExprNode*>(arg), leaves))
                    for (const auto& [suffix, leaf] : leaves)
                        if (leaf != InvalidIRValue) nameToValue_[structKey + suffix] = leaf;
                structCopyOut.push_back({i, param->name + ".", structKey + "."});
                continue;
            }
        }
        if (structArrayElement(param->type.get()) && !param->name.empty() && structElementsOf(arg))
        {
            structCopyOut.push_back({i, param->name + "#", structElementPrefix(*structElementsOf(arg))});
            continue;
        }
        if (pt.isArray() || getStructFields(param->type.get()) || param->name.empty() || !lvalue)
        {
            error(expr->loc, "cannot inline user function '" + name +
                             "': out/inout parameter '" + param->name +
                             "' needs a plain variable argument, and for an array or a struct with arrays a local one");
            return false;
        }
        copyOut.push_back(i);
    }

    // Where the caller keeps each argument, "" if it has no such name: before
    // a parameter is bound, which can hide a name in the row index `q[1-i]`.
    std::vector<std::string> argumentKeys(callee->parameters.size());
    for (size_t i = 0; i < argumentKeys.size() && i < expr->arguments.size(); ++i)
    {
        const auto call = structCallNames_.find(expr->arguments[i].get());
        if (call != structCallNames_.end()) argumentKeys[i] = call->second;
        else if (!expr->arguments[i] || !storageKey(expr->arguments[i].get(), argumentKeys[i])) argumentKeys[i].clear();
    }

    auto savedDecls = declToValue_;
    const ScopeState savedScope = scope_;   // the whole per-scope state, once
    // Names this call marks flattened (a helper parameter bound to a
    // flattened uniform struct argument), unmarked however the call ends.
    std::vector<std::string> flattenedForCall;
    struct FlattenedRestore
    {
        std::unordered_set<std::string>& set;
        std::vector<std::string>& names;
        ~FlattenedRestore() { for (const auto& n : names) set.erase(n); }
    } flattenedRestore{flattenedUniformStructParams_, flattenedForCall};
    const auto& savedNames = savedScope.names;
    const auto& savedArrays = savedScope.arrays;
    auto savedSwizzles = identityPrefixSwizzleBase_;

    // calleeDirect is the parameters plus the body's own top-level
    // declarations actually reached: a name declared inside a nested block ends with
    // that block (buildBlockStmt), so a write to the FILE-SCOPE name after
    // the block is the global's and must reach the caller - a walked set
    // used to mark it callee-scoped and drop it (`{ float4 G = q*3; }
    // G = q*2;` left the caller reading the uniform; the established compiler reads 2q).
    std::unordered_set<std::string> calleeDirect;
    for (const auto& param : callee->parameters)
        if (!param->name.empty()) calleeDirect.insert(param->name);
    // Locals are added from the executed body's declaration frame below.
    // A declaration after return never shadows an earlier global write.
    // Ownership, not equality: a callee that binds `s` owns "s.f" too (review:
    // review - the callee's own struct field write must not be routed to the
    // caller's stash as a write to the global struct of the same name).
    auto calleeOwns = [&](const std::string& key) -> bool
    {
        for (const auto& n : calleeDirect)
            if (key == n || (key.size() > n.size() && key[n.size()] == '.' && key.compare(0, n.size(), n) == 0))
                return true;
        return false;
    };

    // Decided before any parameter is bound: binding marks names flattened.
    std::vector<bool> flattenedArgument(callee->parameters.size(), false);
    for (size_t i = 0; i < callee->parameters.size(); ++i)
        flattenedArgument[i] = flattenedStructArgument(expr, i);
    // An omitted argument was built from the default of the declaration the
    // call resolved to, which may be a prototype.
    const auto* declared = expr->resolvedFunction && expr->resolvedFunction->kind == DeclKind::Function
        ? static_cast<const FunctionDecl*>(expr->resolvedFunction) : callee;
    for (size_t i = 0; i < callee->parameters.size(); ++i)
    {
        ParamDecl* param = callee->parameters[i].get();
        ExprNode* argument = i < expr->arguments.size() ? expr->arguments[i].get()
                                                        : declared->parameters[i]->defaultValue.get();
        // An array that no longer has the uniform's values is not the uniform
        // for this function, nor for one that it is passed on to.
        const bool changedUniform = argument && !argumentKeys[i].empty() &&
            savedScope.uniformElementsChanged(argumentKeys[i]);
        const IRValueID argumentValue = changedUniform ? currentFunction_->allocateValueId() : args[i];
        IRValueID boundValue = argumentValue;
        if (argument)
        {
            const IRTypeInfo sourceType = getExprType(argument);
            const IRTypeInfo targetType = getIRType(param->type.get());
            const IRValueID known = (param->type->baseType == BaseType::Half || isSmallInteger(param->type->baseType)) &&
                    param->storage != StorageQualifier::Out &&
                    !sourceType.isMatrix() && !sourceType.isArray()
                ? foldNarrowConstantConversion(param->type.get(), boundValue,
                                               isSmallInteger(param->type->baseType) ? argument : nullptr) : boundValue;
            if (known != boundValue)
                boundValue = known;
            else if (sourceType.isMatrix() && !targetType.isMatrix() &&
                (targetType.isScalar() || targetType.isVector()))
            {
                boundValue = emitMatrixComponents(sourceType, targetType, boundValue, argument->loc);
            }
            // A wider vector argument to a narrower in parameter keeps its
            // leading lanes (overload resolution admits the truncation for
            // source functions; measured: f(float a) given t.xy reads t.x).
            else if (param->storage != StorageQualifier::Out &&
                     param->storage != StorageQualifier::InOut &&
                     sourceType.isVector() && sourceType.arraySize == 0 &&
                     !targetType.isMatrix() && targetType.arraySize == 0 &&
                     (targetType.isScalar() || targetType.isVector()) &&
                     sourceType.componentCount() > targetType.componentCount())
            {
                // A bool parameter normalises the kept lane (x != 0); the
                // scalar narrowing would hand over the raw lane value.
                const bool boolTarget = (targetType.isVector() ? targetType.elementType
                                                               : targetType.baseType) == IRType::Bool;
                boundValue = targetType.isScalar() && !boolTarget
                    ? emitScalarNarrowing(sourceType, targetType, boundValue, argument->loc)
                    : emitVectorNarrowing(sourceType, targetType, boundValue, argument->loc);
            }
            // A scalar argument fills every lane of a vector parameter; bound as
            // a scalar, dot(x, x) of a float2 x summed three lanes.
            else if (param->storage != StorageQualifier::Out &&
                     param->storage != StorageQualifier::InOut &&
                     sourceType.isScalar() && sourceType.arraySize == 0 &&
                     targetType.isVector() && targetType.arraySize == 0)
            {
                boundValue = emitScalarVectorBroadcast(sourceType, targetType, boundValue, argument->loc,
                                                       param->type->baseType);
            }
            // A numeric in-argument to a bool parameter of the same width is
            // normalised too: f(bool x) given t.x binds (t.x != 0), as the
            // established compiler's SNE does - binding the raw float made !x read 1-x.
            else if (param->storage != StorageQualifier::Out &&
                     param->storage != StorageQualifier::InOut &&
                     sourceType.arraySize == 0 && targetType.arraySize == 0 &&
                     !sourceType.isMatrix() && !targetType.isMatrix() &&
                     (targetType.isScalar() || targetType.isVector()) &&
                     (targetType.isVector() ? targetType.elementType : targetType.baseType) == IRType::Bool &&
                     (sourceType.isVector() ? sourceType.elementType : sourceType.baseType) != IRType::Bool)
            {
                boundValue = emitNumericToBool(sourceType, targetType, boundValue, argument->loc);
            }
        }
        if (param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut)
            boundValue = convertToInteger(getIRType(param->type.get()),
                                          foldNarrowConstantConversion(param->type.get(), boundValue, argument),
                                          argument ? argument->loc : expr->loc,
                                          argument && holdsFloats(getExprType(argument)));
        else if (param->storage == StorageQualifier::InOut)
            boundValue = convertToInteger(getIRType(param->type.get()), boundValue, expr->loc);
        declToValue_[param] = boundValue;
        // A parameter that shadows a file-scope name moves the global's
        // binding into the stash, exactly as the entry function's does
        // (inline-entry-parameter-scope): a helper called from this body then reads the
        // global, and its write to the global lands in the stash and
        // comes back out below (inline-global-stash - this used to be REFUSED).
        stashShadowedGlobal(param->name);
        if (i < structArguments.size() && !structArguments[i].empty()) {
            const std::string prefix = param->name + ".";
            for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
                if (it->first == param->name || it->first.compare(0, prefix.size(), prefix) == 0)
                    it = nameToValue_.erase(it);
                else ++it;
            for (const auto& [suffix, value] : structArguments[i])
                nameToValue_[param->name + suffix] = value;
            if (flattenedUniformStructParams_.insert(param->name).second)
                flattenedForCall.push_back(param->name);
            continue;
        }
        // `helper(IN)` with IN a flattened uniform struct parameter: the
        // parameter is IN's members under the parameter's name (libretro
        // passes its `uniform input IN` to helpers this way; it was
        // refused).  It stays flattened inside the helper, so passing it on
        // works the same way.
        if (flattenedArgument[i])
        {
            const std::string from =
                static_cast<IdentifierExpr*>(expr->arguments[i].get())->name + ".";
            const std::string to = param->name + ".";
            for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
                if (it->first.compare(0, to.size(), to) == 0) it = nameToValue_.erase(it);
                else ++it;
            for (const auto& entry : savedNames)
                if (entry.first.compare(0, from.size(), from) == 0)
                    nameToValue_[to + entry.first.substr(from.size())] = entry.second;
            // The parameter shadows a caller name it shares (main's `x`):
            // inside the helper the name has no whole value, so forwarding
            // it on (h(x)) is again a flattened argument (review).
            // The scope restore after the call brings the caller's back.
            nameToValue_.erase(param->name);
            if (flattenedUniformStructParams_.insert(param->name).second)
                flattenedForCall.push_back(param->name);
            continue;
        }
        // A BY-VALUE STRUCT PARAMETER IS ITS ARGUMENT'S LEAVES UNDER ITS OWN
        // NAME (struct-value-argument).  A struct has no whole value here,
        // only `name.member` bindings, and nothing renamed them, so inside
        // the helper `q.a` meant one of two wrong things: the caller's own
        // variable `q` when it had one (name capture), or - with no such
        // name - a fresh entry load, which dropped every write the caller
        // had made to the argument.  Measured against the established
        // compiler: `l.a = i.b * 2; l.b = i.a * 3; f(l)` is 3*TEX0 + 2*TEX1
        // there and was TEX0 + TEX1 here, exit 0.
        //
        // A leaf the caller never wrote is still loaded lazily, as the entry
        // input it is, when the argument is (a path into) an entry struct
        // parameter; for any other argument there is no input behind it and
        // emitInputMemberLoad refuses by name.
        if (!param->name.empty() && getStructFields(param->type.get()))
        {
            const std::string& source = argumentKeys[i];
            const bool keyed = !source.empty();
            if (!keyed || source != param->name)
            {
                const std::string to = param->name + ".";
                for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
                    if (it->first.compare(0, to.size(), to) == 0) it = nameToValue_.erase(it);
                    else ++it;
                if (keyed)
                {
                    const std::string from = source + ".";
                    for (const auto& entry : savedNames)
                        if (entry.first.compare(0, from.size(), from) == 0)
                            nameToValue_[to + entry.first.substr(from.size())] = entry.second;
                }
            }
            const ExprNode* root = argument;
            while (root && root->kind == ExprKind::MemberAccess)
                root = static_cast<const MemberAccessExpr*>(root)->object.get();
            bool entryInput = false;
            if (root && root->kind == ExprKind::Identifier)
            {
                const auto* decl = static_cast<const IdentifierExpr*>(root)->resolvedDecl;
                if (decl && decl->kind == DeclKind::Parameter)
                    entryInput = inlineStack_.empty() ||
                        valueStructParams_.count(static_cast<const ParamDecl*>(decl)) == 0;
            }
            // A local copied whole from an entry struct input (`V l = i;`)
            // carries that input's value: its unwritten members are still
            // the entry's, as emitInputMemberLoad resolves them.
            if (!entryInput && boundValue != InvalidIRValue)
                for (const auto& entryParam : currentFunction_->parameters)
                    if (entryParam.valueId == boundValue) entryInput = true;
            if (entryInput) valueStructParams_.erase(param);
            else valueStructParams_.insert(param);
        }
        if (!param->name.empty())
        {
            nameToValue_[param->name] = boundValue;
            // The caller's parameter of this name is out of sight here.
            scope_.uniformArrayAliases.erase(param->name);
            scope_.uniformElements.erase(param->name);
        }

        // An array of structs: the caller's elements under this name.
        if (!param->name.empty() && structArrayElement(param->type.get()))
        {
            structArrays_.erase(param);
            if (const auto* elements = argument ? structElementsOf(argument) : nullptr)
            {
                makeStructElements(param, param->type.get());
                if (structArrays_.at(param).size() != elements->size())
                {
                    error(expr->loc, "an array of structs of another size as an argument is not supported "
                                     "(local-struct-array)");
                    return false;
                }
                const std::string to = param->name + "#", from = structElementPrefix(*elements);
                const auto rename = [&](auto& current, const auto& saved) {
                    for (auto it = current.begin(); it != current.end(); )
                        if (it->first.compare(0, to.size(), to) == 0) it = current.erase(it);
                        else ++it;
                    for (const auto& entry : saved)
                        if (entry.first.compare(0, from.size(), from) == 0)
                            current[to + entry.first.substr(from.size())] = entry.second;
                };
                rename(nameToValue_, savedNames);
                rename(localArrayValues_, savedArrays);
                continue;
            }
        }

        // An array parameter given a file-scope uniform array by name (or a
        // parameter that is itself such an alias) reads that global's
        // elements: `float h(float c[7]) ... h(coeffs_x)` with `const float
        // coeffs_x[] = {...}` (lcd-grid-v2).  The argument's own value is not
        // an array the body can index.  Entry-parameter arrays and globals
        // the program assigns stay on the existing path.
        if (!param->name.empty() && param->type && param->type->isArray() &&
            param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut &&
            argument && argument->kind == ExprKind::Identifier)
        {
            const std::string& argName = static_cast<IdentifierExpr*>(argument)->name;
            std::string target;
            const auto prior = savedScope.uniformArrayAliases.find(argName);
            const auto priorBound = savedNames.find(argName);
            if (prior != savedScope.uniformArrayAliases.end() && priorBound != savedNames.end() &&
                priorBound->second == prior->second.second && !savedScope.uniformElementsChanged(argName))
                target = prior->second.first;
            else if (priorBound == savedNames.end() && !savedArrays.count(argName))
            {
                const IRGlobal* g = module_->findGlobal(argName);
                if (g && g->type.isArray() && g->storage == StorageQualifier::Uniform)
                    target = argName;
            }
            if (!target.empty())
                scope_.uniformArrayAliases[param->name] = {target, boundValue};
        }

        // Array-bearing arguments are values, not caller spelling aliases.
        // Take the call's completed argument state (the established compiler's measured
        // g(s, s.a[0]=...) cell sees that write), then rename its qualified
        // fields into this parameter's scope. savedScope also prevents an
        // earlier parameter binding from corrupting a later argument.
        auto arrayFields = [&](auto& self, TypeNode* type, const std::string& key,
                               std::vector<std::pair<std::string, int>>& fields) -> void {
            const auto irType = getIRType(type);
            if (irType.isArray()) { fields.emplace_back(key, irType.arraySize); return; }
            if (const auto* members = getStructFields(type))
                for (const auto& member : *members)
                    if (member.type) self(self, member.type.get(), key + "." + member.name, fields);
        };
        std::vector<std::pair<std::string, int>> fields;
        arrayFields(arrayFields, param->type.get(), param->name, fields);
        // Preserve the existing entry-uniform array alias instead of
        // intercepting it with an all-uninitialised local element map.
        const bool uniformArrayAlias = getIRType(param->type.get()).isArray() &&
            std::any_of(currentFunction_->parameters.begin(), currentFunction_->parameters.end(),
                [&](const IRParameter& p) { return p.valueId == argumentValue && p.type.isArray() &&
                    p.storage == StorageQualifier::Uniform; });
        if (uniformArrayAlias)
        {
            // The caller can have a local array with this parameter's name.
            // Its snapshot is restored after the call; it must not intercept
            // reads through the uniform parameter while the helper executes.
            localArrayValues_.erase(param->name);
            fields.clear();
        }
        if (!fields.empty())
        {
            // Entry struct inputs carry semantic/uniform provenance in their
            // original parameter value, not in local element storage. An
            // invented all-undefined array map hides that existing load path.
            // Still overlay any real tracked fields from the completed call
            // state below; local aggregates keep their normal undefined rows.
            const bool entryStructAlias = getStructFields(param->type.get()) &&
                std::any_of(currentFunction_->parameters.begin(), currentFunction_->parameters.end(),
                    [&](const IRParameter& p) { return p.valueId == args[i]; });
            const std::string parameterPrefix = param->name + ".";
            for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
                if (it->first.compare(0, parameterPrefix.size(), parameterPrefix) == 0)
                    it = nameToValue_.erase(it);
                else ++it;
            for (const auto& field : fields)
                if (entryStructAlias) localArrayValues_.erase(field.first);
                else localArrayValues_[field.first].assign(static_cast<size_t>(field.second), InvalidIRValue);

            const std::string& source = argumentKeys[i];
            if (!source.empty())
            {
                const std::string prefix = source + ".";
                auto belongs = [&](const std::string& key) {
                    return key == source || key.compare(0, prefix.size(), prefix) == 0;
                };
                for (const auto& entry : savedArrays)
                    if (belongs(entry.first))
                        localArrayValues_[param->name + entry.first.substr(source.size())] = entry.second;
                for (const auto& entry : savedNames)
                    if (entry.first != source && belongs(entry.first))
                        nameToValue_[param->name + entry.first.substr(source.size())] = entry.second;
            }
            // Its array members are this parameter's own, whatever the name
            // stands for outside (see buildDeclStmt).
            if (!entryStructAlias)
                for (const auto& field : fields)
                    if (field.first != param->name && !nameToValue_.count(field.first))
                        nameToValue_[field.first] = currentFunction_->allocateValueId();
            if (!source.empty())
            {

                // A file-scope array that the program has written to in part:
                // the other elements still come from the uniform.
                // The name of a member, s.q, stays bound to it; the declaration
                // tells it from a local struct of the same name.
                const ExprNode* root = i < expr->arguments.size() ? expr->arguments[i].get() : nullptr;
                const bool member = root && root->kind == ExprKind::MemberAccess;
                while (root && root->kind == ExprKind::MemberAccess)
                    root = static_cast<const MemberAccessExpr*>(root)->object.get();
                const bool uniformMember = member && root && root->kind == ExprKind::Identifier &&
                    globalDeclarations_.count(static_cast<const IdentifierExpr*>(root)->resolvedDecl);
                const IRGlobal* written = savedArrays.count(source) && (uniformMember || !savedNames.count(source))
                    ? module_->findGlobal(source) : nullptr;
                const auto elements = localArrayValues_.find(param->name);
                if (written && written->type.isArray() && written->storage == StorageQualifier::Uniform &&
                    elements != localArrayValues_.end())
                    for (size_t e = 0; e < elements->second.size(); ++e)
                        if (elements->second[e] == InvalidIRValue)
                            elements->second[e] = loadUniformElement(*written, static_cast<int>(e), expr->loc);
            }

            // A static const file-scope array passed whole has no tracked
            // elements to copy - its value is its initialiser - so the
            // parameter's elements are its folded elements (inferred-array-
            // to-sized-param: `g(cx)` with `float g(float v[3])` read v[2]
            // as undefined and emit refused).  Only when no caller binding
            // of the name (a local array) shadows the global.
            if (i < expr->arguments.size() && expr->arguments[i] &&
                expr->arguments[i]->kind == ExprKind::Identifier)
            {
                const std::string& name = static_cast<IdentifierExpr*>(expr->arguments[i].get())->name;
                IRGlobal* g = savedArrays.count(name) || savedNames.count(name)
                    ? nullptr : module_->findGlobal(name);
                auto slot = localArrayValues_.find(param->name);
                if (g && g->storage == StorageQualifier::Const && g->declaredStatic &&
                    g->type.isArray() && slot != localArrayValues_.end() &&
                    slot->second.size() == static_cast<size_t>(g->type.arraySize))
                {
                    for (int e = 0; e < g->type.arraySize; ++e)
                        slot->second[static_cast<size_t>(e)] = foldStaticConstArrayElement(*g, e);
                }
            }
        }

        if ((uniformArrayAlias || scope_.uniformArrayAliases.count(param->name)) && writesTo(callee->body.get(), param))
            ownUniformElements(param);
    }

    // Names the caller shadows with a local: for the body, the name means
    // the GLOBAL.  Bind its stashed value, or unbind the name so a read
    // falls through to the global load when nothing ever assigned it.
    // Only the callee's PARAMETERS are exempt here - they were bound above
    // and every occurrence in the body names them.  A top-level local the
    // callee declares LATER is not: a read before that declaration names
    // the global (review - `D = G; float4 G = ...;` read the
    // enclosing helper's parameter when the whole-body ownership set was
    // used as the exemption; the declaration rebinds the name when it is
    // reached, as buildDeclStmt does for any shadowing local).
    auto calleeParamOwns = [&](const std::string& key) -> bool
    {
        for (const auto& param : callee->parameters)
        {
            const std::string& n = param->name;
            if (n.empty()) continue;
            if (key == n || (key.size() > n.size() && key[n.size()] == '.' && key.compare(0, n.size(), n) == 0))
                return true;
        }
        return false;
    };
    // In the body the name is visible, so its stash entry goes as well: with it,
    // the write of a function called from the body went there and was lost.
    for (auto it = shadowedGlobals_.begin(); it != shadowedGlobals_.end();)
    {
        if (calleeParamOwns(it->first)) { ++it; continue; }
        if (it->second != InvalidIRValue) nameToValue_[it->first] = it->second;
        else nameToValue_.erase(it->first);
        it = shadowedGlobals_.erase(it);
    }
    for (auto it = shadowedGlobalArrays_.begin(); it != shadowedGlobalArrays_.end();)
    {
        if (calleeParamOwns(it->first)) { ++it; continue; }
        if (!it->second.empty()) localArrayValues_[it->first] = it->second;
        else localArrayValues_.erase(it->first);
        it = shadowedGlobalArrays_.erase(it);
    }

    // The nested-helper refusal that stood here ("names file-scope X while
    // an enclosing helper's parameter or local of that name is in scope")
    // is gone (inline-global-stash): the enclosing helper's parameter now stashes
    // the global at binding, its locals stash at declaration and unstash
    // at block exit, so a nested helper reads and writes the GLOBAL by
    // name through the stash like any other caller shadow.
    const auto& savedStash = savedScope.shadowedGlobals;
    const auto& savedStashArrays = savedScope.shadowedGlobalArrays;
    // (Guard 2) The destination this callee's struct return lands in,
    // looked up by the EXACT CallExpr being initialised.  buildDeclStmt
    // recorded it under `expr` when it began building `Plan q = compute(...)`
    // and consumed it after the call.  This is the FIRST inliner to run for
    // this expr, so the value is unambiguous.  A nested inliner - a helper
    // called from a body, or a call acting as an ARGUMENT (`compute` inside
    // `Plan q = wrap(compute(t))`, inlined while wrap's argument is built,
    // ahead of wrap's own frame) - looks its OWN expression up and finds
    // nothing under its pointer, so it can never claim the caller's
    // destination.  (The pre-existing design used a single global name,
    // and that nested inliner - running FIRST - consumed it and installed
    // ITS returned struct's storage onto the caller's `q`: a silent wrong
    // value the base had refused.)
    auto destIt = structReturnDest_.find(expr);
    const std::string structReturnDest = (destIt != structReturnDest_.end()) ? destIt->second : std::string();
    // (Guard 1) The struct locals THIS callee's body returns by value, a
    // set (not a single name) so a run-time-conditioned pair of returns
    // (if (c) return p; return r;) is not collapsed to whichever arm was
    // built last.  runInlineStatements adds a name to the set at every
    // struct return.  Each frame snapshots the set BEFORE its body and
    // treats only the entries it ADDED as this callee's returned locals,
    // so a nested helper's own struct returns never leak into this
    // callee's set.
    const std::unordered_set<std::string> priorBaseSet = inlineStructReturnBaseSet_;
    const size_t priorNonlocal = inlineStructReturnNonlocalCount_;
    inlineStack_.push_back(callee);
    blockDeclared_.emplace_back();   // the callee's top-level locals are its own, never the caller's block's
    const size_t savedFrameTopBlock = inlineFrameTopBlock_;
    inlineFrameTopBlock_ = blockDeclared_.size() - 1;
    const bool ok = buildInlineFunctionBody(callee, result);
    inlineFrameTopBlock_ = savedFrameTopBlock;
    calleeDirect.insert(blockDeclared_.back().begin(), blockDeclared_.back().end());
    blockDeclared_.pop_back();       // discarded: scope_ = savedScope below drops them
    inlineStack_.pop_back();
    // The set of struct locals THIS callee returned by value (entries added
    // during its body).  Restoring the member to its pre-body value keeps a
    // caller's set intact even if this callee's own body called other
    // helpers that returned structs by value.
    std::unordered_set<std::string> thisFrameBaseSet;
    for (const auto& n : inlineStructReturnBaseSet_) if (priorBaseSet.count(n) == 0) thisFrameBaseSet.insert(n);
    const size_t thisFrameNonlocal = inlineStructReturnNonlocalCount_ - priorNonlocal;
    inlineStructReturnBaseSet_.clear();
    for (const auto& n : priorBaseSet) inlineStructReturnBaseSet_.insert(n);
    inlineStructReturnNonlocalCount_ = priorNonlocal;
    // A stash entry the callee CREATED (its own parameter or local shadowing
    // a global) is the callee's scope and ends with it - but the VALUE it
    // holds is the global's, as a nested helper left it, and that write
    // reaches the caller below (createdStash), exactly as block exit
    // unstashes.  An entry that existed before the call keeps the callee's
    // update to the global.
    std::unordered_map<std::string, IRValueID> createdStash;
    std::unordered_map<std::string, std::vector<IRValueID>> createdStashArrays;
    for (auto it = shadowedGlobals_.begin(); it != shadowedGlobals_.end(); )
        if (!savedStash.count(it->first)) { createdStash[it->first] = it->second; it = shadowedGlobals_.erase(it); } else ++it;
    for (auto it = shadowedGlobalArrays_.begin(); it != shadowedGlobalArrays_.end(); )
        if (!savedStashArrays.count(it->first)) { createdStashArrays[it->first] = it->second; it = shadowedGlobalArrays_.erase(it); } else ++it;

    std::vector<IRValueID> copyOutValues;
    for (size_t i : copyOut)
    {
        auto it = nameToValue_.find(callee->parameters[i]->name);
        copyOutValues.push_back(it == nameToValue_.end() ? InvalidIRValue : it->second);
    }
    const auto bodyNames = nameToValue_;
    const auto bodyArrays = localArrayValues_;
    const auto bodyStash = shadowedGlobals_;
    const auto bodyStashArrays = shadowedGlobalArrays_;
    declToValue_ = std::move(savedDecls);
    scope_ = savedScope;   // restore ALL per-scope state; the rules below carry back what reaches the caller
    // a stash entry that existed before the call keeps the helper's update
    for (const auto& kv : bodyStash) if (savedStash.count(kv.first)) shadowedGlobals_[kv.first] = kv.second;
    for (const auto& kv : bodyStashArrays) if (savedStashArrays.count(kv.first)) shadowedGlobalArrays_[kv.first] = kv.second;
    // Keep the body's map for the new keys below. Restore the caller's
    // bindings first, including keys the body overwrote before an error.
    auto inlineSwizzles = std::move(identityPrefixSwizzleBase_);
    identityPrefixSwizzleBase_ = std::move(savedSwizzles);
    // A struct returned BY VALUE (`Plan q = compute(...)`): the return
    // statement bound the callee's whole-struct base plus its tracked array
    // and leaf fields under the callee's local name (each recorded in
    // `thisFrameBaseSet`, the set-diff of the frame's added entries).
    // The scope restore below dropped the callee's scope, including those
    // fields, so they would be lost to the caller - and the caller's copy
    // could not find a tracked source (it was a CallExpr, unresolvable by
    // name).  When the callee returned EXACTLY ONE struct local AND built
    // NO non-local return (no `return mk(a);`, no `return x;` parameter, no
    // constructor / member / ternary arm), remap that local's tracked
    // fields and leaf bindings under the caller's destination and mark the
    // install so the caller's copy can be skipped (nothing left to do).
    // When the callee returned MORE THAN ONE (a run-time-conditioned choice,
    // `if (c) return p; return r;`) OR returned a non-local on any arm
    // (e.g. `if (c) return mk(a); return r;`, or `if (c) return x;
    // return r;` where x is a parameter), there is another arm the caller
    // cannot select: the inliner's `result` (a Select over the arms' base
    // values) does not tell us which arm's tracked storage the caller
    // reads, and installing our one local on top of it is a silent wrong
    // value.  So do NOT install, and let the caller's copy fire the
    // correct member-array-storage refusal.
    if (thisFrameBaseSet.size() == 1 && thisFrameNonlocal == 0 && !structReturnDest.empty())
    {
        const std::string& base = *thisFrameBaseSet.begin();
        const std::string& dest = structReturnDest;
        const std::string basePrefix = base + ".";
        const std::string destPrefix = dest + ".";
        auto remapKey = [&](const std::string& key) -> std::string
        {
            if (key == base) return dest;
            if (key.compare(0, basePrefix.size(), basePrefix) == 0)
                return destPrefix + key.substr(basePrefix.size());
            return std::string();
        };
        for (const auto& kv : bodyArrays)
        {
            const std::string to = remapKey(kv.first);
            if (!to.empty()) localArrayValues_[to] = kv.second;
        }
        for (const auto& kv : bodyNames)
        {
            const std::string to = remapKey(kv.first);
            if (!to.empty()) nameToValue_[to] = kv.second;
        }
        structReturnInstalled_.insert(expr);
    }
    // Carry the callee's writes to file-scope names back to the caller.
    // A CALLER-LOCAL (or the caller's PARAMETER) that shadows a global of
    // the same name is the caller's binding: the callee wrote the global,
    // which the caller cannot see by that name any more, so the caller's
    // binding is kept (the flat map cannot hold both; the reverse-shadow
    // fixtures pin it).  The STASH is the test: a name has a
    // shadowedGlobals entry exactly when this function binds it itself (a
    // local from buildDeclStmt, a parameter from buildFunction), and the
    // entry outlives every reassignment of that binding.  The earlier
    // test compared the name's current value with the declaration's
    // value, which stopped matching after one `G = G * 2` (review:
    // review, scope-param-rebound; inline-entry-parameter-scope) - a reassigned local lost
    // the same way.
    for (const auto& kv : bodyNames)
    {
        if (calleeOwns(kv.first)) continue;
        if (!isFileScopeName(kv.first)) continue;
        auto prior = nameToValue_.find(kv.first);
        // `float4 h` hides "h[1].p" as well, which it does not bind itself.
        if (shadowedGlobals_.count(kv.first))
        {
            // the caller's local keeps the name; the global's new value
            // lives in the stash for the next helper that names it
            shadowedGlobals_[kv.first] = kv.second;
            continue;
        }
        if (prior != nameToValue_.end() && prior->second == kv.second) continue;
        nameToValue_[kv.first] = kv.second;
    }
    // Arrays follow the same rule with their own stash: the callee's write
    // to the file-scope array of the same name must not replace the
    // caller's own array (review - reverse_array.cg returned 2*p
    // where the established compiler returns the caller's p).
    auto callerLocalArray = [&](const std::string& name) -> bool
    {
        return shadowedGlobalArrays_.count(name) != 0;
    };
    for (const auto& kv : bodyArrays)
    {
        if (calleeOwns(kv.first)) continue;
        if (!isFileScopeArray(kv.first)) continue;
        if (callerLocalArray(kv.first)) { shadowedGlobalArrays_[kv.first] = kv.second; continue; }
        localArrayValues_[kv.first] = kv.second;
    }
    // Global writes that landed in a stash entry the callee CREATED (a nested
    // helper wrote the global while this callee's parameter or local shadowed
    // it): the callee's own binding is gone, the global's new value goes
    // where the caller keeps the global - its stash if it shadows, its name
    // otherwise.  Not skipped by ownership: the key is the callee's binding
    // NAME but the value is the GLOBAL's.
    for (const auto& kv : createdStash)
    {
        if (kv.second == InvalidIRValue || !isFileScopeName(kv.first)) continue;
        if (shadowedGlobals_.count(kv.first)) shadowedGlobals_[kv.first] = kv.second;
        else nameToValue_[kv.first] = kv.second;
    }
    for (const auto& kv : createdStashArrays)
    {
        if (kv.second.empty()) continue;
        if (!isFileScopeArray(kv.first)) continue;
        if (shadowedGlobalArrays_.count(kv.first)) shadowedGlobalArrays_[kv.first] = kv.second;
        else localArrayValues_[kv.first] = kv.second;
    }
    for (const auto& kv : inlineSwizzles)
        identityPrefixSwizzleBase_.try_emplace(kv.first, kv.second);
    // Copy-out into the caller's own scope (restored above), so the argument
    // names the CALLER's variable; left to right, see above.
    for (size_t i = 0, value = 0, array = 0, whole = 0; ok && i < callee->parameters.size(); ++i)
    {
        const ParamDecl* param = callee->parameters[i].get();
        if (whole < structCopyOut.size() && structCopyOut[whole].parameter == i)
        {
            const std::string &from = structCopyOut[whole].from, &to = structCopyOut[whole].to;
            ++whole;
            for (const auto& entry : bodyNames)
                if (entry.first.compare(0, from.size(), from) == 0)
                    nameToValue_[to + entry.first.substr(from.size())] = entry.second;
            for (const auto& entry : bodyArrays)
                if (entry.first.compare(0, from.size(), from) == 0)
                    localArrayValues_[to + entry.first.substr(from.size())] = entry.second;
            emitEntryStructOutputs(expr->arguments[i].get());
        }
        if (array < arrayCopyOut.size() && arrayCopyOut[array].first == i)
        {
            const auto body = bodyArrays.find(param->name);
            auto caller = localArrayValues_.find(arrayCopyOut[array++].second);
            if (body == bodyArrays.end() || caller == localArrayValues_.end() ||
                body->second.size() != caller->second.size())
            {
                error(expr->loc, "cannot inline user function '" + callee->name +
                                 "': inout array parameter '" + param->name + "' lost its elements");
                return false;
            }
            caller->second = body->second;
        }
        if (value < copyOut.size() && copyOut[value] == i)
        {
            const IRValueID last = copyOutValues[value++];
            if (last == InvalidIRValue)
            {
                error(expr->loc, "cannot inline user function '" + callee->name +
                                 "': out parameter '" + param->name + "' is never assigned");
                return false;
            }
            buildAssignment(expr->arguments[i].get(), last);
        }
    }
    // A nested inlining inside the callee's body inlines and installs ITS
    // own returned struct under ITS OWN CallExpr (structReturnInstalled_
    // is a set of pointers, not a shared flag), so it cannot flip this
    // frame's install state, and no reset is needed here.
    // A void helper (a statement-position call that writes globals or
    // nothing) has no result value; its inlined body is the whole effect.
    const bool returnsVoid =
        getIRType(callee->returnType.get()).baseType == IRType::Void;
    return ok && (returnsVoid || result != InvalidIRValue);
}

// The shapes an inlined control-flow statement may NOT contain yet: a
// return inside a branch would need the function's value merged across the
// join (a predicated result), and loops/switch need the general path's
// control-flow milestone.  Each is refused BY NAME so the row stays a named
// gap rather than a silent drop (the established compiler accepts all of them).
static bool inlineBlockedShape(const StmtNode* stmt, std::string& why, bool inFor = false)
{
    if (!stmt) return false;
    switch (stmt->kind)
    {
    case StmtKind::Return:   why = "a return inside control flow"; return true;
    case StmtKind::For:
        // The statement builder will prove the trip sequence at the call
        // site, and expands a break or continue of the loop with it
        // (static-loop-early-exit); a loop it cannot prove is refused there.
        return inlineBlockedShape(static_cast<const ForStmt*>(stmt)->body.get(), why, true);
    case StmtKind::While:
        return inlineBlockedShape(static_cast<const WhileStmt*>(stmt)->body.get(), why);
    case StmtKind::DoWhile:
        return inlineBlockedShape(static_cast<const DoWhileStmt*>(stmt)->body.get(), why);
    case StmtKind::Switch:
    case StmtKind::Case:
    case StmtKind::Default:  why = "a switch"; return true;
    case StmtKind::Break:
    case StmtKind::Continue:
        if (inFor) return false;
        why = "break/continue"; return true;
    case StmtKind::Block:
        for (const auto& inner : static_cast<const BlockStmt*>(stmt)->statements)
            if (inlineBlockedShape(inner.get(), why, inFor)) return true;
        return false;
    case StmtKind::If:
    {
        const auto* ifs = static_cast<const IfStmt*>(stmt);
        return inlineBlockedShape(ifs->thenBranch.get(), why, inFor) ||
               inlineBlockedShape(ifs->elseBranch.get(), why, inFor);
    }
    default:
        return false;
    }
}

bool IRBuilder::buildInlineFunctionBody(FunctionDecl* callee, IRValueID& result)
{
    result = InvalidIRValue;
    bool sawReturn = false;
    const bool returnsVoid =
        getIRType(callee->returnType.get()).baseType == IRType::Void;
    std::vector<StmtNode*> statements;
    for (const auto& s : callee->body->statements) statements.push_back(s.get());
    // A helper called from inside another helper's arm has its OWN
    // continuation: the caller's tail is not part of this body.
    const std::vector<StmtNode*> outerContinuation = std::move(inlineContinuation_);
    const bool outerRan = inlineContinuationRun_;
    inlineContinuation_.clear();
    const bool ran = runInlineStatements(callee, statements, result, sawReturn);
    inlineContinuation_ = outerContinuation;
    inlineContinuationRun_ = outerRan;
    if (!ran)
        return false;

    if (!sawReturn && !returnsVoid)
    {
        error(callee->loc, "cannot inline user function '" + callee->name +
                           "': no return expression");
        return false;
    }
    return returnsVoid || result != InvalidIRValue;
}

// An if whose arms reach a return through nothing but blocks and nested ifs
// (no loop, switch, break or continue around the return): the shape
// runInlineStatements lowers by running each arm with the rest of the body.
static bool returnOnlyShape(const StmtNode* stmt, bool& hasReturn)
{
    if (!stmt) return true;
    switch (stmt->kind)
    {
    case StmtKind::Return: hasReturn = true; return true;
    case StmtKind::Block:
        for (const auto& inner : static_cast<const BlockStmt*>(stmt)->statements)
            if (!returnOnlyShape(inner.get(), hasReturn)) return false;
        return true;
    case StmtKind::If:
    {
        const auto* ifs = static_cast<const IfStmt*>(stmt);
        return returnOnlyShape(ifs->thenBranch.get(), hasReturn) &&
               returnOnlyShape(ifs->elseBranch.get(), hasReturn);
    }
    case StmtKind::For:
    {
        bool inner = false;
        return returnOnlyShape(static_cast<const ForStmt*>(stmt)->body.get(), inner) && !inner;
    }
    case StmtKind::While: case StmtKind::DoWhile: case StmtKind::Switch:
    case StmtKind::Case: case StmtKind::Default:
    case StmtKind::Break: case StmtKind::Continue:
        return false;
    default:
        return true;
    }
}

// Whether any of `stmts` may read or write a variable spelled as one of
// `names`.  The inliner resolves a name through its scope by spelling, so a
// statement that mentions a name a still-open block declared would see that
// block's local instead of the outer variable.  A called source function
// is inlined through the same scope, so its body is walked too (once per
// function); a prototype with no body, and any construct this walk does not
// model, counts as a mention.  Conservative: a callee's own parameter or
// local that happens to share a name also counts.
static bool mentionsAnyName(const std::vector<StmtNode*>& stmts,
                            const std::unordered_set<std::string>& names)
{
    if (names.empty()) return false;
    std::unordered_set<const FunctionDecl*> walked;
    std::function<bool(const StmtNode*)> stmt;
    std::function<bool(const ExprNode*)> expr;
    expr = [&](const ExprNode* e) -> bool {
        if (!e) return false;
        switch (e->kind)
        {
        case ExprKind::Literal:
        case ExprKind::Sizeof:
            return false;
        case ExprKind::Identifier:
            return names.count(static_cast<const IdentifierExpr*>(e)->name) != 0;
        case ExprKind::Binary: {
            const auto* b = static_cast<const BinaryExpr*>(e);
            return expr(b->left.get()) || expr(b->right.get());
        }
        case ExprKind::Unary:
            return expr(static_cast<const UnaryExpr*>(e)->operand.get());
        case ExprKind::Call: {
            const auto* c = static_cast<const CallExpr*>(e);
            for (const auto& a : c->arguments) if (expr(a.get())) return true;
            if (c->resolvedFunction && c->resolvedFunction->kind == DeclKind::Function)
            {
                const auto* f = static_cast<const FunctionDecl*>(c->resolvedFunction);
                if (f->isIntrinsic) return false;
                if (!f->body) return true;
                if (!walked.insert(f).second) return false;
                return stmt(f->body.get());
            }
            return false;
        }
        case ExprKind::Constructor:
            for (const auto& a : static_cast<const ConstructorExpr*>(e)->arguments)
                if (expr(a.get())) return true;
            return false;
        case ExprKind::Cast:
            return expr(static_cast<const CastExpr*>(e)->operand.get());
        case ExprKind::MemberAccess:
            return expr(static_cast<const MemberAccessExpr*>(e)->object.get());
        case ExprKind::Index: {
            const auto* i = static_cast<const IndexExpr*>(e);
            return expr(i->array.get()) || expr(i->index.get());
        }
        case ExprKind::Ternary: {
            const auto* t = static_cast<const TernaryExpr*>(e);
            return expr(t->condition.get()) || expr(t->thenExpr.get()) || expr(t->elseExpr.get());
        }
        default:
            return true;
        }
    };
    stmt = [&](const StmtNode* node) -> bool {
        if (!node) return false;
        switch (node->kind)
        {
        case StmtKind::Expr:
            return expr(static_cast<const ExprStmt*>(node)->expr.get());
        case StmtKind::Decl:
            for (const auto& d : static_cast<const DeclStmt*>(node)->declarations)
            {
                if (!d || d->kind != DeclKind::Variable) return true;
                const auto* v = static_cast<const VarDecl*>(d.get());
                if (names.count(v->name) || expr(v->initializer.get())) return true;
            }
            return false;
        case StmtKind::Block:
            for (const auto& child : static_cast<const BlockStmt*>(node)->statements)
                if (stmt(child.get())) return true;
            return false;
        case StmtKind::If: {
            const auto* i = static_cast<const IfStmt*>(node);
            return expr(i->condition.get()) || stmt(i->thenBranch.get()) || stmt(i->elseBranch.get());
        }
        case StmtKind::For: {
            const auto* f = static_cast<const ForStmt*>(node);
            return stmt(f->init.get()) || expr(f->condition.get()) ||
                   expr(f->increment.get()) || stmt(f->body.get());
        }
        case StmtKind::While: {
            const auto* w = static_cast<const WhileStmt*>(node);
            return expr(w->condition.get()) || stmt(w->body.get());
        }
        case StmtKind::DoWhile: {
            const auto* w = static_cast<const DoWhileStmt*>(node);
            return stmt(w->body.get()) || expr(w->condition.get());
        }
        case StmtKind::Return:
            return expr(static_cast<const ReturnStmt*>(node)->value.get());
        case StmtKind::Break: case StmtKind::Continue:
        case StmtKind::Discard: case StmtKind::Empty:
            return false;
        default:
            return true;
        }
    };
    for (const StmtNode* s : stmts)
        if (stmt(s)) return true;
    return false;
}

bool IRBuilder::runInlineStatements(FunctionDecl* callee, const std::vector<StmtNode*>& statements,
                                    IRValueID& result, bool& sawReturn)
{
    const bool returnsVoid =
        getIRType(callee->returnType.get()).baseType == IRType::Void;
    for (size_t index = 0; index < statements.size(); ++index)
    {
        StmtNode* stmt = statements[index];
        if (!stmt) continue;

        // This path has returned (including a taken constant branch).
        // Its suffix is unreachable; callers still unwind scopes and copy
        // out parameters normally. Runtime joins handle their own tails.
        if (sawReturn)
            break;

        std::unique_ptr<ExprNode> none;
        const StructElements elements(*this,
            stmt->kind == StmtKind::Return ? static_cast<ReturnStmt*>(stmt)->value
            : stmt->kind == StmtKind::If ? static_cast<IfStmt*>(stmt)->condition : none,
            stmt->kind == StmtKind::Return);

        if (stmt->kind == StmtKind::Return)
        {
            auto* ret = static_cast<ReturnStmt*>(stmt);
            if (!ret->value)
            {
                if (!returnsVoid)
                {
                    error(stmt->loc, "cannot inline user function '" + callee->name +
                                     "': void return");
                    return false;
                }
                sawReturn = true;   // `return;` ends a void body
                continue;
            }
            // A struct return (return p;) has caller-visible meaning only
            // when the whole helper returns exactly ONE struct local by
            // value: the inliner then carries that local's tracked array
            // fields and leaf bindings back to the caller's destination
            // (see inlineUserFunctionCall).  If the helper returns by value
            // in a way the caller cannot see - MORE THAN ONE struct local, a
            // CALL (`return mk(a);`), a constructor, a member, a ternary, or
            // a PARAMETER (`return x;`) - the arm the caller cannot select
            // is the one the runtime picks at call time, and the caller's
            // copy must refuse rather than silently install one arm's
            // storage on top of another's.  So count EVERY struct return the
            // frame builds: a return naming a struct local contributes that
            // local's base name to inlineStructReturnBaseSet_; a return
            // naming NO single tracked local (call / constructor / member /
            // ternary / parameter) increments
            // inlineStructReturnNonlocalCount_.  The frame refuses to
            // remap unless it built exactly one base-name return and zero
            // non-locals.
            const bool isStructReturn =
                callee->returnType &&
                callee->returnType->baseType == BaseType::Struct &&
                getStructFields(callee->returnType.get()) != nullptr;
            if (isStructReturn)
            {
                bool namedStructLocal = false;
                if (ret->value->kind == ExprKind::Identifier)
                {
                    auto* retId = static_cast<IdentifierExpr*>(ret->value.get());
                    if (retId->resolvedDecl && retId->resolvedDecl->kind == DeclKind::Variable)
                    {
                        auto* vd = static_cast<VarDecl*>(retId->resolvedDecl);
                        // Only a local declared in the callee's TOP-LEVEL
                        // block survives to the frame's end, where the
                        // remap reads its storage.  A local of an inner
                        // block (`if (c) { Plan r; ...; return r; }`) is
                        // gone by then - its block's exit restored any
                        // outer `r` of the same name, whose storage the
                        // remap would install instead (review,
                        // shadow_outer / single_constant_inner).  The
                        // innermost frame block declaring the name is the
                        // one the identifier resolves to; anything but the
                        // top level, or no frame block at all, is a
                        // non-local return and the caller's copy refuses.
                        // An element of a parameter, or a uniform read as a
                        // whole, is in no block and lives as long.
                        bool topLevelLocal = retId->name.find_first_of("#$") != std::string::npos;
                        for (size_t i = blockDeclared_.size(); i-- > inlineFrameTopBlock_; )
                            if (blockDeclared_[i].count(retId->name))
                            {
                                topLevelLocal = (i == inlineFrameTopBlock_);
                                break;
                            }
                        if (topLevelLocal && vd->type && vd->type->baseType == BaseType::Struct &&
                            getStructFields(vd->type.get()))
                        {
                            inlineStructReturnBaseSet_.insert(retId->name);
                            namedStructLocal = true;
                        }
                    }
                }
                if (!namedStructLocal)
                    inlineStructReturnNonlocalCount_++;
            }
            result = buildExpr(ret->value.get());
            // Normalize a scalar return to the declared vector type before
            // branch results are joined. Otherwise `return 0` gives the
            // Select an int type and truncates the other vector arm to x.
            // Reuse constructor conversion/folding and evaluate the returned
            // expression once, just as an explicit float4(expression) does.
            const IRTypeInfo returnType = getIRType(callee->returnType.get());
            const IRTypeInfo valueType = getExprType(ret->value.get());
            if (result != InvalidIRValue && returnType.isVector() && returnType.arraySize == 0 &&
                valueType.isScalar() && valueType.arraySize == 0)
            {
                result = emitScalarVectorBroadcast(valueType, returnType, result,
                    ret->loc, callee->returnType->baseType);
            }
            result = narrowToScalar(callee->returnType.get(), ret->value.get(), result);
            // t_8c4a982e: whatever this return carries claims its inputs'
            // implicit TEXCOORDs, used or not - the value, and for a struct
            // local every member value it holds at this return.
            if (currentFunction_ && currentFunction_->isEntryPoint)
            {
                if (result != InvalidIRValue) implicitClaimRoots_.push_back(result);
                // A returned struct LOCAL's members, by the declared return
                // type's own field paths only: a scalar return named like a
                // caller's struct, or a caller struct of another type that
                // shares the name, must not contribute (review).
                const std::vector<StructField>* fields =
                    ret->value->kind == ExprKind::Identifier ? getStructFields(callee->returnType.get())
                                                             : nullptr;
                if (fields)
                {
                    std::vector<std::string> paths;
                    const auto walk = [&](const auto& self, const std::vector<StructField>& fs,
                                          const std::string& prefix) -> void {
                        for (const auto& f : fs)
                        {
                            const std::string path = prefix + "." + f.name;
                            if (const auto* inner = f.type ? getStructFields(f.type.get()) : nullptr)
                                self(self, *inner, path);
                            else
                                paths.push_back(path);
                        }
                    };
                    walk(walk, *fields, static_cast<IdentifierExpr*>(ret->value.get())->name);
                    for (const auto& path : paths)
                        for (const auto& entry : nameToValue_)
                            if (entry.second != InvalidIRValue &&
                                (entry.first == path ||
                                 (entry.first.size() > path.size() && entry.first[path.size()] == '[' &&
                                  entry.first.compare(0, path.size(), path) == 0)))
                                implicitClaimRoots_.push_back(entry.second);
                }
            }
            sawReturn = true;
            continue;
        }

        if (stmt->kind == StmtKind::Empty)
            continue;

        // An if whose condition is a compile-time constant runs only its
        // taken branch, inline, as if its statements were written here: a
        // return in that branch is then an ordinary top-level return.  The
        // untaken branch is never built - it is dead code the established compiler
        // never emits (libretro decode_input: `if (linearize_input) {
        // if (assume_opaque_alpha) return ...; else return ...; } else
        // return color;` over `static const bool`s).
        if (stmt->kind == StmtKind::If)
        {
            auto* ifs = static_cast<IfStmt*>(stmt);
            if (const std::optional<bool> taken = constCondition(ifs->condition.get()))
            {
                StmtNode* branch = *taken ? ifs->thenBranch.get() : ifs->elseBranch.get();
                const bool block = branch && branch->kind == StmtKind::Block;
                std::vector<StmtNode*> inner;
                if (block)
                    for (const auto& s : static_cast<BlockStmt*>(branch)->statements)
                        inner.push_back(s.get());
                else if (branch)
                    inner.push_back(branch);
                // The branch's braces are still a block: its own
                // declarations end with it, as buildBlockStmt ends them.
                const ScopeState pre = scope_;
                if (block) blockDeclared_.emplace_back();
                const std::vector<StmtNode*> inherited = inlineContinuation_;
                std::vector<StmtNode*> tail(statements.begin() + static_cast<std::ptrdiff_t>(index) + 1,
                                            statements.end());
                tail.insert(tail.end(), inherited.begin(), inherited.end());
                inlineContinuation_ = tail;
                inlineContinuationRun_ = false;
                const size_t savedFrame = inlineContinuationFrame_;
                inlineContinuationFrame_ = block ? blockDeclared_.size() - 1 : blockDeclared_.size();
                const bool ok = runInlineStatements(callee, inner, result, sawReturn);
                inlineContinuationFrame_ = savedFrame;
                inlineContinuation_ = inherited;
                const bool tailRan = inlineContinuationRun_;
                if (block)
                {
                    const std::unordered_set<std::string> declared = std::move(blockDeclared_.back());
                    blockDeclared_.pop_back();
                    for (const auto& name : declared)
                        exitBlockBinding(name, pre);
                }
                if (!ok)
                    return false;
                if (tailRan)
                    return true;   // a run-time return inside ran this list's tail already
                continue;
            }
        }

        // A return under a RUN-TIME condition.  Each arm runs as its own
        // statements followed - when the arm does not itself return - by the
        // rest of the body, and the if-join merges the two arms' results
        // (and every local and global they wrote) with Select, the
        // straight-line predicated program the established compiler emits.  The
        // result travels through a reserved scope key no source name can
        // spell.  An arm's braces are still a block: its own declarations
        // end before the rest of the body runs.
        if (stmt->kind == StmtKind::If)
        {
            auto* ifs = static_cast<IfStmt*>(stmt);
            bool hasReturn = false;
            if (returnOnlyShape(ifs, hasReturn) && hasReturn &&
                (module_->shaderStage == ShaderStage::Fragment ||
                 module_->shaderStage == ShaderStage::Vertex))
            {
                // Both backends lower the joined result and side effects
                // through Select. Vertex helpers need the same continuation
                // handling as fragment helpers; no entry Return is emitted.
                // A constant part of the condition that the guard declines to
                // fold (mixed int/float or half comparisons, aliases of them)
                // would be folded here by the evaluator anyway, at our
                // precision rather than the established compiler's: refuse it by name.
                if (conditionFoldHazard(ifs->condition.get()))
                {
                    error(ifs->loc, "cannot inline user function '" + callee->name +
                                    "': a return inside control flow under a constant comparison "
                                    "this compiler cannot fold at the established compiler's precision");
                    return false;
                }
                // Each level copies the rest of the body into both arms, so
                // n sequential early returns build 2^n tails: bounded.
                if (inlineReturnDepth_ >= 8)
                {
                    error(ifs->loc, "cannot inline user function '" + callee->name +
                                    "': more than 8 nested run-time returns");
                    return false;
                }
                struct DepthGuard { int& d; explicit DepthGuard(int& x) : d(x) { ++d; } ~DepthGuard() { --d; } } guard(inlineReturnDepth_);
                static const std::string kReturnKey = "#inline-return";
                // The rest of the body: this list's tail, then whatever an
                // enclosing arm or constant branch still has to run after it.
                // The inherited continuation belongs OUTSIDE the enclosing
                // arm's block; running it in here would let a local that
                // block declared shadow the outer name it reads (an inner
                // `float4 k` returned for the outer `return k`).  That only
                // happens when the continuation mentions a name one of those
                // blocks declared, so only that case is refused; a block whose
                // locals the rest of the body never names is safe to run
                // through.
                if (!inlineContinuation_.empty())
                {
                    std::unordered_set<std::string> openLocals;
                    for (size_t f = inlineContinuationFrame_; f < blockDeclared_.size(); ++f)
                        openLocals.insert(blockDeclared_[f].begin(), blockDeclared_[f].end());
                    if (mentionsAnyName(inlineContinuation_, openLocals))
                    {
                        error(ifs->loc, "cannot inline user function '" + callee->name +
                                        "': a return inside control flow inside a block that "
                                        "declares a local the statements after the block also name");
                        return false;
                    }
                }
                std::vector<StmtNode*> rest(statements.begin() + static_cast<std::ptrdiff_t>(index) + 1,
                                            statements.end());
                rest.insert(rest.end(), inlineContinuation_.begin(), inlineContinuation_.end());
                const std::vector<StmtNode*> inherited = inlineContinuation_;
                bool armsOk = true;
                auto runArm = [&](StmtNode* branch) {
                    if (!armsOk) return;
                    IRValueID armResult = InvalidIRValue;
                    bool armReturned = false;
                    std::vector<StmtNode*> own;
                    const bool block = branch && branch->kind == StmtKind::Block;
                    if (block)
                        for (const auto& s : static_cast<BlockStmt*>(branch)->statements) own.push_back(s.get());
                    else if (branch)
                        own.push_back(branch);
                    const ScopeState pre = scope_;
                    if (block) blockDeclared_.emplace_back();
                    inlineContinuation_ = rest;   // a nested run-time return runs it
                    const size_t savedFrame = inlineContinuationFrame_;
                    inlineContinuationFrame_ = block ? blockDeclared_.size() - 1 : blockDeclared_.size();
                    bool ok = runInlineStatements(callee, own, armResult, armReturned);
                    inlineContinuationFrame_ = savedFrame;
                    inlineContinuation_.clear();  // `rest` already carries it
                    if (block)
                    {
                        const std::unordered_set<std::string> declared = std::move(blockDeclared_.back());
                        blockDeclared_.pop_back();
                        for (const auto& name : declared)
                            exitBlockBinding(name, pre);
                    }
                    if (ok && !armReturned)
                        ok = runInlineStatements(callee, rest, armResult, armReturned);
                    inlineContinuation_ = inherited;
                    if (ok && !armReturned && !returnsVoid)
                    {
                        error(ifs->loc, "cannot inline user function '" + callee->name +
                                        "': a path through it has no return expression");
                        ok = false;
                    }
                    if (ok && !returnsVoid && armResult == InvalidIRValue)
                        ok = false;
                    armsOk = armsOk && ok;
                    if (ok && !returnsVoid)
                        nameToValue_[kReturnKey] = armResult;
                };
                const std::function<void()> thenArm = [&] { runArm(ifs->thenBranch.get()); };
                const std::function<void()> elseArm = [&] { runArm(ifs->elseBranch.get()); };
                buildConditional(ifs->condition.get(), ifs->loc, thenArm, &elseArm);
                if (!armsOk)
                    return false;
                if (!returnsVoid)
                {
                    auto it = nameToValue_.find(kReturnKey);
                    if (it == nameToValue_.end() || it->second == InvalidIRValue)
                        return false;
                    result = it->second;
                    nameToValue_.erase(it);
                }
                sawReturn = true;
                inlineContinuationRun_ = true;   // the enclosing lists' tails ran in the arms
                return true;
            }
        }

        // if/else and nested blocks inline through the ordinary statement
        // builder: the if-join merges the callee's locals (and its
        // parameters, which are plain names here) exactly as it merges the
        // entry function's, so `if (mag > 1) { mv /= mag; }` inside a
        // helper lowers to the same select/predicate shape it would at the
        // call site.  The shapes the join cannot carry are refused by name.
        if (stmt->kind == StmtKind::Decl || stmt->kind == StmtKind::Expr ||
            stmt->kind == StmtKind::If || stmt->kind == StmtKind::Block ||
            stmt->kind == StmtKind::For || stmt->kind == StmtKind::While ||
            stmt->kind == StmtKind::DoWhile)
        {
            std::string why;
            if (inlineBlockedShape(stmt, why))
            {
                error(stmt->loc, "cannot inline user function '" + callee->name +
                                 "': " + why + " inside its body is not supported");
                return false;
            }
            buildStmt(stmt);
            if (currentBlock_->hasTerminator())
            {
                error(stmt->loc, "cannot inline user function '" + callee->name +
                                 "': statement terminated the caller block");
                return false;
            }
            continue;
        }

        std::string why;
        if (!inlineBlockedShape(stmt, why))
            why = "unsupported control flow";
        error(stmt->loc, "cannot inline user function '" + callee->name +
                         "': " + why + " inside its body is not supported");
        return false;
    }

    return true;
}

std::optional<bool> IRBuilder::constCondition(const ExprNode* e)
{
    // Not folded (nullopt), so the caller refuses by name rather than guess:
    //  - any name the function binds itself (a local or parameter) shadows
    //    the file-scope constant of that name;
    //  - a half or fixed operand: the established compiler does not compare at the
    //    reduced precision (static const half H = 0.1; H == 0.1 is TRUE
    //    there), and its exact rule is unmeasured;
    //  - a comparison between a float and an integer operand: the established compiler
    //    does not round the integer to float (G = 16777217.0, the float
    //    16777216, against the int 16777217 is UNEQUAL there, while float
    //    promotion here would make them equal);
    //  - an expression kind not walked below.
    const auto category = [](const ExprNode* x) -> int {
        if (!x || !x->resolvedType) return -1;
        switch (x->resolvedType->baseType)
        {
        case BaseType::Bool:  return 0;
        case BaseType::Float: return 2;
        case BaseType::Half:
        case BaseType::Fixed: return 3;
        default:              return 1;   // the integer kinds
        }
    };
    int depth = 0;
    std::function<bool(const ExprNode*)> namesLocal = [&](const ExprNode* x) -> bool {
        if (!x) return false;
        if (category(x) == 3) return true;
        if (x->kind == ExprKind::Binary)
        {
            const auto* b = static_cast<const BinaryExpr*>(x);
            switch (b->op)
            {
            case BinaryOp::Equal: case BinaryOp::NotEqual: case BinaryOp::Less:
            case BinaryOp::LessEqual: case BinaryOp::Greater: case BinaryOp::GreaterEqual:
            {
                const int l = category(b->left.get()), r = category(b->right.get());
                if (l < 0 || r < 0 || l != r) return true;
                break;
            }
            default:
                break;
            }
        }
        switch (x->kind)
        {
        case ExprKind::Literal:
            return false;
        case ExprKind::Identifier:
        {
            const auto* id = static_cast<const IdentifierExpr*>(x);
            if (nameToValue_.count(id->name) != 0) return true;
            // A static const carries its initialiser's precision rules with
            // it (review - static const bool B = (G == 16777217);
            // if (B) bypassed the comparison guard, and the established compiler keeps
            // static const float Z = 16777217; as 16777217, unequal to the
            // float 16777217.0).  Walk the initialiser with the same guard,
            // and decline when its category differs from the declared one.
            const DeclNode* d = id->resolvedDecl;
            if (!d || !globalDeclarations_.count(d) || d->kind != DeclKind::Variable)
                return false;   // not a file-scope variable: the evaluator decides
            const auto* v = static_cast<const VarDecl*>(d);
            if (v->type && (v->type->baseType == BaseType::Half || v->type->baseType == BaseType::Fixed))
                return true;
            if (!v->initializer) return false;
            if (++depth > 16) return true;
            const int declared = !v->type ? -1
                               : v->type->baseType == BaseType::Bool  ? 0
                               : v->type->baseType == BaseType::Float ? 2 : 1;
            const bool bad = category(v->initializer.get()) != declared ||
                             namesLocal(v->initializer.get());
            --depth;
            return bad;
        }
        case ExprKind::Unary:
            return namesLocal(static_cast<const UnaryExpr*>(x)->operand.get());
        case ExprKind::Binary:
        {
            const auto* b = static_cast<const BinaryExpr*>(x);
            return namesLocal(b->left.get()) || namesLocal(b->right.get());
        }
        case ExprKind::Ternary:
        {
            const auto* t = static_cast<const TernaryExpr*>(x);
            return namesLocal(t->condition.get()) || namesLocal(t->thenExpr.get()) ||
                   namesLocal(t->elseExpr.get());
        }
        case ExprKind::Cast:
            return namesLocal(static_cast<const CastExpr*>(x)->operand.get());
        case ExprKind::MemberAccess:
            return namesLocal(static_cast<const MemberAccessExpr*>(x)->object.get());
        case ExprKind::Constructor:
            for (const auto& arg : static_cast<const ConstructorExpr*>(x)->arguments)
                if (namesLocal(arg.get())) return true;
            return false;
        default:
            return true;
        }
    };
    if (!e || namesLocal(e)) return std::nullopt;
    // The file-scope initialiser evaluator is the one constant semantics:
    // typed scalar arithmetic and comparisons (1 == 2 is false, not "both
    // truthy"), and only a STATIC const is a constant - a plain file-scope
    // const is a uniform with a default in the established compiler.
    ConstLanes lanes;
    ConstShape shape;
    if (!evaluateConstValue(e, lanes, shape, module_.get()) || lanes.size() != 1 || !shape.isScalar())
        return std::nullopt;
    return lanes[0].isTruthy();
}

bool IRBuilder::conditionFoldHazard(const ExprNode* e)
{
    if (!e) return false;
    // A name the function binds itself is a run-time value here, whatever a
    // file-scope constant of that name would evaluate to.
    std::function<bool(const ExprNode*)> mentionsLocal = [&](const ExprNode* x) -> bool {
        if (!x) return false;
        switch (x->kind)
        {
        case ExprKind::Identifier: return nameToValue_.count(static_cast<const IdentifierExpr*>(x)->name) != 0;
        case ExprKind::Unary: return mentionsLocal(static_cast<const UnaryExpr*>(x)->operand.get());
        case ExprKind::Binary: { const auto* b = static_cast<const BinaryExpr*>(x);
                                 return mentionsLocal(b->left.get()) || mentionsLocal(b->right.get()); }
        case ExprKind::Ternary: { const auto* t = static_cast<const TernaryExpr*>(x);
                                  return mentionsLocal(t->condition.get()) || mentionsLocal(t->thenExpr.get()) ||
                                         mentionsLocal(t->elseExpr.get()); }
        case ExprKind::Cast: return mentionsLocal(static_cast<const CastExpr*>(x)->operand.get());
        case ExprKind::MemberAccess: return mentionsLocal(static_cast<const MemberAccessExpr*>(x)->object.get());
        default: return false;
        }
    };
    ConstLanes lanes;
    ConstShape shape;
    if (!mentionsLocal(e) &&
        evaluateConstValue(e, lanes, shape, module_.get()) && lanes.size() == 1 && shape.isScalar() &&
        !constCondition(e))
        return true;
    switch (e->kind)
    {
    case ExprKind::Unary:
        return conditionFoldHazard(static_cast<const UnaryExpr*>(e)->operand.get());
    case ExprKind::Binary:
    {
        const auto* b = static_cast<const BinaryExpr*>(e);
        return conditionFoldHazard(b->left.get()) || conditionFoldHazard(b->right.get());
    }
    case ExprKind::Ternary:
    {
        const auto* t = static_cast<const TernaryExpr*>(e);
        return conditionFoldHazard(t->condition.get()) || conditionFoldHazard(t->thenExpr.get()) ||
               conditionFoldHazard(t->elseExpr.get());
    }
    case ExprKind::Cast:
        return conditionFoldHazard(static_cast<const CastExpr*>(e)->operand.get());
    case ExprKind::MemberAccess:
        return conditionFoldHazard(static_cast<const MemberAccessExpr*>(e)->object.get());
    case ExprKind::Constructor:
        for (const auto& arg : static_cast<const ConstructorExpr*>(e)->arguments)
            if (conditionFoldHazard(arg.get())) return true;
        return false;
    case ExprKind::Call:
        for (const auto& arg : static_cast<const CallExpr*>(e)->arguments)
            if (conditionFoldHazard(arg.get())) return true;
        return false;
    default:
        return false;
    }
}

// The load of a varying struct parameter's member, as `valueId`, into the
// current block: the lazy first read, and an if-join's untouched side of a
// member one arm assigned before any read.  `member` may be a path through
// nested struct members ("in1.n"); the load carries the whole path, the
// name the established compiler records ("v.in1.n").  False when `param` is not a
// struct parameter with that member (nothing is emitted).
bool IRBuilder::emitInputMemberLoad(const ParamDecl* param, const std::string& member,
                                    IRValueID valueId)
{
    if (!param || !param->type || param->type->baseType != BaseType::Struct) return false;
    if (module_->shaderStage == ShaderStage::Vertex && !inlineStack_.empty() &&
        currentFunctionDecl_ && std::none_of(currentFunctionDecl_->parameters.begin(),
            currentFunctionDecl_->parameters.end(), [param](const auto& p) { return p.get() == param; })) {
        error(param->loc, "uncaptured by-value struct member '" + param->name + "." + member +
              "' cannot be loaded as a vertex attribute (struct-argument-binding)");
        return true;
    }
    // A helper parameter bound to a struct VALUE (a caller local, a call
    // result) has no entry input behind an unwritten member: loading one
    // would read whatever varying the member's semantic names.
    if (!inlineStack_.empty() && valueStructParams_.count(param))
    {
        error(param->loc, "member '" + param->name + "." + member +
              "' of a by-value struct argument is read but the argument never assigned it "
              "(struct-value-argument)");
        return true;
    }
    const std::vector<StructField>* fields = getStructFields(param->type.get());
    if (!fields) return false;
    std::string leaf = member;
    for (size_t dot; (dot = leaf.find('.')) != std::string::npos; )
    {
        const std::string head = leaf.substr(0, dot);
        const std::vector<StructField>* inner = nullptr;
        for (const auto& field : *fields)
            if (field.name == head && field.type && !field.type->isArray())
                inner = getStructFields(field.type.get());
        if (!inner) return false;
        fields = inner;
        leaf = leaf.substr(dot + 1);
    }
    for (size_t fieldIdx = 0; fieldIdx < fields->size(); ++fieldIdx)
    {
        const auto& field = (*fields)[fieldIdx];
        if (field.name != leaf) continue;
        if (getStructFields(field.type.get())) return false;
        IRTypeInfo fieldType = getIRType(field.type.get());
        auto inst = std::make_unique<IRInstruction>(IROp::LoadAttribute, valueId, fieldType);
        inst->semanticName     = field.semantic.name;
        inst->rawSemanticName  = field.semantic.rawName;
        inst->bracketText      = field.semantic.bracket;
        inst->inferredSemantic = field.semantic.inferred;
        inst->semanticIndex    = field.semantic.isEmpty()
            ? static_cast<int>(fieldIdx)
            : field.semantic.index;
        // THE RECORD IS THE ENTRY'S.  Inside an inlined helper `param` is the
        // helper's own parameter, bound to an entry struct input's value; a
        // load stamped with the helper's name is filtered out of the
        // container's input records ("t" is not an entry parameter), so a
        // member read only through a helper lost its varying record while
        // the ucode still read it (measured: on the established compiler `helper(i)`
        // reading i.col is byte-identical to the direct read, records
        // included).  The helper parameter's bound value is the entry
        // parameter's own, through one helper level or more.
        std::string owner = param->name;
        if (!inlineStack_.empty())
        {
            const auto bound = declToValue_.find(const_cast<ParamDecl*>(param));
            if (bound != declToValue_.end())
                for (const auto& entryParam : currentFunction_->parameters)
                    if (entryParam.valueId == bound->second && !entryParam.name.empty())
                    {
                        owner = entryParam.name;
                        break;
                    }
        }
        inst->structParamName  = owner;             // e.g. "input"
        inst->fieldName        = member;            // e.g. "pos"
        currentBlock_->addInstruction(std::move(inst));
        return true;
    }
    return false;
}

IRValueID IRBuilder::buildMemberAccessExpr(MemberAccessExpr* expr)
{
    // A temporary aggregate has no qualified name to bind. Do not allocate
    // an undefined scalar value for a field of S(...), including nested fields.
    ExprNode* root = expr->object.get();
    while (root && root->kind == ExprKind::MemberAccess)
        root = static_cast<MemberAccessExpr*>(root)->object.get();
    if (root && root->kind == ExprKind::Constructor &&
        getStructFields(static_cast<ConstructorExpr*>(root)->constructedType.get()))
    {
        error(expr->loc, "struct constructor member access is not supported (local-struct-initializer)");
        return InvalidIRValue;
    }
    // A matrix element selector reads row r then lane c of each element:
    // a matrix's VecExtract index denotes a row, a vector's a lane.
    if (expr->isMatrixSwizzle)
    {
        const IRValueID matrix = buildExpr(expr->object.get());
        if (matrix == InvalidIRValue) return InvalidIRValue;
        const IRTypeInfo matrixType = getExprType(expr->object.get());
        const IRTypeInfo resultType = getExprType(expr);
        if (!matrixType.isMatrix() || matrixType.arraySize != 0)
        {
            error(expr->loc, "matrix element selector on a value that is not a matrix");
            return InvalidIRValue;
        }
        const IRType element = matrixType.elementType;
        const IRTypeInfo rowType = matrixType.matrixCols == 1 ? IRTypeInfo::Float() :
                  matrixType.matrixCols == 2 ? IRTypeInfo::Float2() :
                  matrixType.matrixCols == 3 ? IRTypeInfo::Float3() : IRTypeInfo::Float4();
        if (!isFloatOrHalf(element))
        {
            error(expr->loc, "matrix element selector on a non-float matrix is not lowered (matrix-swizzle)");
            return InvalidIRValue;
        }
        std::vector<IRValueID> lanes;
        const bool unwritten = holdsUnwritten(matrix);
        for (const auto& rc : expr->matrixSwizzle)
        {
            // What was stored in a matrix that is not completely written yet.
            const IRValueID known = unwritten
                ? constructedMatrixRow(matrix, static_cast<int>(rc.first), rowType) : InvalidIRValue;
            const IRValueID number = known == InvalidIRValue ? InvalidIRValue
                : constructedLane(known, static_cast<int>(rc.second), IRTypeInfo::Float());
            if (number != InvalidIRValue)
            {
                lanes.push_back(number);
                continue;
            }
            IRValueID row = known != InvalidIRValue ? known : emitInstruction(IROp::VecExtract, rowType,
                {matrix, createConstant(static_cast<int32_t>(rc.first))}, expr->loc);
            if (matrixType.matrixCols != 1)
                row = emitInstruction(IROp::VecExtract, IRTypeInfo::Float(),
                    {row, createConstant(static_cast<int32_t>(rc.second))}, expr->loc);
            lanes.push_back(row);
        }
        return lanes.size() == 1 ? lanes.front()
                                 : emitInstruction(IROp::VecConstruct, resultType, lanes, expr->loc);
    }
    // Check for swizzle first
    if (expr->swizzleLength > 0)
    {
        IRValueID objectValue = buildExpr(expr->object.get());
        IRTypeInfo resultType = getExprType(expr);
        if (expr->swizzleLength == 1)
        {
            const IRValueID stored = insertedLane(objectValue, expr->swizzleIndices[0], resultType);
            if (stored != InvalidIRValue) return stored;
        }
        // m[r].yx that was stored in a row whose other elements are not written yet.
        if (isMatrixRow(expr->object.get()) && holdsUnwritten(objectValue))
        {
            IRTypeInfo laneType;
            laneType.baseType = laneType.elementType = resultType.elementType;
            laneType.vectorSize = 1;
            std::vector<IRValueID> lanes;
            for (int s = 0; s < expr->swizzleLength && s < 4; ++s)
            {
                const IRValueID number = constructedLane(objectValue, expr->swizzleIndices[s], laneType);
                if (number != InvalidIRValue) lanes.push_back(number);
            }
            if (lanes.size() == static_cast<size_t>(expr->swizzleLength))
                return lanes.size() == 1 ? lanes.front()
                                         : emitInstruction(IROp::VecConstruct, resultType, lanes, expr->loc);
        }
        bool identityPrefix = true;
        for (int s = 0; s < expr->swizzleLength && s < 4; ++s)
        {
            if (expr->swizzleIndices[s] != s)
            {
                identityPrefix = false;
                break;
            }
        }

        // Constant-fold swizzles of constant vectors — e.g. `v.y`
        // where `v` was const-initialised lifts to a scalar
        // IRConstant.  Multi-lane swizzles (e.g. `.xz` from a vec3)
        // collapse to a vec IRConstant of `swizzleLength` components.
        std::vector<float> objComps;
        if (extractFloatComponents(*currentFunction_, objectValue, objComps))
        {
            std::vector<float> picked;
            picked.reserve(static_cast<size_t>(expr->swizzleLength));
            bool ok = true;
            for (int s = 0; s < expr->swizzleLength; ++s)
            {
                const size_t lane = static_cast<size_t>(expr->swizzleIndices[s]);
                if (lane >= objComps.size()) { ok = false; break; }
                picked.push_back(objComps[lane]);
            }
            if (ok)
            {
                IRValue* v = currentFunction_->getValue(objectValue);
                auto* c = v ? dynamic_cast<IRConstant*>(v) : nullptr;
                if (picked.size() == 1)
                {
                    const size_t lane = static_cast<size_t>(expr->swizzleIndices[0]);
                    if (c && !c->intValues.empty() && lane < c->intValues.size())
                    {
                        const int64_t rawInt = c->intValues[lane];
                        switch (resultType.baseType)
                        {
                        case IRType::Int32:
                            return createConstant(static_cast<int32_t>(rawInt));
                        case IRType::UInt32:
                            return createConstant(static_cast<uint32_t>(rawInt));
                        case IRType::Bool:
                            return createConstant(rawInt != 0);
                        default:
                            return createConstant(resultType, picked[0]);
                        }
                    }
                    switch (resultType.baseType)
                    {
                    case IRType::Int32:
                        return createConstant(static_cast<int32_t>(picked[0]));
                    case IRType::UInt32:
                        return createConstant(static_cast<uint32_t>(picked[0]));
                    case IRType::Bool:
                        return createConstant(picked[0] != 0.0f);
                    default:
                        return createConstant(resultType, picked[0]);
                    }
                }
                std::vector<int64_t> pickedInts;
                if (c && !c->intValues.empty())
                {
                    pickedInts.reserve(static_cast<size_t>(expr->swizzleLength));
                    for (int s = 0; s < expr->swizzleLength; ++s)
                    {
                        const size_t lane = static_cast<size_t>(expr->swizzleIndices[s]);
                        if (lane < c->intValues.size())
                            pickedInts.push_back(c->intValues[lane]);
                    }
                }
                return createConstant(resultType, picked, pickedInts);
            }
        }

        if (expr->swizzleLength == 1 && !expr->isMatrixSwizzle && expr->object->kind == ExprKind::Constructor)
            if (const IRValueID part = constructedInteger(objectValue, expr->swizzleIndices[0], resultType);
                part != InvalidIRValue)
                return part;
        if (!expr->isMatrixSwizzle)
        {
            const std::vector<int> lanes(expr->swizzleIndices, expr->swizzleIndices + expr->swizzleLength);
            if (const IRValueID part = constructedNumbers(expr->object.get(), objectValue, lanes, resultType);
                part != InvalidIRValue)
                return part;
        }

        auto inst = std::make_unique<IRInstruction>(IROp::VecShuffle,
            currentFunction_->allocateValueId(), resultType);
        inst->addOperand(objectValue);
        inst->swizzleMask = IRUtils::encodeSwizzle(expr->member);
        currentBlock_->addInstruction(std::move(inst));

        if (identityPrefix)
            identityPrefixSwizzleBase_[currentFunction_->nextValueId - 1] = objectValue;

        return currentFunction_->nextValueId - 1;
    }

    // A uniform struct-array member keeps its declaration identity. Constant
    // reads remain ordinary flattened loads; dynamic VP reads name the root
    // and leaf, for a shared element-major allocation after inlining.
    {
        std::vector<std::string> members{expr->member};
        ExprNode* cur = expr->object.get();
        while (cur->kind == ExprKind::MemberAccess && !static_cast<MemberAccessExpr*>(cur)->isSwizzle)
        {
            members.push_back(static_cast<MemberAccessExpr*>(cur)->member);
            cur = static_cast<MemberAccessExpr*>(cur)->object.get();
        }
        auto* index = cur->kind == ExprKind::Index ? static_cast<IndexExpr*>(cur) : nullptr;
        auto* base = index && index->array->kind == ExprKind::Identifier
                         ? static_cast<IdentifierExpr*>(index->array.get()) : nullptr;
        const IRGlobal* array = base && !nameToValue_.count(base->name) ? module_->findGlobal(base->name) : nullptr;
        std::string path;
        for (auto it = members.rbegin(); it != members.rend(); ++it) path += "." + *it;
        if (array && array->storage == StorageQualifier::Uniform &&
            module_->findGlobal(base->name + "[0]" + path))
        {
            const IRValueID indexValue = buildExpr(index->index.get());
            int32_t k = 0;
            if (indexValue == InvalidIRValue) return InvalidIRValue;
            bool constantIndex = extractIntScalar(*currentFunction_, indexValue, k);
            if (!constantIndex && module_->shaderStage == ShaderStage::Vertex) {
                // Literal builtin expressions can still be instructions here
                // (for example int(abs(-1.0))). Use the existing typed
                // evaluator before choosing a whole dynamic block. No module
                // means no identifier/default may be mistaken for a constant;
                // the evaluator also excludes source-function calls/effects.
                ConstLanes values;
                ConstShape shape;
                ConstEvalScalar integer;
                if (evaluateConstValue(index->index.get(), values, shape, nullptr, true) &&
                    values.size() == 1 && !shape.rows && !shape.elems &&
                    convertScalar(values[0], BaseType::Int, integer)) {
                    k = static_cast<int32_t>(integer.i);
                    constantIndex = true;
                }
            }
            // A helper built alone is never lowered; its call has the index.
            if (!constantIndex && buildsHelperAlone())
                return emitInstruction(IROp::Undef, getExprType(expr), {}, expr->loc);
            if (!constantIndex && uniformElementsWritten(base->name))
            {
                error(expr->loc, "'" + base->name + "' is assigned at run time and read with a run-time index "
                                 "(struct-array-dynamic-index); refusing");
                return InvalidIRValue;
            }
            if (const auto written = nameToValue_.find(base->name + "[" + std::to_string(k) + "]" + path);
                constantIndex && written != nameToValue_.end())
                return written->second;
            if (!constantIndex)
            {
                const auto* first = module_->findGlobal(base->name + "[0]" + path);
                if (module_->shaderStage != ShaderStage::Vertex || !array->uniformStructRoot ||
                    !first || !first->uniformStructMember ||
                    !array->uniformStructRoot->dynamicRefusalReason.empty()) {
                    error(expr->loc, "run-time index into uniform struct array '" + base->name +
                          "' has an unsupported profile or shape (struct-array-dynamic-index)");
                    return InvalidIRValue;
                }
                auto inst = std::make_unique<IRInstruction>(IROp::LoadUniform,
                    currentFunction_->allocateValueId(), getExprType(expr));
                inst->targetName = array->name + "." + first->uniformStructMember->path;
                inst->uniformSource = array->valueId;
                inst->uniformStructRead = UniformStructRead{first->uniformStructMember->leaf, 0};
                inst->arrayIndexKind = IRInstruction::ArrayIndexKind::Dynamic;
                inst->addOperand(indexValue);
                inst->loc = expr->loc;
                const auto id = inst->result;
                currentBlock_->addInstruction(std::move(inst));
                return id;
            }
            const std::string name = base->name + "[" + std::to_string(k) + "]" + path;
            const IRGlobal* member = module_->findGlobal(name);
            if (!member)
            {
                error(expr->loc, "'" + name + "' is out of range or not a uniform leaf (struct-array-member)");
                return InvalidIRValue;
            }
            auto inst = std::make_unique<IRInstruction>(IROp::LoadUniform,
                currentFunction_->allocateValueId(), getExprType(expr));
            inst->targetName = name;
            inst->uniformSource = member->valueId;
            const IRValueID id = inst->result;
            currentBlock_->addInstruction(std::move(inst));
            return id;
        }
    }

    // Struct member access - build a composite name
    // For local variables, use "varname.member" as the key
    if (expr->object->kind == ExprKind::Identifier)
    {
        auto* ident = static_cast<IdentifierExpr*>(expr->object.get());
        std::string compositeName = ident->name + "." +
            (expr->isSwizzle ? canonicalizeSwizzleKey(expr->member) : expr->member);

        // Look up in local names
        auto it = nameToValue_.find(compositeName);
        if (it != nameToValue_.end())
        {
            return it->second;
        }

        // If not found, this is the first read - allocate a value
        IRValueID valueId = currentFunction_->allocateValueId();
        nameToValue_[compositeName] = valueId;

        // Emit a load for input parameters with semantics
        if (ident->resolvedDecl && ident->resolvedDecl->kind == DeclKind::Parameter)
        {
            if (emitInputMemberLoad(static_cast<ParamDecl*>(ident->resolvedDecl),
                                    expr->member, valueId))
                return valueId;
        }

        // Check if this is a uniform struct global - emit LoadUniform with qualified name
        IRGlobal* global = module_->findGlobal(ident->name);
        if (global && global->storage == StorageQualifier::Uniform)
        {
            IRTypeInfo memberType = getExprType(expr);
            auto inst = std::make_unique<IRInstruction>(IROp::LoadUniform,
                valueId, memberType);
            inst->targetName = compositeName;  // Use qualified name e.g. "u_data.color"
            if (const auto* memberGlobal = module_->findGlobal(compositeName))
                inst->uniformSource = memberGlobal->valueId;
            currentBlock_->addInstruction(std::move(inst));
            return valueId;
        }

        return valueId;
    }

    // A member read directly off a struct-returning user-function call
    // (`return helper(uv).colour;`).  The call is inlined; the inliner
    // hands the callee's tracked struct fields back under the caller's
    // destination, but only when a destination was claimed for THAT call
    // (structReturnDest_) AND the inliner installed the callee's returned
    // local on top of it (structReturnInstalled_).  A direct member-off-call
    // has no local variable to claim, so without this the field would fall
    // through to the placeholder below and the program would read an
    // undefined value.  Claim a destination for the call, inline it, and
    // read the field back by its tracked name.
    //
    // The destination name is unique per CALL EXPRESSION (a counter, not the
    // CallExpr address, so the name is the same string on every host): two
    // calls to the same helper in one expression are two CallExprs, and a
    // name shared by both would let the second call's member access find the
    // first call's installed field - a silent wrong value.  Every name under
    // the claimed prefix is erased from nameToValue_ and localArrayValues_
    // after the read, so nothing is left for a later call to find; a call the
    // inliner did NOT install leaves no entry, and its member access is
    // refused by name rather than built twice.
    //
    // `path` is the member path below the call: "colour", or "a.c" for
    // `helper(uv).a.c`.  A path of more than one member reaches this builder
    // through the nested-member branch below, whose base is then the call
    // and not an identifier; without the same treatment there the call was
    // never built at all (its writes to inout arguments were lost and the
    // member was a value with nothing behind it).
    // Returns false if `call` is not a call to a struct-returning user
    // function; otherwise true with `value` set (InvalidIRValue after an
    // error has been reported).
    auto readOffStructCall = [&](CallExpr* call, const std::string& path, IRValueID& value) -> bool
    {
        const auto* callee = (call->resolvedFunction &&
                             call->resolvedFunction->kind == DeclKind::Function)
                                ? static_cast<const FunctionDecl*>(call->resolvedFunction)
                                : nullptr;
        const bool structReturn = callee && callee->returnType &&
                                  callee->returnType->baseType == BaseType::Struct &&
                                  getStructFields(callee->returnType.get()) != nullptr;
        if (!structReturn)
            return false;
        const std::string synthetic =
            "$call.return." + std::to_string(++structReturnSerial_);
        structReturnDest_[call] = synthetic;
        (void)buildExpr(call);
        const bool installed = structReturnInstalled_.count(call) != 0;
        structReturnDest_.erase(call);
        structReturnInstalled_.erase(call);
        // Copy the value out BEFORE erasing: erase invalidates the iterator.
        const auto it = nameToValue_.find(synthetic + "." + path);
        value = (installed && it != nameToValue_.end()) ? it->second : InvalidIRValue;
        // Remove the claimed destination and every name under it, so a
        // later call cannot find them.  The inliner installs the bare
        // destination name too (the struct itself), not only its fields.
        const std::string prefix = synthetic + ".";
        for (auto nit = nameToValue_.begin(); nit != nameToValue_.end();)
        {
            if (nit->first == synthetic || nit->first.compare(0, prefix.size(), prefix) == 0)
                nit = nameToValue_.erase(nit);
            else
                ++nit;
        }
        for (auto ait = localArrayValues_.begin(); ait != localArrayValues_.end();)
        {
            if (ait->first == synthetic || ait->first.compare(0, prefix.size(), prefix) == 0)
                ait = localArrayValues_.erase(ait);
            else
                ++ait;
        }
        if (!installed)
            error(expr->loc, "member '" + path + "' of the struct returned by '" +
                  callee->name + "' cannot be read directly: the helper must return one "
                  "struct local of its own");
        else if (value == InvalidIRValue)
            error(expr->loc, "member '" + path + "' of the struct returned by '" +
                  callee->name + "' has no value behind it");
        return true;
    };

    // For nested member access (a.b.c), recursively resolve
    if (expr->object->kind == ExprKind::MemberAccess)
    {
        // Build name by walking the member access chain
        std::string baseName;
        ExprNode* current = expr->object.get();
        std::vector<std::string> members;
        members.push_back(expr->isSwizzle
                              ? canonicalizeSwizzleKey(expr->member) : expr->member);

        while (current->kind == ExprKind::MemberAccess)
        {
            auto* memberExpr = static_cast<MemberAccessExpr*>(current);
            members.push_back(memberExpr->isSwizzle
                                  ? canonicalizeSwizzleKey(memberExpr->member)
                                  : memberExpr->member);
            current = memberExpr->object.get();
        }

        if (current->kind == ExprKind::Identifier)
        {
            baseName = static_cast<IdentifierExpr*>(current)->name;
        }
        else if (current->kind == ExprKind::Call)
        {
            std::string path;
            for (auto it = members.rbegin(); it != members.rend(); ++it)
                path += (path.empty() ? "" : ".") + *it;
            IRValueID value = InvalidIRValue;
            if (readOffStructCall(static_cast<CallExpr*>(current), path, value))
                return value;
        }

        // Build composite name (reverse order)
        std::string compositeName = baseName;
        for (auto it = members.rbegin(); it != members.rend(); ++it)
        {
            compositeName += "." + *it;
        }

        auto nameIt = nameToValue_.find(compositeName);
        if (nameIt != nameToValue_.end())
        {
            return nameIt->second;
        }

        IRValueID valueId = currentFunction_->allocateValueId();
        nameToValue_[compositeName] = valueId;
        // A nested member of a varying struct parameter ("v.in1.n") is an
        // input of its own, loaded on first read like a direct member.
        // Without this the value was allocated with nothing behind it and
        // lowering refused the program (the established compiler accepts it).
        if (current->kind == ExprKind::Identifier)
        {
            const auto* ident = static_cast<IdentifierExpr*>(current);
            if (ident->resolvedDecl && ident->resolvedDecl->kind == DeclKind::Parameter &&
                emitInputMemberLoad(static_cast<ParamDecl*>(ident->resolvedDecl),
                                    compositeName.substr(baseName.size() + 1), valueId))
                return valueId;
        }
        // A nested member of a FILE-SCOPE uniform struct ("u.in1.a") is a
        // flattened uniform global of that full name: load it, the way the
        // single-level path above loads "u.b".  Without this the value was
        // allocated with no instruction behind it and lowering refused an
        // unresolved operand - the shape a helper reading the global hits
        // when an entry parameter of the same name shadows it.
        if (const IRGlobal* member = module_->findGlobal(compositeName);
            member && member->storage == StorageQualifier::Uniform)
        {
            auto inst = std::make_unique<IRInstruction>(IROp::LoadUniform,
                valueId, getExprType(expr));
            inst->targetName = compositeName;
            inst->uniformSource = member->valueId;
            currentBlock_->addInstruction(std::move(inst));
        }
        return valueId;
    }

    if (expr->object->kind == ExprKind::Call)
    {
        IRValueID value = InvalidIRValue;
        if (readOffStructCall(static_cast<CallExpr*>(expr->object.get()), expr->member, value))
            return value;
    }

    // Fallback - evaluate object and return placeholder
    IRValueID objectValue = buildExpr(expr->object.get());
    (void)objectValue;

    IRTypeInfo resultType = getExprType(expr);
    IRValueID valueId = currentFunction_->allocateValueId();
    return valueId;
}

// A uniform array's index is classified BEFORE any IR is built for it:
//
//   Constant   the whole expression evaluates, at compile time and with
//              checked arithmetic, to one integer - literals, unary minus,
//              + - * / % and parentheses over those.  `u_colors[1 + 1]` is
//              element 2, not a run-time index: the IR-level folder does
//              not fold integer Add, so relying on it misclassified this
//              shape (found in design review).
//   Runtime    something in it is not a compile-time integer (a varying, a
//              call, a cast of one) - the element is chosen on the GPU.
//   Invalid    it IS constant but not a valid one: a non-integer literal,
//              a divisor of zero, or arithmetic that overflows.  Reported,
//              never demoted to Runtime, and never allowed to reach signed
//              overflow on the host.
//
// The value is kept in int64 until the bounds check so a negative index
// and an over-wide unsigned one are both seen as what they are.
namespace
{

enum class IndexEval { Constant, Runtime, Invalid };

// Checked int64 arithmetic without compiler builtins (MSVC has none): the
// bound is tested before the operation, so the host never overflows.
constexpr int64_t kI64Max = std::numeric_limits<int64_t>::max();
constexpr int64_t kI64Min = std::numeric_limits<int64_t>::min();
bool checkedAdd(int64_t a, int64_t b, int64_t& out)
{
    if ((b > 0 && a > kI64Max - b) || (b < 0 && a < kI64Min - b)) return false;
    out = a + b; return true;
}
bool checkedSub(int64_t a, int64_t b, int64_t& out)
{
    if ((b < 0 && a > kI64Max + b) || (b > 0 && a < kI64Min + b)) return false;
    out = a - b; return true;
}
bool checkedMul(int64_t a, int64_t b, int64_t& out)
{
    if (a == 0 || b == 0) { out = 0; return true; }
    if ((a == -1 && b == kI64Min) || (b == -1 && a == kI64Min)) return false;
    if (a > 0) { if (b > 0 ? a > kI64Max / b : b < kI64Min / a) return false; }
    else       { if (b > 0 ? a < kI64Min / b : b < kI64Max / a) return false; }
    out = a * b; return true;
}

// THIS EVALUATOR HOLDS ONE int64 AND CANNOT CARRY A FLOATING VALUE between
// operations.  The established compiler evaluates a floating index expression in
// float and truncates ONCE on the result: u[1.7 * 2] is element 3,
// u[((float)3 / 2) * 2] is element 3, u[(int)(bool)(float)0.5] is element
// 1 (the fraction is truthy).  Truncating leaf by leaf read those as 2, 2
// and 0 (review found the second and third, the second with no
// float literal in it at all).  So the only floating shapes evaluated
// here are the two whose measured rule is exactly one truncation - a bare
// float literal (or its negation), and a cast to a floating type around a
// constant this evaluator can already hold - and EVERY OTHER constant
// expression with a floating leaf is REFUSED BY NAME rather than read
// wrongly, until the typed constant evaluator (static-const-qualifiers) serves this
// path.  An expression that names a VARIABLE is the run-time path's, typed,
// as before.
static bool isFloatingTarget(const TypeNode* t)
{
    return t && (t->baseType == BaseType::Float || t->baseType == BaseType::Half ||
                 t->baseType == BaseType::Fixed);
}

static bool isFloatLiteral(const ExprNode* e)
{
    return e && e->kind == ExprKind::Literal &&
           static_cast<const LiteralExpr*>(e)->literalKind == LiteralExpr::LiteralKind::Float;
}

static bool containsFloatingLeaf(const ExprNode* e)
{
    if (!e) return false;
    switch (e->kind)
    {
    case ExprKind::Literal:
        return isFloatLiteral(e);
    case ExprKind::Unary:
        return containsFloatingLeaf(static_cast<const UnaryExpr*>(e)->operand.get());
    case ExprKind::Binary:
    {
        auto* b = static_cast<const BinaryExpr*>(e);
        return containsFloatingLeaf(b->left.get()) || containsFloatingLeaf(b->right.get());
    }
    case ExprKind::Cast:
    {
        auto* c = static_cast<const CastExpr*>(e);
        return isFloatingTarget(c->targetType.get()) ||
               containsFloatingLeaf(c->operand.get());
    }
    default:
        return false;
    }
}

// Does the expression name anything that is not a constant (a variable, a
// member, a call, an element)?  Then it is a run-time index whatever else
// it contains.
static bool containsNonConstant(const ExprNode* e)
{
    if (!e) return false;
    switch (e->kind)
    {
    case ExprKind::Literal:
        return false;
    case ExprKind::Unary:
        return containsNonConstant(static_cast<const UnaryExpr*>(e)->operand.get());
    case ExprKind::Binary:
    {
        auto* b = static_cast<const BinaryExpr*>(e);
        return containsNonConstant(b->left.get()) || containsNonConstant(b->right.get());
    }
    case ExprKind::Cast:
        return containsNonConstant(static_cast<const CastExpr*>(e)->operand.get());
    default:
        return true;
    }
}

// An expression of type int or unsigned int; `onlyUnsigned` for the latter alone.
bool isInteger(const ExprNode* e, bool onlyUnsigned = false)
{
    const TypeNode* type = e->resolvedType.get();
    return type && type->isScalar() &&
           (type->baseType == BaseType::UInt || (!onlyUnsigned && type->baseType == BaseType::Int));
}

IndexEval evaluateIntegralIndex(const ExprNode* e, int64_t& out, std::string& why)
{
    if (!e) { why = "array index is missing"; return IndexEval::Invalid; }
    {
        // The two floating shapes this evaluator may hold (see above):
        // a bare float literal or its negation, and a cast to a floating
        // type whose operand carries no floating leaf of its own (u[(float)2]).
        auto* asCast = e->kind == ExprKind::Cast ? static_cast<const CastExpr*>(e) : nullptr;
        const bool bareFloat = isFloatLiteral(e) ||
            (e->kind == ExprKind::Unary &&
             static_cast<const UnaryExpr*>(e)->op == UnaryOp::Negate &&
             isFloatLiteral(static_cast<const UnaryExpr*>(e)->operand.get()));
        // A FIXED cast is never admitted here: fixed clamps to [-2, 2 - 2^-10]
        // before it is read (the established compiler reads u[(fixed)3] as element 1),
        // and that conversion belongs to the typed evaluator.
        const bool floatingCastOfConstant = asCast &&
            isFloatingTarget(asCast->targetType.get()) &&
            asCast->targetType->baseType != BaseType::Fixed &&
            !containsFloatingLeaf(asCast->operand.get()) &&
            !containsNonConstant(asCast->operand.get());
        // ... and an INTEGRAL cast around a bare float literal, u[(int)2.5],
        // which is one truncation under the cast's own rule (commit A's
        // measured row: element 2; (int)(bool)2.5 would be element 1).
        const bool integralCastOfBareFloat = asCast &&
            !isFloatingTarget(asCast->targetType.get()) &&
            isFloatLiteral(asCast->operand.get());
        if (!bareFloat && !floatingCastOfConstant && !integralCastOfBareFloat &&
            containsFloatingLeaf(e))
        {
            if (containsNonConstant(e))
                return IndexEval::Runtime;
            why = "array index is a constant expression with a floating value; "
                  "this compiler does not evaluate it at compile time yet and "
                  "refuses rather than truncating a subexpression (the reference "
                  "evaluates it in float and truncates the result)";
            return IndexEval::Invalid;
        }
    }
    switch (e->kind)
    {
    case ExprKind::Literal:
    {
        auto* lit = static_cast<const LiteralExpr*>(e);
        if (lit->literalKind == LiteralExpr::LiteralKind::Int)
        {
            out = std::get<int64_t>(lit->value);
            return IndexEval::Constant;
        }
        if (lit->literalKind == LiteralExpr::LiteralKind::Float)
        {
            // A float constant index TRUNCATES toward zero, as int() does
            // and as the established compiler reads it: u[1.7] is u[1], u[-0.5] is
            // u[0] (measured, float-array-index-conversion).  Arithmetic over float leaves
            // is left to the run-time path (see Binary below), because
            // truncating each leaf first would read u[1.7 * 2] as element
            // 2 where the established compiler reads element 3.
            // The established compiler holds a float literal in SINGLE precision: the
            // rounding happens before any conversion (4294967297.0 is
            // 4294967296 by the time an unsigned cast wraps it - the review's
            // boundary rows), so the lexer's double is narrowed first.
            const double d = static_cast<double>(static_cast<float>(std::get<double>(lit->value)));
            if (!(d > -9.2e18 && d < 9.2e18))
            {
                why = "array index constant overflows";
                return IndexEval::Invalid;
            }
            out = static_cast<int64_t>(d);
            return IndexEval::Constant;
        }
        why = "array index must be an integer constant expression";
        return IndexEval::Invalid;
    }
    case ExprKind::Unary:
    {
        auto* u = static_cast<const UnaryExpr*>(e);
        if (u->op != UnaryOp::Negate)
            return IndexEval::Runtime;
        int64_t v = 0;
        const IndexEval r = evaluateIntegralIndex(u->operand.get(), v, why);
        if (r != IndexEval::Constant) return r;
        out = isInteger(e) ? wrapInteger(-v, isInteger(e, true))
            : isSmallInteger(e) ? cutToSmall(e->resolvedType->baseType, -v) : -v;
        return IndexEval::Constant;
    }
    case ExprKind::Binary:
    {
        auto* b = static_cast<const BinaryExpr*>(e);
        if (b->op != BinaryOp::Add && b->op != BinaryOp::Sub &&
            b->op != BinaryOp::Mul && b->op != BinaryOp::Div &&
            b->op != BinaryOp::Mod)
            return IndexEval::Runtime;
        int64_t l = 0, r = 0;
        const IndexEval lr = evaluateIntegralIndex(b->left.get(), l, why);
        if (lr == IndexEval::Invalid) return lr;
        const IndexEval rr = evaluateIntegralIndex(b->right.get(), r, why);
        if (rr == IndexEval::Invalid) return rr;
        if (lr == IndexEval::Runtime || rr == IndexEval::Runtime)
            return IndexEval::Runtime;
        const auto common = commonSmallType(b->left.get(), b->right.get());
        if (common) { l = cutToSmall(*common, l); r = cutToSmall(*common, r); }
        if (isInteger(e) || common)
        {
            const auto value = foldIntegers(b->op, l, r, isInteger(e, true));
            if (!value) { why = "array index constant divides by zero"; return IndexEval::Invalid; }
            out = common ? cutToSmall(*common, *value) : *value;
            return IndexEval::Constant;
        }
        int64_t v = 0;
        bool ok = true;
        switch (b->op)
        {
        case BinaryOp::Add: ok = checkedAdd(l, r, v); break;
        case BinaryOp::Sub: ok = checkedSub(l, r, v); break;
        case BinaryOp::Mul: ok = checkedMul(l, r, v); break;
        case BinaryOp::Div:
        case BinaryOp::Mod:
            if (r == 0) { why = "array index constant divides by zero"; return IndexEval::Invalid; }
            if (l == kI64Min && r == -1) { ok = false; break; }
            v = (b->op == BinaryOp::Div) ? l / r : l % r;
            break;
        default: return IndexEval::Runtime;
        }
        if (!ok) { why = "array index constant overflows"; return IndexEval::Invalid; }
        out = v;
        return IndexEval::Constant;
    }
    case ExprKind::Cast:
    {
        // A cast APPLIES ITS TARGET'S SEMANTICS to a constant operand; it
        // is not a pass-through.  (int)(bool)2 is element 1, because
        // (bool)2 is true - a first draft returned the operand unchanged
        // and read element 2, byte-identical to u[2] where the established compiler is
        // byte-identical to u[1] (found in review).  Integral scalar
        // targets are evaluated with C semantics; any other target is
        // refused by name rather than evaluated wrongly or demoted to a
        // run-time index.  int(uv.x) is still Runtime: the operand decides.
        auto* c = static_cast<const CastExpr*>(e);
        const TypeNode* t = c->targetType.get();
        if (!t || t->vectorSize != 1 || t->matrixRows != 0 || t->arraySize != 0)
        {
            why = "array index constant cast to a non-scalar type is not evaluated";
            return IndexEval::Invalid;
        }
        int64_t v = 0;
        // A FLOAT literal is a constant only under an integral cast, where
        // C truncates it toward zero: the established compiler compiles u[(int)2.5]
        // as element 2.  A bare float index stays Invalid (the operand
        // rule below), and a float-typed TARGET is refused further down.
        const ExprNode* operand = c->operand.get();
        if (operand && operand->kind == ExprKind::Literal &&
            static_cast<const LiteralExpr*>(operand)->literalKind ==
                LiteralExpr::LiteralKind::Float &&
            (t->baseType == BaseType::Bool || t->baseType == BaseType::Int ||
             t->baseType == BaseType::UInt || t->baseType == BaseType::Short ||
             t->baseType == BaseType::UShort || t->baseType == BaseType::Char ||
             t->baseType == BaseType::UChar))
        {
            // Single precision first, as above: (unsigned char)4294967297.0
            // and (unsigned int)4294967297.0 are element 0 to the established compiler,
            // because the literal is 4294967296 before the wrap.
            const double d = static_cast<double>(static_cast<float>(
                std::get<double>(static_cast<const LiteralExpr*>(operand)->value)));
            // The small unsigned types go through int, as in convertScalar.
            const bool unsignedTarget = t->baseType == BaseType::UInt;
            if (t->baseType == BaseType::Bool)
                v = d != 0.0 ? 1 : 0;
            else if (!isSmallInteger(t->baseType) && (d != d || !(d > -9.2e18 && d < 9.2e18)))
            {
                why = "array index constant overflows";
                return IndexEval::Invalid;
            }
            else if (!unsignedTarget && !(d > -2147483649.0 && d < 2147483648.0))
                // A SIGNED target out of int32 range: the established compiler's
                // float-to-int folds to INT_MIN (the x86 indefinite value,
                // measured on static-const-qualifiers), so u[(int)4294967296.0] is out of
                // bounds.  An UNSIGNED target wraps instead - the established compiler
                // reads u[(unsigned int)4294967296.0] as element 0 (review:
                // review) - and the narrowing below does that.
                v = INT32_MIN;
            else
                v = static_cast<int64_t>(d);
        }
        else
        {
            const IndexEval r = evaluateIntegralIndex(operand, v, why);
            if (r != IndexEval::Constant) return r;
        }
        // Past the end of its dimension: buildCastExpr reports it.
        if (c->indexBound && (v < 0 || v >= c->indexBound)) return IndexEval::Runtime;
        switch (t->baseType)
        {
        case BaseType::Bool:   out = (v != 0) ? 1 : 0; return IndexEval::Constant;
        case BaseType::Int:    out = static_cast<int64_t>(static_cast<int32_t>(v));  return IndexEval::Constant;
        case BaseType::UInt:   out = static_cast<int64_t>(static_cast<uint32_t>(v)); return IndexEval::Constant;
        case BaseType::Short:  out = static_cast<int64_t>(static_cast<int16_t>(v));  return IndexEval::Constant;
        case BaseType::UShort: out = static_cast<int64_t>(static_cast<uint16_t>(v)); return IndexEval::Constant;
        case BaseType::Char:   out = static_cast<int64_t>(static_cast<int8_t>(v));   return IndexEval::Constant;
        case BaseType::UChar:  out = static_cast<int64_t>(static_cast<uint8_t>(v));  return IndexEval::Constant;
        case BaseType::Float:
        case BaseType::Half:
            // Only reached for a float/half cast around a constant with no
            // floating leaf of its own (the top of this function refuses
            // every other floating shape by name, fixed included):
            // u[(float)2] is u[2].
            out = v; return IndexEval::Constant;
        default:
            why = "array index constant cast to '" + baseTypeToString(t->baseType) +
                  "' is not evaluated";
            return IndexEval::Invalid;
        }
    }
    default:
        return IndexEval::Runtime;
    }
}

} // namespace

namespace {
bool arrayStorageKey(ExprNode* expr, std::string& key,
                     const std::function<bool(ExprNode*, int64_t&)>* rowIndex)
{
    if (expr->kind == ExprKind::Identifier)
    {
        auto* id = static_cast<IdentifierExpr*>(expr);
        if (!id->resolvedDecl) return false;
        key = id->name;
        return true;
    }
    // A ROW of a multi-dimensional local array by a literal index:
    // `crd[1]` of `float2 crd[4][4]` is tracked as its own array "crd[1]".
    if (expr->kind == ExprKind::Index)
    {
        auto* index = static_cast<IndexExpr*>(expr);
        if (!expr->resolvedType || !expr->resolvedType->isArray() || !index->index) return false;
        int64_t row = -1;
        if (index->index->kind == ExprKind::Literal &&
            static_cast<LiteralExpr*>(index->index.get())->literalKind == LiteralExpr::LiteralKind::Int)
            row = std::get<int64_t>(static_cast<LiteralExpr*>(index->index.get())->value);
        // A name bound to an integer constant (an expanded loop's induction)
        // when the builder supplies its bindings.
        else if (!rowIndex || !(*rowIndex)(index->index.get(), row)) return false;
        if (row < 0 || !arrayStorageKey(index->array.get(), key, rowIndex)) return false;
        key += "[" + std::to_string(row) + "]";
        return true;
    }
    if (expr->kind != ExprKind::MemberAccess) return false;
    auto* member = static_cast<MemberAccessExpr*>(expr);
    if (member->isSwizzle || !arrayStorageKey(member->object.get(), key, rowIndex)) return false;
    key += "." + member->member;
    return true;
}
}

bool IRBuilder::buildLocalStructInitializer(const std::string& destination, TypeNode* type, ExprNode* source,
                                           bool replaceExisting, StructLeafBindings* captured)
{
    // A struct has qualified leaf bindings, not a scalar IR value. Snapshot
    // every source leaf in source order before installing any destination.
    // Clone only side-effect-free member paths; calls returning a whole struct
    // and indexed aggregate paths remain named gaps, never evaluated per leaf.
    const auto clonePath = [&](const auto& self, ExprNode* expr) -> std::unique_ptr<ExprNode> {
        if (!expr) return nullptr;
        std::unique_ptr<ExprNode> result;
        if (expr->kind == ExprKind::Identifier)
        {
            auto* id = static_cast<IdentifierExpr*>(expr);
            auto copy = std::make_unique<IdentifierExpr>(id->loc, id->name);
            copy->resolvedDecl = id->resolvedDecl;
            result = std::move(copy);
        }
        else if (expr->kind == ExprKind::MemberAccess)
        {
            auto* member = static_cast<MemberAccessExpr*>(expr);
            if (member->isSwizzle) return nullptr;
            auto object = self(self, member->object.get());
            if (!object) return nullptr;
            result = std::make_unique<MemberAccessExpr>(member->loc, std::move(object), member->member);
        }
        else if (captured && expr->kind == ExprKind::Index) {
            // Only a literal-selected file-scope uniform element is in this
            // slice. Cloning a runtime or effectful index per leaf would read
            // different elements; dynamic aggregate arguments need a saved
            // index and the shared layout descriptor instead.
            auto* index = static_cast<IndexExpr*>(expr);
            if (!index->array || index->array->kind != ExprKind::Identifier ||
                !index->index || index->index->kind != ExprKind::Literal) return nullptr;
            auto* id = static_cast<IdentifierExpr*>(index->array.get());
            auto* literal = static_cast<LiteralExpr*>(index->index.get());
            const auto* global = module_->findGlobal(id->name);
            if (literal->literalKind != LiteralExpr::LiteralKind::Int || nameToValue_.count(id->name) ||
                localArrayValues_.count(id->name) || !global || !global->type.isArray() ||
                global->storage != StorageQualifier::Uniform) return nullptr;
            auto array = self(self, index->array.get());
            auto subscript = std::make_unique<LiteralExpr>(literal->loc, std::get<int64_t>(literal->value));
            subscript->resolvedType = literal->resolvedType;
            result = std::make_unique<IndexExpr>(index->loc, std::move(array), std::move(subscript));
        }
        if (result) result->resolvedType = expr->resolvedType;
        return result;
    };
    std::vector<std::pair<std::string, IRValueID>> leaves;
    std::vector<std::pair<std::string, std::vector<IRValueID>>> arrays;
    const auto collect = [&](const auto& self, const std::string& key,
                             TypeNode* target, ExprNode* value) -> bool {
        if (!target || !value) return false;
        if (target->isArray() && !captured && !getStructFields(target->elementType.get()) &&
            !target->elementType->isArray() && !target->elementType->isSampler())
        {
            std::string from;
            if (value->kind == ExprKind::Constructor)
            {
                auto& arguments = static_cast<ConstructorExpr*>(value)->arguments;
                if (static_cast<int>(arguments.size()) == target->arraySize)
                {
                    // Each element is a leaf for a moment.
                    std::vector<IRValueID> values;
                    for (auto& argument : arguments)
                    {
                        if (!self(self, key, target->elementType.get(), argument.get())) return false;
                        values.push_back(leaves.back().second);
                        leaves.pop_back();
                    }
                    arrays.emplace_back(key, std::move(values));
                    return true;
                }
            }
            else if (storageKey(value, from) && localArrayValues_.count(from) &&
                     static_cast<int>(localArrayValues_.at(from).size()) == target->arraySize)
            {
                arrays.emplace_back(key, localArrayValues_.at(from));
                return true;
            }
        }
        if (target->isArray() || target->isSampler())
        {
            error(value->loc, "array or sampler struct initializer field is not supported (local-struct-initializer)");
            return false;
        }
        if (const auto* fields = getStructFields(target))
        {
            ConstructorExpr* ctor = value->kind == ExprKind::Constructor
                ? static_cast<ConstructorExpr*>(value) : nullptr;
            if (ctor && ctor->arguments.size() != fields->size())
            {
                error(value->loc, "struct initializer field count mismatch (local-struct-initializer)");
                return false;
            }
            for (size_t i = 0; i < fields->size(); ++i)
            {
                const auto& field = (*fields)[i];
                if (ctor)
                {
                    if (!self(self, key + "." + field.name, field.type.get(), ctor->arguments[i].get()))
                        return false;
                }
                else
                {
                    auto object = clonePath(clonePath, value);
                    if (!object)
                    {
                        error(value->loc, "struct initializer source is not a named member path (local-struct-initializer)");
                        return false;
                    }
                    auto member = std::make_unique<MemberAccessExpr>(value->loc, std::move(object), field.name);
                    member->resolvedType = field.type;
                    if (!self(self, key + "." + field.name, field.type.get(), member.get()))
                        return false;
                }
            }
            return true;
        }
        // This is a lowering limitation, not an invalid constructor type.
        // Keep it here so a valid fixed/short constructor in an unreachable
        // helper cannot reject an otherwise supported entry point. Check the
        // AST kinds before IRTypeInfo erases fixed/narrow-integer semantics.
        // A fixed member converts as it does in a declaration or an
        // assignment: Float32 in IR, a constant quantized to fixed below
        // (the libretro handheld shaders build `fixed2` members this way).
        const auto supportedKind = [](const TypeNode* type) {
            return type && (type->baseType == BaseType::Float ||
                            type->baseType == BaseType::Half ||
                            type->baseType == BaseType::Fixed ||
                            type->baseType == BaseType::Int ||
                            type->baseType == BaseType::UInt ||
                            isSmallInteger(type->baseType));
        };
        const auto isBool = [](const TypeNode* type) { return type && type->baseType == BaseType::Bool; };
        const bool toBool = isBool(target) &&
                            (isBool(value->resolvedType.get()) || supportedKind(value->resolvedType.get()));
        // To an unsigned or small member from any number, and from one to an int member.
        const bool toWhole = target->baseType == BaseType::UInt || isSmallInteger(target->baseType) ||
            (target->baseType == BaseType::Int && value->resolvedType && (value->resolvedType->baseType == BaseType::UInt ||
                                                                      isSmallInteger(value->resolvedType->baseType)));
        if (!toBool && (!supportedKind(target) ||
                        !(supportedKind(value->resolvedType.get()) || (toWhole && isBool(value->resolvedType.get())))))
        {
            error(value->loc, "struct initializer numeric kind is not supported (local-struct-initializer)");
            return false;
        }
        IRValueID v = buildExpr(value);
        if (v == InvalidIRValue) return false;
        const auto from = getExprType(value), to = getIRType(target);
        const auto f = from.isVector() || from.isMatrix() ? from.elementType : from.baseType;
        const auto t = to.isVector() || to.isMatrix() ? to.elementType : to.baseType;
        if (toWhole)
        {
            IRTypeInfo type = from;
            v = convertComponents(target->baseType, type, v, value->loc);
            if (v == InvalidIRValue) return false;
        }
        else if (const IRValueID known = foldNarrowConstantConversion(target, v, value); known != v)
            v = known;
        else if (f != t && toBool)
        {
            v = emitNumericToBool(from, to, v, value->loc);
            if (v == InvalidIRValue) return false;
        }
        else if (f != t)
        {
            IROp op;
            if (f == IRType::Float32 && t == IRType::Float16) op = IROp::FloatToHalf;
            else if (f == IRType::Float16 && t == IRType::Float32) op = IROp::HalfToFloat;
            else if ((f == IRType::Float32 || f == IRType::Float16) &&
                     (t == IRType::Int32 || t == IRType::UInt32)) op = IROp::FloatToInt;
            else if ((f == IRType::Int32 || f == IRType::UInt32) &&
                     (t == IRType::Float32 || t == IRType::Float16)) op = IROp::IntToFloat;
            else
            {
                error(value->loc, "struct initializer field conversion is not supported (local-struct-initializer)");
                return false;
            }
            const IRValueID folded = op == IROp::IntToFloat || op == IROp::FloatToInt ? tryFoldUnaryOp(op, to, v)
                                                                                      : InvalidIRValue;
            v = folded != InvalidIRValue ? folded : emitInstruction(op, to, {v}, value->loc);
        }
        leaves.emplace_back(key, v);
        return true;
    };
    if (!collect(collect, destination, type, source)) return false;
    if (captured) {
        *captured = std::move(leaves);
        return true;
    }
    if (replaceExisting)
    {
        // A former partial write must not survive replacement of its parent.
        // All source values, including overlapping paths, are already captured.
        // The name itself stays bound: `return s;` looks it up.
        const bool named = nameToValue_.count(destination) != 0;
        for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
            if (it->first == destination || it->first.compare(0, destination.size() + 1, destination + ".") == 0)
                it = nameToValue_.erase(it);
            else ++it;
        if (named) nameToValue_[destination] = currentFunction_->allocateValueId();
    }
    for (const auto& leaf : leaves) nameToValue_[leaf.first] = leaf.second;
    for (auto& array : arrays)
    {
        nameToValue_[array.first] = currentFunction_->allocateValueId();
        localArrayValues_[array.first] = std::move(array.second);
    }
    return true;
}

void IRBuilder::emitEntryStructOutputs(ExprNode* target)
{
    if (!target || !currentFunction_->isEntryPoint || !currentFunctionDecl_ ||
        !inlineStack_.empty() || module_->shaderStage != ShaderStage::Vertex) return;
    std::vector<std::string> members;
    ExprNode* root = target;
    while (root->kind == ExprKind::MemberAccess)
    {
        auto* member = static_cast<MemberAccessExpr*>(root);
        if (member->isSwizzle) return;
        members.push_back(member->member);
        root = member->object.get();
    }
    if (root->kind != ExprKind::Identifier) return;
    const auto* identifier = static_cast<IdentifierExpr*>(root);
    if (!identifier->resolvedDecl || identifier->resolvedDecl->kind != DeclKind::Parameter) return;
    const auto* parameter = static_cast<ParamDecl*>(identifier->resolvedDecl);
    if ((parameter->storage != StorageQualifier::Out && parameter->storage != StorageQualifier::InOut) ||
        !std::any_of(currentFunctionDecl_->parameters.begin(), currentFunctionDecl_->parameters.end(),
            [&](const auto& own) { return own.get() == parameter; })) return;
    if (deferredOutStructs_.count(parameter)) return;   // storeOutStructs
    TypeNode* type = parameter->type.get();
    if (!getStructFields(type)) return;
    std::string path;
    const StructField* selected = nullptr;
    for (auto it = members.rbegin(); it != members.rend(); ++it)
    {
        const auto* fields = getStructFields(type);
        if (!fields) return;
        selected = nullptr;
        for (const auto& field : *fields)
            if (field.name == *it) { selected = &field; break; }
        if (!selected) return;
        path += (path.empty() ? "" : ".") + *it;
        type = selected->type.get();
    }
    const auto emit = [&](auto& self, TypeNode* leafType, const std::string& fieldPath,
                          const StructField* field) -> void {
        if (const auto* fields = getStructFields(leafType))
        {
            for (const auto& child : *fields)
                self(self, child.type.get(), fieldPath.empty() ? child.name : fieldPath + "." + child.name, &child);
            return;
        }
        if (!field || field->semantic.isEmpty()) return;
        const IRTypeInfo irType = getIRType(leafType);
        // A fixed leaf is Float32 in IR, as in any other fixed assignment.
        const bool allowMat = module_->shaderStage == ShaderStage::Vertex && irType.isMatrix() && !irType.isArray();
        if (!leafType ||
            (leafType->baseType != BaseType::Float && leafType->baseType != BaseType::Fixed &&
             !(module_->shaderStage == ShaderStage::Vertex && leafType->baseType == BaseType::Half)) ||
            irType.isArray() || (irType.isMatrix() && !allowMat))
        {
            error(target->loc, "entry struct output assignment requires float scalar/vector leaves "
                               "(struct-constructor-assignment)");
            return;
        }
        const auto value = nameToValue_.find(identifier->name + "." + fieldPath);
        if (value == nameToValue_.end())
        {
            error(target->loc, "entry struct output has no assigned leaf '" + fieldPath + "'");
            return;
        }
        // Only a later write in this same block supersedes the earlier output.
        // A predecessor's store may still be needed on another control-flow path.
        auto& instructions = currentBlock_->instructions;
        for (auto it = instructions.begin(); it != instructions.end(); )
            if ((*it)->op == IROp::StoreOutput && (*it)->semanticName == field->semantic.name &&
                (*it)->semanticIndex == field->semantic.index)
                it = instructions.erase(it);
            else ++it;
        auto store = std::make_unique<IRInstruction>(IROp::StoreOutput, InvalidIRValue, irType);
        store->addOperand(value->second);
        store->semanticName = field->semantic.name;
        store->rawSemanticName = field->semantic.rawName;
        store->bracketText = field->semantic.bracket;
        store->inferredSemantic = field->semantic.inferred;
        store->semanticIndex = field->semantic.index;
        store->fieldName = fieldPath;
        // The record is the out parameter's member (`o.a`, at the
        // parameter's ordinal), not a return field (measured).
        store->structParamName = identifier->name;
        store->loc = target->loc;
        currentBlock_->addInstruction(std::move(store));
    };
    emit(emit, type, path, selected);
}

// A struct whose members, also those of nested structs, are plain numbers,
// vectors or matrices.  One with an array keeps its own storage path.
bool IRBuilder::hasPlainLeaves(TypeNode* type)
{
    const auto* fields = getStructFields(type);
    if (!fields || fields->empty()) return false;
    for (const auto& field : *fields)
    {
        if (!field.type || field.type->isSampler() || getIRType(field.type.get()).isArray()) return false;
        if (getStructFields(field.type.get()) && !hasPlainLeaves(field.type.get())) return false;
    }
    return true;
}

// The value of every member of the struct `source` names, in declaration
// order.  A member nothing assigned yet has no value.  Returns false, and
// reports nothing, for a source whose members cannot be named.
bool IRBuilder::readStructLeaves(TypeNode* type, ExprNode* source, StructLeafBindings& leaves)
{
    // An element of a uniform array, with what the program has written to it.
    if (source->kind == ExprKind::Index && !uniformElementPath(source).empty())
        return captureUniformStructElement(type, static_cast<IndexExpr*>(source),
                                           buildExpr(static_cast<IndexExpr*>(source)->index.get()), leaves);
    std::string origin;
    ExprNode* root = source;
    const bool call = source->kind == ExprKind::Call;
    if (call)
    {
        // '$' cannot occur in a source name.  Nested calls build their own
        // leaves under this name before this one's are installed.
        origin = "$struct.value";
        const auto* returned = static_cast<const CallExpr*>(source);
        structReturnDest_[returned] = origin;
        buildExpr(source);
        const bool installed = structReturnInstalled_.count(returned) != 0;
        structReturnDest_.erase(returned);
        structReturnInstalled_.erase(returned);
        if (hasErrors()) return true;
        if (!installed) return false;
    }
    else
    {
        while (root && root->kind == ExprKind::MemberAccess)
        {
            if (static_cast<MemberAccessExpr*>(root)->isSwizzle) return false;
            root = static_cast<MemberAccessExpr*>(root)->object.get();
        }
        if (!root || root->kind != ExprKind::Identifier || !storageKey(source, origin)) return false;
    }

    const DeclNode* declaration = call ? nullptr : static_cast<IdentifierExpr*>(root)->resolvedDecl;
    // Behind an unbound member of an input or of a file-scope struct is the
    // input or the uniform; behind one of a variable there is nothing.
    bool external = !call, opaque = false, complete = true;
    if (declaration && declaration->kind == DeclKind::Parameter)
    {
        const auto* param = static_cast<const ParamDecl*>(declaration);
        external = param->storage != StorageQualifier::Out && !valueStructParams_.count(param);
    }
    else if (declaration && !globalDeclarations_.count(declaration))
    {
        external = false;
        // A variable that still stands for another value as a whole.
        const auto whole = nameToValue_.find(static_cast<IdentifierExpr*>(root)->name);
        if (whole != nameToValue_.end() && whole->second != InvalidIRValue)
            for (const auto& param : currentFunction_->parameters)
                opaque |= param.valueId == whole->second;
    }

    const std::function<std::unique_ptr<ExprNode>(ExprNode*)> clone = [&](ExprNode* expr) {
        std::unique_ptr<ExprNode> result;
        if (expr->kind == ExprKind::Identifier)
        {
            auto* id = static_cast<IdentifierExpr*>(expr);
            auto copy = std::make_unique<IdentifierExpr>(id->loc, id->name);
            copy->resolvedDecl = id->resolvedDecl;
            result = std::move(copy);
        }
        else
        {
            auto* member = static_cast<MemberAccessExpr*>(expr);
            result = std::make_unique<MemberAccessExpr>(member->loc, clone(member->object.get()), member->member);
        }
        result->resolvedType = expr->resolvedType;
        return result;
    };
    const std::function<void(TypeNode*, const std::string&, const std::function<std::unique_ptr<ExprNode>()>&)> read =
        [&](TypeNode* t, const std::string& path, const std::function<std::unique_ptr<ExprNode>()>& object) {
            for (const auto& field : *getStructFields(t))
            {
                const std::string leaf = path + "." + field.name;
                const auto member = [&]() -> std::unique_ptr<ExprNode> {
                    auto access = std::make_unique<MemberAccessExpr>(source->loc, object(), field.name);
                    access->resolvedType = field.type;
                    return access;
                };
                if (getStructFields(field.type.get()))
                {
                    read(field.type.get(), leaf, member);
                    continue;
                }
                const auto bound = nameToValue_.find(origin + leaf);
                IRValueID value = InvalidIRValue;
                if (bound != nameToValue_.end())
                    value = undefinedFieldBases_.count(bound->second) ? InvalidIRValue : bound->second;
                else if (external)
                    value = buildExpr(member().get());
                else if (opaque)
                    complete = false;
                leaves.emplace_back(leaf, value);
            }
        };
    read(type, "", [&] { return clone(source); });
    if (call)
        for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
            if (it->first == origin || it->first.compare(0, origin.size() + 1, origin + ".") == 0)
                it = nameToValue_.erase(it);
            else ++it;
    return complete;
}

// Give every member of the struct variable `destination` a value; one
// without a value is as after a declaration without an initialiser.
void IRBuilder::installStructLeaves(const std::string& destination, TypeNode* type, const StructLeafBindings& leaves)
{
    // The name itself keeps its binding: the same one on every path.
    for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
        if (it->first.compare(0, destination.size() + 1, destination + ".") == 0)
            it = nameToValue_.erase(it);
        else ++it;
    bindUndefinedLeaves(destination, type);
    for (const auto& leaf : leaves)
        if (leaf.second != InvalidIRValue) nameToValue_[destination + leaf.first] = leaf.second;
}

void IRBuilder::bindUndefinedLeaves(const std::string& destination, TypeNode* type)
{
    for (const auto& field : *getStructFields(type))
    {
        const std::string name = destination + "." + field.name;
        if (getStructFields(field.type.get()))
            bindUndefinedLeaves(name, field.type.get());
        else if (field.type->vectorSize > 1)
        {
            const IRValueID base = currentFunction_->allocateValueId();
            nameToValue_[name] = base;
            undefinedFieldBases_.insert(base);
        }
    }
}

// `a = b;`, `a = f(x);` and `a = b = c;` on whole structs.  A struct has no
// value of its own here, only its members have; assigning the missing whole
// value left every member as it was, without a message.  Returns false for
// anything else.
bool IRBuilder::assignStructValue(BinaryExpr* expr)
{
    TypeNode* type = expr->left->resolvedType.get();
    if (!hasPlainLeaves(type)) return false;
    std::vector<ExprNode*> targets{expr->left.get()};
    ExprNode* source = expr->right.get();
    while (source && source->kind == ExprKind::Binary && static_cast<BinaryExpr*>(source)->op == BinaryOp::Assign)
    {
        targets.push_back(static_cast<BinaryExpr*>(source)->left.get());
        source = static_cast<BinaryExpr*>(source)->right.get();
    }
    // A helper is also built alone, without its arguments; its real build is
    // at each call.  Only that one may refuse.
    const bool alone = !currentFunction_->isEntryPoint && inlineStack_.empty();
    const auto refuse = [&](const std::string& why) {
        if (!alone) error(expr->loc, "assignment to a whole struct " + why +
                          " (struct-value-assignment), refusing rather than dropping the write");
        return true;
    };
    if (expr != statementExpr_) return refuse("is only supported as a statement");
    if (!source) return false;
    std::vector<std::string> names;
    for (ExprNode* target : targets)
    {
        std::string name;
        if (!storageKey(target, name)) return refuse("needs a named variable or member");
        names.push_back(name);
    }
    StructLeafBindings leaves;
    if (!readStructLeaves(type, source, leaves))
        return refuse("needs a struct variable, a member, or a call that returns one local struct as its value");
    if (hasErrors()) return true;
    for (size_t i = names.size(); i-- > 0; )
    {
        installStructLeaves(names[i], type, leaves);
        // A copy into an `out` struct writes all of it: a member the source
        // never got is 0 there and takes its index (measured).  Between
        // variables it stays unwritten.
        ExprNode* root = targets[i];
        while (root->kind == ExprKind::MemberAccess) root = static_cast<MemberAccessExpr*>(root)->object.get();
        if (root->kind != ExprKind::Identifier) continue;
        const DeclNode* declaration = static_cast<IdentifierExpr*>(root)->resolvedDecl;
        if (!declaration || declaration->kind != DeclKind::Parameter ||
            !deferredOutStructs_.count(static_cast<const ParamDecl*>(declaration)))
            continue;
        const std::function<void(TypeNode*, const std::string&)> fill = [&](TypeNode* t, const std::string& path) {
            for (const auto& field : *getStructFields(t))
            {
                const std::string name = path + "." + field.name;
                if (getStructFields(field.type.get()))
                {
                    fill(field.type.get(), name);
                    continue;
                }
                const auto bound = nameToValue_.find(name);
                if (bound != nameToValue_.end() && !undefinedFieldBases_.count(bound->second)) continue;
                const IRTypeInfo leaf = getIRType(field.type.get());
                nameToValue_[name] = leaf.isVector()
                    ? createConstant(leaf, std::vector<float>(static_cast<size_t>(leaf.componentCount()), 0.0f))
                    : createConstant(0.0f);
            }
        };
        fill(type, names[i]);
    }
    for (auto it = targets.rbegin(); it != targets.rend(); ++it) emitEntryStructOutputs(*it);
    return true;
}

// Store the written members of every `out` struct parameter, in declaration
// order, where the entry function ends.  Until then the parameter is a local
// struct: a store at each assignment lost component writes and the value of
// the path that did not assign.
void IRBuilder::storeOutStructs(const SourceLocation& loc)
{
    if (!currentFunctionDecl_ || !currentFunction_->isEntryPoint || !inlineStack_.empty()) return;
    for (const auto& param : currentFunctionDecl_->parameters)
    {
        if (!param || !deferredOutStructs_.count(param.get())) continue;
        const std::function<void(TypeNode*, const std::string&)> store = [&](TypeNode* type, const std::string& path) {
            for (const auto& field : *getStructFields(type))
            {
                const std::string name = path.empty() ? field.name : path + "." + field.name;
                if (getStructFields(field.type.get()))
                {
                    store(field.type.get(), name);
                    continue;
                }
                const auto value = nameToValue_.find(param->name + "." + name);
                if (field.semantic.isEmpty() || value == nameToValue_.end() ||
                    undefinedFieldBases_.count(value->second))
                    continue;
                auto output = std::make_unique<IRInstruction>(IROp::StoreOutput, InvalidIRValue,
                                                              getIRType(field.type.get()));
                output->addOperand(value->second);
                output->semanticName = field.semantic.name;
                output->rawSemanticName = field.semantic.rawName;
                output->bracketText = field.semantic.bracket;
                output->inferredSemantic = field.semantic.inferred;
                output->semanticIndex = field.semantic.index;
                output->fieldName = name;
                output->structParamName = param->name;
                output->loc = loc;
                currentBlock_->addInstruction(std::move(output));
            }
        };
        store(param->type.get(), "");
    }
}

bool IRBuilder::copyArrayAggregate(const std::string& destination, ExprNode* source, TypeNode* type)
{
    // The standalone helper IR has no caller element bindings. Its body is
    // rebuilt at each inline call with those bindings installed below.
    if (!currentFunction_->isEntryPoint && inlineStack_.empty()) return false;
    auto hasArray = [&](auto& self, TypeNode* t) -> bool {
        if (!t) return false;
        if (getIRType(t).isArray()) return true;
        if (const auto* fields = getStructFields(t))
            for (const auto& field : *fields)
                if (self(self, field.type.get())) return true;
        return false;
    };
    if (!getStructFields(type) || !hasArray(hasArray, type)) return false;
    std::string origin;
    // An assignment expression denotes its newly assigned destination.
    while (source && source->kind == ExprKind::Binary &&
           static_cast<BinaryExpr*>(source)->op == BinaryOp::Assign)
        source = static_cast<BinaryExpr*>(source)->left.get();
    const auto call = structCallNames_.find(source);
    if (call != structCallNames_.end())
        origin = call->second;
    else if (!source || !storageKey(source, origin))
    {
        error("array-bearing struct copy requires a tracked source (member-array-storage)");
        return true;
    }
    const auto arrays = localArrayValues_;
    const auto names = nameToValue_;
    auto copy = [&](auto& self, TypeNode* t, const std::string& from, const std::string& to) -> void {
        const auto ir = getIRType(t);
        if (ir.isArray())
        {
            const auto found = arrays.find(from);
            if (found == arrays.end())
                error("array-bearing struct copy requires tracked elements (member-array-storage)");
            else localArrayValues_[to] = found->second;
            return;
        }
        if (const auto* fields = getStructFields(t))
        {
            for (const auto& field : *fields)
                if (field.type) self(self, field.type.get(), from + "." + field.name, to + "." + field.name);
            return;
        }
        // An absent source leaf must not leave an older destination value.
        for (auto it = nameToValue_.begin(); it != nameToValue_.end(); )
            if (it->first == to || it->first.compare(0, to.size() + 1, to + ".") == 0)
                it = nameToValue_.erase(it);
            else ++it;
        for (const auto& entry : names)
            if (entry.first == from || entry.first.compare(0, from.size() + 1, from + ".") == 0)
                nameToValue_[to + entry.first.substr(from.size())] = entry.second;
    };
    copy(copy, type, origin, destination);
    return true;
}

// A helper is also built alone, without its arguments, and that build is never
// lowered: its real build is at each call.  There an index that comes from a
// parameter is not known yet, nor is a static that a caller changes; only the
// build at the call may refuse an index.  Until then what it selects is
// undefined, and never a constant that a later check would take for real.
bool IRBuilder::buildsHelperAlone() const
{
    return !currentFunction_->isEntryPoint && inlineStack_.empty();
}

bool IRBuilder::resolveTrackedArrayElement(IndexExpr* expr, std::string& key, int32_t& index)
{
    const auto type = getExprType(expr->array.get());
    if (!type.isArray() || !storageKey(expr->array.get(), key))
    {
        // `q[i][0]`: which row it is, is known at the call.
        if (type.isArray() && buildsHelperAlone() && expr->array->kind == ExprKind::Index)
        {
            key.clear();
            index = kUnknownElement;
            return buildExpr(expr->index.get()) != InvalidIRValue;
        }
        error(expr->loc, "member-array storage path is not supported (member-array-storage)");
        return false;
    }
    auto found = localArrayValues_.find(key);
    if (found == localArrayValues_.end())
    {
        // Preserve file-scope promotion. A scoped declaration initializes
        // its own array map, so it cannot inherit a global's element values.
        const auto* global = module_->findGlobal(key);
        // The global's own id as the name's binding is the module-level
        // placeholder a mutable static carries into the first function
        // built, not a scoped shadow: a helper writing `g[0]` of a static
        // array must still reach the global (initialiser_side_effect_array).
        const auto bound = nameToValue_.find(key);
        const bool shadowed = bound != nameToValue_.end() && global &&
                              bound->second != global->valueId;
        if (global && global->type.isArray() && !shadowed)
            found = localArrayValues_.emplace(key,
                std::vector<IRValueID>(static_cast<size_t>(type.arraySize), InvalidIRValue)).first;
    }
    // An array parameter, or an array member of a struct parameter, has
    // elements only in the build at a call.
    const ExprNode* root = expr->array.get();
    while (root->kind == ExprKind::MemberAccess) root = static_cast<const MemberAccessExpr*>(root)->object.get();
    if (found == localArrayValues_.end() && buildsHelperAlone() && root->kind == ExprKind::Identifier)
    {
        const auto* declared = static_cast<const IdentifierExpr*>(root)->resolvedDecl;
        if (declared && (declared->kind == DeclKind::Parameter ||
                         (globalDeclarations_.count(declared) && staticStructs_.count(declared->name))))
        {
            index = kUnknownElement;
            return buildExpr(expr->index.get()) != InvalidIRValue;
        }
    }
    if (found == localArrayValues_.end())
    {
        error(expr->loc, "member-array storage is not tracked (member-array-storage)");
        return false;
    }
    const IRValueID selector = buildExpr(expr->index.get());
    if (selector == InvalidIRValue) return false;
    const char* refusal = nullptr;
    if (!extractIntScalar(*currentFunction_, selector, index))
    {
        auto* constant = dynamic_cast<IRConstant*>(currentFunction_->getValue(selector));
        std::vector<float> components;
        if (!constant || !constant->type.isScalar() ||
            !extractFloatComponents(*currentFunction_, selector, components) || components.size() != 1)
            refusal = "member-array store requires a constant index (member-array-storage)";
        else
        {
            const double truncated = std::trunc(static_cast<double>(components[0]));
            index = std::isfinite(truncated) && truncated >= 0 && truncated < type.arraySize
                ? static_cast<int32_t>(truncated) : -1;
        }
    }
    if (!refusal && (index < 0 || index >= type.arraySize))
        refusal = "member-array index outside OUR supported range (member-array-storage; the established compiler accepts measured forwarding cases)";
    if (!refusal) return true;
    if (!buildsHelperAlone())
    {
        error(expr->loc, refusal);
        return false;
    }
    index = kUnknownElement;
    return true;
}

// In the build of a helper alone: a write to the row `q[i]`, whose index is not
// known yet, can have changed any row of q.
void IRBuilder::forgetRows(ExprNode* row)
{
    TypeNode* element = row->resolvedType.get();
    while (element->isArray()) element = element->elementType.get();
    ExprNode* array = row;
    std::string name;
    while (array->kind == ExprKind::Index)
    {
        array = static_cast<IndexExpr*>(array)->array.get();
        if (storageKey(array, name)) break;
    }
    if (name.empty()) return;
    for (auto& [key, values] : localArrayValues_)
        if (key.compare(0, name.size() + 1, name + "[") == 0)
            for (IRValueID& value : values)
                value = emitInstruction(IROp::Undef, getIRType(element), {}, row->loc);
}

// A write to an element that is not known yet can have changed any of them.
void IRBuilder::writeTrackedArrayElement(IndexExpr* expr, const std::string& key, int32_t index, IRValueID value)
{
    if (index != kUnknownElement)
    {
        localArrayValues_.at(key)[static_cast<size_t>(index)] = value;
        return;
    }
    if (key.empty())
    {
        forgetRows(expr->array.get());
        return;
    }
    const auto elements = localArrayValues_.find(key);
    if (elements == localArrayValues_.end()) return;
    for (IRValueID& element : elements->second)
        element = emitInstruction(IROp::Undef, getExprType(expr), {}, expr->loc);
}

IRValueID IRBuilder::readTrackedArrayElement(IndexExpr* expr, const std::string& key, int32_t index)
{
    if (index == kUnknownElement) return emitInstruction(IROp::Undef, getExprType(expr), {}, expr->loc);
    const IRValueID value = localArrayValues_.at(key)[static_cast<size_t>(index)];
    if (value != InvalidIRValue) return value;
    ExprNode* root = expr->array.get();
    while (root->kind == ExprKind::MemberAccess)
        root = static_cast<MemberAccessExpr*>(root)->object.get();
    const auto* global = module_->findGlobal(key);
    if (!global || (uniformElementPath(expr->array.get()).empty() &&
                    (root->kind != ExprKind::Identifier ||
                     !globalDeclarations_.count(static_cast<IdentifierExpr*>(root)->resolvedDecl))))
        return InvalidIRValue;
    // A promoted global's untouched elements still come from the uniform.
    // Compound assignment must use this value, never an undefined local.
    return loadUniformElement(*global, index, expr->loc);
}

IRValueID IRBuilder::loadUniformElement(const IRGlobal& array, int index, SourceLocation loc)
{
    IRTypeInfo type = array.type;
    type.arraySize = 0;
    const IRValueID id = currentFunction_->allocateValueId();
    auto load = std::make_unique<IRInstruction>(IROp::LoadUniform, id, type);
    load->targetName = array.name;
    load->uniformSource = array.valueId;
    load->componentIndex = index;
    load->arrayIndexKind = IRInstruction::ArrayIndexKind::Constant;
    load->loc = loc;
    currentBlock_->addInstruction(std::move(load));
    return id;
}

namespace
{

// Whether a statement or an expression assigns to a variable, or to a part of it.
template <typename Node>
bool writesIn(const Node* code, const DeclNode* variable)
{
    const auto isPart = [&](const ExprNode* e) {
        while (e && (e->kind == ExprKind::Index || e->kind == ExprKind::MemberAccess))
            e = e->kind == ExprKind::Index ? static_cast<const IndexExpr*>(e)->array.get()
                                           : static_cast<const MemberAccessExpr*>(e)->object.get();
        return e && e->kind == ExprKind::Identifier && static_cast<const IdentifierExpr*>(e)->resolvedDecl == variable;
    };
    bool found = false;
    walkExpressions(code, [&](const ExprNode& e) {
        if (e.kind == ExprKind::Binary)
        {
            const auto& binary = static_cast<const BinaryExpr&>(e);
            if (TypeOperations::isAssignmentOp(binary.op)) found = found || isPart(binary.left.get());
        }
        else if (e.kind == ExprKind::Unary)
        {
            const auto& unary = static_cast<const UnaryExpr&>(e);
            if (unary.op == UnaryOp::PreIncrement || unary.op == UnaryOp::PreDecrement ||
                unary.op == UnaryOp::PostIncrement || unary.op == UnaryOp::PostDecrement)
                found = found || isPart(unary.operand.get());
        }
        else if (e.kind == ExprKind::Call)
        {
            const auto& call = static_cast<const CallExpr&>(e);
            const auto* callee = call.resolvedFunction && call.resolvedFunction->kind == DeclKind::Function
                ? static_cast<const FunctionDecl*>(call.resolvedFunction) : nullptr;
            // These builtin functions write to every argument but the first.
            const bool writes = !callee && (call.functionName == "sincos" || call.functionName == "modf" ||
                                            call.functionName == "frexp");
            for (size_t i = 0; i < call.arguments.size(); ++i)
            {
                const bool out = callee ? i < callee->parameters.size() &&
                                              (callee->parameters[i]->storage == StorageQualifier::Out ||
                                               callee->parameters[i]->storage == StorageQualifier::InOut)
                                        : writes && i > 0;
                found = found || (out && isPart(call.arguments[i].get()));
            }
        }
    });
    return found;
}

bool writesTo(const StmtNode* code, const DeclNode* variable) { return writesIn(code, variable); }
bool writesTo(const ExprNode* code, const DeclNode* variable) { return writesIn(code, variable); }

} // namespace

// A parameter that stands for a uniform array, in a helper that writes to it:
// it gets elements of its own, which start with the uniform's.  The writes were
// lost, because every read went to the uniform.
void IRBuilder::ownUniformElements(ParamDecl* param)
{
    auto name = std::make_unique<IdentifierExpr>(param->loc, param->name);
    name->resolvedDecl = param;
    name->resolvedType = param->type;
    std::unique_ptr<ExprNode> array = std::move(name);
    std::vector<IRValueID> values;
    for (int i = 0; i < param->type->arraySize; ++i)
    {
        auto number = std::make_unique<LiteralExpr>(param->loc, static_cast<int64_t>(i));
        number->resolvedType = TypeNode::makeInt();
        IndexExpr element(param->loc, std::move(array), std::move(number));
        element.resolvedType = param->type->elementType;
        values.push_back(buildExpr(&element));
        array = std::move(element.array);
    }
    scope_.uniformElements[param->name] = {values, nameToValue_[param->name]};
    localArrayValues_[param->name] = std::move(values);
}

bool IRBuilder::ScopeState::uniformElementsKept(const std::string& name) const
{
    const auto start = uniformElements.find(name);
    const auto bound = names.find(name);
    const auto now = arrays.find(name);
    return start != uniformElements.end() && bound != names.end() && bound->second == start->second.second &&
           now != arrays.end() && now->second == start->second.first;
}

bool IRBuilder::ScopeState::uniformElementsChanged(const std::string& name) const
{
    const auto start = uniformElements.find(name);
    const auto bound = names.find(name);
    return start != uniformElements.end() && bound != names.end() && bound->second == start->second.second &&
           !uniformElementsKept(name);
}

// Whether this is the name of a helper's parameter that stands for a file-scope
// uniform array.  Its tracked elements are empty and are not its values.
bool IRBuilder::aliasesUniformArray(const ExprNode* array) const
{
    if (array->kind != ExprKind::Identifier) return false;
    const std::string& name = static_cast<const IdentifierExpr*>(array)->name;
    const auto alias = scope_.uniformArrayAliases.find(name);
    const auto bound = nameToValue_.find(name);
    return alias != scope_.uniformArrayAliases.end() && bound != nameToValue_.end() &&
           bound->second == alias->second.second && !scope_.uniformElementsChanged(name);
}

// The name of the uniform behind an array member of a uniform struct: s.q, s.i.q,
// z[1].q.  Every such member of a file-scope struct or of an entry parameter is a
// uniform of its own, named by its path.  Empty for any other variable, whatever
// its name, and for a run-time element.
std::string IRBuilder::uniformMemberArray(ExprNode* array)
{
    std::string path;
    ExprNode* at = array;
    while (at->kind == ExprKind::MemberAccess && !static_cast<MemberAccessExpr*>(at)->isSwizzle) {
        auto* member = static_cast<MemberAccessExpr*>(at);
        path = "." + member->member + path;
        at = member->object.get();
    }
    if (path.empty()) return {};
    const ExprNode* named = at->kind == ExprKind::Index ? static_cast<IndexExpr*>(at)->array.get() : at;
    if (named->kind != ExprKind::Identifier) return {};
    const auto* root = static_cast<const IdentifierExpr*>(named);
    if (root->resolvedDecl && root->resolvedDecl->kind == DeclKind::Parameter &&
        flattenedUniformStructParams_.count(root->name)) {
        const std::string name = root->name + path;
        const auto bound = nameToValue_.find(name);
        if (at->kind != ExprKind::Identifier || bound == nameToValue_.end() ||
            (localArrayValues_.count(name) && !scope_.uniformElementsKept(name))) return {};
        for (const auto& parameter : currentFunction_->parameters)
            if (parameter.valueId == bound->second && parameter.storage == StorageQualifier::Uniform &&
                parameter.type.isArray()) return name;
        return {};
    }
    if (!globalDeclarations_.count(root->resolvedDecl)) return {};
    if (at->kind == ExprKind::Index) {
        auto* element = static_cast<IndexExpr*>(at);
        int64_t index = 0;
        std::string why;
        if (evaluateIntegralIndex(element->index.get(), index, why) != IndexEval::Constant) {
            // The counter of an unrolled loop is a number in the IR only.
            int32_t known = 0;
            if (exprHasSideEffects(element->index.get()) ||
                !extractIntScalar(*currentFunction_, buildExpr(element->index.get()), known)) return {};
            index = known;
        }
        path = "[" + std::to_string(index) + "]" + path;
    }
    IRGlobal* global = module_->findGlobal(root->name + path);
    if (!global || global->storage != StorageQualifier::Uniform || !global->type.isArray()) return {};
    // A store has given the member another value.
    const auto bound = nameToValue_.find(global->name);
    if (localArrayValues_.count(global->name) ||
        (bound != nameToValue_.end() && bound->second != global->valueId)) return {};
    return global->name;
}

IRValueID IRBuilder::buildIndexExpr(IndexExpr* expr)
{
    // `f(x).q[i]`: the call once, then an element of the array it returned.
    KeptStructCalls kept(*this);
    // Not for a component of a vector or matrix: that builds the call itself.
    if (ExprNode* call = kept.memberOf(expr->array.get());
        call && getExprType(expr->array.get()).isArray() && !structCallNames_.count(call))
    {
        kept.build(call);
        if (buildsHelperAlone())
        {
            // The elements are known in the build at a call.
            buildExpr(expr->index.get());
            return emitInstruction(IROp::Undef, getExprType(expr), {}, expr->loc);
        }
    }
    const std::string memberArray = uniformMemberArray(expr->array.get());
    // A helper parameter that aliases a file-scope uniform array is read
    // from the global below, never from the element values the inliner
    // copied for array arguments (a uniform array has none to copy).
    const bool uniformAlias = !memberArray.empty() || aliasesUniformArray(expr->array.get()) ||
        (expr->array->kind == ExprKind::Identifier &&
         scope_.uniformElementsKept(static_cast<const IdentifierExpr*>(expr->array.get())->name));
    std::string trackedKey;
    if (!uniformAlias && getExprType(expr->array.get()).isArray() &&
        storageKey(expr->array.get(), trackedKey) && localArrayValues_.count(trackedKey))
    {
        const IRGlobal* global = module_->findGlobal(trackedKey);
        // Entry setup seeds initialized mutable static arrays by element,
        // even after a preceding function has cleared their name bindings.
        // Read that tracked state using the once-built IR selector: an
        // unrolled induction variable is constant here, though its AST is
        // still an identifier. Preserve writes instead of refolding the
        // initializer, and require global declaration provenance so a local
        // shadow cannot acquire this path through its spelling alone.
        const bool initializedStatic = global && global->declaredStatic &&
            global->storage == StorageQualifier::Static && !global->type.isMatrix() &&
            (!global->initialValue.empty() || !global->initialIntValues.empty()) &&
            expr->array->kind == ExprKind::Identifier &&
            globalDeclarations_.count(static_cast<IdentifierExpr*>(expr->array.get())->resolvedDecl);
        // A written member array of a uniform struct, s.q, keeps its elements
        // across a call, but not the binding of its name.
        const bool writtenMember = expr->array->kind == ExprKind::MemberAccess;
        if (nameToValue_.count(trackedKey) || !global || initializedStatic || writtenMember)
        {
            int32_t index = 0;
            if (!resolveTrackedArrayElement(expr, trackedKey, index)) return InvalidIRValue;
            return readTrackedArrayElement(expr, trackedKey, index);
        }
    }
    // A UNIFORM ARRAY element is a LoadUniform that names how the element
    // was chosen (IRInstruction::arrayIndexKind), never a VecExtract: the
    // VecExtract lowering reads its selector as a LANE and falls back to
    // lane 0, which for an array base would silently read element 0 for
    // every index (constant-uniform-array-index).
    if (expr->array->kind == ExprKind::Identifier || !memberArray.empty())
    {
        IdentifierExpr memberName(expr->array->loc, memberArray);
        auto* ident = !memberArray.empty() ? &memberName : static_cast<IdentifierExpr*>(expr->array.get());

        // Provenance comes from the SCOPED binding first: an entry
        // PARAMETER array (`uniform float4 u_colors[4]` in the signature -
        // the SDK's usual spelling) is a name in nameToValue_, and it used
        // to fall through to the generic VecExtract below, which read one
        // LANE of the parameter as the element (the e88 miscompile).  A
        // parameter that shadows a global must not inherit the global's
        // shape either, so the binding table is consulted before findGlobal.
        // ANY scoped binding wins over a global of the same name.  A local
        // or a non-array parameter that shadows a global array is that
        // local or parameter - the first draft consulted the binding only
        // when it was itself a uniform-array parameter and otherwise fell
        // back to findGlobal, so `float4 u = p; return u[2];` under a
        // global `u[4]` read the GLOBAL's element (found in review: the
        // parent refused that shape, the draft accepted it wrongly).
        // A helper parameter aliasing a file-scope uniform array (see the
        // inliner's parameter binding) indexes that global.
        std::string lookupName = ident->name;
        bool aliased = false;
        {
            const auto alias = scope_.uniformArrayAliases.find(ident->name);
            const auto bound = nameToValue_.find(ident->name);
            if (alias != scope_.uniformArrayAliases.end() && bound != nameToValue_.end() &&
                bound->second == alias->second.second)
            {
                lookupName = alias->second.first;
                aliased = true;
            }
        }
        const IRParameter* arrayParam = nullptr;
        const bool nameIsBound = !aliased && nameToValue_.count(ident->name) != 0 &&
            (memberArray.empty() || !module_->findGlobal(memberArray) ||
             module_->findGlobal(memberArray)->valueId != nameToValue_[memberArray]);
        if (nameIsBound && currentFunction_)
        {
            const IRValueID boundId = nameToValue_[ident->name];
            for (const auto& p : currentFunction_->parameters)
            {
                if (p.valueId == boundId && p.type.isArray() &&
                    p.storage == StorageQualifier::Uniform)
                {
                    arrayParam = &p;
                    break;
                }
            }
        }
        IRGlobal* global = nameIsBound ? nullptr : module_->findGlobal(lookupName);
        if (global && !global->type.isArray())
            global = nullptr;

        // A file-scope array (implicitly uniform in Cg) that the program has
        // ASSIGNED is promoted to a value array by the store (user-function-inlining):
        // an element written earlier reads the written value, exactly as
        // the established compiler does (it lists the array as UNDEFINED params and
        // computes from the stores).  Before this, the store was dropped
        // and every read came from the uniform slot - a silent wrong
        // picture on both profiles (GpuBezierTessellation's B[10]).  An
        // element never written falls through to the uniform load below;
        // a run-time index over a written array is refused by name.
        // An alias stands for the uniform as it was at the call, before any
        // store; an array of this name can be the helper's own.
        if (global && !arrayParam && !aliased)
        {
            auto promoted = localArrayValues_.find(lookupName);
            if (promoted != localArrayValues_.end())
            {
                int64_t index = 0;
                std::string why;
                const IndexEval eval = evaluateIntegralIndex(expr->index.get(), index, why);
                if (eval == IndexEval::Invalid)
                {
                    error(expr->loc, why + " ('" + ident->name + "')");
                    return InvalidIRValue;
                }
                if (eval != IndexEval::Constant)
                {
                    error(expr->loc, "file-scope array '" + ident->name +
                                     "' is assigned at run time and read with a run-time index; refusing");
                    return InvalidIRValue;
                }
                if (index >= 0 && index < static_cast<int64_t>(promoted->second.size()) &&
                    promoted->second[static_cast<size_t>(index)] != InvalidIRValue)
                    return promoted->second[static_cast<size_t>(index)];
            }
        }

        if (arrayParam || global)
        {
            const std::string& arrayName = arrayParam ? arrayParam->name : global->name;
            const int64_t arrayCount = arrayParam ? arrayParam->type.arraySize
                                                  : global->type.arraySize;
            int64_t index = 0;
            std::string why;
            const IndexEval eval = evaluateIntegralIndex(expr->index.get(), index, why);
            if (eval == IndexEval::Invalid)
            {
                error(expr->loc, why + " ('" + arrayName + "')");
                return InvalidIRValue;
            }

            // The run-time index is built BEFORE the load's own id is
            // allocated, and the load's id is what is returned - a first
            // draft allocated the load first and returned "the last id",
            // which was the index expression's; the load then had no users,
            // was eliminated, and the shader returned the INDEX as its
            // colour with exit 0 (caught by fp_array_uniform_dynamic's
            // expectation of a refusal).
            IRValueID indexValue = InvalidIRValue;
            int elementIndex = 0;
            if (eval == IndexEval::Constant)
            {
                // Bounds are checked on the evaluated int64, before it is
                // narrowed, and out of range REFUSES - the established compiler does
                // (C1068 array index out of bounds) and a clamp would
                // silently read a different element.
                if (index < 0 || index >= arrayCount)
                {
                    if (buildsHelperAlone())
                        return emitInstruction(IROp::Undef, getExprType(expr), {}, expr->loc);
                    error(expr->loc, "array index " + std::to_string(index) +
                          " out of bounds for '" + arrayName + "[" +
                          std::to_string(arrayCount) + "]'");
                    return InvalidIRValue;
                }
                elementIndex = static_cast<int>(index);

                // A file-scope CONST array read at a constant index is its
                // element, folded here like a const scalar's read: there is
                // no uniform record behind a const, so a LoadUniform of it
                // refused in the lowering ("array index 0 out of bounds for
                // array uniform", `static const float k[3] = {...}`).
                // STATIC const only: a non-static `const` array is a uniform
                // with a default on the established compiler (it lists k[0..2] as
                // parameters), the separate t_528b9869 gap, and folding it
                // would drop those parameters silently.
                if (global && global->storage == StorageQualifier::Const && global->declaredStatic)
                {
                    const IRValueID folded = foldStaticConstArrayElement(*global, elementIndex);
                    if (folded != InvalidIRValue) return folded;
                }
            }
            else
            {
                indexValue = buildExpr(expr->index.get());
                if (indexValue == InvalidIRValue)
                    return InvalidIRValue;
                // A proven unrolled loop binds its induction variable to an
                // IR constant, although the AST still contains an identifier.
                // Evaluate the selector once (including any increment), then
                // use that bound integer for a static const array's element.
                // Non-static arrays retain their uniform records and loads.
                int32_t boundIndex = 0;
                if (global && global->storage == StorageQualifier::Const &&
                    global->declaredStatic &&
                    extractIntScalar(*currentFunction_, indexValue, boundIndex))
                {
                    if (boundIndex < 0 || boundIndex >= arrayCount)
                    {
                        if (buildsHelperAlone())
                            return emitInstruction(IROp::Undef, getExprType(expr), {}, expr->loc);
                        error(expr->loc, "array index " + std::to_string(boundIndex) +
                              " out of bounds for '" + arrayName + "[" +
                              std::to_string(arrayCount) + "]'");
                        return InvalidIRValue;
                    }
                    const IRValueID folded = foldStaticConstArrayElement(*global, boundIndex);
                    if (folded != InvalidIRValue) return folded;
                    error(expr->loc, "cannot fold static const array element (static-array-loop)");
                    return InvalidIRValue;
                }
                // A FLOAT or HALF index is int(index): the established compiler emits
                // the same address-register load for u[idx] and u[int(idx)]
                // with a float idx (float-array-index-conversion).  The cast is what the
                // lowering folds into the ARL (vertex) or, when the value
                // is a constant, into the element read on either profile.
                const IRTypeInfo indexType = getExprType(expr->index.get());
                if (indexType.baseType == IRType::Float32 ||
                    indexType.baseType == IRType::Float16)
                {
                    const IRValueID castId = currentFunction_->allocateValueId();
                    auto cast = std::make_unique<IRInstruction>(
                        IROp::FloatToInt, castId, IRTypeInfo::Int());
                    cast->addOperand(indexValue);
                    cast->loc = expr->index->loc;
                    currentBlock_->addInstruction(std::move(cast));
                    indexValue = castId;
                }
            }

            IRTypeInfo resultType = getExprType(expr);
            const IRValueID loadId = currentFunction_->allocateValueId();
            auto inst = std::make_unique<IRInstruction>(IROp::LoadUniform,
                loadId, resultType);
            inst->targetName = arrayName;
            inst->uniformSource = arrayParam ? arrayParam->valueId : global->valueId;
            if (eval == IndexEval::Constant)
            {
                inst->componentIndex = elementIndex;
                inst->arrayIndexKind = IRInstruction::ArrayIndexKind::Constant;
            }
            else
            {
                inst->addOperand(indexValue);
                inst->componentIndex = -1;
                inst->arrayIndexKind = IRInstruction::ArrayIndexKind::Dynamic;
            }
            currentBlock_->addInstruction(std::move(inst));
            return loadId;
        }

        auto localIt = localArrayValues_.find(ident->name);
        if (localIt != localArrayValues_.end())
        {
            IRValueID indexValue = buildExpr(expr->index.get());
            if (indexValue == InvalidIRValue)
                return InvalidIRValue;

            int32_t constIndex = 0;
            if (extractIntScalar(*currentFunction_, indexValue, constIndex))
            {
                if (constIndex >= 0 &&
                    constIndex < static_cast<int32_t>(localIt->second.size()))
                    return localIt->second[static_cast<size_t>(constIndex)];
                if (buildsHelperAlone())
                    return emitInstruction(IROp::Undef, getExprType(expr), {}, expr->loc);
                error(expr->loc, "array index out of bounds");
                return InvalidIRValue;
            }

            if (buildsHelperAlone())
                return emitInstruction(IROp::Undef, getExprType(expr), {}, expr->loc);
            error(expr->loc, "local array dynamic indexing is not supported by this profile");
            return InvalidIRValue;
        }
    }

    // Fallback: vector component extraction (e.g., vec.x, vec[i])
    IRValueID arrayValue = buildExpr(expr->array.get());
    IRValueID indexValue = buildExpr(expr->index.get());

    IRTypeInfo resultType = getExprType(expr);

    int32_t constIdx = 0;
    bool constantIndex = extractIntScalar(*currentFunction_, indexValue, constIdx);
    const IRTypeInfo aggregateType = getExprType(expr->array.get());
    auto* constantAggregate = dynamic_cast<IRConstant*>(currentFunction_->getValue(arrayValue));
    // Instruction results are not entries in the function's constant/value
    // table. The expression type also covers varying loads and local temps.
    if ((aggregateType.isVector() ||
        (constantAggregate && aggregateType.isMatrix())) && !constantIndex)
    {
        auto* index = dynamic_cast<IRConstant*>(currentFunction_->getValue(indexValue));
        std::vector<float> components;
        if (index && index->type.isScalar() &&
            extractFloatComponents(*currentFunction_, indexValue, components) &&
            components.size() == 1)
        {
            // The established compiler truncates the evaluated index once, for both
            // matrix rows and vector lanes: [1.9] selects 1, [-0.9] selects
            // 0, [1.7*1.2] selects 2. Check before integer conversion,
            // including nonfinite/overflowing values. Keep the aggregate's
            // payload untouched: integer lane extraction below stays exact.
            // Runtime vector operands use this same selector rule; matrix
            // normalization remains limited to constant matrix operands.
            const double element = std::trunc(static_cast<double>(components[0]));
            const int count = aggregateType.isMatrix()
                ? aggregateType.matrixRows : aggregateType.vectorSize;
            if (!std::isfinite(element) || element < 0 || element >= count)
            {
                if (buildsHelperAlone()) return emitInstruction(IROp::Undef, resultType, {}, expr->loc);
                error(expr->index->loc, aggregateType.isMatrix()
                    ? "matrix row index out of bounds" : "vector index out of bounds");
                return InvalidIRValue;
            }
            constIdx = static_cast<int32_t>(element);
            constantIndex = true;
            // VecExtract consumes indexValue, not constIdx. A float operand
            // would otherwise survive this check and still lower as lane 0.
            if (aggregateType.isVector())
                indexValue = createConstant(constIdx);
        }
    }
    // A RUN-TIME index into a VECTOR (not an array, not a matrix row) is
    // refused, as the established compiler does (C1011 "cannot index a non-array value",
    // measured on the established compiler 2026-09-25 for float, int and varying indices,
    // both profiles, and for m[0][s]; m[s] and a[s] are accepted there).
    // Accepting it lowered the VecExtract's selector as lane 0, so t[s]
    // silently returned t.x whatever s was.
    if (aggregateType.isVector() && !constantIndex && buildsHelperAlone())
        return emitInstruction(IROp::Undef, resultType, {}, expr->loc);
    if (aggregateType.isVector() && !constantIndex)
    {
        error(expr->loc, "cannot index a non-array value with a run-time index "
                         "(the established compiler refuses this too: C1011)");
        return InvalidIRValue;
    }
    // An int selector is checked here, a float one was above.  A component
    // that does not exist used to come out as one that does.
    const int parts = aggregateType.isMatrix() ? aggregateType.matrixRows
                    : aggregateType.isVector() ? aggregateType.vectorSize : 0;
    if (constantIndex && parts > 0 && !aggregateType.isArray() && (constIdx < 0 || constIdx >= parts))
    {
        if (buildsHelperAlone()) return emitInstruction(IROp::Undef, resultType, {}, expr->loc);
        error(expr->index->loc, aggregateType.isMatrix()
            ? "matrix row index out of bounds" : "vector index out of bounds");
        return InvalidIRValue;
    }
    if (constantIndex)
    {
        if (aggregateType.isMatrix())
        {
            const IRValueID row = constructedMatrixRow(arrayValue, constIdx, resultType);
            if (row != InvalidIRValue) return row;
        }
        const IRValueID stored = insertedLane(arrayValue, constIdx, resultType);
        if (stored != InvalidIRValue) return stored;
        // m[r][c] that was stored in a row whose other elements are not written yet.
        if (isMatrixRow(expr->array.get()) && holdsUnwritten(arrayValue))
        {
            const IRValueID number = constructedLane(arrayValue, constIdx, resultType);
            if (number != InvalidIRValue) return number;
        }
        if (constantAggregate && constantAggregate->type.isMatrix())
        {
            // Matrix constants are flat row-major payloads. M[r] selects a
            // complete vector, whereas the scalar fallback below selects one
            // component. Check signed bounds before converting to size_t.
            const int rows = constantAggregate->type.matrixRows;
            const int cols = constantAggregate->type.matrixCols;
            if (constIdx < 0 || constIdx >= rows)
            {
                error(expr->index->loc, "matrix row index out of bounds");
                return InvalidIRValue;
            }
            std::vector<float> components;
            if (cols <= 0 || resultType.isMatrix() ||
                resultType.componentCount() != cols ||
                !extractFloatComponents(*currentFunction_, arrayValue, components) ||
                components.size() != static_cast<size_t>(rows * cols) ||
                (!constantAggregate->intValues.empty() && constantAggregate->intValues.size() != components.size()))
            {
                error(expr->loc, "constant matrix row has an inconsistent payload");
                return InvalidIRValue;
            }
            const size_t begin = static_cast<size_t>(constIdx * cols);
            std::vector<float> row(components.begin() + begin,
                                   components.begin() + begin + cols);
            std::vector<int64_t> integers;
            if (!constantAggregate->intValues.empty())
                integers.assign(constantAggregate->intValues.begin() + begin,
                                constantAggregate->intValues.begin() + begin + cols);
            return createConstant(resultType, row, integers);
        }
    }
    if (constantIndex && constIdx >= 0)
    {
        IRValue* av = currentFunction_->getValue(arrayValue);
        if (auto* ac = dynamic_cast<IRConstant*>(av))
        {
            const size_t uIdx = static_cast<size_t>(constIdx);
            if (!ac->intValues.empty() && uIdx < ac->intValues.size())
            {
                const int64_t rawInt = ac->intValues[uIdx];
                switch (resultType.baseType)
                {
                case IRType::Int32:  return createConstant(static_cast<int32_t>(rawInt));
                case IRType::UInt32: return createConstant(static_cast<uint32_t>(rawInt));
                case IRType::Bool:   return createConstant(rawInt != 0);
                default: break;
                }
            }
            std::vector<float> comps;
            if (extractFloatComponents(*currentFunction_, arrayValue, comps) && uIdx < comps.size())
            {
                switch (resultType.baseType)
                {
                case IRType::Int32:  return createConstant(static_cast<int32_t>(comps[uIdx]));
                case IRType::UInt32: return createConstant(static_cast<uint32_t>(comps[uIdx]));
                case IRType::Bool:   return createConstant(comps[uIdx] != 0.0f);
                default:             return createConstant(resultType, comps[uIdx]);
                }
            }
        }
    }

    if (constantIndex && aggregateType.isVector() && !aggregateType.isArray() &&
        expr->array->kind == ExprKind::Constructor)
        if (const IRValueID part = constructedInteger(arrayValue, constIdx, resultType); part != InvalidIRValue)
            return part;
    if (constantIndex && aggregateType.isVector() && !aggregateType.isArray())
        if (const IRValueID part = constructedNumbers(expr->array.get(), arrayValue, {constIdx}, resultType);
            part != InvalidIRValue)
            return part;

    auto inst = std::make_unique<IRInstruction>(IROp::VecExtract,
        currentFunction_->allocateValueId(), resultType);
    inst->addOperand(arrayValue);
    inst->addOperand(indexValue);
    currentBlock_->addInstruction(std::move(inst));

    return currentFunction_->nextValueId - 1;
}

IRValueID IRBuilder::buildTernaryExpr(TernaryExpr* expr)
{
    IRValueID condValue = buildExpr(expr->condition.get());
    condValue = normalizeCondition(expr->condition.get(), condValue);
    IRValueID thenValue = buildExpr(expr->thenExpr.get());
    IRValueID elseValue = buildExpr(expr->elseExpr.get());

    IRTypeInfo resultType = getExprType(expr);
    if (isSmallInteger(expr))
    {
        // true ? (short)-1 : (unsigned short)0 is 65535.
        thenValue = smallIntegerConstant(expr->resolvedType.get(), thenValue, false);
        elseValue = smallIntegerConstant(expr->resolvedType.get(), elseValue, false);
    }
    else if ((resultType.isVector() ? resultType.elementType : resultType.baseType) == IRType::UInt32)
    {
        // The constant -1 is 4294967295 next to an unsigned int; a run-time
        // int keeps its number (measured).
        thenValue = constantToUnsigned(thenValue);
        elseValue = constantToUnsigned(elseValue);
    }
    // With a known condition and a known whole number the result is that number.
    if (resultType.isScalar() && resultType.arraySize == 0 &&
        (resultType.baseType == IRType::Int32 || resultType.baseType == IRType::UInt32))
        if (std::vector<double> condition; numberLanes(condValue, condition) && condition.size() == 1)
        {
            const IRValueID chosen = condition[0] != 0 ? thenValue : elseValue;
            const auto* number = dynamic_cast<const IRConstant*>(currentFunction_->getValue(chosen));
            // The number gets the type of the result: (true ? (unsigned short)5 : 0) is an int.
            if (number && std::holds_alternative<uint32_t>(number->value))
                return resultType.baseType == IRType::Int32
                    ? createConstant(static_cast<int32_t>(std::get<uint32_t>(number->value))) : chosen;
            if (number && std::holds_alternative<int32_t>(number->value))
                return resultType.baseType == IRType::UInt32
                    ? createConstant(static_cast<uint32_t>(std::get<int32_t>(number->value))) : chosen;
        }
    // c ? 1x : int2(3, -3) and c ? h : int2(2049, 2051) keep their numbers (measured).
    const auto scalarHalf = [](const ExprNode* arm) { return isNarrowExpr(arm) && !arm->resolvedType->isVector(); };
    if (armsAreFixed(expr) || (isNarrowExpr(expr) && !isFixedExpr(expr) &&
                               !(resultType.isVector() && (scalarHalf(expr->thenExpr.get()) || scalarHalf(expr->elseExpr.get())))))
    {
        thenValue = knownToNarrow(expr->thenExpr.get(), expr->elseExpr.get(), thenValue);
        elseValue = knownToNarrow(expr->elseExpr.get(), expr->thenExpr.get(), elseValue);
    }
    // x * (c ? 3.0 : 1.0): the numbers are limited to -2..2 for a fixed, not
    // rounded, also those of a ?: inside.  A vertex program does so only when
    // every number is known here, and there (d ? 3 : 1) inside a decimal ?: is a
    // run-time int, except in a division and beside the other arm of a ?:.
    // Known conditions are decided first: when one number is left it is rounded
    // as if it stood there alone (all measured).
    if (isNarrowExpr(expr) && resultType.isScalar() && !isNarrowExpr(expr->thenExpr.get()) && !isNarrowExpr(expr->elseExpr.get()))
    {
        const double most = isFixedExpr(expr) ? 2.0 : std::numeric_limits<double>::infinity();
        const auto number = [&](IRValueID id, double& out) {
            std::vector<double> lanes;
            if (!numberLanes(id, lanes) || lanes.size() != 1) return false;
            out = lanes[0];
            return true;
        };
        const auto selectOf = [&](const ExprNode* e, IRValueID id) -> const IRInstruction* {
            LaneSearch search;
            const IRInstruction* found = e->kind == ExprKind::Ternary ? definitionOf(id, search) : nullptr;
            return found && found->op == IROp::Select && found->operands.size() == 3 ? found : nullptr;
        };
        const auto known = [&](const auto& self, const ExprNode* e, IRValueID id) -> bool {
            double value = 0;
            if (number(id, value)) return true;
            const IRInstruction* select = selectOf(e, id);
            const TypeNode* type = e->resolvedType.get();
            if (!select || !type ||
                (!expr->limitsWholeArms && (type->baseType == BaseType::Int || type->baseType == BaseType::UInt))) return false;
            const auto* inner = static_cast<const TernaryExpr*>(e);
            double condition = 0;
            if (number(select->operands[0], condition))
                return condition != 0 ? self(self, inner->thenExpr.get(), select->operands[1])
                                      : self(self, inner->elseExpr.get(), select->operands[2]);
            return self(self, inner->thenExpr.get(), select->operands[1]) &&
                   self(self, inner->elseExpr.get(), select->operands[2]);
        };
        const auto limited = [&](const auto& self, const ExprNode* e, IRValueID id) -> IRValueID {
            double value = 0;
            if (number(id, value)) return createConstant(static_cast<float>(std::min(std::max(value, -most), most)));
            const IRInstruction* select = isFixedExpr(expr) ? selectOf(e, id) : nullptr;
            if (!select) return id;
            const auto* inner = static_cast<const TernaryExpr*>(e);
            const std::vector<IRValueID> operands = select->operands;
            const IRValueID a = self(self, inner->thenExpr.get(), operands[1]);
            const IRValueID b = self(self, inner->elseExpr.get(), operands[2]);
            return a == operands[1] && b == operands[2]
                ? id : emitInstruction(IROp::Select, IRTypeInfo::Float(), {operands[0], a, b}, e->loc);
        };
        double condition = 0;
        if (number(condValue, condition))
        {
            const ExprNode* chosen = condition != 0 ? expr->thenExpr.get() : expr->elseExpr.get();
            IRValueID& value = condition != 0 ? thenValue : elseValue;
            double alone = 0;
            if (number(value, alone))
                value = createConstant(static_cast<float>(narrowValue(expr->resolvedType->baseType, alone)));
            else if (module_->shaderStage == ShaderStage::Fragment || known(known, chosen, value))
                value = limited(limited, chosen, value);
            (condition != 0 ? elseValue : thenValue) = value;
        }
        else if (module_->shaderStage == ShaderStage::Fragment ||
            (known(known, expr->thenExpr.get(), thenValue) && known(known, expr->elseExpr.get(), elseValue)))
        {
            thenValue = limited(limited, expr->thenExpr.get(), thenValue);
            elseValue = limited(limited, expr->elseExpr.get(), elseValue);
        }
    }
    if (armsAreFixed(expr))
    {
        thenValue = constantToFixed(thenValue);
        elseValue = constantToFixed(elseValue);
    }

    // Match the fragment if-join's no-write path for a local declaration,
    // e.g. `float4 q; q = c ? value : q`. The established compiler emits the same
    // program as `if (c) q = value`. Do not turn arbitrary unresolved ids,
    // globals, parameters, or two undefined arms into initialized values.
    // Vertex no-write behavior remains unmeasured and keeps its refusal.
    if (module_->shaderStage == ShaderStage::Fragment &&
        (resultType.isScalar() || resultType.isVector()))
    {
        const auto isUnwrittenLocal = [&](IRValueID id) {
            if (id == InvalidIRValue || id >= IRModule::kGlobalIdBase)
                return false;
            for (const auto& binding : declToValue_)
            {
                if (binding.second != id || binding.first->kind != DeclKind::Variable)
                    continue;
                const auto* declaration = static_cast<const VarDecl*>(binding.first);
                if (!declaration->initializer) return true;
            }
            return false;
        };
        const bool thenUnwritten = isUnwrittenLocal(thenValue);
        const bool elseUnwritten = isUnwrittenLocal(elseValue);
        if (thenUnwritten != elseUnwritten &&
            thenValue != InvalidIRValue && elseValue != InvalidIRValue)
        {
            const int count = std::max(1, resultType.componentCount());
            const auto zero = createConstant(resultType,
                std::vector<float>(static_cast<size_t>(count), 0.0f),
                std::vector<int64_t>(static_cast<size_t>(count), 0));
            (thenUnwritten ? thenValue : elseValue) = zero;
        }
    }

    auto inst = std::make_unique<IRInstruction>(IROp::Select,
        currentFunction_->allocateValueId(), resultType);
    inst->addOperand(condValue);
    inst->addOperand(thenValue);
    inst->addOperand(elseValue);
    currentBlock_->addInstruction(std::move(inst));

    return currentFunction_->nextValueId - 1;
}

IRValueID IRBuilder::emitVectorNarrowing(const IRTypeInfo& sourceType,
                                        const IRTypeInfo& targetType,
                                        IRValueID operandValue,
                                        SourceLocation loc,
                                        std::optional<BaseType> baseTypeOverride)
{
    const int tgtWidth = targetType.isVector() ? targetType.vectorSize : (targetType.isScalar() ? 1 : 0);
    if (tgtWidth <= 0 || tgtWidth > 4)
        return InvalidIRValue;

    if ((targetType.isVector() ? targetType.elementType : targetType.baseType) == IRType::Bool &&
        sourceType.elementType != IRType::Bool)
    {
        IRTypeInfo numericType = targetType;
        if (tgtWidth == 1) numericType.baseType = sourceType.elementType;
        numericType.elementType = sourceType.elementType;
        IRValueID narrowed = emitVectorNarrowing(sourceType, numericType, operandValue, loc);
        return emitNumericToBool(numericType, targetType, narrowed, loc);
    }

    BaseType targetBase = BaseType::Float;
    if (baseTypeOverride.has_value())
    {
        targetBase = *baseTypeOverride;
    }
    else
    {
        switch (targetType.elementType)
        {
        case IRType::Bool:    targetBase = BaseType::Bool; break;
        case IRType::Int32:   targetBase = BaseType::Int; break;
        case IRType::UInt32:  targetBase = BaseType::UInt; break;
        case IRType::Float16: targetBase = BaseType::Half; break;
        case IRType::Float32: targetBase = BaseType::Float; break;
        default: targetBase = BaseType::Float; break;
        }
    }

    // Try constant folding first
    IRValue* v = currentFunction_->getValue(operandValue);
    auto* c = v ? dynamic_cast<IRConstant*>(v) : nullptr;
    std::vector<float> objComps;
    if (c && extractFloatComponents(*currentFunction_, operandValue, objComps) &&
        objComps.size() >= static_cast<size_t>(tgtWidth))
    {
        std::vector<ConstEvalScalar> rawComponents;
        rawComponents.reserve(tgtWidth);
        for (size_t i = 0; i < static_cast<size_t>(tgtWidth); ++i)
        {
            if (!c->intValues.empty() && i < c->intValues.size())
            {
                if (c->type.elementType == IRType::Int32)
                    rawComponents.push_back(ConstEvalScalar::fromInt(c->intValues[i]));
                else if (c->type.elementType == IRType::UInt32)
                    rawComponents.push_back(ConstEvalScalar::fromUInt(static_cast<uint64_t>(c->intValues[i])));
                else if (c->type.elementType == IRType::Bool)
                    rawComponents.push_back(ConstEvalScalar::fromBool(c->intValues[i] != 0));
                else
                    rawComponents.push_back(ConstEvalScalar::fromFloat(objComps[i]));
            }
            else
            {
                rawComponents.push_back(ConstEvalScalar::fromFloat(objComps[i]));
            }
        }

        const bool isIntOrBoolTarget = (targetBase == BaseType::Int ||
                                        targetBase == BaseType::UInt ||
                                        targetBase == BaseType::Bool ||
                                        targetBase == BaseType::Short ||
                                        targetBase == BaseType::UShort ||
                                        targetBase == BaseType::Char ||
                                        targetBase == BaseType::UChar);

        std::vector<float> all;
        std::vector<int64_t> allInts;
        all.reserve(tgtWidth);
        if (isIntOrBoolTarget)
            allInts.reserve(tgtWidth);

        bool convertOk = true;
        for (size_t i = 0; i < static_cast<size_t>(tgtWidth); ++i)
        {
            ConstEvalScalar converted;
            if (!convertScalar(rawComponents[i], targetBase, converted))
            {
                convertOk = false;
                break;
            }
            all.push_back(static_cast<float>(converted.asDouble()));
            if (isIntOrBoolTarget)
                allInts.push_back(converted.asInt64());
        }

        if (convertOk)
        {
            if (tgtWidth == 1)
            {
                if (isIntOrBoolTarget && !allInts.empty())
                {
                    switch (targetType.baseType)
                    {
                    case IRType::Int32:  return createConstant(static_cast<int32_t>(allInts[0]));
                    case IRType::UInt32: return createConstant(static_cast<uint32_t>(allInts[0]));
                    case IRType::Bool:   return createConstant(allInts[0] != 0);
                    default: break;
                    }
                }
                return createConstant(targetType, all[0]);
            }
            return createConstant(targetType, all, allInts);
        }
    }

    static const char* const kNarrowSwizzles[] = { "", "x", "xy", "xyz", "xyzw" };
    IRTypeInfo narrowType;
    narrowType.elementType = sourceType.elementType;
    narrowType.vectorSize = tgtWidth;
    narrowType.matrixRows = 0;
    narrowType.matrixCols = 0;
    narrowType.arraySize = 0;
    switch (tgtWidth)
    {
    case 1: narrowType.baseType = sourceType.elementType; break;
    case 2: narrowType.baseType = IRType::Vec2; break;
    case 3: narrowType.baseType = IRType::Vec3; break;
    case 4: narrowType.baseType = IRType::Vec4; break;
    default: narrowType.baseType = IRType::Vec4; break;
    }

    const IRValueID shuffleId = currentFunction_->allocateValueId();
    auto shuffleInst = std::make_unique<IRInstruction>(
        IROp::VecShuffle, shuffleId, narrowType);
    shuffleInst->addOperand(operandValue);
    shuffleInst->swizzleMask = IRUtils::encodeSwizzle(kNarrowSwizzles[tgtWidth]);
    shuffleInst->loc = loc;
    currentBlock_->addInstruction(std::move(shuffleInst));
    identityPrefixSwizzleBase_[shuffleId] = operandValue;

    if (sourceType.elementType == targetType.elementType)
        return shuffleId;

    IROp convOp = IROp::Bitcast;
    const IRType srcElem = sourceType.elementType;
    const IRType dstElem = targetType.elementType;

    if ((srcElem == IRType::Int32 || srcElem == IRType::UInt32 || srcElem == IRType::Bool) &&
        (dstElem == IRType::Float32 || dstElem == IRType::Float16))
    {
        convOp = IROp::IntToFloat;
    }
    else if ((srcElem == IRType::Float32 || srcElem == IRType::Float16) &&
             (dstElem == IRType::Int32 || dstElem == IRType::UInt32 || dstElem == IRType::Bool))
    {
        convOp = IROp::FloatToInt;
    }
    else if (srcElem == IRType::Float32 && dstElem == IRType::Float16)
    {
        convOp = IROp::FloatToHalf;
    }
    else if (srcElem == IRType::Float16 && dstElem == IRType::Float32)
    {
        convOp = IROp::HalfToFloat;
    }

    if (IRValueID folded = tryFoldUnaryOp(convOp, targetType, shuffleId);
        folded != InvalidIRValue)
    {
        return folded;
    }
    return emitUnaryOp(convOp, targetType, shuffleId);
}

IRValueID IRBuilder::emitMatrixNarrowing(const IRTypeInfo& sourceType,
                                        const IRTypeInfo& targetType,
                                        IRValueID operandValue,
                                        SourceLocation loc)
{
    static const char* const kNarrowSwizzles[] = { "", "x", "xy", "xyz", "xyzw" };
    const int r = targetType.matrixRows;
    const int c = targetType.matrixCols;
    const int C = sourceType.matrixCols;

    std::vector<IRValueID> rowValues;
    rowValues.reserve(r);

    for (int i = 0; i < r; ++i)
    {
        IRTypeInfo srcRowType;
        srcRowType.elementType = sourceType.elementType;
        srcRowType.vectorSize = C;
        srcRowType.matrixRows = 0;
        srcRowType.matrixCols = 0;
        srcRowType.arraySize = 0;
        switch (C)
        {
        case 1: srcRowType.baseType = sourceType.elementType; break;
        case 2: srcRowType.baseType = IRType::Vec2; break;
        case 3: srcRowType.baseType = IRType::Vec3; break;
        case 4: srcRowType.baseType = IRType::Vec4; break;
        default: srcRowType.baseType = IRType::Vec4; break;
        }

        const IRValueID constIdx = createConstant(static_cast<int32_t>(i));
        const IRValueID extractId = currentFunction_->allocateValueId();
        auto extractInst = std::make_unique<IRInstruction>(
            IROp::VecExtract, extractId, srcRowType);
        extractInst->addOperand(operandValue);
        extractInst->addOperand(constIdx);
        extractInst->loc = loc;
        currentBlock_->addInstruction(std::move(extractInst));
        IRValueID rowVal = extractId;

        if (c < C)
        {
            IRTypeInfo narrowRowType;
            narrowRowType.elementType = sourceType.elementType;
            narrowRowType.vectorSize = c;
            narrowRowType.matrixRows = 0;
            narrowRowType.matrixCols = 0;
            narrowRowType.arraySize = 0;
            switch (c)
            {
            case 1: narrowRowType.baseType = sourceType.elementType; break;
            case 2: narrowRowType.baseType = IRType::Vec2; break;
            case 3: narrowRowType.baseType = IRType::Vec3; break;
            case 4: narrowRowType.baseType = IRType::Vec4; break;
            default: narrowRowType.baseType = IRType::Vec4; break;
            }

            const IRValueID shuffleId = currentFunction_->allocateValueId();
            auto shuffleInst = std::make_unique<IRInstruction>(
                IROp::VecShuffle, shuffleId, narrowRowType);
            shuffleInst->addOperand(rowVal);
            shuffleInst->swizzleMask = IRUtils::encodeSwizzle(kNarrowSwizzles[c]);
            shuffleInst->loc = loc;
            currentBlock_->addInstruction(std::move(shuffleInst));
            identityPrefixSwizzleBase_[shuffleId] = rowVal;
            rowVal = shuffleId;
        }

        if (sourceType.elementType != targetType.elementType)
        {
            IRTypeInfo dstRowType;
            dstRowType.elementType = targetType.elementType;
            dstRowType.vectorSize = c;
            dstRowType.matrixRows = 0;
            dstRowType.matrixCols = 0;
            dstRowType.arraySize = 0;
            switch (c)
            {
            case 1: dstRowType.baseType = targetType.elementType; break;
            case 2: dstRowType.baseType = IRType::Vec2; break;
            case 3: dstRowType.baseType = IRType::Vec3; break;
            case 4: dstRowType.baseType = IRType::Vec4; break;
            default: dstRowType.baseType = IRType::Vec4; break;
            }

            if (targetType.elementType == IRType::Bool)
            {
                // A numeric bool cast tests nonzero, including fractional values.
                // Describe the narrowed row rather than its original width.
                IRTypeInfo sourceRowType = dstRowType;
                sourceRowType.elementType = sourceType.elementType;
                if (c == 1) sourceRowType.baseType = sourceType.elementType;
                rowVal = emitNumericToBool(sourceRowType, dstRowType, rowVal, loc);
                if (rowVal == InvalidIRValue) return InvalidIRValue;
                rowValues.push_back(rowVal);
                continue;
            }

            IROp convOp = IROp::Bitcast;
            if (sourceType.elementType == IRType::Float32 && targetType.elementType == IRType::Float16)
                convOp = IROp::FloatToHalf;
            else if (sourceType.elementType == IRType::Float16 && targetType.elementType == IRType::Float32)
                convOp = IROp::HalfToFloat;
            else if ((sourceType.elementType == IRType::Int32 || sourceType.elementType == IRType::UInt32 || sourceType.elementType == IRType::Bool) &&
                     (targetType.elementType == IRType::Float32 || targetType.elementType == IRType::Float16))
                convOp = IROp::IntToFloat;
            else if ((sourceType.elementType == IRType::Float32 || sourceType.elementType == IRType::Float16) &&
                     (targetType.elementType == IRType::Int32 || targetType.elementType == IRType::UInt32))
                convOp = IROp::FloatToInt;

            if (convOp != IROp::Bitcast)
            {
                if (IRValueID folded = tryFoldUnaryOp(convOp, dstRowType, rowVal);
                    folded != InvalidIRValue)
                {
                    rowVal = folded;
                }
                else
                {
                    rowVal = emitUnaryOp(convOp, dstRowType, rowVal);
                }
            }
        }

        rowValues.push_back(rowVal);
    }

    const IRValueID matId = currentFunction_->allocateValueId();
    auto matInst = std::make_unique<IRInstruction>(
        IROp::MatConstruct, matId, targetType);
    for (IRValueID rVal : rowValues)
        matInst->addOperand(rVal);
    matInst->loc = loc;
    currentBlock_->addInstruction(std::move(matInst));
    return matId;
}

// (unsigned int)-1 is 4294967295, and back.  A run-time number keeps its
// value: the hardware has it as a float (measured).  InvalidIRValue for any
// other pair of types.
IRValueID IRBuilder::changeSignedness(const IRTypeInfo& sourceType, const IRTypeInfo& targetType, IRValueID value)
{
    if (!sourceType.isScalar() || !targetType.isScalar() || sourceType.arraySize != 0 || targetType.arraySize != 0 ||
        !((sourceType.baseType == IRType::Int32 && targetType.baseType == IRType::UInt32) ||
          (sourceType.baseType == IRType::UInt32 && targetType.baseType == IRType::Int32)))
        return InvalidIRValue;
    const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(value));
    if (!constant) return value;
    const auto* i = std::get_if<int32_t>(&constant->value);
    const auto* u = std::get_if<uint32_t>(&constant->value);
    if (!i && !u) return InvalidIRValue;
    return targetType.baseType == IRType::UInt32 ? createConstant(i ? static_cast<uint32_t>(*i) : *u)
                                                 : createConstant(i ? *i : static_cast<int32_t>(*u));
}

// `float v = 1` keeps the whole number 1, so (int)v is that number, with all
// digits for a float and up to 2048 for a half.  An unsigned number that is no
// int gives the smallest int, a negative one wraps (measured).
IRValueID IRBuilder::wholeNumberInFloat(const IRTypeInfo& from, const IRTypeInfo& to, IRValueID value)
{
    if (!from.isScalar() || !to.isScalar() || from.arraySize != 0 || to.arraySize != 0 ||
        (from.baseType != IRType::Float32 && from.baseType != IRType::Float16) ||
        (to.baseType != IRType::Int32 && to.baseType != IRType::UInt32))
        return InvalidIRValue;
    uint32_t raw = 0;
    bool isUnsigned = false;
    if (!extractIntegerScalar(*currentFunction_, value, raw, isUnsigned)) return InvalidIRValue;
    const int64_t number = isUnsigned ? static_cast<int64_t>(raw) : static_cast<int32_t>(raw);
    const bool isFloat = from.baseType == IRType::Float32;
    if (!isFloat && std::abs(number) > 2048) return InvalidIRValue;
    if (to.baseType == IRType::Int32)
        return createConstant(number > std::numeric_limits<int32_t>::max() ? std::numeric_limits<int32_t>::min()
                                                                           : static_cast<int32_t>(number));
    return createConstant(raw);
}

static bool isWholeScalar(const IRTypeInfo& type)
{
    return type.isScalar() && type.arraySize == 0 && (type.baseType == IRType::Int32 || type.baseType == IRType::UInt32);
}

// The operand of a cast to float, (float)k or float(k), else null.
static const ExprNode* castToFloat(const ExprNode* expr)
{
    const auto isFloat = [](const TypeNode* type) {
        return type && type->baseType == BaseType::Float && type->vectorSize <= 1 && !type->isMatrix() && !type->isArray();
    };
    if (expr->kind == ExprKind::Cast)
    {
        const auto* cast = static_cast<const CastExpr*>(expr);
        return isFloat(cast->targetType.get()) ? cast->operand.get() : nullptr;
    }
    if (expr->kind != ExprKind::Constructor) return nullptr;
    const auto* made = static_cast<const ConstructorExpr*>(expr);
    return isFloat(made->constructedType.get()) && made->arguments.size() == 1 ? made->arguments[0].get() : nullptr;
}

IRValueID IRBuilder::buildCastExpr(CastExpr* expr)
{
    if (const int bound = expr->indexBound)
    {
        expr->indexBound = 0;
        const IRValueID value = buildCastExpr(expr);
        expr->indexBound = bound;
        int32_t index = 0;
        if (value == InvalidIRValue || !extractIntScalar(*currentFunction_, value, index) ||
            (index >= 0 && index < bound) || buildsHelperAlone())
            return value;
        error(expr->loc, "array index out of bounds: " + std::to_string(index) + " for a dimension of " +
                         std::to_string(bound));
        return InvalidIRValue;
    }
    // (int)(float)16777217 is 16777217: a whole number goes through the cast to
    // float with all digits when a cast to a whole number follows (measured).
    const bool keepsWhole = std::exchange(wholeThroughFloat_, false);
    IRTypeInfo targetType = getIRType(expr->targetType.get());
    wholeThroughFloat_ = (isWholeScalar(targetType) || keepsWhole) && castToFloat(expr->operand.get());
    IRValueID operandValue = buildExpr(expr->operand.get());
    wholeThroughFloat_ = false;
    if (operandValue == InvalidIRValue)
        return InvalidIRValue;
    uint32_t whole = 0;
    bool isUnsignedWhole = false;
    if (keepsWhole && extractIntegerScalar(*currentFunction_, operandValue, whole, isUnsignedWhole)) return operandValue;

    IRTypeInfo sourceType = getExprType(expr->operand.get());
    if (const IRValueID folded = foldNarrowConstantConversion(expr->targetType.get(), operandValue, expr->operand.get());
        folded != operandValue)
        return folded;

    // Same base and element type is not the same SHAPE for matrices: every
    // non-square matrix shares the Mat4x4 base tag, so (float3x4)float4x4
    // must still narrow (rectangular-matrices).
    if (sourceType.baseType == targetType.baseType &&
        sourceType.elementType == targetType.elementType &&
        sourceType.matrixRows == targetType.matrixRows &&
        sourceType.matrixCols == targetType.matrixCols &&
        sourceType.vectorSize == targetType.vectorSize)
    {
        return operandValue;
    }

    // Matrix cast handling
    if (sourceType.isMatrix() || targetType.isMatrix())
    {
        if (sourceType.isMatrix() && (targetType.isScalar() || targetType.isVector()))
            return emitMatrixComponents(sourceType, targetType, operandValue, expr->loc);
        if (targetType.isMatrix() && sourceType.isScalar() &&
            (targetType.elementType == IRType::Float32 || targetType.elementType == IRType::Float16))
            return emitScalarMatrixBroadcast(sourceType, targetType, operandValue, expr->loc);
        if (targetType.isMatrix() && targetType.elementType == IRType::Bool && sourceType.isScalar())
        {
            error(expr->loc, "scalar-to-bool-matrix casts are not implemented; use a bool matrix constructor");
            return InvalidIRValue;
        }
        if (sourceType.isMatrix() && targetType.isMatrix())
        {
            if (targetType.matrixRows > sourceType.matrixRows ||
                targetType.matrixCols > sourceType.matrixCols)
            {
                error(expr->loc, "error C1033: cast not allowed");
                return InvalidIRValue;
            }

            return emitMatrixNarrowing(sourceType, targetType, operandValue, expr->loc);
        }

        // Casting between matrix and vector/non-scalar is refused
        if ((sourceType.isMatrix() && !targetType.isMatrix()) ||
            (!sourceType.isMatrix() && targetType.isMatrix() && !sourceType.isScalar()))
        {
            error(expr->loc, "error C1033: cast not allowed");
            return InvalidIRValue;
        }
    }

    // Vector / scalar cast handling
    const int srcWidth = sourceType.isVector() ? sourceType.vectorSize : (sourceType.isScalar() ? 1 : 0);
    const int tgtWidth = targetType.isVector() ? targetType.vectorSize : (targetType.isScalar() ? 1 : 0);

    if (srcWidth > 0 && tgtWidth > 0 && !sourceType.isMatrix() && !targetType.isMatrix())
    {
        // Vector widening is refused
        if (sourceType.isVector() && tgtWidth > srcWidth)
        {
            error(expr->loc, "error C1033: cast not allowed");
            return InvalidIRValue;
        }

        // Vector narrowing: N -> M (M < N), including vector to scalar (M = 1)
        if (sourceType.isVector() && tgtWidth < srcWidth)
        {
            return emitVectorNarrowing(sourceType, targetType, operandValue, expr->loc,
                expr->targetType ? std::optional<BaseType>(expr->targetType->baseType) : std::nullopt);
        }
    }

    if (const IRValueID number = changeSignedness(sourceType, targetType, operandValue); number != InvalidIRValue)
        return number;

    // Keep mixed signed/unsigned casts on their existing unsupported Bitcast
    // path. Reusing integer register storage in a constructor does not establish
    // the full signedness-cast contract.
    const bool mixedIntegerCast =
        (sourceType.baseType == IRType::Int32 && targetType.elementType == IRType::UInt32) ||
        (sourceType.baseType == IRType::UInt32 && targetType.elementType == IRType::Int32);
    if (sourceType.isScalar() && sourceType.arraySize == 0 &&
        targetType.isVector() && targetType.arraySize == 0 && !mixedIntegerCast)
        return emitScalarVectorBroadcast(sourceType, targetType, operandValue, expr->loc,
            expr->targetType ? std::optional<BaseType>(expr->targetType->baseType) : std::nullopt);

    if (targetType.arraySize == 0 && !targetType.isMatrix() &&
        (targetType.isVector() ? targetType.elementType : targetType.baseType) == IRType::Bool)
        return emitNumericToBool(sourceType, targetType, operandValue, expr->loc);

    if (targetType.isVector())
    {
        if (IRValueID folded = tryFoldVecConstruct(targetType, { operandValue },
                expr->targetType ? std::optional<BaseType>(expr->targetType->baseType) : std::nullopt);
            folded != InvalidIRValue)
        {
            return folded;
        }
    }

    // Determine conversion operation
    IROp op = IROp::Bitcast;  // Default
    const IRType srcElem = sourceType.isVector() ? sourceType.elementType : sourceType.baseType;
    const IRType dstElem = targetType.isVector() ? targetType.elementType : targetType.baseType;

    if ((srcElem == IRType::Int32 || srcElem == IRType::UInt32 || srcElem == IRType::Bool) &&
        (dstElem == IRType::Float32 || dstElem == IRType::Float16))
    {
        op = IROp::IntToFloat;
    }
    else if ((srcElem == IRType::Float32 || srcElem == IRType::Float16) &&
             (dstElem == IRType::Int32 || dstElem == IRType::UInt32 || dstElem == IRType::Bool))
    {
        op = IROp::FloatToInt;
    }
    else if (srcElem == IRType::Float32 && dstElem == IRType::Float16)
    {
        op = IROp::FloatToHalf;
    }
    else if (srcElem == IRType::Float16 && dstElem == IRType::Float32)
    {
        op = IROp::HalfToFloat;
    }

    if (const IRValueID number = wholeNumberInFloat(sourceType, targetType, operandValue); number != InvalidIRValue)
        return number;

    // (int)(1 < 2) is 1.
    if (sourceType.isScalar() && targetType.isScalar() && sourceType.arraySize == 0 && targetType.arraySize == 0 &&
        srcElem == IRType::Bool && (dstElem == IRType::Int32 || dstElem == IRType::UInt32))
        if (std::vector<double> truth; numberLanes(operandValue, truth) && truth.size() == 1)
            return dstElem == IRType::UInt32 ? createConstant(static_cast<uint32_t>(truth[0] != 0))
                                             : createConstant(static_cast<int32_t>(truth[0] != 0));

    if (IRValueID folded = tryFoldUnaryOp(op, targetType, operandValue);
        folded != InvalidIRValue)
    {
        return folded;
    }
    return emitUnaryOp(op, targetType, operandValue);
}

IRValueID IRBuilder::buildConstructorExpr(ConstructorExpr* expr)
{
    if (getStructFields(expr->constructedType.get()))
    {
        error(expr->loc, "struct constructor used as a value is not supported (local-struct-initializer)");
        return InvalidIRValue;
    }
    IRTypeInfo resultType = getIRType(expr->constructedType.get());

    // Build argument values
    const bool keepsWhole = std::exchange(wholeThroughFloat_, false);
    std::vector<IRValueID> argValues;
    for (auto& arg : expr->arguments)
    {
        wholeThroughFloat_ = (keepsWhole || (isWholeScalar(resultType) && expr->arguments.size() == 1)) &&
                             castToFloat(arg.get());
        argValues.push_back(buildExpr(arg.get()));
        wholeThroughFloat_ = false;
    }
    uint32_t whole = 0;
    bool isUnsignedWhole = false;
    if (keepsWhole && argValues.size() == 1 &&
        extractIntegerScalar(*currentFunction_, argValues[0], whole, isUnsignedWhole)) return argValues[0];

    // Single argument handling
    if (argValues.size() == 1)
    {
        if (argValues[0] == InvalidIRValue)
            return InvalidIRValue;

        IRTypeInfo argType = getExprType(expr->arguments[0].get());
        if (const IRValueID folded = foldNarrowConstantConversion(expr->constructedType.get(), argValues[0], expr->arguments[0].get());
            folded != argValues[0])
            return folded;

        if (argType.isScalar() && argType.arraySize == 0 &&
            resultType.isVector() && resultType.arraySize == 0)
            return emitScalarVectorBroadcast(argType, resultType, argValues[0], expr->loc,
                expr->constructedType ? std::optional<BaseType>(expr->constructedType->baseType) : std::nullopt);

        // Matrix single argument constructor
        if (resultType.isMatrix() || argType.isMatrix())
        {
            if (argType.isMatrix() && (resultType.isScalar() || resultType.isVector()))
                return emitMatrixComponents(argType, resultType, argValues[0], expr->loc);
            if (resultType.isMatrix() && argType.isScalar() &&
                (resultType.elementType == IRType::Float16 || (resultType.elementType == IRType::Float32 &&
                 (argType.baseType == IRType::Float32 || argType.baseType == IRType::Int32))))
                return emitScalarMatrixBroadcast(argType, resultType, argValues[0], expr->loc);
            if (resultType.isMatrix() && argType.isMatrix())
            {
                if (resultType.matrixRows > argType.matrixRows ||
                    resultType.matrixCols > argType.matrixCols)
                {
                    error(expr->loc, "error C1033: cast not allowed");
                    return InvalidIRValue;
                }

                if (resultType.matrixRows == argType.matrixRows &&
                    resultType.matrixCols == argType.matrixCols &&
                    resultType.elementType == argType.elementType)
                {
                    return argValues[0];
                }

                return emitMatrixNarrowing(argType, resultType, argValues[0], expr->loc);
            }

            if (resultType.isMatrix() && resultType.elementType == IRType::Bool && argType.isScalar())
            {
                const IRValueID value = emitNumericToBool(argType, IRTypeInfo::Bool(), argValues[0], expr->loc);
                if (value == InvalidIRValue) return InvalidIRValue;
                return emitInstruction(IROp::MatConstruct, resultType,
                    std::vector<IRValueID>(resultType.matrixRows * resultType.matrixCols, value), expr->loc);
            }

            // A vector whose lanes exactly fill the matrix constructs it
            // row-major (measured: float2x2(float4) is accepted, rows a.xy and
            // a.zw).  Only a cast of a different shape is C1033.
            if (!argType.isMatrix() && resultType.isMatrix() && argType.isVector() &&
                argType.vectorSize == resultType.matrixRows * resultType.matrixCols)
            {
                if (resultType.elementType == IRType::Float16)
                    argValues[0] = convertComponents(BaseType::Half, argType, argValues[0], expr->loc);
                IRTypeInfo laneType = IRTypeInfo::Float();
                laneType.baseType = argType.elementType;
                if (resultType.elementType == IRType::Bool)
                {
                    IRTypeInfo boolType = argType;
                    boolType.elementType = IRType::Bool;
                    argValues[0] = emitNumericToBool(argType, boolType, argValues[0], expr->loc);
                    if (argValues[0] == InvalidIRValue) return InvalidIRValue;
                    laneType = IRTypeInfo::Bool();
                }
                std::vector<IRValueID> lanes;
                for (int k = 0; k < argType.vectorSize; ++k)
                    lanes.push_back(emitInstruction(IROp::VecExtract, laneType,
                        {argValues[0], createConstant(static_cast<int32_t>(k))}, expr->loc));
                return emitInstruction(IROp::MatConstruct, resultType, lanes, expr->loc);
            }
            if ((argType.isMatrix() && !resultType.isMatrix()) ||
                (!argType.isMatrix() && resultType.isMatrix() && !argType.isScalar()))
            {
                error(expr->loc, "error C1033: cast not allowed");
                return InvalidIRValue;
            }
        }

        // Vector / scalar single argument constructor
        const int srcWidth = argType.isVector() ? argType.vectorSize : (argType.isScalar() ? 1 : 0);
        const int tgtWidth = resultType.isVector() ? resultType.vectorSize : (resultType.isScalar() ? 1 : 0);

        if (srcWidth > 0 && tgtWidth > 0 && !resultType.isMatrix() && !argType.isMatrix())
        {
            if (argType.isVector() && tgtWidth > srcWidth)
            {
                error(expr->loc, "error C1033: cast not allowed");
                return InvalidIRValue;
            }

            if (argType.isVector() && tgtWidth < srcWidth)
            {
                return emitVectorNarrowing(argType, resultType, argValues[0], expr->loc,
                    expr->constructedType ? std::optional<BaseType>(expr->constructedType->baseType) : std::nullopt);
            }
        }

        if (argType.componentCount() == resultType.componentCount())
        {
            if (resultType.arraySize == 0 && !resultType.isMatrix() &&
                (resultType.isVector() ? resultType.elementType : resultType.baseType) == IRType::Bool)
                return emitNumericToBool(argType, resultType, argValues[0], expr->loc);
            // Same type - just return it
            if (argType.baseType == resultType.baseType &&
                argType.elementType == resultType.elementType)
            {
                return argValues[0];
            }

            if (resultType.isVector())
            {
                if (IRValueID folded = tryFoldVecConstruct(resultType, argValues,
                        expr->constructedType ? std::optional<BaseType>(expr->constructedType->baseType) : std::nullopt);
                    folded != InvalidIRValue)
                {
                    return folded;
                }
            }

            if (const IRValueID number = changeSignedness(argType, resultType, argValues[0]); number != InvalidIRValue)
                return number;
            if (const IRValueID number = wholeNumberInFloat(argType, resultType, argValues[0]); number != InvalidIRValue)
                return number;

            // Different base type - need type conversion (e.g., half(1.0) = float->half)
            IROp convOp = IROp::Bitcast;  // Default
            const IRType srcElem = argType.isVector() ? argType.elementType : argType.baseType;
            const IRType dstElem = resultType.isVector() ? resultType.elementType : resultType.baseType;

            if (srcElem == IRType::Float32 && dstElem == IRType::Float16)
            {
                convOp = IROp::FloatToHalf;
            }
            else if (srcElem == IRType::Float16 && dstElem == IRType::Float32)
            {
                convOp = IROp::HalfToFloat;
            }
            else if ((srcElem == IRType::Int32 || srcElem == IRType::UInt32 || srcElem == IRType::Bool) &&
                     (dstElem == IRType::Float32 || dstElem == IRType::Float16))
            {
                convOp = IROp::IntToFloat;
            }
            else if ((srcElem == IRType::Float32 || srcElem == IRType::Float16) &&
                     (dstElem == IRType::Int32 || dstElem == IRType::UInt32 || dstElem == IRType::Bool))
            {
                convOp = IROp::FloatToInt;
            }

            if (IRValueID folded = tryFoldUnaryOp(convOp, resultType, argValues[0]);
                folded != InvalidIRValue)
            {
                return folded;
            }
            return emitUnaryOp(convOp, resultType, argValues[0]);
        }
    }

    // Vector construction
    if (resultType.isVector())
    {
        for (size_t i = 0; resultType.arraySize == 0 && expr->constructedType && i < argValues.size(); ++i)
        {
            IRTypeInfo part = getExprType(expr->arguments[i].get());
            argValues[i] = convertComponents(expr->constructedType->baseType, part, argValues[i], expr->loc);
        }
        if (IRValueID folded = tryFoldVecConstruct(resultType, argValues,
                expr->constructedType ? std::optional<BaseType>(expr->constructedType->baseType) : std::nullopt);
            folded != InvalidIRValue)
        {
            return folded;
        }
        auto inst = std::make_unique<IRInstruction>(IROp::VecConstruct,
            currentFunction_->allocateValueId(), resultType);
        for (IRValueID arg : argValues)
        {
            inst->addOperand(arg);
        }
        currentBlock_->addInstruction(std::move(inst));
        return currentFunction_->nextValueId - 1;
    }

    // Matrix construction from vectors (e.g., half3x3(v1, v2, v3))
    if (resultType.isMatrix())
    {
        if (resultType.elementType == IRType::Bool)
        {
            for (size_t i = 0; i < argValues.size(); ++i)
            {
                const IRTypeInfo sourceType = getExprType(expr->arguments[i].get());
                IRTypeInfo boolType = sourceType;
                if (sourceType.isVector()) boolType.elementType = IRType::Bool;
                else boolType = IRTypeInfo::Bool();
                argValues[i] = emitNumericToBool(sourceType, boolType, argValues[i], expr->loc);
                if (argValues[i] == InvalidIRValue) return InvalidIRValue;
            }
        }
        // Every number of a half matrix is a half; float2(.1, a.y) as a row
        // keeps the .1 (measured), as it does for a half2.
        if (resultType.elementType == IRType::Float16)
            for (size_t i = 0; i < argValues.size(); ++i)
            {
                IRTypeInfo part = getExprType(expr->arguments[i].get());
                argValues[i] = convertComponents(BaseType::Half, part, argValues[i], expr->loc);
            }
        // Component widths of the arguments (a matrix argument is not
        // flattened here).
        std::vector<int> widths;
        bool anyMatrixArg = false;
        for (size_t i = 0; i < argValues.size() && i < expr->arguments.size(); ++i)
        {
            const IRTypeInfo t = getExprType(expr->arguments[i].get());
            anyMatrixArg = anyMatrixArg || t.isMatrix();
            widths.push_back(t.isMatrix() ? 0 : std::max(1, t.vectorSize));
        }
        const bool rowVectors = widths.size() == static_cast<size_t>(resultType.matrixRows) &&
            std::all_of(widths.begin(), widths.end(), [&](int w) { return w == resultType.matrixCols; });
        int total = 0;
        for (int w : widths) total += w;
        // Mixed vector/scalar arguments fill the matrix in row-major order
        // (measured: float4x4(a, b, a.x .. a.w, b.x .. b.w) has rows a, b,
        // a, b; float4x4 from eight float2s; float2x2(float4)).  Flatten to
        // scalar lanes when the arguments are not exactly the row vectors.
        if (!rowVectors && !anyMatrixArg && widths.size() == argValues.size() &&
            total == resultType.matrixRows * resultType.matrixCols &&
            argValues.size() != static_cast<size_t>(total))
        {
            std::vector<IRValueID> lanes;
            for (size_t i = 0; i < argValues.size(); ++i)
            {
                if (widths[i] == 1) { lanes.push_back(argValues[i]); continue; }
                const IRTypeInfo t = getExprType(expr->arguments[i].get());
                IRTypeInfo laneType = IRTypeInfo::Float();
                laneType.baseType = t.elementType;
                if (resultType.elementType == IRType::Bool) laneType = IRTypeInfo::Bool();
                for (int k = 0; k < widths[i]; ++k)
                    lanes.push_back(emitInstruction(IROp::VecExtract, laneType,
                        {argValues[i], createConstant(static_cast<int32_t>(k))}, expr->loc));
            }
            argValues = std::move(lanes);
        }
        // Verify we have the right number of row/column vectors
        int expectedVectors = resultType.matrixRows; // Assume row-major: N rows of M-component vectors
        if (argValues.size() == (size_t)expectedVectors && rowVectors)
        {
            auto inst = std::make_unique<IRInstruction>(IROp::MatConstruct,
                currentFunction_->allocateValueId(), resultType);
            for (IRValueID arg : argValues)
            {
                inst->addOperand(arg);
            }
            currentBlock_->addInstruction(std::move(inst));
            return currentFunction_->nextValueId - 1;
        }
        // Could also be constructed from all scalar components
        int totalComponents = resultType.matrixRows * resultType.matrixCols;
        if (argValues.size() == (size_t)totalComponents)
        {
            auto inst = std::make_unique<IRInstruction>(IROp::MatConstruct,
                currentFunction_->allocateValueId(), resultType);
            for (IRValueID arg : argValues)
            {
                inst->addOperand(arg);
            }
            currentBlock_->addInstruction(std::move(inst));
            return currentFunction_->nextValueId - 1;
        }
    }

    // Single scalar broadcast
    if (argValues.size() == 1)
    {
        return argValues[0];
    }

    error(expr->loc, "Complex constructor not yet implemented");
    return InvalidIRValue;
}

// True when building `e` could change state: ++/--, any assignment, or a
// call (a user function may write a global or an out argument).  Used where
// an lvalue's subexpressions would otherwise be built more than once.
static bool exprHasSideEffects(const ExprNode* e)
{
    if (!e) return false;
    switch (e->kind)
    {
    case ExprKind::Unary: {
        const auto* u = static_cast<const UnaryExpr*>(e);
        if (u->op == UnaryOp::PreIncrement || u->op == UnaryOp::PreDecrement ||
            u->op == UnaryOp::PostIncrement || u->op == UnaryOp::PostDecrement)
            return true;
        return exprHasSideEffects(u->operand.get());
    }
    case ExprKind::Binary: {
        const auto* b = static_cast<const BinaryExpr*>(e);
        return TypeOperations::isAssignmentOp(b->op) || exprHasSideEffects(b->left.get()) ||
               exprHasSideEffects(b->right.get());
    }
    case ExprKind::Call:
        return true;
    case ExprKind::MemberAccess:
        return exprHasSideEffects(static_cast<const MemberAccessExpr*>(e)->object.get());
    case ExprKind::Index: {
        const auto* i = static_cast<const IndexExpr*>(e);
        return exprHasSideEffects(i->array.get()) || exprHasSideEffects(i->index.get());
    }
    case ExprKind::Ternary: {
        const auto* t = static_cast<const TernaryExpr*>(e);
        return exprHasSideEffects(t->condition.get()) || exprHasSideEffects(t->thenExpr.get()) ||
               exprHasSideEffects(t->elseExpr.get());
    }
    case ExprKind::Cast:
        return exprHasSideEffects(static_cast<const CastExpr*>(e)->operand.get());
    case ExprKind::Constructor: {
        for (const auto& a : static_cast<const ConstructorExpr*>(e)->arguments)
            if (exprHasSideEffects(a.get())) return true;
        return false;
    }
    default:
        return false;
    }
}

// Whether an expression goes through a matrix selector: m._m00_m01.x
static bool usesMatrixSelector(const ExprNode* expr)
{
    for (;;)
    {
        if (expr->kind == ExprKind::Index)
            expr = static_cast<const IndexExpr*>(expr)->array.get();
        else if (expr->kind == ExprKind::MemberAccess)
        {
            if (static_cast<const MemberAccessExpr*>(expr)->isMatrixSwizzle) return true;
            expr = static_cast<const MemberAccessExpr*>(expr)->object.get();
        }
        else
            return false;
    }
}

IRValueID IRBuilder::buildAssignment(ExprNode* target, IRValueID value, const ExprNode* from)
{
    if (value == InvalidIRValue || value != elementStore_) value = coerceAssignmentValue(target, value, from);

    if (target->kind == ExprKind::Identifier)
    {
        auto* ident = static_cast<IdentifierExpr*>(target);
        nameToValue_[ident->name] = value;

        // Check if this is an out parameter with a semantic - emit StoreOutput
        if (ident->resolvedDecl && ident->resolvedDecl->kind == DeclKind::Parameter)
        {
            auto* param = static_cast<ParamDecl*>(ident->resolvedDecl);
            const bool defaultedOut = isDefaultedFragmentOutput(param);
            if (isCurrentFunctionParameter(param) &&
                (param->storage == StorageQualifier::Out ||
                 param->storage == StorageQualifier::InOut) &&
                (!param->semantic.isEmpty() || defaultedOut))
            {
                // Emit a store output instruction for the out parameter
                auto inst = std::make_unique<IRInstruction>(IROp::StoreOutput,
                    InvalidIRValue, getIRType(param->type.get()));
                inst->addOperand(value);
                inst->semanticName    = defaultedOut ? "COLOR" : param->semantic.name;
                inst->rawSemanticName = defaultedOut ? "COLOR" : param->semantic.rawName;
                inst->bracketText     = defaultedOut ? "" : param->semantic.bracket;
                inst->semanticIndex   = defaultedOut ? 0 : param->semantic.index;
                inst->inferredSemantic = param->semantic.inferred;
                currentBlock_->addInstruction(std::move(inst));
            }
        }
        return value;
    }

    // Handle struct member assignment
    if (usesMatrixSelector(target))
    {
        if (!storeMatrixElements(target, value))
            error(target->loc, "store to these matrix elements is not supported (matrix-element-store); refusing");
        return value;
    }
    if (target->kind == ExprKind::MemberAccess)
    {
        auto* memberExpr = static_cast<MemberAccessExpr*>(target);

        // `v.wz.x = s` names components of components: it is `v.w = s`.  No
        // store path looks through the inner one, so the write was lost.
        while (memberExpr->isSwizzle && !memberExpr->isMatrixSwizzle && memberExpr->object &&
               memberExpr->object->kind == ExprKind::MemberAccess)
        {
            auto* inner = static_cast<MemberAccessExpr*>(memberExpr->object.get());
            if (!inner->isSwizzle || inner->isMatrixSwizzle || !inner->object ||
                !getExprType(inner->object.get()).isVector())
                break;
            std::string components;
            for (int k = 0; k < memberExpr->swizzleLength; ++k)
            {
                const int lane = memberExpr->swizzleIndices[k];
                if (lane < 0 || lane >= inner->swizzleLength)
                {
                    error(memberExpr->loc, "component write outside the selected components");
                    return InvalidIRValue;
                }
                memberExpr->swizzleIndices[k] = inner->swizzleIndices[lane];
                components += "xyzw"[memberExpr->swizzleIndices[k]];
            }
            memberExpr->member = components;
            std::unique_ptr<ExprNode> object = std::move(inner->object);
            memberExpr->object = std::move(object);
        }

        // Single-lane swizzle write-back: `c.a = scalar;` rewrites a
        // single lane of an existing vector value.  Lower as VecInsert
        // against the variable's prior SSA value.  Multi-lane swizzle
        // assignment (`c.rgb = vec3;`) is split into per-lane VecInserts
        // — one per swizzle index — so the back-end sees a sequence of
        // single-lane overrides.
        // A swizzle write into an ARRAY ELEMENT (`d[0].y = 7;`, 2xbrz's
        // helpers): read the element, insert the lanes, store the element
        // back through the ordinary element assignment.  The index is read
        // twice, so only a literal or a plain name is accepted here.
        if (memberExpr->isSwizzle && memberExpr->swizzleLength >= 1 && memberExpr->object &&
            memberExpr->object->kind == ExprKind::Index)
        {
            auto* element = static_cast<IndexExpr*>(memberExpr->object.get());
            if (element->array && getExprType(element->array.get()).isArray() && element->index &&
                (element->index->kind == ExprKind::Literal || element->index->kind == ExprKind::Identifier))
            {
                IRValueID currentVec = buildExpr(element);
                if (currentVec == InvalidIRValue) return InvalidIRValue;
                const IRTypeInfo vecType = getExprType(element);
                for (int s = 0; s < memberExpr->swizzleLength; ++s)
                {
                    IRValueID scalar = value;
                    if (memberExpr->swizzleLength > 1)
                    {
                        auto extractInst = std::make_unique<IRInstruction>(
                            IROp::VecExtract, currentFunction_->allocateValueId(), IRTypeInfo::Float());
                        extractInst->addOperand(value);
                        extractInst->componentIndex = s;
                        scalar = extractInst->result;
                        currentBlock_->addInstruction(std::move(extractInst));
                    }
                    auto insertInst = std::make_unique<IRInstruction>(
                        IROp::VecInsert, currentFunction_->allocateValueId(), vecType);
                    insertInst->addOperand(currentVec);
                    insertInst->addOperand(scalar);
                    insertInst->componentIndex = memberExpr->swizzleIndices[s];
                    currentVec = insertInst->result;
                    currentBlock_->addInstruction(std::move(insertInst));
                }
                if (buildAssignment(element, currentVec) == InvalidIRValue) return InvalidIRValue;
                return value;
            }
        }
        // A whole member of an element of a uniform array, h[1].p.
        if (!memberExpr->isSwizzle)
            if (const std::string element = uniformElementPath(target);
                !element.empty() && module_->findGlobal(element))
            {
                nameToValue_[element] = value;
                return value;
            }
        // `i.s.x = v` on a SCALAR member is the member itself.
        if (memberExpr->isSwizzle && memberExpr->swizzleLength == 1 && memberExpr->object &&
            memberExpr->object->kind == ExprKind::MemberAccess &&
            getExprType(memberExpr->object.get()).isScalar())
            return buildAssignment(memberExpr->object.get(), value);
        if (memberExpr->isSwizzle && memberExpr->swizzleLength >= 1)
        {
            // A field that already has a whole value needs the same
            // read/modify/write as a local vector. Storing r.color.rgb
            // under a separate key leaves return r reading stale r.color.
            ExprNode* base = memberExpr->object.get();
            std::vector<std::string> fields;
            while (base->kind == ExprKind::MemberAccess)
            {
                auto* field = static_cast<MemberAccessExpr*>(base);
                if (field->isSwizzle) break;
                fields.push_back(field->member);
                base = field->object.get();
            }
            auto* ident = base->kind == ExprKind::Identifier
                ? static_cast<IdentifierExpr*>(base) : nullptr;
            std::string objectName = ident ? ident->name : std::string();
            for (auto it = fields.rbegin(); it != fields.rend(); ++it)
                objectName += "." + *it;
            if (!ident && !fields.empty() && base->kind == ExprKind::Index)
            {
                // One component of a member of an array element, h[1].p.x.
                objectName = uniformElementPath(memberExpr->object.get());
                if (objectName.empty() && buildsHelperAlone()) return value;
                if (objectName.empty())
                {
                    error(memberExpr->loc, "store to a component of this array element is not supported "
                                           "(array-element-component-store); refusing");
                    return InvalidIRValue;
                }
                if (!nameToValue_.count(objectName))
                {
                    const IRValueID loaded = buildExpr(memberExpr->object.get());
                    if (loaded == InvalidIRValue) return InvalidIRValue;
                    nameToValue_[objectName] = loaded;
                }
            }
            // A FILE-SCOPE vector (implicitly uniform) written through a
            // swizzle - `ToonConfig.xyz = 4;` in mudlord toon - has no binding
            // yet: its current value IS the uniform.  Load it and bind the
            // name, so the read/modify/write below rebinds it and later
            // reads see the written lanes (the established compiler uses the written 4
            // and leaves ToonConfig unread; we kept reading the uniform -
            // wrong pixels, found by the pixel judge).
            if (ident && fields.empty() && !nameToValue_.count(objectName))
            {
                const IRGlobal* global = module_->findGlobal(objectName);
                if (global && global->storage == StorageQualifier::Uniform &&
                    !global->type.isArray() && global->type.isVector())
                {
                    const IRValueID loaded = buildExpr(memberExpr->object.get());
                    if (loaded != InvalidIRValue) nameToValue_[objectName] = loaded;
                }
            }
            // A struct MEMBER that arrives from outside - a varying of an
            // entry input (`i.pos.w = 1.0;`) or a file-scope uniform struct -
            // is bound lazily, at its first read.  A lane write before that
            // read must load it first: without a binding the write went
            // under its own "i.pos.w" key, which no read looks up, so every
            // later use saw the untouched input.  Locals and out parameters
            // have no outside value and keep their per-lane keys; a by-value
            // struct argument whose member the caller never assigned is
            // refused where it is read.
            if (ident && !fields.empty() && !nameToValue_.count(objectName) &&
                getExprType(memberExpr->object.get()).isVector())
            {
                const DeclNode* declaration = ident->resolvedDecl;
                bool external = false;
                if (declaration && declaration->kind == DeclKind::Parameter)
                {
                    const auto* param = static_cast<const ParamDecl*>(declaration);
                    external = param->storage != StorageQualifier::Out && !valueStructParams_.count(param);
                }
                else if (!declaration || globalDeclarations_.count(declaration))
                {
                    const IRGlobal* member = module_->findGlobal(objectName);
                    external = member && member->storage == StorageQualifier::Uniform && !member->type.isArray();
                }
                if (external && buildExpr(memberExpr->object.get()) == InvalidIRValue)
                    return InvalidIRValue;
            }
            auto nvIt = nameToValue_.find(objectName);
            if (nvIt != nameToValue_.end())
            {
                IRValueID currentVec = nvIt->second;
                IRTypeInfo vecType = getExprType(memberExpr->object.get());

                for (int s = 0; s < memberExpr->swizzleLength; ++s)
                {
                    const int lane = memberExpr->swizzleIndices[s];
                    IRValueID scalar = value;
                    if (memberExpr->swizzleLength > 1)
                    {
                        // For multi-lane swizzle, RHS is a vector; pull out
                        // the matching scalar lane via VecExtract.
                        auto extractInst = std::make_unique<IRInstruction>(
                            IROp::VecExtract,
                            currentFunction_->allocateValueId(),
                            IRTypeInfo::Float());
                        extractInst->addOperand(value);
                        extractInst->componentIndex = s;
                        scalar = extractInst->result;
                        currentBlock_->addInstruction(std::move(extractInst));
                    }

                    auto insertInst = std::make_unique<IRInstruction>(
                        IROp::VecInsert,
                        currentFunction_->allocateValueId(),
                        vecType);
                    insertInst->addOperand(currentVec);
                    insertInst->addOperand(scalar);
                    insertInst->componentIndex = lane;
                    currentVec = insertInst->result;
                    currentBlock_->addInstruction(std::move(insertInst));
                }

                nameToValue_[objectName] = currentVec;

                // If the underlying identifier is an out parameter
                // carrying a semantic, fall through to the regular
                // identifier-assignment StoreOutput emit so the lane-
                // overridden vec value propagates to the output.
                //
                // Sequential swizzle-writes (`oColor.rgb = ...;
                // oColor.a = ...;`) each fire this branch, so the
                // emitted StoreOutputs would stack with intermediate
                // values reaching the back-end.  Suppress the chain:
                // if the last instruction in the current block is
                // already a StoreOutput to this same semantic, just
                // update its operand instead of appending a fresh
                // store — the latest VecInsert chain holds all the
                // accumulated lane writes.
                if (fields.empty() && ident && ident->resolvedDecl &&
                    ident->resolvedDecl->kind == DeclKind::Parameter)
                {
                    auto* param = static_cast<ParamDecl*>(ident->resolvedDecl);
                    const bool defaultedOut = isDefaultedFragmentOutput(param);
                    const std::string outSemName =
                        defaultedOut ? std::string("COLOR") : param->semantic.name;
                    const std::string outSemRaw =
                        defaultedOut ? std::string("COLOR") : param->semantic.rawName;
                    const std::string outSemBracket =
                        defaultedOut ? std::string() : param->semantic.bracket;
                    const int outSemIndex =
                        defaultedOut ? 0 : param->semantic.index;
                    if (isCurrentFunctionParameter(param) &&
                        (param->storage == StorageQualifier::Out ||
                         param->storage == StorageQualifier::InOut) &&
                        (!param->semantic.isEmpty() || defaultedOut))
                    {
                        // Drop any earlier StoreOutput in this block
                        // that targets the same semantic — this
                        // swizzle-write supersedes it.  Walk forward
                        // erasing matches; nothing depends on a
                        // StoreOutput's side effect within the IR
                        // (StoreOutputs have no result), so removal
                        // is safe.  Crucially this fires for
                        // chained `oColor.rgb = ...; oColor.a = ...;`
                        // where the rgb StoreOutput is no longer the
                        // last instruction (the alpha VecInsert was
                        // already appended above).
                        auto& insts = currentBlock_->instructions;
                        for (auto it = insts.begin(); it != insts.end(); )
                        {
                            const auto& cur = *it;
                            if (cur && cur->op == IROp::StoreOutput &&
                                cur->semanticName == outSemName &&
                                cur->semanticIndex == outSemIndex)
                            {
                                it = insts.erase(it);
                            }
                            else
                            {
                                ++it;
                            }
                        }

                        auto inst = std::make_unique<IRInstruction>(
                            IROp::StoreOutput,
                            InvalidIRValue, IRTypeInfo::Void());
                        inst->addOperand(currentVec);
                        inst->semanticName    = outSemName;
                        inst->rawSemanticName = outSemRaw;
                        inst->bracketText     = outSemBracket;
                        inst->semanticIndex   = outSemIndex;
                        inst->inferredSemantic = param->semantic.inferred;
                        currentBlock_->addInstruction(std::move(inst));
                    }
                }
                // The lvalue now holds the updated vector, but the value
                // of an assignment expression is its coerced RHS.
                if (!fields.empty()) emitEntryStructOutputs(memberExpr->object.get());
                return value;
            }
        }

        // Build the composite name for the member
        if (memberExpr->object->kind == ExprKind::Identifier)
        {
            auto* ident = static_cast<IdentifierExpr*>(memberExpr->object.get());
            std::string compositeName = ident->name + "." +
                (memberExpr->isSwizzle ? canonicalizeSwizzleKey(memberExpr->member)
                                       : memberExpr->member);
            nameToValue_[compositeName] = value;

            // Entry parameter leaves need immediate stores. Local struct
            // returns keep their existing deferred, declaration-order stores.
            emitEntryStructOutputs(target);

            return value;
        }

        // Handle nested member access (a.b.c = value)
        if (memberExpr->object->kind == ExprKind::MemberAccess)
        {
            std::string baseName;
            ExprNode* current = memberExpr->object.get();
            std::vector<std::string> members;
            members.push_back(memberExpr->isSwizzle
                                  ? canonicalizeSwizzleKey(memberExpr->member)
                                  : memberExpr->member);

            while (current->kind == ExprKind::MemberAccess)
            {
                auto* nested = static_cast<MemberAccessExpr*>(current);
                members.push_back(nested->isSwizzle
                                      ? canonicalizeSwizzleKey(nested->member)
                                      : nested->member);
                current = nested->object.get();
            }

            if (current->kind == ExprKind::Identifier)
            {
                baseName = static_cast<IdentifierExpr*>(current)->name;
            }

            // Build composite name (reverse order)
            std::string compositeName = baseName;
            for (auto it = members.rbegin(); it != members.rend(); ++it)
            {
                compositeName += "." + *it;
            }

            nameToValue_[compositeName] = value;
            emitEntryStructOutputs(target);
            return value;
        }
    }

    // Handle array index assignment
    if (target->kind == ExprKind::Index)
    {
        auto* indexExpr = static_cast<IndexExpr*>(target);
        if (getExprType(indexExpr->array.get()).isArray())
        {
            // A helper's standalone IR (never lowered; rebuilt at each
            // inline call with the caller's elements bound) has no element
            // storage for an array PARAMETER: nothing to record.
            if (!currentFunction_->isEntryPoint && inlineStack_.empty() &&
                indexExpr->array && indexExpr->array->kind == ExprKind::Identifier &&
                currentFunctionDecl_ &&
                std::any_of(currentFunctionDecl_->parameters.begin(), currentFunctionDecl_->parameters.end(),
                    [&](const auto& param) {
                        return param && param->name == static_cast<IdentifierExpr*>(indexExpr->array.get())->name;
                    }))
                return value;
            std::string key;
            int32_t index = 0;
            if (!resolveTrackedArrayElement(indexExpr, key, index)) return InvalidIRValue;
            writeTrackedArrayElement(indexExpr, key, index, value);
            return value;
        }
        // A CONSTANT index into a vector or a matrix is a lane or a row:
        // `int4 b; b[2] = x;` is `b.z = x` (4xbrz) and `float4x4 w; w[0] =
        // r;` replaces row 0 (jinc2, lanczos, biquad).  Rebuild the whole
        // value with that part replaced and assign it through the same
        // lvalue path as the aggregate itself, so locals, struct members and
        // outputs all keep their own handling.  The index follows the read
        // rule: an integer exactly, a float constant truncated once; out of
        // range refuses.
        const IRTypeInfo aggregateType = getExprType(indexExpr->array.get());
        if (storeMatrixElements(target, value)) return value;
        if (!aggregateType.isArray() && (aggregateType.isVector() || aggregateType.isMatrix()) &&
            (exprHasSideEffects(indexExpr->array.get()) || exprHasSideEffects(indexExpr->index.get())))
        {
            // This path reads the aggregate and then assigns it through its
            // own lvalue, so the lvalue's subexpressions build TWICE: `a[i++][1]
            // = x` would step i twice (review).  Refuse the
            // side-effecting shapes rather than build them twice.
            error(target->loc, "lane or row store through an lvalue with side effects "
                               "(++, --, an assignment or a call) is not supported; refusing");
            return value;
        }
        if (!aggregateType.isArray() && (aggregateType.isVector() || aggregateType.isMatrix()))
        {
            const IRValueID indexValue = buildExpr(indexExpr->index.get());
            int32_t k = 0;
            bool constant = extractIntScalar(*currentFunction_, indexValue, k);
            if (!constant)
            {
                std::vector<float> components;
                auto* idx = dynamic_cast<IRConstant*>(currentFunction_->getValue(indexValue));
                if (idx && idx->type.isScalar() &&
                    extractFloatComponents(*currentFunction_, indexValue, components) &&
                    components.size() == 1 && std::isfinite(components[0]))
                {
                    const double t = std::trunc(static_cast<double>(components[0]));
                    if (t >= -1.0 && t <= 64.0)
                    {
                        k = static_cast<int32_t>(t);
                        constant = true;
                    }
                }
            }
            const int parts = aggregateType.isMatrix() ? aggregateType.matrixRows : aggregateType.vectorSize;
            if (buildsHelperAlone() && (!constant || k < 0 || k >= parts))
            {
                buildAssignment(indexExpr->array.get(),
                                emitInstruction(IROp::Undef, aggregateType, {}, target->loc));
                return value;
            }
            if (constant)
            {
                const bool matrix = aggregateType.isMatrix();
                const int count = matrix ? aggregateType.matrixRows : aggregateType.vectorSize;
                if (k < 0 || k >= count)
                {
                    error(indexExpr->index->loc, matrix ? "matrix row index out of bounds"
                                                        : "vector index out of bounds");
                    return value;
                }
                IRTypeInfo partType;
                partType.elementType = aggregateType.elementType;
                partType.matrixRows = 0;
                partType.matrixCols = 0;
                partType.arraySize = 0;
                const int width = matrix ? aggregateType.matrixCols : 1;
                partType.vectorSize = width;
                switch (width)
                {
                case 2: partType.baseType = IRType::Vec2; break;
                case 3: partType.baseType = IRType::Vec3; break;
                case 4: partType.baseType = IRType::Vec4; break;
                default: partType.baseType = aggregateType.elementType; break;
                }
                // The caller hands over the RHS already coerced to the
                // element's type (the value of an assignment expression).
                const IRValueID current = buildExpr(indexExpr->array.get());
                // t[1] = x; is t.y = x; in a vector that began without a value.
                if (!matrix && insertsIntoUnwritten(current))
                {
                    const IRValueID inserted = emitInstruction(IROp::VecInsert, aggregateType, {current, value}, target->loc);
                    currentBlock_->instructions.back()->componentIndex = k;
                    currentBlock_->instructions.back()->storedByIndex = true;
                    buildAssignment(indexExpr->array.get(), inserted);
                    return value;
                }
                // A row of whole numbers or bools becomes floats: an if that joins
                // two matrices looks for float rows, and took any other for one
                // that was never written.
                IRValueID part = value;
                if (const IRTypeInfo given = valueType(value);
                    matrix && isFloatOrHalf(partType.elementType) && given.arraySize == 0 && !given.isMatrix() &&
                    given.componentCount() == width)
                {
                    const IRType kind = given.isVector() ? given.elementType : given.baseType;
                    if (kind == IRType::Int32 || kind == IRType::UInt32 || kind == IRType::Bool)
                    {
                        IRTypeInfo floats = partType;
                        floats.elementType = IRType::Float32;
                        if (width == 1) floats.baseType = IRType::Float32;
                        std::vector<float> known;
                        part = extractFloatComponents(*currentFunction_, value, known) &&
                               known.size() == static_cast<size_t>(width)
                            ? (width == 1 ? createConstant(floats, known[0]) : createConstant(floats, known))
                            : emitInstruction(IROp::IntToFloat, floats, {value}, target->loc);
                    }
                }
                std::vector<IRValueID> parts;
                for (int i = 0; i < count; ++i)
                {
                    if (i == k) { parts.push_back(part); continue; }
                    if (matrix)
                    {
                        if (partType.elementType == IRType::Float16) partType.elementType = IRType::Float32;
                        const IRValueID row = constructedMatrixRow(current, i, partType);
                        if (row != InvalidIRValue) { parts.push_back(row); continue; }
                    }
                    parts.push_back(emitInstruction(IROp::VecExtract, partType,
                                                    {current, createConstant(static_cast<int32_t>(i))},
                                                    target->loc));
                }
                const IRValueID rebuilt = emitInstruction(matrix ? IROp::MatConstruct : IROp::VecConstruct,
                                                          aggregateType, parts, target->loc);
                if (IRInstruction* store = currentBlock_->instructions.back().get();
                    !matrix && store->result == rebuilt)
                {
                    store->elementStoreBase = current;
                    store->componentIndex = static_cast<int>(k);
                    elementStore_ = rebuilt;
                }
                buildAssignment(indexExpr->array.get(), rebuilt);
                elementStore_ = InvalidIRValue;
                return value;
            }
        }
        // Any other element store used to fall out of this function with
        // the value discarded and no diagnostic - the program compiled
        // and read whatever the array held before.  Refuse by name.
        error(target->loc, "assignment to an array element this compiler cannot "
                           "track (non-local array or non-literal index); refusing");
        return value;
    }

    if (storeMatrixElements(target, value)) return value;
    error(target->loc, "Complex assignment target not yet implemented");
    return value;
}

// m[r] of a matrix; v[r] of an array of vectors looks the same but is none.
bool IRBuilder::isMatrixRow(ExprNode* expr)
{
    if (expr->kind != ExprKind::Index) return false;
    const IRTypeInfo type = getExprType(static_cast<IndexExpr*>(expr)->array.get());
    return type.isMatrix() && !type.isArray();
}

// The join of two versions of a matrix of which at least one was put together
// from parts and is not completely written.  Elements without a value on both
// sides stay without one, so a later store can still write them; an element
// without a value on one side reads zero there in a fragment program, as a
// variable does.  InvalidIRValue if the matrix can be selected as a whole.
IRValueID IRBuilder::joinPartlyWritten(IRValueID condition, IRValueID thenValue, IRValueID elseValue,
                                       bool zeroUnwritten)
{
    IRTypeInfo type = valueType(thenValue);
    if (type.baseType == IRType::Void) type = valueType(elseValue);
    if (!type.isMatrix() || type.isArray() || type.matrixCols < 2 ||
        !isFloatOrHalf(type.elementType))
        return InvalidIRValue;
    const auto partly = [&](IRValueID value) {
        return valueType(value).baseType != IRType::Void && holdsUnwritten(value);
    };
    if (!partly(thenValue) && !partly(elseValue)) return InvalidIRValue;

    const IRTypeInfo laneType = IRTypeInfo::Float();
    const IRTypeInfo rowType = type.matrixCols == 2 ? IRTypeInfo::Float2()
                             : type.matrixCols == 3 ? IRTypeInfo::Float3() : IRTypeInfo::Float4();
    const SourceLocation loc;
    const auto part = [&](const IRTypeInfo& partType, IRValueID whole, int index) {
        return emitInstruction(IROp::VecExtract, partType, {whole, createConstant(static_cast<int32_t>(index))}, loc);
    };
    const auto choose = [&](const IRTypeInfo& chosen, IRValueID a, IRValueID b) {
        return a == b ? a : emitInstruction(IROp::Select, chosen, {condition, a, b}, loc);
    };
    std::vector<IRValueID> rows;
    for (int r = 0; r < type.matrixRows; ++r)
    {
        IRValueID a = constructedMatrixRow(thenValue, r, rowType);
        IRValueID b = constructedMatrixRow(elseValue, r, rowType);
        if (a == InvalidIRValue) a = part(rowType, thenValue, r);
        if (b == InvalidIRValue) b = part(rowType, elseValue, r);
        if (a == b || (!holdsUnwritten(a) && !holdsUnwritten(b)))
        {
            rows.push_back(choose(rowType, a, b));
            continue;
        }
        std::vector<IRValueID> lanes;
        for (int c = 0; c < type.matrixCols; ++c)
        {
            IRValueID x = constructedLane(a, c, laneType);
            IRValueID y = constructedLane(b, c, laneType);
            if (x == InvalidIRValue) x = part(laneType, a, c);
            if (y == InvalidIRValue) y = part(laneType, b, c);
            const bool noX = holdsUnwritten(x), noY = holdsUnwritten(y);
            if (noX && noY) y = x;
            else if (zeroUnwritten && noX) x = createConstant(0.0f);
            else if (zeroUnwritten && noY) y = createConstant(0.0f);
            lanes.push_back(choose(laneType, x, y));
        }
        rows.push_back(emitInstruction(IROp::VecConstruct, rowType, lanes, loc));
    }
    return emitInstruction(IROp::MatConstruct, type, rows, loc);
}

// Whether a vector began without a value and has only got single components
// since, all of them perhaps, in one of the arms of an if as well.
bool IRBuilder::insertsIntoUnwritten(IRValueID value) const
{
    std::vector<IRValueID> pending{value};
    std::unordered_set<IRValueID> seen;
    while (!pending.empty())
    {
        const IRValueID id = pending.back();
        pending.pop_back();
        if (!seen.insert(id).second) continue;
        // An out parameter begins as InvalidIRValue.
        if (id == InvalidIRValue || valueType(id).baseType == IRType::Void) return true;
        for (const auto& global : module_->globals)
            if (global.valueId == id && global.declaredStatic && global.initialValue.empty() &&
                global.initialIntValues.empty() && global.storage != StorageQualifier::Const) return true;
        for (const auto& block : currentFunction_->blocks)
            for (const auto& instruction : block->instructions)
            {
                if (instruction->result != id) continue;
                if (instruction->op == IROp::VecInsert) pending.push_back(instruction->operands[0]);
                if (instruction->op == IROp::Select)
                    pending.insert(pending.end(), instruction->operands.begin() + 1, instruction->operands.end());
            }
    }
    return false;
}

// Whether a row or matrix that was put together from parts has a part that
// nothing has written: its value has no definition.  Of a vector or matrix that a
// number or row is taken from, only that part counts.
bool IRBuilder::holdsUnwritten(IRValueID value) const
{
    const auto definition = [&](IRValueID id) -> const IRInstruction* {
        for (const auto& block : currentFunction_->blocks)
            for (const auto& instruction : block->instructions)
                if (instruction->result == id) return instruction.get();
        return nullptr;
    };
    std::vector<IRValueID> pending{value};
    std::unordered_set<IRValueID> seen;
    while (!pending.empty())
    {
        const IRValueID id = pending.back();
        pending.pop_back();
        if (!seen.insert(id).second) continue;
        if (valueType(id).baseType == IRType::Void) return true;
        const IRInstruction* made = definition(id);
        if (!made) continue;
        if (made->op == IROp::MatConstruct || made->op == IROp::VecConstruct)
            pending.insert(pending.end(), made->operands.begin(), made->operands.end());
        if (made->op != IROp::VecExtract || made->operands.empty()) continue;
        const IRInstruction* whole = definition(made->operands[0]);
        int32_t part = -1;
        if (whole && made->operands.size() == 2 && extractIntScalar(*currentFunction_, made->operands[1], part) && part >= 0)
        {
            const IRTypeInfo& type = whole->resultType;
            const size_t count = whole->operands.size(), at = static_cast<size_t>(part);
            const bool rows = whole->op == IROp::MatConstruct && count == static_cast<size_t>(type.matrixRows);
            const bool lanes = whole->op == IROp::VecConstruct && count == static_cast<size_t>(type.vectorSize);
            if ((rows || lanes) && at < count)
            {
                pending.push_back(whole->operands[at]);
                continue;
            }
        }
        pending.push_back(made->operands[0]);
    }
    return false;
}

// The operand that a VecConstruct of single numbers has for this lane, if it is
// one number of exactly this type.
IRValueID IRBuilder::constructedLane(IRValueID vector, int lane, const IRTypeInfo& laneType) const
{
    for (const auto& block : currentFunction_->blocks)
        for (const auto& instruction : block->instructions)
        {
            if (instruction->result != vector) continue;
            if (instruction->op != IROp::VecConstruct || !instruction->resultType.isVector() ||
                !sameNumberKind(instruction->resultType.elementType, laneType.baseType) ||
                instruction->operands.size() != static_cast<size_t>(instruction->resultType.vectorSize))
                return InvalidIRValue;
            const IRValueID selected = instruction->operands[static_cast<size_t>(lane)];
            const IRTypeInfo type = valueType(selected);
            return type.isScalar() && type.arraySize == 0 && sameNumberKind(type.baseType, laneType.baseType)
                ? selected : InvalidIRValue;
        }
    return InvalidIRValue;
}

// The number that was stored in a component of a vector, if nothing has been
// stored there since and it is better read without the vector: one that t[0] = x;
// stored, and a known whole number or bool, which has to stay known beside an
// unsigned number and as an array index.
IRValueID IRBuilder::insertedLane(IRValueID vector, int lane, const IRTypeInfo& laneType) const
{
    const IRType kind = laneType.baseType;
    if (!laneType.isScalar() || laneType.arraySize != 0) return InvalidIRValue;
    for (;;)
    {
        const IRInstruction* insert = nullptr;
        for (const auto& block : currentFunction_->blocks)
            for (const auto& instruction : block->instructions)
                if (instruction->result == vector && instruction->op == IROp::VecInsert) insert = instruction.get();
        if (vector == InvalidIRValue || !insert || insert->operands.size() != 2) return InvalidIRValue;
        if (insert->componentIndex == lane)
        {
            const IRTypeInfo stored = valueType(insert->operands[1]);
            const bool whole = kind == IRType::Int32 || kind == IRType::UInt32;
            const bool known = dynamic_cast<const IRConstant*>(currentFunction_->getValue(insert->operands[1])) != nullptr;
            // Converting a run-time whole number is shorter from the vector.
            if (whole ? !known : !insert->storedByIndex && !(known && kind == IRType::Bool)) return InvalidIRValue;
            return stored.isScalar() && stored.arraySize == 0 &&
                   (stored.baseType == kind || sameNumberKind(stored.baseType, kind)) ? insert->operands[1] : InvalidIRValue;
        }
        vector = insert->operands[0];
    }
}

// The matrix and the elements of it that an expression names, in its order:
// m[1], m[1].yx, m[1][2], m._m01_m10 and any swizzle or index of these.  False
// for anything else and for an index that is not known.
bool IRBuilder::matrixElements(ExprNode* target, ExprNode*& matrix, std::vector<std::pair<int, int>>& elements)
{
    if (target->kind == ExprKind::MemberAccess)
    {
        auto* member = static_cast<MemberAccessExpr*>(target);
        if (member->isMatrixSwizzle)
        {
            matrix = member->object.get();
            for (const auto& element : member->matrixSwizzle)
                elements.emplace_back(static_cast<int>(element.first), static_cast<int>(element.second));
            return true;
        }
        std::vector<std::pair<int, int>> whole;
        if (!member->isSwizzle || !matrixElements(member->object.get(), matrix, whole)) return false;
        for (int i = 0; i < member->swizzleLength; ++i)
        {
            const size_t lane = static_cast<size_t>(member->swizzleIndices[i]);
            if (lane >= whole.size()) return false;
            elements.push_back(whole[lane]);
        }
        return true;
    }
    if (target->kind != ExprKind::Index) return false;
    auto* index = static_cast<IndexExpr*>(target);
    ExprNode* array = index->array.get();
    const IRTypeInfo type = getExprType(array);
    std::vector<std::pair<int, int>> whole;
    const bool row = type.isMatrix() && !type.isArray();
    if (!row && !matrixElements(array, matrix, whole)) return false;
    int32_t at = 0;
    if (exprHasSideEffects(index->index.get()) ||
        !extractIntScalar(*currentFunction_, buildExpr(index->index.get()), at) || at < 0) return false;
    if (!row)
    {
        if (static_cast<size_t>(at) >= whole.size()) return false;
        elements.push_back(whole[static_cast<size_t>(at)]);
        return true;
    }
    if (at >= type.matrixRows) return false;
    matrix = array;
    for (int c = 0; c < type.matrixCols; ++c) elements.emplace_back(static_cast<int>(at), c);
    return true;
}

// A store to single elements of a matrix: m[1][2], m[1].yx, m._m01_m10.  The rows
// that it touches are rebuilt from their elements and the matrix is assigned as a
// whole.  Elements known from an earlier store are taken over directly, so a new
// matrix that is filled element by element reads nothing of its undefined start.
// False if the target has another shape or an index that is not known.
bool IRBuilder::storeMatrixElements(ExprNode* target, IRValueID value)
{
    ExprNode* object = nullptr;
    std::vector<std::pair<int, int>> elements;
    // A whole row is assigned as one part of the matrix, not by elements.
    if (target->kind == ExprKind::Index && getExprType(static_cast<IndexExpr*>(target)->array.get()).isMatrix())
        return false;
    if (!matrixElements(target, object, elements)) return false;
    const IRTypeInfo matrixType = getExprType(object);
    if (!matrixType.isMatrix() || matrixType.isArray() || matrixType.matrixCols < 2 || exprHasSideEffects(object))
        return false;
    for (const auto& [r, c] : elements)
        if (r < 0 || r >= matrixType.matrixRows || c < 0 || c >= matrixType.matrixCols) return false;

    IRTypeInfo laneType;
    laneType.baseType = laneType.elementType =
        matrixType.elementType == IRType::Float16 ? IRType::Float32 : matrixType.elementType;
    laneType.vectorSize = 1;
    IRTypeInfo rowType = laneType;
    rowType.vectorSize = matrixType.matrixCols;
    rowType.baseType = matrixType.matrixCols == 2 ? IRType::Vec2
                     : matrixType.matrixCols == 3 ? IRType::Vec3 : IRType::Vec4;
    const auto part = [&](const IRTypeInfo& type, IRValueID whole, int index) {
        return emitInstruction(IROp::VecExtract, type, {whole, createConstant(static_cast<int32_t>(index))}, target->loc);
    };
    // The number for one element, as a float if the matrix has floats or halves.
    const auto stored = [&](int index) {
        const IRTypeInfo given = valueType(value);
        IRTypeInfo type = given;
        IRValueID number = value;
        if (elements.size() > 1)
        {
            type = laneType;
            if (given.isVector()) type.baseType = type.elementType = given.elementType;
            number = part(type, value, index);
        }
        if (laneType.baseType != IRType::Float32 || !type.isScalar() || type.arraySize != 0 ||
            (type.baseType != IRType::Int32 && type.baseType != IRType::UInt32 && type.baseType != IRType::Bool &&
             type.baseType != IRType::Float16))
            return number;
        std::vector<float> known;
        if (extractFloatComponents(*currentFunction_, number, known) && known.size() == 1)
            return createConstant(laneType, known[0]);
        return emitInstruction(type.baseType == IRType::Float16 ? IROp::HalfToFloat : IROp::IntToFloat, laneType,
                               {number}, target->loc);
    };
    const IRValueID current = buildExpr(object);
    std::vector<IRValueID> rows;
    for (int r = 0; r < matrixType.matrixRows; ++r)
    {
        IRValueID row = constructedMatrixRow(current, r, rowType);
        if (row == InvalidIRValue) row = part(rowType, current, r);
        std::vector<IRValueID> lanes(static_cast<size_t>(matrixType.matrixCols), InvalidIRValue);
        bool touched = false;
        for (size_t i = 0; i < elements.size(); ++i)
            if (elements[i].first == r)
            {
                lanes[static_cast<size_t>(elements[i].second)] = stored(static_cast<int>(i));
                touched = true;
            }
        if (touched)
        {
            for (int c = 0; c < matrixType.matrixCols; ++c)
            {
                IRValueID& lane = lanes[static_cast<size_t>(c)];
                if (lane == InvalidIRValue) lane = constructedLane(row, c, laneType);
                if (lane == InvalidIRValue) lane = part(laneType, row, c);
            }
            row = emitInstruction(IROp::VecConstruct, rowType, lanes, target->loc);
        }
        rows.push_back(row);
    }
    buildAssignment(object, emitInstruction(IROp::MatConstruct, matrixType, rows, target->loc));
    return true;
}

// Keep the scalar's conversion separate from its shape: VecConstruct only
// packs lanes and cannot truncate a float just because its result is intN.
IRValueID IRBuilder::emitScalarVectorBroadcast(const IRTypeInfo& sourceType,
                                               const IRTypeInfo& targetType,
                                               IRValueID value, const SourceLocation& loc,
                                               std::optional<BaseType> targetBase)
{
    if (value == InvalidIRValue) return value;
    if (!sourceType.isScalar() || sourceType.arraySize != 0 ||
        !targetType.isVector() || targetType.arraySize != 0)
    {
        error(loc, "scalar-vector broadcast requires a scalar and a non-array vector");
        return InvalidIRValue;
    }
    if (IRValueID folded = tryFoldVecConstruct(targetType, {value}, targetBase);
        folded != InvalidIRValue)
        return folded;
    if (targetType.elementType == IRType::Bool)
        return emitNumericToBool(sourceType, targetType, value, loc);

    IRTypeInfo elementType = sourceType;
    elementType.baseType = targetType.elementType;
    elementType.elementType = targetType.elementType;
    const IRType from = sourceType.baseType, to = targetType.elementType;
    const auto integer = [](IRType type) {
        return type == IRType::Int32 || type == IRType::UInt32 || type == IRType::Bool;
    };
    const auto numeric = [&](IRType type) {
        return integer(type) || type == IRType::Float32 || type == IRType::Float16;
    };
    if (!numeric(from) || !numeric(to))
    {
        error(loc, "scalar-vector broadcast requires numeric element types");
        return InvalidIRValue;
    }
    // Preserve existing integer-family constructor/storage behavior. A bool
    // lane is already canonical 0/1; no unsupported Bitcast is needed to pack
    // it into an integer vector. This does not add signedness-cast semantics.
    if (from != to && !(integer(from) && integer(to)))
    {
        IROp conversion = IROp::Bitcast;
        if ((from == IRType::Float32 || from == IRType::Float16) &&
            (to == IRType::Int32 || to == IRType::UInt32))
            conversion = IROp::FloatToInt;
        else if ((from == IRType::Int32 || from == IRType::UInt32 || from == IRType::Bool) &&
                 (to == IRType::Float32 || to == IRType::Float16))
            conversion = IROp::IntToFloat;
        else if (from == IRType::Float32 && to == IRType::Float16)
            conversion = IROp::FloatToHalf;
        else if (from == IRType::Float16 && to == IRType::Float32)
            conversion = IROp::HalfToFloat;
        value = emitInstruction(conversion, elementType, {value}, loc);
    }
    // The expression was already evaluated by the caller. Every lane reuses
    // this one converted SSA value, including for postincrement arguments.
    return emitInstruction(IROp::VecConstruct, targetType, {value}, loc);
}

// Convert one scalar lane between numeric element types.
IRValueID IRBuilder::emitScalarConversion(const IRTypeInfo& fromType, const IRTypeInfo& targetType,
                                          IRValueID lane, const SourceLocation& loc)
{
    const IRType from = fromType.baseType, to = targetType.baseType;
    if (from == to) return lane;
    if ((from == IRType::Float32 || from == IRType::Float16) &&
        (to == IRType::Int32 || to == IRType::UInt32))
        return emitInstruction(IROp::FloatToInt, targetType, {lane}, loc);
    if (from == IRType::Float32 && to == IRType::Float16)
        return emitInstruction(IROp::FloatToHalf, targetType, {lane}, loc);
    if (from == IRType::Float16 && to == IRType::Float32)
        return emitInstruction(IROp::HalfToFloat, targetType, {lane}, loc);
    if ((from == IRType::Int32 || from == IRType::UInt32) &&
        (to == IRType::Float32 || to == IRType::Float16))
    {
        // float q[2] = {1, 2} holds constants, so q[0] can be an index.
        const IRValueID folded = tryFoldUnaryOp(IROp::IntToFloat, targetType, lane);
        return folded != InvalidIRValue ? folded : emitInstruction(IROp::IntToFloat, targetType, {lane}, loc);
    }
    return lane;
}

// A vector stored into a numeric scalar keeps lane x, converted to the
// scalar's type (measured on the established compiler; allowsScalarNarrowing).
IRValueID IRBuilder::emitScalarNarrowing(const IRTypeInfo& sourceType, const IRTypeInfo& targetType,
                                         IRValueID value, const SourceLocation& loc)
{
    IRTypeInfo laneType = targetType;
    laneType.baseType = sourceType.elementType;
    if (const IRValueID whole = wholeConstantVector(targetType.baseType, sourceType, value); whole != InvalidIRValue)
    {
        value = whole;
        laneType.baseType = targetType.baseType;
    }
    const IRValueID lane = emitInstruction(IROp::VecExtract, laneType,
        {value, createConstant(static_cast<int32_t>(0))}, loc);
    return emitScalarConversion(laneType, targetType, lane, loc);
}

// A vector returned from a function declared to return a numeric scalar
// keeps lane x (measured: float f() { return t.zyx; } is t.z).
IRValueID IRBuilder::narrowToScalar(TypeNode* declared, ExprNode* valueExpr, IRValueID value)
{
    if (!declared || !valueExpr || value == InvalidIRValue) return value;
    const IRTypeInfo to = getIRType(declared);
    const IRTypeInfo from = getExprType(valueExpr);
    if (!from.isMatrix())
        if (const IRValueID known = foldNarrowConstantConversion(declared, value, valueExpr); known != value) return known;
    if (from.isMatrix() && (to.isScalar() || to.isVector()))
        return emitMatrixComponents(from, to, value, valueExpr->loc);
    // A function that returns bool gives 0 or 1, also where the result is
    // used as a number (measured: bool g(float v){return v;} is 1 for 1.5).
    const auto element = [](const IRTypeInfo& t) { return t.isVector() ? t.elementType : t.baseType; };
    const auto width = [](const IRTypeInfo& t) { return t.isVector() ? t.vectorSize : 1; };
    if (element(to) == IRType::Bool && element(from) != IRType::Bool && to.arraySize == 0 && from.arraySize == 0 &&
        !to.isMatrix() && !from.isMatrix() && width(to) == width(from))
        return emitNumericToBool(from, to, value, valueExpr->loc);
    value = convertToInteger(to, value, valueExpr->loc, holdsFloats(from));
    if (to.isVector() || to.isMatrix() || to.arraySize != 0 || to.baseType == IRType::Void ||
        to.baseType == IRType::Bool || getStructFields(declared))
        return value;
    if (!from.isVector() || from.isMatrix() || from.arraySize != 0)
        return value;
    return emitScalarNarrowing(from, to, value, valueExpr->loc);
}

IRValueID IRBuilder::emitMatrixComponents(const IRTypeInfo& sourceType,
                                         const IRTypeInfo& targetType,
                                         IRValueID value, const SourceLocation& loc)
{
    if (value == InvalidIRValue) return value;
    const int width = targetType.isVector() ? targetType.vectorSize : 1;
    const bool scalar = targetType.isScalar();
    if (sourceType.arraySize != 0 || targetType.arraySize != 0 ||
        !sourceType.isMatrix() || sourceType.elementType != IRType::Float32 ||
        (!scalar && !targetType.isVector()) ||
        (scalar ? targetType.baseType : targetType.elementType) != IRType::Float32 ||
        sourceType.matrixRows < 1 || sourceType.matrixRows > 4 ||
        sourceType.matrixCols < 1 || sourceType.matrixCols > 4 || width < 1 || width > 4 ||
        (!scalar && ((sourceType.matrixRows != 1 && sourceType.matrixCols != 1 &&
                      width != sourceType.matrixRows * sourceType.matrixCols) ||
                     ((sourceType.matrixRows == 1 || sourceType.matrixCols == 1) &&
                      width > std::max(sourceType.matrixRows, sourceType.matrixCols)))))
    {
        error(loc, "matrix component conversion requires a float scalar or a non-widening float vector from a one-dimensional float matrix");
        return InvalidIRValue;
    }
    const IRTypeInfo rowType = sourceType.matrixCols == 1 ? IRTypeInfo::Float() :
        sourceType.matrixCols == 2 ? IRTypeInfo::Float2() :
        sourceType.matrixCols == 3 ? IRTypeInfo::Float3() : IRTypeInfo::Float4();
    std::vector<IRValueID> lanes;
    // A two-dimensional matrix converts only when the vector holds exactly
    // its components (measured: float4(float2x2) is m00 m01 m10 m11, row-major;
    // float3(float2x3) and float4(float3x3) are C1033).
    const bool flat2d = sourceType.matrixRows != 1 && sourceType.matrixCols != 1;
    for (int i = 0; i < width; ++i)
    {
        // Extract rows first: a matrix's VecExtract index denotes a row,
        // while a vector's denotes a lane. Reuse the already evaluated value.
        const int row = flat2d ? i / sourceType.matrixCols : (sourceType.matrixCols == 1 ? i : 0);
        const int col = flat2d ? i % sourceType.matrixCols : i;
        IRValueID lane = emitInstruction(IROp::VecExtract, rowType,
            {value, createConstant(static_cast<int32_t>(row))}, loc);
        if (sourceType.matrixCols != 1)
            lane = emitInstruction(IROp::VecExtract, IRTypeInfo::Float(),
                {lane, createConstant(static_cast<int32_t>(col))}, loc);
        lanes.push_back(lane);
    }
    return scalar ? lanes.front() : emitInstruction(IROp::VecConstruct, targetType, lanes, loc);
}

IRValueID IRBuilder::emitScalarMatrixBroadcast(const IRTypeInfo& sourceType,
                                               const IRTypeInfo& targetType,
                                               IRValueID value, const SourceLocation& loc)
{
    if (value == InvalidIRValue) return value;
    if (!sourceType.isScalar() || sourceType.arraySize != 0 || targetType.arraySize != 0 ||
        !targetType.isMatrix() || (targetType.elementType != IRType::Float32 && targetType.elementType != IRType::Float16) ||
        targetType.matrixRows < 1 || targetType.matrixRows > 4 ||
        targetType.matrixCols < 1 || targetType.matrixCols > 4)
    {
        error(loc, "scalar-to-matrix conversion requires a scalar and a float or half matrix (scalar-matrix-broadcast)");
        return InvalidIRValue;
    }
    // A half stays one in a half matrix, and a number is rounded.
    const bool half = targetType.elementType == IRType::Float16;
    if (!half || sourceType.baseType != IRType::Float16) value = prepareFloatMatrixScalar(sourceType, value, loc);
    if (value == InvalidIRValue) return value;
    if (half)
    {
        IRTypeInfo part = valueType(value);
        value = convertComponents(BaseType::Half, part, value, loc);
    }
    return emitInstruction(IROp::MatConstruct, targetType,
        std::vector<IRValueID>(targetType.matrixRows * targetType.matrixCols, value), loc);
}

IRValueID IRBuilder::prepareFloatMatrixScalar(const IRTypeInfo& sourceType,
                                              IRValueID value, const SourceLocation& loc)
{
    if (value == InvalidIRValue) return value;
    const IRType from = sourceType.baseType;
    if (from == IRType::Float32 && sourceType.isScalar() && !sourceType.isArray()) return value;
    const bool whole = from == IRType::Int32 || from == IRType::UInt32 || from == IRType::Bool;
    if (!sourceType.isScalar() || sourceType.isArray() || (!whole && from != IRType::Float16))
    {
        error(loc, "float matrix arithmetic requires a scalar number (scalar-matrix-source-type)");
        return InvalidIRValue;
    }
    // Convert once, then reuse that SSA value. A postincrement argument
    // must not run again for each lane, and a scalar id is not a matrix.
    const IROp op = whole ? IROp::IntToFloat : IROp::HalfToFloat;
    const IRValueID folded = tryFoldUnaryOp(op, IRTypeInfo::Float(), value);
    return folded != InvalidIRValue ? folded : emitInstruction(op, IRTypeInfo::Float(), {value}, loc);
}

// The type a value carries: the value map holds constants only, inputs and
// instruction results have theirs on parameters and instructions.
IRTypeInfo IRBuilder::valueType(IRValueID value) const
{
    if (!currentFunction_ || value == InvalidIRValue) return IRTypeInfo::Void();
    if (const IRValue* held = currentFunction_->getValue(value)) return held->type;
    for (const auto& parameter : currentFunction_->parameters)
        if (parameter.valueId == value) return parameter.type;
    for (const auto& block : currentFunction_->blocks)
        for (const auto& instruction : block->instructions)
            if (instruction->result == value) return instruction->resultType;
    // A member of a uniform struct is read by the uniform's own name.
    for (const auto& global : module_->globals)
        if (global.valueId == value) return global.type;
    return IRTypeInfo::Void();
}

// Whether every lane of a value is a whole number whatever the inputs are:
// `int k = floor(t.x);` needs no truncation.  A value that depends on itself
// (a loop's carried value) is whole when everything else it takes is.
// `signedZero` false also asks that it is never -0, as ceil(-0.25) is: only
// floor, round and sign, and vectors of them, are known not to give one.
bool IRBuilder::holdsWholeNumbers(IRValueID value, std::unordered_set<IRValueID>& open, bool signedZero) const
{
    if (value == InvalidIRValue || !currentFunction_) return false;
    if (const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(value)))
    {
        const auto whole = [signedZero](float f) {
            return std::trunc(f) == f && (signedZero || f != 0 || !std::signbit(f));
        };
        if (const auto* f = std::get_if<float>(&constant->value)) return whole(*f);
        if (const auto* many = std::get_if<std::vector<float>>(&constant->value))
            return std::all_of(many->begin(), many->end(), whole);
        return true;
    }
    if (!open.insert(value).second) return true;
    for (const auto& block : currentFunction_->blocks)
        for (const auto& instruction : block->instructions)
        {
            if (instruction->result != value) continue;
            size_t first = 0;
            if (!signedZero)
                switch (instruction->op)
                {
                case IROp::Floor: case IROp::Round: case IROp::Sign:
                    return true;
                case IROp::VecConstruct: case IROp::VecShuffle: case IROp::VecInsert: case IROp::VecExtract:
                    break;
                default:
                    return false;
                }
            switch (instruction->op)
            {
            case IROp::FloatToInt: case IROp::Floor: case IROp::Ceil: case IROp::Round: case IROp::Trunc:
            case IROp::Sign: case IROp::Step: case IROp::CmpEq: case IROp::CmpNe: case IROp::CmpLt:
            case IROp::CmpLe: case IROp::CmpGt: case IROp::CmpGe: case IROp::LogicalAnd:
            case IROp::LogicalOr: case IROp::LogicalNot:
                return true;
            case IROp::Select:
                first = 1;
                break;
            case IROp::Add: case IROp::Sub: case IROp::Mul: case IROp::Neg: case IROp::Abs: case IROp::Min:
            case IROp::Max: case IROp::IntToFloat: case IROp::HalfToFloat: case IROp::VecConstruct:
            case IROp::VecShuffle: case IROp::VecInsert:
                break;
            case IROp::VecExtract:
                return holdsWholeNumbers(instruction->operands[0], open, signedZero);
            default:
                return false;
            }
            for (size_t i = first; i < instruction->operands.size(); ++i)
                if (!holdsWholeNumbers(instruction->operands[i], open, signedZero)) return false;
            return instruction->operands.size() > first;
        }
    return false;
}

// The whole numbers of an integer constant, one for each lane.
bool IRBuilder::integerLanes(IRValueID id, std::vector<int64_t>& out) const
{
    const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(id));
    if (!constant) return false;
    if (const auto* i = std::get_if<int32_t>(&constant->value)) out = {*i};
    else if (const auto* u = std::get_if<uint32_t>(&constant->value)) out = {*u};
    else if (const auto* floats = std::get_if<std::vector<float>>(&constant->value);
             floats && constant->type.isVector())
    {
        out = constant->intValues;
        if (out.size() == floats->size()) return true;
        out.clear();
        for (const float lane : *floats)
        {
            if (lane != std::trunc(lane) || std::fabs(lane) > 16777216.0f) return false;
            out.push_back(static_cast<int64_t>(lane));
        }
    }
    else return false;
    return true;
}

// The same for a vector whose components were written one by one, or a choice
// that is known here.
bool IRBuilder::knownIntegerLanes(IRValueID id, std::vector<int64_t>& out) const
{
    if (integerLanes(id, out)) return true;
    std::vector<double> lanes;
    if (!exactLanes(id, lanes)) return false;
    out.clear();
    for (const double lane : lanes)
    {
        if (lane != std::trunc(lane) || std::fabs(lane) > 4294967296.0) return false;
        out.push_back(static_cast<int64_t>(lane));
    }
    return true;
}

// Beyond this a float does not hold every whole number.
static bool isLargeInteger(int64_t number) { return number > 16777216 || number < -16777216; }

const IRInstruction* IRBuilder::definitionOf(IRValueID id, LaneSearch& search) const
{
    if (search.definitions.empty())
        for (const auto& block : currentFunction_->blocks)
            for (const auto& instruction : block->instructions)
                if (instruction->result != InvalidIRValue)
                    search.definitions[instruction->result] = instruction.get();
    const auto found = search.definitions.find(id);
    return found == search.definitions.end() ? nullptr : found->second;
}

// The width of a constant or an instruction's result, 0 for anything else.
size_t IRBuilder::laneCount(IRValueID id, LaneSearch& search) const
{
    const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(id));
    const IRInstruction* definition = constant ? nullptr : definitionOf(id, search);
    const IRTypeInfo* type = constant ? &constant->type : definition ? &definition->resultType : nullptr;
    if (!type || type->isMatrix() || type->arraySize != 0) return 0;
    return type->isVector() ? static_cast<size_t>(type->vectorSize) : 1;
}

static uint64_t laneKey(IRValueID id, size_t lane) { return (static_cast<uint64_t>(id) << 8) | lane; }

// The value that wrote this lane of `id`: writes of other components (v.y = x,
// v[1] = x) are passed over, and so is an if where no branch wrote the lane.
// If a branch wrote it, the if itself is the writer, whatever the values are
// (measured).
IRValueID IRBuilder::laneWriter(IRValueID id, size_t lane, LaneSearch& search) const
{
    if (const auto known = search.writers.find(laneKey(id, lane)); known != search.writers.end())
        return known->second;
    const LaneSearch::Step step(search);
    if (step.tooDeep()) return id;
    IRValueID writer = id;
    while (const IRInstruction* definition = definitionOf(writer, search))
    {
        const bool component = static_cast<size_t>(definition->componentIndex) != lane;
        if (component && definition->op == IROp::VecInsert && definition->operands.size() == 2)
            writer = definition->operands[0];
        else if (component && definition->elementStoreBase != InvalidIRValue)
            writer = definition->elementStoreBase;
        else if (definition->op == IROp::Select && definition->operands.size() == 3 &&
                 definition->operands[1] != definition->operands[2])
        {
            const IRValueID source = laneWriter(definition->operands[1], lane, search);
            if (source != laneWriter(definition->operands[2], lane, search)) break;
            writer = source;
        }
        else break;
    }
    return search.writers[laneKey(id, lane)] = writer;
}

// One lane of a value that is known here: of a constant, of a vector whose
// components were written one by one (`v.x = 1; v.y *= 3f;`), or of + - * / and
// - of such values.  A constructor with a run-time part is not looked into, as
// in the established compiler (measured).
std::optional<double> IRBuilder::numberLane(IRValueID id, size_t lane, LaneSearch& search) const
{
    const LaneSearch::Step step(search);
    if (id == InvalidIRValue || step.tooDeep()) return std::nullopt;
    id = laneWriter(id, lane, search);
    const uint64_t key = laneKey(id, lane);
    if (const auto known = search.numbers.find(key); known != search.numbers.end()) return known->second;
    std::optional<double>& out = search.numbers[key];   // references stay valid in an unordered_map
    if (const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(id)))
    {
        double value = 0;
        if (constant->type.isMatrix() || constant->type.arraySize != 0) return out;
        if (const auto* v = std::get_if<std::vector<float>>(&constant->value))
        {
            if (lane >= v->size()) return out;
            value = (*v)[lane];
            if (search.exact && lane < constant->intValues.size() &&
                (constant->type.elementType == IRType::Int32 || constant->type.elementType == IRType::UInt32))
                value = static_cast<double>(constant->intValues[lane]);
        }
        else if (lane != 0) return out;
        else if (const auto* f = std::get_if<float>(&constant->value)) value = *f;
        else if (const auto* i = std::get_if<int32_t>(&constant->value)) value = *i;
        else if (const auto* u = std::get_if<uint32_t>(&constant->value)) value = *u;
        else if (const auto* b = std::get_if<bool>(&constant->value)) value = *b ? 1.0 : 0.0;
        else return out;
        if (std::isfinite(value)) out = value;
        return out;
    }
    const IRInstruction* definition = definitionOf(id, search);
    if (!definition || definition->operands.empty() || lane >= laneCount(id, search)) return out;
    const std::vector<IRValueID>& operands = definition->operands;
    const auto operand = [&](size_t which) {
        return numberLane(operands[which], laneCount(operands[which], search) == 1 ? 0 : lane, search);
    };
    switch (definition->op)
    {
    case IROp::VecInsert:
        if (operands.size() == 2) out = numberLane(operands[1], 0, search);
        break;
    case IROp::VecConstruct:
        if (definition->elementStoreBase != InvalidIRValue && lane < operands.size())
            out = numberLane(operands[lane], 0, search);
        break;
    case IROp::VecExtract:
    {
        // v.y has the lane in the instruction, v[1] as a second operand.
        const std::optional<double> index = operands.size() > 1 ? numberLane(operands[1], 0, search)
                                                                : std::optional<double>(definition->componentIndex);
        if (index && *index >= 0 && *index < 4) out = numberLane(operands[0], static_cast<size_t>(*index), search);
        break;
    }
    case IROp::VecShuffle:
        if (operands.size() == 1)
            out = numberLane(operands[0], static_cast<size_t>((definition->swizzleMask >> (2 * lane)) & 3), search);
        break;
    case IROp::Select:
        // true ? .1 : .3
        if (operands.size() == 3)
            if (const auto condition = operand(0)) out = operand(*condition != 0 ? 1 : 2);
        break;
    case IROp::CmpEq: case IROp::CmpNe: case IROp::CmpLt: case IROp::CmpLe: case IROp::CmpGt: case IROp::CmpGe:
    {
        // d == 1 in an unrolled loop.
        if (operands.size() != 2) break;
        const auto kind = [&](IRValueID side) {
            const IRTypeInfo type = valueType(side);
            const IRType element = type.isVector() ? type.elementType : type.baseType;
            return element == IRType::Float16 ? IRType::Float32 : element;
        };
        if (kind(operands[0]) != kind(operands[1])) break;
        const auto left = operand(0), right = operand(1);
        if (!left || !right) break;
        const double a = *left, b = *right;
        out = definition->op == IROp::CmpEq ? a == b : definition->op == IROp::CmpNe ? a != b
            : definition->op == IROp::CmpLt ? a < b : definition->op == IROp::CmpLe ? a <= b
            : definition->op == IROp::CmpGt ? a > b : a >= b;
        break;
    }
    case IROp::LogicalNot:
        if (const auto value = operand(0)) out = *value == 0;
        break;
    case IROp::LogicalAnd: case IROp::LogicalOr:
        if (operands.size() == 2)
            if (const auto left = operand(0), right = operand(1); left && right)
                out = definition->op == IROp::LogicalAnd ? *left != 0 && *right != 0 : *left != 0 || *right != 0;
        break;
    case IROp::Neg:
        // -bool2(true, false) is computed by the program: as an unsigned
        // number its -1 stays -1 (measured).
        if (const IRTypeInfo type = valueType(operands[0]);
            search.exact && type.isVector() && type.elementType == IRType::Bool) break;
        if (const auto value = operand(0))
        {
            const IRType element = definition->resultType.isVector() ? definition->resultType.elementType
                                                                     : definition->resultType.baseType;
            // -1u is 4294967295.
            out = search.exact && element == IRType::UInt32 ? static_cast<double>(0u - lowWord(*value)) : -*value;
        }
        break;
    case IROp::Add: case IROp::Sub: case IROp::Mul: case IROp::Div:
    {
        const IRType element = definition->resultType.isVector() ? definition->resultType.elementType
                                                                 : definition->resultType.baseType;
        const bool whole = search.exact && definition->op != IROp::Div &&
                           (element == IRType::Int32 || element == IRType::UInt32);
        if ((element != IRType::Float32 && element != IRType::Float16 && !whole) || operands.size() != 2) break;
        const auto left = operand(0);
        const auto right = left ? operand(1) : std::nullopt;
        if (!left || !right) break;
        if (whole)
        {
            const uint32_t a = lowWord(*left), b = lowWord(*right);
            const uint32_t word = definition->op == IROp::Add ? a + b : definition->op == IROp::Sub ? a - b : a * b;
            out = element == IRType::Int32 ? static_cast<double>(static_cast<int32_t>(word)) : static_cast<double>(word);
            break;
        }
        const float value = static_cast<float>(
            definition->op == IROp::Add ? *left + *right : definition->op == IROp::Sub ? *left - *right
            : definition->op == IROp::Mul ? *left * *right : *left / *right);
        if (std::isfinite(value)) out = value;
        break;
    }
    default:
        break;
    }
    return out;
}

// Every lane of a value that is known here, see numberLane.
bool IRBuilder::numberLanes(IRValueID id, std::vector<double>& out) const
{
    out.clear();
    if (id == InvalidIRValue) return false;
    LaneSearch search;
    const size_t width = laneCount(id, search);
    for (size_t lane = 0; lane < width; ++lane)
    {
        const auto value = numberLane(id, lane, search);
        if (!value) return false;
        out.push_back(*value);
    }
    return !out.empty();
}

// A constant of any number type as fixed; any other value stays.
IRValueID IRBuilder::constantToFixed(IRValueID value)
{
    std::vector<double> lanes;
    if (!numberLanes(value, lanes)) return value;
    std::vector<float> result;
    for (const double lane : lanes) result.push_back(static_cast<float>(fixedValue(lane)));
    if (result.size() == 1) return createConstant(result[0]);
    return createConstant(result.size() == 2 ? IRTypeInfo::Float2() : result.size() == 3 ? IRTypeInfo::Float3()
                          : IRTypeInfo::Float4(), result);
}

// fixed y = c ? 3.0 : 5.0 is 2: a value chosen among numbers that are all known
// here has each of them limited to -2..2, not rounded.  With one run-time value
// among them all stay (measured).
IRValueID IRBuilder::choiceToFixed(IRValueID value, const ExprNode* from)
{
    LaneSearch search;
    const auto known = [&](IRValueID id, std::vector<double>& lanes) {
        const size_t count = laneCount(id, search);
        lanes.clear();
        for (size_t lane = 0; lane < count; ++lane)
        {
            const std::optional<double> number = numberLane(id, lane, search);
            if (!number) return false;
            lanes.push_back(*number);
        }
        return count != 0;
    };
    // One side of true ? a : b, or both of a choice made at run time.
    const auto sides = [&](const IRInstruction& select) {
        std::vector<double> condition;
        const bool decided = known(select.operands[0], condition) && condition.size() == 1;
        return std::pair<bool, bool>(!decided || condition[0] != 0, !decided || condition[0] == 0);
    };
    // The source goes along: a number may have a name, a choice may not.  Nothing
    // is emitted before all numbers are known.
    const auto canLimit = [&](const auto& self, IRValueID id, const ExprNode* e) -> bool {
        std::vector<double> lanes;
        if (known(id, lanes)) return true;
        const TernaryExpr* ternary = choiceBehind(e);
        const IRInstruction* select = ternary ? definitionOf(id, search) : nullptr;
        if (!select || select->op != IROp::Select || select->operands.size() != 3 || select->resultType.isMatrix() ||
            select->resultType.arraySize != 0) return false;
        const auto [first, second] = sides(*select);
        return (!first || self(self, select->operands[1], ternary->thenExpr.get())) &&
               (!second || self(self, select->operands[2], ternary->elseExpr.get()));
    };
    if (!canLimit(canLimit, value, from)) return value;
    const auto convert = [&](const auto& self, IRValueID id) -> IRValueID {
        std::vector<double> lanes;
        if (known(id, lanes))
        {
            std::vector<float> limited;
            for (const double lane : lanes) limited.push_back(static_cast<float>(std::min(std::max(lane, -2.0), 2.0)));
            return limited.size() == 1 ? createConstant(limited[0])
                : createConstant(limited.size() == 2 ? IRTypeInfo::Float2() : limited.size() == 3 ? IRTypeInfo::Float3()
                                 : IRTypeInfo::Float4(), limited);
        }
        const IRInstruction* select = definitionOf(id, search);
        const std::vector<IRValueID> operands = select->operands;
        IRTypeInfo type = select->resultType;
        const SourceLocation loc = select->loc;
        const auto [first, second] = sides(*select);
        (type.isVector() ? type.elementType : type.baseType) = IRType::Float32;
        // A side can be one number for every component: true ? 3.0 : v.
        const auto side = [&](IRValueID operand) {
            const IRValueID limited = self(self, operand);
            return !type.isVector() || valueType(limited).isVector() ? limited
                : emitInstruction(IROp::VecConstruct, type, std::vector<IRValueID>(static_cast<size_t>(type.vectorSize), limited), loc);
        };
        if (!first || !second) return side(operands[first ? 1 : 2]);
        const IRValueID a = side(operands[1]);
        const IRValueID b = side(operands[2]);
        return emitInstruction(IROp::Select, type, {operands[0], a, b}, loc);
    };
    return convert(convert, value);
}

// A whole number that is known here becomes a fixed or a half next to such a
// value: x * k with const int k = 3 is x * 1.99902.  The two sides of a ?: that
// chooses between known numbers are only limited to -2..2 for a fixed, and not
// changed for a half.  A run-time int stays, and in a vertex program the number
// beside it in a ?: does too (all measured).
IRValueID IRBuilder::knownToNarrow(const ExprNode* expr, const ExprNode* other, IRValueID value)
{
    const TypeNode* type = expr->resolvedType.get();
    if (!isNarrowExpr(other) || !type || (type->baseType != BaseType::Int && type->baseType != BaseType::UInt)) return value;
    const IRTypeInfo from = getExprType(const_cast<ExprNode*>(expr));
    if (from.isMatrix() || from.arraySize != 0 || (!from.isScalar() && !from.isVector())) return value;
    const bool half = other->resolvedType->baseType == BaseType::Half;
    IRTypeInfo to = from;
    (from.isVector() ? to.elementType : to.baseType) = half ? IRType::Float16 : IRType::Float32;
    const auto convert = [&](const auto& self, const ExprNode* e, IRValueID id) -> IRValueID {
        std::vector<double> lanes;
        const size_t width = from.isVector() ? static_cast<size_t>(from.vectorSize) : 1;
        if (numberLanes(id, lanes) && (lanes.size() == width || (e != expr && lanes.size() == 1)))
        {
            lanes.resize(width, lanes[0]);
            std::vector<float> numbers;
            for (const double lane : lanes)
                numbers.push_back(static_cast<float>(e == expr ? narrowValue(other->resolvedType->baseType, lane)
                                                     : half ? lane : std::min(std::max(lane, -2.0), 2.0)));
            return from.isVector() ? createConstant(to, numbers) : createConstant(to, numbers[0]);
        }
        LaneSearch search;
        const IRInstruction* select = e->kind == ExprKind::Ternary ? definitionOf(id, search) : nullptr;
        if (!select || select->op != IROp::Select || select->operands.size() != 3)
            return e != expr && module_->shaderStage == ShaderStage::Fragment ? id : InvalidIRValue;
        const auto* ternary = static_cast<const TernaryExpr*>(e);
        const std::vector<IRValueID> operands = select->operands;
        // true ? (i ? 3 : 4) : r is i ? 3 : 4.
        std::vector<double> condition;
        if (numberLanes(operands[0], condition) && condition.size() == 1)
            return condition[0] != 0 ? self(self, ternary->thenExpr.get(), operands[1])
                                     : self(self, ternary->elseExpr.get(), operands[2]);
        const IRValueID a = self(self, ternary->thenExpr.get(), operands[1]);
        const IRValueID b = a == InvalidIRValue ? a : self(self, ternary->elseExpr.get(), operands[2]);
        return b == InvalidIRValue ? b : emitInstruction(IROp::Select, to, {operands[0], a, b}, e->loc);
    };
    const IRValueID result = convert(convert, expr, value);
    return result == InvalidIRValue ? value : result;
}

// + - * / of two constants with a fixed or a half result: both are converted
// to that type first, 1x / 3x is 1 / 1.99902 = 0.5 (measured), and then the
// result, 1000h * 1000h is infinite.  An assignment such as `x += 1h` is
// computed in the wider type and only its result is a fixed.
// A division by 0 is left.
IRValueID IRBuilder::foldNarrowArithmetic(IROp op, BaseType type, const IRTypeInfo& resultType, IRValueID left,
                                          IRValueID right, bool narrowOperands)
{
    if (resultType.isMatrix() || resultType.arraySize != 0) return InvalidIRValue;
    const size_t width = resultType.isVector() ? static_cast<size_t>(resultType.vectorSize) : 1;
    const auto lanes = [&](IRValueID id, std::vector<double>& out) {
        if (!numberLanes(id, out) || (out.size() != 1 && out.size() < width)) return false;
        out.resize(width, out[0]);
        if (narrowOperands)
            for (double& lane : out) lane = narrowValue(type, lane);
        return true;
    };
    std::vector<double> a, b;
    if (!lanes(left, a) || !lanes(right, b)) return InvalidIRValue;
    std::vector<float> result(width);
    for (size_t k = 0; k < width; ++k)
    {
        double lane = 0;
        switch (op)
        {
        case IROp::Add: lane = a[k] + b[k]; break;
        case IROp::Sub: lane = a[k] - b[k]; break;
        case IROp::Mul: lane = a[k] * b[k]; break;
        case IROp::Div: if (b[k] == 0) return InvalidIRValue; lane = a[k] / b[k]; break;
        default: return InvalidIRValue;
        }
        result[k] = static_cast<float>(narrowValue(type, lane));
        // The zero of a half has no sign.
        if (type == BaseType::Half && result[k] == 0) result[k] = 0.0f;
    }
    if (resultType.isVector()) return createConstant(resultType, result);
    const IRValueID id = createConstant(resultType, result[0]);
    if (type == BaseType::Half && narrowOperands && constantLoopDepth_ > 0 && (op == IROp::Add || op == IROp::Sub))
        halfSums_[id] = {left, right, a[0], b[0], op == IROp::Sub};
    return id;
}

// + - * / % of integers whose numbers are known here: every lane wraps at
// 32 bits.  Sums and products of small ints are exact as floats; their code stays
// as it is.  Neg has the right value only.  With an unsigned operand the
// operation is unsigned, whatever the type of the result is.
IRValueID IRBuilder::foldIntegerNumbers(IROp op, const IRTypeInfo& resultType, IRValueID left, IRValueID right,
                                        bool unsignedOperand)
{
    const bool negates = op == IROp::Neg;
    if (negates) op = IROp::Sub;
    const BinaryOp operation = op == IROp::Add ? BinaryOp::Add : op == IROp::Sub ? BinaryOp::Sub
                             : op == IROp::Mul ? BinaryOp::Mul : op == IROp::Div ? BinaryOp::Div
                             : op == IROp::And ? BinaryOp::BitwiseAnd : op == IROp::Or ? BinaryOp::BitwiseOr
                             : op == IROp::Xor ? BinaryOp::BitwiseXor : op == IROp::Shl ? BinaryOp::ShiftLeft
                             : op == IROp::Shr ? BinaryOp::ShiftRight : BinaryOp::Mod;
    if (operation == BinaryOp::Mod && op != IROp::Mod) return InvalidIRValue;
    const bool bits = isBitOp(op);
    std::vector<int64_t> a{0}, b;
    const IRType element = resultType.isVector() ? resultType.elementType : resultType.baseType;
    const bool unsignedResult = element == IRType::UInt32;
    const bool isUnsigned = unsignedResult || unsignedOperand;
    if (resultType.isMatrix() || resultType.arraySize != 0 || (!unsignedResult && element != IRType::Int32) ||
        (!negates && !knownIntegerLanes(left, a)) || !knownIntegerLanes(right, b))
        return InvalidIRValue;
    const size_t width = resultType.isVector() ? static_cast<size_t>(resultType.vectorSize) : 1;
    if (a.size() == 1) a.resize(width, a[0]);
    if (b.size() == 1) b.resize(width, b[0]);
    if (a.size() < width || b.size() < width) return InvalidIRValue;
    std::vector<float> floats(width);
    std::vector<int64_t> integers(width);
    bool large = false;
    for (size_t k = 0; k < width; ++k)
    {
        const auto lane = bits ? foldBits(operation, a[k], b[k], isUnsigned)
                               : foldIntegers(operation, a[k], b[k], isUnsigned);
        if (!lane) return InvalidIRValue;
        // Two numbers of at most 32 bits: the product fits, before it wraps.
        const int64_t whole = op == IROp::Add ? a[k] + b[k] : op == IROp::Sub ? a[k] - b[k]
                            : op == IROp::Mul && !isUnsigned ? a[k] * b[k] : *lane;
        large = large || isLargeInteger(a[k]) || isLargeInteger(b[k]) || isLargeInteger(whole);
        integers[k] = wrapInteger(*lane, unsignedResult);
        floats[k] = static_cast<float>(integers[k]);
    }
    if (!isUnsigned && !large && !bits && op != IROp::Div && op != IROp::Mod) return InvalidIRValue;
    if (!resultType.isVector())
        return unsignedResult ? createConstant(static_cast<uint32_t>(integers[0]))
                          : createConstant(static_cast<int32_t>(integers[0]));
    return createConstant(resultType, floats, integers);
}

// & | ^ << >> of numbers known here, as a value of `result`: a bool is 0 or 1, a
// short or a char keeps its low bits, and a float count of a shift is cut to an
// int.  Invalid for a run-time value, which is refused later.
IRValueID IRBuilder::foldBitOperation(IROp op, TypeNode* result, BinaryExpr* expr, IRValueID left, IRValueID right)
{
    if (!result) return InvalidIRValue;
    const IRTypeInfo type = getIRType(result);
    IRTypeInfo whole = type;
    IRType& element = whole.isVector() ? whole.elementType : whole.baseType;
    if (element != IRType::UInt32) element = IRType::Int32;
    if (IRTypeInfo count = getExprType(expr->right.get()); holdsFloats(count))
    {
        (count.isVector() ? count.elementType : count.baseType) = IRType::Int32;
        right = convertToInteger(count, right, expr->loc, true);
    }
    const IRValueID known = foldIntegerNumbers(op, whole, left, right);
    if (known == InvalidIRValue) return known;
    if (isSmallInteger(result->baseType)) return smallIntegerConstant(result, known, false);
    std::vector<int64_t> lanes;
    if ((type.isVector() ? type.elementType : type.baseType) != IRType::Bool || !knownIntegerLanes(known, lanes))
        return known;
    std::vector<IRValueID> truths;
    for (const int64_t lane : lanes) truths.push_back(createConstant(lane != 0));
    return type.isVector() ? tryFoldVecConstruct(type, truths, BaseType::Bool) : truths[0];
}

// A float value stored where an integer is declared is cut toward zero
// (measured: initializers, assignments, arguments and returned values alike).
// The value itself was bound before, so `int k = t.x;` kept the fraction.
IRValueID IRBuilder::compareIntegerConstants(IROp op, const IRTypeInfo& resultType, IRType leftType, IRType rightType,
                                             IRValueID left, IRValueID right)
{
    const auto integer = [](IRType t) { return t == IRType::Int32 || t == IRType::UInt32; };
    if (!integer(leftType) || !integer(rightType) || resultType.isMatrix() || resultType.arraySize != 0)
        return InvalidIRValue;
    std::vector<int64_t> a, b;
    if (!knownIntegerLanes(left, a) || !knownIntegerLanes(right, b)) return InvalidIRValue;
    const size_t width = resultType.isVector() ? static_cast<size_t>(resultType.vectorSize) : 1;
    if (a.size() == 1) a.resize(width, a[0]);
    if (b.size() == 1) b.resize(width, b[0]);
    if (a.size() < width || b.size() < width) return InvalidIRValue;
    const bool isUnsigned = leftType == IRType::UInt32 || rightType == IRType::UInt32;
    std::vector<float> result(width);
    for (size_t k = 0; k < width; ++k)
    {
        const int64_t x = isUnsigned ? int64_t(static_cast<uint32_t>(a[k])) : a[k];
        const int64_t y = isUnsigned ? int64_t(static_cast<uint32_t>(b[k])) : b[k];
        result[k] = op == IROp::CmpEq ? x == y : op == IROp::CmpNe ? x != y : op == IROp::CmpLt ? x < y
                  : op == IROp::CmpLe ? x <= y : op == IROp::CmpGt ? x > y : x >= y;
    }
    return resultType.isVector() ? createConstant(resultType, result) : createConstant(result[0] != 0);
}

IRValueID IRBuilder::constantToUnsigned(IRValueID value)
{
    const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(value));
    if (!constant) return value;
    if (const auto* number = std::get_if<int32_t>(&constant->value))
        return *number < 0 ? createConstant(static_cast<uint32_t>(*number)) : value;
    const auto* lanes = std::get_if<std::vector<float>>(&constant->value);
    if (!lanes || !constant->type.isVector() || constant->type.elementType != IRType::Int32 ||
        std::none_of(lanes->begin(), lanes->end(), [](float lane) { return lane < 0; }))
        return value;
    IRTypeInfo type = constant->type;
    type.elementType = IRType::UInt32;
    std::vector<float> floats = *lanes;
    std::vector<int64_t> integers = constant->intValues;
    for (float& lane : floats)
        if (lane < 0) lane = static_cast<float>(4294967296.0 + lane);
    for (int64_t& lane : integers)
        if (lane < 0) lane += int64_t(1) << 32;
    return createConstant(type, floats, integers);
}

// A constant vector with each number converted to `element`, int or unsigned int;
// invalid for any other value.
IRValueID IRBuilder::wholeConstantVector(IRType element, const IRTypeInfo& type, IRValueID value)
{
    if ((element != IRType::Int32 && element != IRType::UInt32) || !type.isVector() || type.arraySize != 0 ||
        type.elementType == element || !dynamic_cast<const IRConstant*>(currentFunction_->getValue(value)))
        return InvalidIRValue;
    IRTypeInfo converted = type;
    converted.elementType = element;
    return tryFoldVecConstruct(converted, {value}, element == IRType::Int32 ? BaseType::Int : BaseType::UInt);
}

IRValueID IRBuilder::convertToInteger(const IRTypeInfo& targetType, IRValueID value, const SourceLocation& loc,
                                      bool fromFloat)
{
    const auto element = [](const IRTypeInfo& t) { return t.isVector() ? t.elementType : t.baseType; };
    if (value == InvalidIRValue || targetType.isMatrix() || targetType.arraySize != 0 ||
        (element(targetType) != IRType::Int32 && element(targetType) != IRType::UInt32))
        return value;
    // float f = 3000001024u; keeps that number, and it is too large for an int:
    // int i = f; is the smallest int, as (int)f is (measured).
    if (uint32_t raw = 0; fromFloat && element(targetType) == IRType::Int32)
        if (bool isUnsigned = false; extractIntegerScalar(*currentFunction_, value, raw, isUnsigned) && isUnsigned &&
                                     raw > static_cast<uint32_t>(std::numeric_limits<int32_t>::max()))
            return createConstant(std::numeric_limits<int32_t>::min());
    // `unsigned int k = -1;` is 4294967295, and back it is -1 (measured).
    if (!targetType.isVector())
        if (const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(value)))
        {
            const auto* number = std::get_if<int32_t>(&constant->value);
            const auto* natural = std::get_if<uint32_t>(&constant->value);
            if (targetType.baseType == IRType::UInt32 && number && *number < 0)
                return createConstant(static_cast<uint32_t>(*number));
            if (targetType.baseType == IRType::Int32 && natural)
                return createConstant(static_cast<int32_t>(*natural));
        }
    const IRTypeInfo sourceType = valueType(value);
    // So does each number of a constant vector, before the vector gets shorter.
    if (targetType.isVector())
        if (const IRValueID whole = wholeConstantVector(element(targetType), sourceType, value); whole != InvalidIRValue)
        {
            const IRTypeInfo type = valueType(whole);
            return type.componentCount() > targetType.componentCount() ? emitVectorNarrowing(type, targetType, whole, loc)
                                                                       : whole;
        }
    if (sourceType.isMatrix() || sourceType.arraySize != 0 ||
        (element(sourceType) != IRType::Float32 && element(sourceType) != IRType::Float16) ||
        (sourceType.isVector() && !targetType.isVector()) ||
        (sourceType.isVector() && sourceType.componentCount() < targetType.componentCount()))
        return value;
    // A scalar for an integer vector is cut once; the caller repeats it.
    if (targetType.isVector() && !sourceType.isVector())
        return convertToInteger(element(targetType) == IRType::Int32 ? IRTypeInfo::Int() : IRTypeInfo::UInt(),
                                value, loc);
    // A wider vector keeps its leading lanes, and only these are cut.
    if (sourceType.isVector() && sourceType.componentCount() > targetType.componentCount())
    {
        IRTypeInfo leading = targetType;
        leading.elementType = sourceType.elementType;
        return convertToInteger(targetType, emitVectorNarrowing(sourceType, leading, value, loc), loc);
    }
    if (const IRValueID folded = tryFoldUnaryOp(IROp::FloatToInt, targetType, value); folded != InvalidIRValue)
        return folded;
    std::unordered_set<IRValueID> open;
    // A run-time value keeps its number for an unsigned target too, but -0
    // becomes 0 there (measured with 1.0 / float(k)).
    if (holdsWholeNumbers(value, open, element(targetType) == IRType::Int32)) return value;
    return emitInstruction(IROp::FloatToInt, targetType, {value}, loc);
}

IRValueID IRBuilder::coerceAssignmentValue(ExprNode* target, IRValueID value, const ExprNode* from)
{
    // A float for an unsigned short goes through int, not through unsigned int.
    if (target && target->resolvedType && currentFunction_ && value != InvalidIRValue &&
        isSmallInteger(target->resolvedType->baseType))
        value = smallIntegerConstant(target->resolvedType.get(), value,
                                     from && holdsFloats(getExprType(const_cast<ExprNode*>(from))));
    if (target && target->resolvedType && currentFunction_)
        value = convertToInteger(getExprType(target), value, target->loc,
                                 from && holdsFloats(getExprType(const_cast<ExprNode*>(from))));
    if (value == InvalidIRValue || !target || !currentFunction_)
        return value;

    // One component of a vector keeps its number, w.x = c ? 3.0 : 5.0, as a part
    // of fixed2(c ? 3.0 : 5.0, 1) does when the whole vector is used (measured).
    const ExprNode* whole = target->kind == ExprKind::MemberAccess ? static_cast<const MemberAccessExpr*>(target)->object.get()
                          : target->kind == ExprKind::Index ? static_cast<const IndexExpr*>(target)->array.get() : nullptr;
    if (whole && whole->resolvedType && getIRType(whole->resolvedType.get()).arraySize == 0 &&
        getIRType(whole->resolvedType.get()).isVector()) from = nullptr;
    value = foldNarrowConstantConversion(target->resolvedType.get(), value, from);

    const IRTypeInfo targetType = getExprType(target);
    IRValue* srcValue = currentFunction_->getValue(value);
    if (targetType.arraySize == 0 && (targetType.isScalar() || targetType.isVector()))
    {
        IRTypeInfo sourceType = srcValue ? srcValue->type : IRTypeInfo::Void();
        for (const auto& parameter : currentFunction_->parameters)
            if (parameter.valueId == value) sourceType = parameter.type;
        for (const auto& block : currentFunction_->blocks)
            for (const auto& instruction : block->instructions)
                if (instruction->result == value) sourceType = instruction->resultType;
        if (sourceType.baseType == IRType::Void) sourceType = valueType(value);
        if (sourceType.isMatrix())
            return emitMatrixComponents(sourceType, targetType, value, target->loc);
        if (sourceType.isScalar() && sourceType.arraySize == 0 && targetType.isVector())
            return emitScalarVectorBroadcast(sourceType, targetType, value, target->loc,
                target->resolvedType ? std::optional<BaseType>(target->resolvedType->baseType) : std::nullopt);
    }
    if (targetType.arraySize == 0 && !targetType.isMatrix() &&
        (targetType.isVector() ? targetType.elementType : targetType.baseType) == IRType::Bool)
    {
        // The value map holds constants; inputs and instruction results have
        // their types on parameters and instructions instead.
        IRTypeInfo sourceType = srcValue ? srcValue->type : IRTypeInfo::Void();
        for (const auto& parameter : currentFunction_->parameters)
            if (parameter.valueId == value) sourceType = parameter.type;
        for (const auto& block : currentFunction_->blocks)
            for (const auto& instruction : block->instructions)
                if (instruction->result == value) sourceType = instruction->resultType;
        if (sourceType.baseType == IRType::Void) sourceType = valueType(value);
        if (sourceType.baseType != IRType::Void && sourceType.arraySize == 0 && !sourceType.isMatrix())
        {
            if (sourceType.isVector() && sourceType.componentCount() > targetType.componentCount())
                return emitVectorNarrowing(sourceType, targetType, value, target->loc);
            return emitNumericToBool(sourceType, targetType, value, target->loc);
        }
    }
    // A vector into a numeric scalar keeps lane x, converted to the scalar's
    // type (allowsScalarNarrowing in the semantic pass; measured).  The
    // source's type is found the way the bool path above finds it: the value
    // map holds constants only.
    if (targetType.arraySize == 0 && !targetType.isMatrix() && !targetType.isVector())
    {
        IRTypeInfo sourceType = srcValue ? srcValue->type : IRTypeInfo::Void();
        for (const auto& parameter : currentFunction_->parameters)
            if (parameter.valueId == value) sourceType = parameter.type;
        for (const auto& block : currentFunction_->blocks)
            for (const auto& instruction : block->instructions)
                if (instruction->result == value) sourceType = instruction->resultType;
        if (sourceType.baseType == IRType::Void) sourceType = valueType(value);
        if (sourceType.isVector() && sourceType.arraySize == 0 && !sourceType.isMatrix())
            return emitScalarNarrowing(sourceType, targetType, value, target->loc);
    }
    // Not only a constant: `static float2 n = g;` for a uniform float4 g.
    const IRTypeInfo sourceType = valueType(value);
    if (targetType.arraySize != 0 || sourceType.arraySize != 0 || !targetType.isVector() || !sourceType.isVector() ||
        sourceType.vectorSize <= targetType.vectorSize)
        return value;

    static const char lanes[4] = {'x', 'y', 'z', 'w'};
    std::string swizzle;
    for (int i = 0; i < targetType.vectorSize && i < 4; ++i)
        swizzle.push_back(lanes[i]);

    auto inst = std::make_unique<IRInstruction>(
        IROp::VecShuffle,
        currentFunction_->allocateValueId(),
        targetType);
    inst->addOperand(value);
    inst->swizzleMask = IRUtils::encodeSwizzle(swizzle);
    IRValueID result = inst->result;
    currentBlock_->addInstruction(std::move(inst));
    return result;
}

// ============================================================================
// Instruction Emission
// ============================================================================

// Each component of a number or vector as a bool, an integer or a fixed
// number; the width stays, and `type` becomes the type of the result.  Every
// value put together from parts needs this for each part: int2(2.7, a.x).
// Other targets are left to the caller.
IRValueID IRBuilder::convertComponents(BaseType target, IRTypeInfo& type, IRValueID value, const SourceLocation& loc)
{
    if (value == InvalidIRValue || type.isMatrix() || type.arraySize != 0 || (!type.isScalar() && !type.isVector()))
        return value;
    IRTypeInfo converted = type;
    const auto become = [&](IRType element) {
        if (type.isVector()) converted.elementType = element;
        else converted = element == IRType::Bool ? IRTypeInfo::Bool()
                       : element == IRType::Int32 ? IRTypeInfo::Int() : IRTypeInfo::UInt();
    };
    if (target == BaseType::Half)
    {
        const auto half = TypeNode::makeFloat();
        half->baseType = BaseType::Half;
        if (type.isVector()) half->vectorSize = type.vectorSize;
        value = foldNarrowConstantConversion(half.get(), value);
        if (dynamic_cast<IRConstant*>(currentFunction_->getValue(value))) type = valueType(value);
        return value;
    }
    if (target == BaseType::Fixed)
    {
        // Only constants: a run-time value keeps its number, as elsewhere.
        if (!type.isVector())
        {
            const auto fixed = TypeNode::makeFloat();
            fixed->baseType = BaseType::Fixed;
            value = foldNarrowConstantConversion(fixed.get(), value);
        }
        else
        {
            converted.elementType = IRType::Float32;
            const IRValueID folded = tryFoldVecConstruct(converted, {value}, BaseType::Fixed);
            if (folded == InvalidIRValue) return value;
            type = converted;
            return folded;
        }
        if (dynamic_cast<IRConstant*>(currentFunction_->getValue(value))) type = valueType(value);
        return value;
    }
    if (isSmallInteger(target))
    {
        const auto node = TypeNode::makeFloat();
        node->baseType = target;
        if (type.isVector()) node->vectorSize = type.vectorSize;
        const IRValueID cut = smallIntegerConstant(node.get(), value, holdsFloats(type));
        const bool isUnsigned = target == BaseType::UShort || target == BaseType::UChar;
        return convertComponents(isUnsigned ? BaseType::UInt : BaseType::Int, type, cut, loc);
    }
    if (target == BaseType::Bool)
    {
        become(IRType::Bool);
        value = emitNumericToBool(type, converted, value, loc);
    }
    else if (target == BaseType::Int || target == BaseType::UInt)
    {
        become(target == BaseType::Int ? IRType::Int32 : IRType::UInt32);
        // A constant vector stays one constant: it can be an index.
        const IRValueID folded = type.isVector() ? tryFoldVecConstruct(converted, {value}, target) : InvalidIRValue;
        value = folded != InvalidIRValue ? folded : convertToInteger(converted, value, loc, holdsFloats(type));
    }
    else return value;
    type = converted;
    return value;
}

// numberLanes with exact whole numbers, see LaneSearch::exact.
bool IRBuilder::exactLanes(IRValueID id, std::vector<double>& out) const
{
    out.clear();
    if (id == InvalidIRValue) return false;
    LaneSearch search;
    search.exact = true;
    const size_t width = laneCount(id, search);
    for (size_t lane = 0; lane < width; ++lane)
    {
        const auto value = numberLane(id, lane, search);
        if (!value) return false;
        out.push_back(*value);
    }
    return !out.empty();
}

// k += 1 for a k of a small integer type whose numbers are all known here.  The
// store keeps the low 16 or 8 bits, so 16 bits of each result are enough, and a
// float holds them.  A wider right side gives its first numbers.
IRValueID IRBuilder::foldSmallIntegers(IROp op, const IRTypeInfo& type, IRValueID lhs, IRValueID rhs)
{
    std::vector<double> left, right;
    const size_t width = type.isVector() ? static_cast<size_t>(type.vectorSize) : 1;
    if (type.arraySize != 0 || type.isMatrix() || (op != IROp::Add && op != IROp::Sub && op != IROp::Mul) ||
        !exactLanes(lhs, left) || !exactLanes(rhs, right) || (left.size() != 1 && left.size() < width) ||
        (right.size() != 1 && right.size() < width))
        return InvalidIRValue;
    std::vector<IRValueID> numbers;
    for (size_t lane = 0; lane < width; ++lane)
    {
        const uint32_t a = lowWord(left[left.size() == 1 ? 0 : lane]), b = lowWord(right[right.size() == 1 ? 0 : lane]);
        const uint32_t result = op == IROp::Add ? a + b : op == IROp::Sub ? a - b : a * b;
        numbers.push_back(createConstant(static_cast<int32_t>(static_cast<int16_t>(result & 0xFFFF))));
    }
    if (!type.isVector()) return numbers[0];
    IRTypeInfo whole = type;
    whole.elementType = IRType::Int32;
    return tryFoldVecConstruct(whole, numbers, BaseType::Int);
}

// A known operand in the small type both operands meet in, with its own width.
IRValueID IRBuilder::constantAsSmall(const ExprNode* side, BaseType common, IRValueID value)
{
    TypeNode type;
    type.baseType = common;
    type.vectorSize = side->resolvedType->vectorSize;
    return smallIntegerConstant(&type, value, false);
}

// A value whose numbers are all known here as a short, a char or an unsigned one,
// also the chosen side of true ? a : b; any other value is returned as it is.
// The result has the width of the target.
IRValueID IRBuilder::smallIntegerConstant(TypeNode* target, IRValueID value, bool fromFloat)
{
    const IRTypeInfo type = getIRType(target);
    if (type.arraySize != 0 || type.isMatrix()) return value;
    const size_t width = type.isVector() ? static_cast<size_t>(type.vectorSize) : 1;
    std::vector<double> lanes;
    if (!exactLanes(value, lanes) || (lanes.size() != 1 && lanes.size() < width)) return value;
    // A whole number wraps at 32 bits; a float stays as it is until it is converted.
    const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(value));
    // `float f = 3000001024u;` keeps the integer in f, but f is converted as a float.
    const IRTypeInfo held = valueType(value);
    const bool whole = !fromFloat &&
        (constant && !held.isVector() ? !std::holds_alternative<float>(constant->value) : !holdsFloats(held));
    std::vector<IRValueID> numbers;
    for (size_t lane = 0; lane < std::min(width, lanes.size()); ++lane)
    {
        ConstEvalScalar cut;
        const ConstEvalScalar number = whole ? ConstEvalScalar::fromUInt(lowWord(lanes[lane]))
                                             : ConstEvalScalar::fromFloat(lanes[lane]);
        if (!convertScalar(number, target->baseType, cut)) return value;
        numbers.push_back(cut.kind == ConstEvalScalar::Kind::UInt ? createConstant(static_cast<uint32_t>(cut.u))
                                                                  : createConstant(static_cast<int32_t>(cut.i)));
    }
    if (!type.isVector()) return numbers[0];
    numbers.resize(width, numbers[0]);
    const IRValueID all = tryFoldVecConstruct(type, numbers, target->baseType);
    return all != InvalidIRValue ? all : value;
}

IRValueID IRBuilder::foldNarrowConstantConversion(TypeNode* target, IRValueID value, const ExprNode* from)
{
    // half y = .1; y is 0.09998 from here on (measured).  A value that is a half
    // already stays as it is, so a whole number keeps its type.
    // float2(.1, a.y) keeps the .1: only a vector of constants is rounded.
    if (target && target->baseType == BaseType::Half && value != InvalidIRValue && currentFunction_)
    {
        const IRTypeInfo type = getIRType(target);
        const size_t width = type.isVector() ? static_cast<size_t>(type.vectorSize) : 1;
        std::vector<double> lanes;
        if (type.isArray() || type.isMatrix() || (!type.isScalar() && !type.isVector()) ||
            !numberLanes(value, lanes) || lanes.size() < width) return value;
        // half x = float2(.1, .3); takes the first number.
        bool same = lanes.size() == width;
        lanes.resize(width);
        std::vector<float> rounded;
        for (const double lane : lanes)
        {
            rounded.push_back(halfValue(static_cast<float>(lane)));
            if (std::isnan(rounded.back())) return value;
            same = same && static_cast<double>(rounded.back()) == lane;
        }
        if (same) return value;
        return type.isVector() ? createConstant(type, rounded) : createConstant(type, rounded[0]);
    }
    // short k = 70000; is 4464, and char k = 200; is -56.  Only constants: a
    // number at run time is not cut to 16 or 8 bits (measured).
    if (target && value != InvalidIRValue && currentFunction_ &&
        isSmallInteger(target->baseType))
        return smallIntegerConstant(target, value, from && holdsFloats(getExprType(const_cast<ExprNode*>(from))));
    // Fixed becomes Float32 in IR. Preserve the source conversion before a
    // same-IR-type shortcut can discard it, using the constant quantization
    // already used by fixed vector constructors. Never rebuild the expression:
    // a constant result can still have come from an evaluated postincrement.
    if (!target || target->baseType != BaseType::Fixed || value == InvalidIRValue || !currentFunction_)
        return value;
    const auto targetType = getIRType(target);
    if (targetType.isArray() || targetType.isMatrix() ||
        (!targetType.isScalar() && !targetType.isVector())) return value;
    const auto* constant = dynamic_cast<IRConstant*>(currentFunction_->getValue(value));
    if (!constant)
    {
        // fixed w = v.x + 1h, with v.x written on its own before.
        std::vector<double> lanes;
        const size_t width = targetType.isVector() ? static_cast<size_t>(targetType.vectorSize) : 1;
        if (numberLanes(value, lanes)) return lanes.size() == width ? constantToFixed(value) : value;
        if (!choiceBehind(from)) return value;
        // The callers take a changed value as finished, so it has the width of
        // the target: one number goes to every component, and a vector that is
        // cut keeps its numbers.
        LaneSearch search;
        const size_t given = laneCount(value, search);
        if (given != width && given != 1) return value;
        const IRValueID limited = choiceToFixed(value, from);
        if (limited == value || given == width) return limited;
        IRTypeInfo type = targetType;
        type.elementType = IRType::Float32;
        return emitInstruction(IROp::VecConstruct, type, std::vector<IRValueID>(width, limited), from->loc);
    }
    if (constant->type.isArray()) return value;
    if (targetType.isVector())
    {
        // Same-width float vectors have the same IR type as fixed vectors.
        // Reuse the per-component constructor conversion before that identity
        // shortcut. Shape changes and other source element kinds stay on their
        // existing paths; this must not become a scalar-parameter splat fix.
        if (constant->type.isVector() && !constant->type.isMatrix() &&
            constant->type.elementType == IRType::Float16 &&
            constant->type.vectorSize == targetType.vectorSize) return constantToFixed(value);
        if (!constant->type.isVector() || constant->type.isMatrix() ||
            constant->type.elementType != IRType::Float32 ||
            constant->type.vectorSize != targetType.vectorSize) return value;
        const IRValueID folded = tryFoldVecConstruct(targetType, {value}, BaseType::Fixed);
        return folded != InvalidIRValue ? folded : value;
    }
    if (!constant->type.isScalar()) return value;
    ConstEvalScalar scalar;
    if (const auto* v = std::get_if<float>(&constant->value)) scalar = ConstEvalScalar::fromFloat(*v);
    else if (const auto* v = std::get_if<int32_t>(&constant->value)) scalar = ConstEvalScalar::fromInt(*v);
    else if (const auto* v = std::get_if<uint32_t>(&constant->value)) scalar = ConstEvalScalar::fromUInt(*v);
    else if (const auto* v = std::get_if<bool>(&constant->value)) scalar = ConstEvalScalar::fromBool(*v);
    else return value;
    ConstEvalScalar converted;
    if (!convertScalar(scalar, BaseType::Fixed, converted)) return value;
    return createConstant(static_cast<float>(converted.asDouble()));
}

IRValueID IRBuilder::normalizeCondition(ExprNode* expr, IRValueID value)
{
    const IRTypeInfo sourceType = getExprType(expr);
    if (sourceType.arraySize == 0 && !sourceType.isMatrix() &&
        (sourceType.isVector() ? sourceType.elementType : sourceType.baseType) == IRType::Bool)
        return value;
    IRTypeInfo boolType = sourceType;
    if (sourceType.isVector()) boolType.elementType = IRType::Bool;
    else boolType = IRTypeInfo::Bool();
    // Reuse the conversion's eager constants and typed zero. A raw float is
    // neither a blend weight nor 1-x when used as a logical condition.
    return emitNumericToBool(sourceType, boolType, value, expr->loc);
}

IRValueID IRBuilder::emitNumericToBool(const IRTypeInfo& sourceType,
                                      const IRTypeInfo& targetType,
                                      IRValueID operand, const SourceLocation& loc)
{
    if (operand == InvalidIRValue) return operand;
    if (sourceType.arraySize != 0 || targetType.arraySize != 0 ||
        sourceType.isMatrix() || targetType.isMatrix())
    {
        error(loc, "numeric-to-bool matrix/array conversion is not implemented");
        return InvalidIRValue;
    }
    const IRType element = sourceType.isVector() ? sourceType.elementType : sourceType.baseType;
    if (element != IRType::Bool && element != IRType::Float32 &&
        element != IRType::Float16 && element != IRType::Int32 && element != IRType::UInt32)
    {
        error(loc, "numeric-to-bool conversion requires a numeric scalar or vector");
        return InvalidIRValue;
    }
    const int width = sourceType.isVector() ? sourceType.vectorSize : 1;
    const int targetWidth = targetType.isVector() ? targetType.vectorSize : 1;
    if (width != targetWidth && width != 1)
    {
        error(loc, "numeric-to-bool conversion requires matching vector widths");
        return InvalidIRValue;
    }
    // Preserve eager constants, including vectors and splats: later indexing
    // and loop recognition need their values before optimization passes run.
    auto* constant = dynamic_cast<IRConstant*>(currentFunction_->getValue(operand));
    if (constant)
    {
        std::vector<int64_t> lanes;
        if (auto* raw = std::get_if<bool>(&constant->value)) lanes = {*raw ? 1 : 0};
        else if (auto* raw = std::get_if<float>(&constant->value)) lanes = {*raw != 0.0f ? 1 : 0};
        else if (auto* raw = std::get_if<int32_t>(&constant->value)) lanes = {*raw != 0 ? 1 : 0};
        else if (auto* raw = std::get_if<uint32_t>(&constant->value)) lanes = {*raw != 0 ? 1 : 0};
        else if (auto* raw = std::get_if<std::vector<float>>(&constant->value))
        {
            for (size_t i = 0; i < raw->size(); ++i)
            {
                const bool nonzero = i < constant->intValues.size()
                    ? constant->intValues[i] != 0 : (*raw)[i] != 0.0f;
                lanes.push_back(nonzero ? 1 : 0);
            }
        }
        if (lanes.size() == static_cast<size_t>(width))
        {
            if (targetWidth == 1) return createConstant(lanes[0] != 0);
            if (width == 1) lanes.resize(targetWidth, lanes[0]);
            std::vector<float> values(lanes.begin(), lanes.end());
            return createConstant(targetType, values, lanes);
        }
    }
    IRValueID value = operand;
    if (element != IRType::Bool)
    {
        IRValueID zero;
        if (element == IRType::UInt32) zero = createConstant(uint32_t(0));
        else if (sourceType.isVector())
        {
            const bool integer = element == IRType::Int32 || element == IRType::UInt32;
            zero = createConstant(sourceType, std::vector<float>(width, 0.0f),
                                  integer ? std::vector<int64_t>(width, 0) : std::vector<int64_t>());
        }
        else if (element == IRType::Int32) zero = createConstant(int32_t(0));
        else zero = createConstant(sourceType, 0.0f);
        IRTypeInfo compareType = width == targetWidth ? targetType : IRTypeInfo::Bool();
        // CmpNe compares every lane, including negative and fractional values.
        // Keep the already-evaluated operand: repeating the source expression
        // here would duplicate side effects and texture fetches.
        value = emitBinaryOp(IROp::CmpNe, compareType, operand, zero, loc);
    }
    if (width == targetWidth) return value;
    return emitInstruction(IROp::VecConstruct, targetType,
                           std::vector<IRValueID>(targetWidth, value), loc);
}

// int2(-1, a.x).x is the constant -1: integer constants compare and choose
// elements by other rules than run-time values.  Only for a component read
// from the constructor itself: that of a named vector is a run-time value, as
// in the established compiler.
IRValueID IRBuilder::constructedInteger(IRValueID vector, int lane, const IRTypeInfo& type)
{
    if (lane < 0 || !type.isScalar() || type.arraySize != 0 ||
        (type.baseType != IRType::Int32 && type.baseType != IRType::UInt32 && type.baseType != IRType::Bool))
        return InvalidIRValue;
    const IRInstruction* construct = nullptr;
    for (const auto& block : currentFunction_->blocks)
        for (const auto& instruction : block->instructions)
            if (instruction->result == vector) construct = instruction.get();
    if (!construct || construct->op != IROp::VecConstruct || construct->resultType.elementType != type.baseType)
        return InvalidIRValue;
    int first = 0;
    IRValueID found = InvalidIRValue;
    int inside = 0;
    for (const IRValueID operand : construct->operands)
    {
        const int width = std::max(1, valueType(operand).componentCount());
        if (lane >= first && lane < first + width) { found = operand; inside = lane - first; }
        first += width;
    }
    if (first != construct->resultType.vectorSize || found == InvalidIRValue) return InvalidIRValue;
    const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(found));
    if (!constant) return InvalidIRValue;
    // A part can have kept another whole-number type: unsigned int2(1, a.x).
    int64_t number = 0;
    if (const auto* whole = std::get_if<int32_t>(&constant->value)) number = *whole;
    else if (const auto* natural = std::get_if<uint32_t>(&constant->value)) number = *natural;
    else if (const auto* truth = std::get_if<bool>(&constant->value)) number = *truth ? 1 : 0;
    else if (constant->type.isVector() && constant->type.elementType == type.baseType &&
             static_cast<size_t>(inside) < constant->intValues.size())
        number = constant->intValues[static_cast<size_t>(inside)];
    else return InvalidIRValue;
    return type.baseType == IRType::Int32 ? createConstant(static_cast<int32_t>(number))
         : type.baseType == IRType::UInt32 ? createConstant(static_cast<uint32_t>(number))
                                           : createConstant(number != 0);
}

static bool containsCall(const ExprNode* expr)
{
    bool found = false;
    walkExpressions(expr, [&](const ExprNode& e) { found = found || e.kind == ExprKind::Call; });
    return found;
}

static bool containsReturn(const StmtNode* stmt)
{
    if (!stmt) return false;
    switch (stmt->kind)
    {
    case StmtKind::Return: return true;
    case StmtKind::Block:
        for (const auto& inner : static_cast<const BlockStmt*>(stmt)->statements)
            if (containsReturn(inner.get())) return true;
        return false;
    case StmtKind::If:
        return containsReturn(static_cast<const IfStmt*>(stmt)->thenBranch.get()) ||
               containsReturn(static_cast<const IfStmt*>(stmt)->elseBranch.get());
    case StmtKind::For: return containsReturn(static_cast<const ForStmt*>(stmt)->body.get());
    case StmtKind::While: return containsReturn(static_cast<const WhileStmt*>(stmt)->body.get());
    case StmtKind::DoWhile: return containsReturn(static_cast<const DoWhileStmt*>(stmt)->body.get());
    case StmtKind::Switch: return containsReturn(static_cast<const SwitchStmt*>(stmt)->body.get());
    default: return false;
    }
}

// What a called function returns: its first return, if none comes before it
// inside another statement.
const ExprNode* IRBuilder::returnedBy(const CallExpr* call, const FunctionDecl*& function) const
{
    const DeclNode* called = call->resolvedFunction;
    function = called && called->kind == DeclKind::Function ? static_cast<const FunctionDecl*>(called) : nullptr;
    if (function && semantic_) function = semantic_->definitionOf(function);
    if (!function || !function->body) return nullptr;
    for (const auto& statement : function->body->statements)
    {
        if (statement && statement->kind == StmtKind::Return)
            return static_cast<const ReturnStmt*>(statement.get())->value.get();
        if (containsReturn(statement.get())) return nullptr;
    }
    return nullptr;
}

// The ?: that gives this value directly.  fixed y = c ? 3.0 : 5.0 is limited, but
// not float v = c ? 3.0 : 5.0; fixed y = v; when v is used again (measured).
const TernaryExpr* IRBuilder::choiceBehind(const ExprNode* from) const
{
    for (int depth = 0; from && depth < 64; ++depth)
    {
        const bool toFloat = from->resolvedType &&
            (from->resolvedType->baseType == BaseType::Float || from->resolvedType->baseType == BaseType::Fixed);
        const FunctionDecl* function = nullptr;
        if (from->kind == ExprKind::Ternary) return static_cast<const TernaryExpr*>(from);
        if (from->kind == ExprKind::Cast && toFloat) from = static_cast<const CastExpr*>(from)->operand.get();
        else if (from->kind == ExprKind::Constructor && toFloat && static_cast<const ConstructorExpr*>(from)->arguments.size() == 1)
            from = static_cast<const ConstructorExpr*>(from)->arguments[0].get();
        else if (from->kind == ExprKind::Binary && static_cast<const BinaryExpr*>(from)->op == BinaryOp::Comma)
            from = static_cast<const BinaryExpr*>(from)->right.get();
        else if (from->kind == ExprKind::Call) from = returnedBy(static_cast<const CallExpr*>(from), function);
        else return nullptr;
    }
    return nullptr;
}

// float2(.1, a.y).x is the constant .1, which half x = float2(.1, a.y).x rounds,
// also for the chosen side of true ? a : b and for a function whose only
// reachable return has such a constructor.  A copy, float2(v), is what v is.  The
// component of a named vector is a run-time value, and so is one of a mixed
// vector inside the constructor or of a converted one (all measured).
IRValueID IRBuilder::constructedNumbers(const ExprNode* from, IRValueID vector, const std::vector<int>& lanes, const IRTypeInfo& type)
{
    const IRType element = type.isVector() ? type.elementType : type.baseType;
    if (type.arraySize != 0 || type.isMatrix() || (element != IRType::Float32 && element != IRType::Float16))
        return InvalidIRValue;
    const auto sameType = [](const TypeNode* a, const TypeNode* b) {
        return a && b && a->baseType == b->baseType && a->vectorSize == b->vectorSize && !a->isMatrix() && !b->isMatrix() &&
               !a->isArray() && !b->isArray();
    };
    if (from->kind == ExprKind::Call)
    {
        const FunctionDecl* function = nullptr;
        const ExprNode* result = returnedBy(static_cast<const CallExpr*>(from), function);
        // return true ? float2(.1, y) : g(y); is a run-time value as well, wherever
        // the ?: has a call.
        const auto callArm = [](const auto& self, const ExprNode* e) -> bool {
            if (e->kind == ExprKind::Call) return true;
            if (e->kind == ExprKind::Cast) return self(self, static_cast<const CastExpr*>(e)->operand.get());
            if (e->kind == ExprKind::Constructor && static_cast<const ConstructorExpr*>(e)->arguments.size() == 1)
                return self(self, static_cast<const ConstructorExpr*>(e)->arguments[0].get());
            return e->kind == ExprKind::Ternary && containsCall(e);
        };
        if (!result || callArm(callArm, result) || !sameType(result->resolvedType.get(), function->returnType.get()))
            return InvalidIRValue;
        return constructedNumbers(result, vector, lanes, type);
    }
    const IRInstruction* construct = irLastDefinition(*currentFunction_, vector);
    if (from->kind == ExprKind::Ternary)
    {
        std::vector<double> condition;
        if (!construct || construct->op != IROp::Select || construct->operands.size() != 3 ||
            !numberLanes(construct->operands[0], condition) || condition.size() != 1) return InvalidIRValue;
        const auto* ternary = static_cast<const TernaryExpr*>(from);
        const bool first = condition[0] != 0;
        const ExprNode* chosen = first ? ternary->thenExpr.get() : ternary->elseExpr.get();
        // A call in the other arm can keep the digits: abs(v) and g(y) * 2 do,
        // sin(v) and g(y) do not (measured).  None is folded here.
        if (containsCall(first ? ternary->elseExpr.get() : ternary->thenExpr.get())) return InvalidIRValue;
        // true ? half2(.1, y) : v with a float2 v converts the number.
        if (!chosen->resolvedType || !from->resolvedType || chosen->resolvedType->baseType != from->resolvedType->baseType)
            return InvalidIRValue;
        return constructedNumbers(chosen, construct->operands[first ? 1 : 2], lanes, type);
    }
    const ExprNode* copied = nullptr;
    if (from->kind == ExprKind::Cast) copied = static_cast<const CastExpr*>(from)->operand.get();
    else if (from->kind != ExprKind::Constructor) return InvalidIRValue;
    else if (static_cast<const ConstructorExpr*>(from)->arguments.size() == 1)
        copied = static_cast<const ConstructorExpr*>(from)->arguments[0].get();
    if (copied)
        return sameType(copied->resolvedType.get(), from->resolvedType.get())
            ? constructedNumbers(copied, vector, lanes, type) : InvalidIRValue;
    if (!construct || construct->op != IROp::VecConstruct || construct->elementStoreBase != InvalidIRValue ||
        !construct->resultType.isVector())
        return InvalidIRValue;
    std::vector<std::optional<float>> parts;
    for (const IRValueID operand : construct->operands)
    {
        const size_t width = static_cast<size_t>(std::max(1, valueType(operand).componentCount()));
        std::vector<double> numbers;
        const auto* constant = dynamic_cast<const IRConstant*>(currentFunction_->getValue(operand));
        if (constant && (!numberLanes(operand, numbers) || numbers.size() != width)) constant = nullptr;
        for (size_t i = 0; i < width; ++i)
        {
            // int(float2(2147483647, a.y).x) converts a run-time value (measured).
            // A folded vector, int2(2147483647, 0) + int2(0, 0), has only floats, so
            // one from 2^31 on may already be rounded.
            const bool listed = constant && constant->type.isVector() && i < constant->intValues.size();
            const double exact = !constant ? 0 : listed ? static_cast<double>(constant->intValues[i]) : numbers[i];
            const float number = static_cast<float>(exact);
            const bool rounded = constant && constant->type.isVector() && !listed && exact >= 2147483648.0 &&
                                 (constant->type.elementType == IRType::Int32 || constant->type.elementType == IRType::UInt32);
            // One component keeps a whole number that a float rounds, as in
            // float k = 16777217;, so that an int gets all its digits.
            if (listed && lanes.size() == 1 && !type.isVector() && static_cast<int>(parts.size()) == lanes[0] &&
                static_cast<double>(number) != exact && number < 2147483648.0f && exact >= -2147483648.0)
                return createConstant(static_cast<int32_t>(exact));
            parts.push_back(constant && !rounded && static_cast<double>(number) == exact ? std::optional<float>(number) : std::nullopt);
        }
    }
    if (parts.size() != static_cast<size_t>(construct->resultType.vectorSize)) return InvalidIRValue;
    std::vector<float> picked;
    for (const int lane : lanes)
    {
        if (lane < 0 || static_cast<size_t>(lane) >= parts.size() || !parts[static_cast<size_t>(lane)]) return InvalidIRValue;
        picked.push_back(*parts[static_cast<size_t>(lane)]);
    }
    return type.isVector() ? createConstant(type, picked) : createConstant(type, picked[0]);
}

IRValueID IRBuilder::constructedMatrixRow(IRValueID matrix, int row,
                                          const IRTypeInfo& rowType) const
{
    // Rebuilding a matrix after w[k]=value must not keep an artificial read
    // of an overwritten row. Forward the already-evaluated row operand of a
    // row-form constructor; DCE can then remove the obsolete constructions.
    // An actually unwritten row is still its unresolved original extract,
    // never an invented zero. Scalar-form constructors use the normal path.
    if (row < 0 || !rowType.isVector() || rowType.arraySize != 0 ||
        !isFloatOrHalf(rowType.elementType))
        return InvalidIRValue;
    for (const auto& block : currentFunction_->blocks)
        for (const auto& instruction : block->instructions)
        {
            if (instruction->result != matrix) continue;
            const IRTypeInfo& type = instruction->resultType;
            if (instruction->op != IROp::MatConstruct || !type.isMatrix() ||
                type.arraySize != 0 || !isFloatOrHalf(type.elementType) ||
                type.matrixCols != rowType.vectorSize || row >= type.matrixRows ||
                instruction->operands.size() != static_cast<size_t>(type.matrixRows))
                return InvalidIRValue;
            const IRValueID selected = instruction->operands[static_cast<size_t>(row)];
            const IRTypeInfo selectedType = valueType(selected);
            if (!selectedType.isVector() || selectedType.arraySize != 0 ||
                selectedType.vectorSize != rowType.vectorSize ||
                !isFloatOrHalf(selectedType.elementType))
                return InvalidIRValue;
            return selected;
        }
    return InvalidIRValue;
}

IRValueID IRBuilder::emitInstruction(IROp op, const IRTypeInfo& resultType,
                                      const std::vector<IRValueID>& operands,
                                      const SourceLocation& loc)
{
    IRValueID result = (resultType.baseType != IRType::Void)
        ? currentFunction_->allocateValueId()
        : InvalidIRValue;

    auto inst = std::make_unique<IRInstruction>(op, result, resultType);
    inst->loc = loc;
    inst->shortCircuitRhs = shortCircuitRhsDepth_ > 0;
    for (IRValueID opnd : operands)
    {
        inst->addOperand(opnd);
    }
    currentBlock_->addInstruction(std::move(inst));

    return result;
}

// A sum of bools keeps its number, 2 or -1 (measured), also through swizzles,
// selects and products.  A logical operator that needs 0 or 1 compares such a
// value with 0 first; any other bool is returned as it is.
IRValueID IRBuilder::boolFromSum(IRValueID value, IROp compare, const SourceLocation& loc)
{
    const auto isBool = [](const IRTypeInfo& t) {
        return (t.isVector() || t.isMatrix() ? t.elementType : t.baseType) == IRType::Bool;
    };
    std::unordered_map<IRValueID, const IRInstruction*> definitions;
    for (const auto& block : currentFunction_->blocks)
        for (const auto& inst : block->instructions)
            if (inst->result != InvalidIRValue && isBool(inst->resultType))
                definitions.emplace(inst->result, inst.get());
    const auto root = definitions.find(value);
    if (root == definitions.end()) return value;
    const IRTypeInfo type = root->second->resultType;
    if (type.isMatrix() || type.arraySize != 0) return value;

    bool sum = false;
    std::vector<IRValueID> open{value};
    std::unordered_set<IRValueID> seen;
    while (!open.empty() && !sum)
    {
        const IRValueID id = open.back();
        open.pop_back();
        const auto found = definitions.find(id);
        if (found == definitions.end() || !seen.insert(id).second) continue;
        switch (found->second->op)
        {
        case IROp::Add: case IROp::Sub: case IROp::Neg:
            sum = true;
            break;
        case IROp::CmpEq: case IROp::CmpNe: case IROp::CmpLt: case IROp::CmpLe:
        case IROp::CmpGt: case IROp::CmpGe: case IROp::LogicalOr: case IROp::LogicalNot:
            break;   // 0 or 1 whatever the operands are
        default:
            open.insert(open.end(), found->second->operands.begin(), found->second->operands.end());
        }
    }
    if (!sum) return value;
    IRTypeInfo number = type.isVector() ? type : IRTypeInfo::Float();
    if (type.isVector()) number.elementType = IRType::Float32;
    const IRValueID zero = type.isVector()
        ? createConstant(number, std::vector<float>(type.vectorSize, 0.0f), std::vector<int64_t>())
        : createConstant(number, 0.0f);
    return emitBinaryOp(compare, type, value, zero, loc);
}

IRValueID IRBuilder::emitBinaryOp(IROp op, const IRTypeInfo& resultType,
                                   IRValueID left, IRValueID right,
                                   const SourceLocation& loc)
{
    // The or is a maximum.  It gives 0 or 1 for a sum of bools too.
    if (op == IROp::LogicalOr)
    {
        left = boolFromSum(left, IROp::CmpGt, loc);
        right = boolFromSum(right, IROp::CmpGt, loc);
    }
    // An integer quotient is cut toward zero, and the remainder is what that
    // leaves, x - z * (x / z), so it has the sign of x, as in the constant
    // folding and in C.  Both were computed as float operations.
    const IRType element = resultType.isVector() ? resultType.elementType : resultType.baseType;
    if ((op == IROp::Div || op == IROp::Mod) && !resultType.isMatrix() && resultType.arraySize == 0 &&
        (element == IRType::Int32 || element == IRType::UInt32))
    {
        if (const IRValueID folded = tryFoldBinaryOp(op, resultType, left, right); folded != InvalidIRValue)
            return folded;
        IRTypeInfo real = resultType;
        (real.isVector() ? real.elementType : real.baseType) = IRType::Float32;
        // The quotient is a product with a rounded reciprocal, so an exact one
        // can come out just below its whole number: 41 * (1 / 41) is
        // 0.99999994, cut to 0 (the established compiler's vertex programs
        // give that).  A quotient that is not whole is at least 1/x below the
        // next whole number, relative to it.  A scale of 1 + 2^-22 is half of
        // that at |x| = 2^21: it moves the exact ones across and no other.  A
        // literal divisor carries the scale in its reciprocal, a power of two
        // needs none.
        constexpr float kAcross = 1.0f + 1.0f / 4194304.0f;
        uint32_t raw = 0;
        bool isUnsigned = false;
        IRValueID ratio = InvalidIRValue;
        if (extractIntegerScalar(*currentFunction_, right, raw, isUnsigned) && raw != 0)
        {
            const double divisor = isUnsigned ? static_cast<double>(raw)
                                              : static_cast<double>(static_cast<int32_t>(raw));
            int exponent = 0;
            const bool exact = std::abs(std::frexp(divisor, &exponent)) == 0.5;
            ratio = emitInstruction(IROp::Mul, real,
                {left, createConstant(static_cast<float>((exact ? 1.0 : static_cast<double>(kAcross)) / divisor))}, loc);
        }
        else
        {
            ratio = emitInstruction(IROp::Div, real, {left, right}, loc);
            ratio = emitInstruction(IROp::Mul, real, {ratio, createConstant(kAcross)}, loc);
        }
        const IRValueID quotient = emitInstruction(IROp::FloatToInt, resultType, {ratio}, loc);
        if (op == IROp::Div) return quotient;
        return emitInstruction(IROp::Sub, resultType,
            {left, emitInstruction(IROp::Mul, resultType, {right, quotient}, loc)}, loc);
    }
    return emitInstruction(op, resultType, {left, right}, loc);
}

IRValueID IRBuilder::emitUnaryOp(IROp op, const IRTypeInfo& resultType,
                                 IRValueID operand, const SourceLocation& loc)
{
    // The not is 1 - x.
    if (op == IROp::LogicalNot) operand = boolFromSum(operand, IROp::CmpNe, loc);
    return emitInstruction(op, resultType, {operand}, loc);
}

IRValueID IRBuilder::emitCall(const std::string& funcName, const IRTypeInfo& resultType,
                               const std::vector<IRValueID>& args)
{
    IRValueID result = (resultType.baseType != IRType::Void)
        ? currentFunction_->allocateValueId()
        : InvalidIRValue;

    auto inst = std::make_unique<IRInstruction>(IROp::Call, result, resultType);
    inst->targetName = funcName;
    inst->shortCircuitRhs = shortCircuitRhsDepth_ > 0;
    for (IRValueID arg : args)
    {
        inst->addOperand(arg);
    }
    currentBlock_->addInstruction(std::move(inst));

    return result;
}

void IRBuilder::emitBranch(IRBasicBlock* target)
{
    auto inst = std::make_unique<IRInstruction>(IROp::Branch, InvalidIRValue, IRTypeInfo::Void());
    inst->targetName = target->name;
    currentBlock_->addInstruction(std::move(inst));

    // Update CFG
    currentBlock_->successors.push_back(target);
    target->predecessors.push_back(currentBlock_);
}

void IRBuilder::emitCondBranch(IRValueID condition, IRBasicBlock* trueTarget, IRBasicBlock* falseTarget)
{
    auto inst = std::make_unique<IRInstruction>(IROp::CondBranch, InvalidIRValue, IRTypeInfo::Void());
    inst->addOperand(condition);
    inst->targetName = trueTarget->name + "," + falseTarget->name;
    currentBlock_->addInstruction(std::move(inst));

    // Update CFG
    currentBlock_->successors.push_back(trueTarget);
    currentBlock_->successors.push_back(falseTarget);
    trueTarget->predecessors.push_back(currentBlock_);
    falseTarget->predecessors.push_back(currentBlock_);
}

void IRBuilder::emitReturn(IRValueID value)
{
    auto inst = std::make_unique<IRInstruction>(IROp::Return, InvalidIRValue, IRTypeInfo::Void());
    if (value != InvalidIRValue)
    {
        inst->addOperand(value);
    }
    currentBlock_->addInstruction(std::move(inst));
}

void IRBuilder::emitStore(IRValueID address, IRValueID value)
{
    auto inst = std::make_unique<IRInstruction>(IROp::Store, InvalidIRValue, IRTypeInfo::Void());
    inst->addOperand(address);
    inst->addOperand(value);
    currentBlock_->addInstruction(std::move(inst));
}

// ============================================================================
// Type Helpers
// ============================================================================

IRTypeInfo IRBuilder::getIRType(const CgType& cgType)
{
    return IRTypeInfo::fromCgType(cgType);
}

IRTypeInfo IRBuilder::getIRType(TypeNode* typeNode)
{
    if (!typeNode) return IRTypeInfo::Void();
    return IRTypeInfo::fromCgType(CgType(std::make_shared<TypeNode>(*typeNode)));
}

IRTypeInfo IRBuilder::getExprType(ExprNode* expr)
{
    if (!expr || !expr->resolvedType) return IRTypeInfo::Void();
    return getIRType(expr->resolvedType.get());
}

const IRGlobal* IRBuilder::uniformStructSourceRoot(ExprNode* source)
{
    while (source && source->kind == ExprKind::MemberAccess) {
        auto* member = static_cast<MemberAccessExpr*>(source);
        if (member->isSwizzle) return nullptr;
        source = member->object.get();
    }
    if (source && source->kind == ExprKind::Index)
        source = static_cast<IndexExpr*>(source)->array.get();
    if (!source || source->kind != ExprKind::Identifier) return nullptr;
    const auto& name = static_cast<IdentifierExpr*>(source)->name;
    if (nameToValue_.count(name) || localArrayValues_.count(name)) return nullptr;
    const auto* global = module_->findGlobal(name);
    return global && global->storage == StorageQualifier::Uniform ? global : nullptr;
}

bool IRBuilder::hasBoundStructLeaves(TypeNode* type, ExprNode* source)
{
    std::string key;
    if (!storageKey(source, key)) return false;
    const auto bound = [&](const auto& self, TypeNode* t, const std::string& name) -> bool {
        if (!t || t->isArray() || t->isSampler()) return false;
        if (const auto* fields = getStructFields(t)) {
            if (fields->empty()) return false;
            for (const auto& field : *fields)
                if (!self(self, field.type.get(), name + "." + field.name)) return false;
            return true;
        }
        const auto found = nameToValue_.find(name);
        return found != nameToValue_.end() && found->second != InvalidIRValue;
    };
    return bound(bound, type, key);
}

bool IRBuilder::captureUniformStructElement(TypeNode* type, IndexExpr* source,
                                            IRValueID index, StructLeafBindings& leaves)
{
    if (!source || !source->array || source->array->kind != ExprKind::Identifier) return false;
    const auto* root = uniformStructSourceRoot(source);
    if (!root || !root->type.isArray()) return false;
    int32_t element = 0;
    bool constant = extractIntScalar(*currentFunction_, index, element);
    if (!constant && !exprHasSideEffects(source->index.get())) {
        ConstLanes values;
        ConstShape shape;
        ConstEvalScalar integer;
        if (evaluateConstValue(source->index.get(), values, shape, nullptr, true) &&
            values.size() == 1 && !shape.rows && !shape.elems &&
            convertScalar(values[0], BaseType::Int, integer)) {
            element = static_cast<int32_t>(integer.i);
            constant = true;
        }
    }
    if (constant && (element < 0 || element >= root->type.arraySize)) return false;
    if (!constant && (!root->uniformStructRoot || uniformElementsWritten(root->name) ||
                      !root->uniformStructRoot->dynamicRefusalReason.empty())) return false;
    const auto collect = [&](const auto& self, TypeNode* t, const std::string& suffix) -> bool {
        if (!t || t->isArray() || t->isSampler() || getIRType(t).isMatrix()) return false;
        if (const auto* fields = getStructFields(t)) {
            for (const auto& field : *fields)
                if (!self(self, field.type.get(), suffix + "." + field.name)) return false;
            return true;
        }
        const auto* leaf = module_->findGlobal(root->name + "[" +
            std::to_string(constant ? element : 0) + "]" + suffix);
        if (!leaf || (!constant && !leaf->uniformStructMember)) return false;
        if (const auto written = nameToValue_.find(leaf->name); constant && written != nameToValue_.end())
        {
            leaves.emplace_back(suffix, written->second);
            return true;
        }
        auto inst = std::make_unique<IRInstruction>(IROp::LoadUniform,
            currentFunction_->allocateValueId(), getIRType(t));
        inst->loc = source->loc;
        if (constant) {
            inst->targetName = leaf->name;
            inst->uniformSource = leaf->valueId;
        } else {
            inst->targetName = root->name + "." + leaf->uniformStructMember->path;
            inst->uniformSource = root->valueId;
            inst->uniformStructRead = UniformStructRead{leaf->uniformStructMember->leaf, 0};
            inst->arrayIndexKind = IRInstruction::ArrayIndexKind::Dynamic;
            inst->addOperand(index);
        }
        leaves.emplace_back(suffix, inst->result);
        currentBlock_->addInstruction(std::move(inst));
        return true;
    };
    return collect(collect, type, "") && !leaves.empty();
}

bool IRBuilder::containsMatrixField(TypeNode* typeNode)
{
    if (!typeNode || typeNode->isArray()) return false;
    if (getIRType(typeNode).isMatrix()) return true;
    if (const auto* fields = getStructFields(typeNode))
        for (const auto& field : *fields)
            if (containsMatrixField(field.type.get())) return true;
    return false;
}

const std::vector<StructField>* IRBuilder::getStructFields(TypeNode* typeNode)
{
    if (!typeNode || typeNode->baseType != BaseType::Struct)
        return nullptr;

    // First check if fields are directly on the TypeNode
    if (!typeNode->structFields.empty())
        return &typeNode->structFields;

    // Otherwise look up the struct declaration by name from symbol table
    if (!typeNode->structName.empty() && semantic_)
    {
        std::optional<CgType> cgTypeOpt = semantic_->symbolTable().lookupType(typeNode->structName);
        if (cgTypeOpt && cgTypeOpt->isStruct() && !cgTypeOpt->structFields().empty())
        {
            // Store fields in the TypeNode for future lookups (avoid repeated lookups)
            typeNode->structFields = cgTypeOpt->structFields();
            return &typeNode->structFields;
        }
    }
    return nullptr;
}

void IRBuilder::emitStructOutputs(ExprNode* structExpr, const std::vector<StructField>& fields)
{
    // For each field with a semantic, emit a StoreOutput
    for (const auto& field : fields)
    {
        if (field.semantic.isEmpty())
            continue;

        // Look up the value for this field from nameToValue_
        // The format is "varname.fieldname"
        std::string fieldKey;
        if (structExpr->kind == ExprKind::Identifier)
        {
            auto* ident = static_cast<IdentifierExpr*>(structExpr);
            fieldKey = ident->name + "." + field.name;
        }

        auto it = nameToValue_.find(fieldKey);
        if (it != nameToValue_.end())
        {
            IRValueID fieldValue = it->second;

            auto inst = std::make_unique<IRInstruction>(IROp::StoreOutput,
                InvalidIRValue, getIRType(field.type.get()));
            inst->addOperand(fieldValue);
            inst->semanticName    = field.semantic.name;
            inst->rawSemanticName = field.semantic.rawName;
            inst->bracketText     = field.semantic.bracket;
            inst->inferredSemantic = field.semantic.inferred;
            inst->semanticIndex   = field.semantic.index;
            inst->fieldName       = field.name;
            currentBlock_->addInstruction(std::move(inst));
        }
    }
}

// ============================================================================
// Operator Mapping
// ============================================================================

IROp IRBuilder::binaryOpToIROp(BinaryOp op)
{
    switch (op)
    {
    case BinaryOp::Add: return IROp::Add;
    case BinaryOp::Sub: return IROp::Sub;
    case BinaryOp::Mul: return IROp::Mul;
    case BinaryOp::Div: return IROp::Div;
    case BinaryOp::Mod: return IROp::Mod;
    case BinaryOp::BitwiseAnd: return IROp::And;
    case BinaryOp::BitwiseOr: return IROp::Or;
    case BinaryOp::BitwiseXor: return IROp::Xor;
    case BinaryOp::ShiftLeft: return IROp::Shl;
    case BinaryOp::ShiftRight: return IROp::Shr;
    case BinaryOp::Equal: return IROp::CmpEq;
    case BinaryOp::NotEqual: return IROp::CmpNe;
    case BinaryOp::Less: return IROp::CmpLt;
    case BinaryOp::LessEqual: return IROp::CmpLe;
    case BinaryOp::Greater: return IROp::CmpGt;
    case BinaryOp::GreaterEqual: return IROp::CmpGe;
    case BinaryOp::LogicalAnd: return IROp::LogicalAnd;
    case BinaryOp::LogicalOr: return IROp::LogicalOr;
    default: return IROp::Nop;
    }
}

IROp IRBuilder::unaryOpToIROp(UnaryOp op)
{
    switch (op)
    {
    case UnaryOp::Negate: return IROp::Neg;
    case UnaryOp::LogicalNot: return IROp::LogicalNot;
    case UnaryOp::BitwiseNot: return IROp::Not;
    default: return IROp::Nop;
    }
}

std::optional<IROp> IRBuilder::builtinToIROp(const std::string& name)
{
    static const std::unordered_map<std::string, IROp> builtins = {
        {"abs", IROp::Abs},
        {"sign", IROp::Sign},
        {"floor", IROp::Floor},
        {"ceil", IROp::Ceil},
        {"frac", IROp::Frac},
        {"round", IROp::Round},
        {"trunc", IROp::Trunc},
        {"min", IROp::Min},
        {"max", IROp::Max},
        {"clamp", IROp::Clamp},
        {"saturate", IROp::Saturate},
        {"ddx", IROp::Ddx},
        {"ddy", IROp::Ddy},
        {"pack_2half", IROp::PackHalf2},
        {"unpack_2half", IROp::UnpackHalf2},
        {"pack_4ubyte", IROp::PackUByte4},
        {"unpack_4ubyte", IROp::UnpackUByte4},
        {"pack_4byte", IROp::PackByte4},
        {"unpack_4byte", IROp::UnpackByte4},
        {"pack_2ushort", IROp::PackUShort2},
        {"unpack_2ushort", IROp::UnpackUShort2},
        {"lerp", IROp::Lerp},
        {"step", IROp::Step},
        {"smoothstep", IROp::SmoothStep},
        {"lit", IROp::Lit},
        {"sin", IROp::Sin},
        {"cos", IROp::Cos},
        {"tan", IROp::Tan},
        {"asin", IROp::Asin},
        {"acos", IROp::Acos},
        {"atan", IROp::Atan},
        {"atan2", IROp::Atan2},
        {"pow", IROp::Pow},
        {"exp", IROp::Exp},
        {"exp2", IROp::Exp2},
        {"log", IROp::Log},
        {"log2", IROp::Log2},
        {"log10", IROp::Log10},
        {"sqrt", IROp::Sqrt},
        {"rsqrt", IROp::RSqrt},
        {"dot", IROp::Dot},
        {"cross", IROp::Cross},
        {"length", IROp::Length},
        {"distance", IROp::Distance},
        {"normalize", IROp::Normalize},
        {"reflect", IROp::Reflect},
        {"refract", IROp::Refract},
        {"faceforward", IROp::FaceForward},
        {"mul", IROp::MatVecMul},
        {"transpose", IROp::Transpose},
        {"tex1D", IROp::TexSample},
        {"tex2D", IROp::TexSample},
        {"tex3D", IROp::TexSample},
        {"texCUBE", IROp::TexSample},
        {"texRECT", IROp::TexSample},
        {"tex2Dbias", IROp::TexSampleBias},
        {"tex2Dlod", IROp::TexSampleLod},
        {"tex2Dproj", IROp::TexSampleProj},
        {"texRECTproj", IROp::TexSampleProj},
        {"tex1Dproj", IROp::TexSampleProj},
        {"tex3Dproj", IROp::TexSampleProj},
        {"texCUBEproj", IROp::TexSampleProj},
        {"tex1Dbias", IROp::TexSampleBias},
        {"tex3Dbias", IROp::TexSampleBias},
        {"texCUBEbias", IROp::TexSampleBias},
        {"texRECTbias", IROp::TexSampleBias},
        {"tex1Dlod", IROp::TexSampleLod},
        {"tex3Dlod", IROp::TexSampleLod},
        {"texCUBElod", IROp::TexSampleLod},
        {"texRECTlod", IROp::TexSampleLod},
        {"texDepth2D", IROp::TexSample},
        {"texDepth2D_precise", IROp::TexSample},
    };

    auto it = builtins.find(name);
    if (it != builtins.end())
    {
        return it->second;
    }
    if (auto tex = lookupTypedTexture(name))
    {
        switch (tex->variant)
        {
        case TypedTexVariant::Base: return IROp::TexSample;
        case TypedTexVariant::Proj: return IROp::TexSampleProj;
        case TypedTexVariant::Bias: return IROp::TexSampleBias;
        case TypedTexVariant::Lod:  return IROp::TexSampleLod;
        }
    }
    return std::nullopt;
}

// ============================================================================
// Constant Creation
// ============================================================================

IRValueID IRBuilder::createConstant(bool value)
{
    auto* constant = currentFunction_->createConstant(IRTypeInfo::Bool(), value);
    return constant->id;
}

IRValueID IRBuilder::createConstant(int32_t value)
{
    auto* constant = currentFunction_->createConstant(IRTypeInfo::Int(), value);
    return constant->id;
}

IRValueID IRBuilder::createConstant(uint32_t value)
{
    auto* constant = currentFunction_->createConstant(IRTypeInfo::UInt(), value);
    return constant->id;
}

IRValueID IRBuilder::createConstant(float value)
{
    auto* constant = currentFunction_->createConstant(IRTypeInfo::Float(), value);
    return constant->id;
}

IRValueID IRBuilder::createConstant(const IRTypeInfo& type, float value)
{
    auto* constant = currentFunction_->createConstant(type, value);
    return constant->id;
}

IRValueID IRBuilder::createConstant(const IRTypeInfo& type, const std::vector<float>& values, const std::vector<int64_t>& intValues)
{
    auto* constant = currentFunction_->createConstant(type, values, intValues);
    return constant->id;
}

// arrayStorageKey with this builder's bindings: a row index may be a name
// bound to an integer constant (`c[i][j]` inside an expanded loop).
std::string IRBuilder::uniformElementPath(ExprNode* expr)
{
    std::string path;
    while (expr->kind == ExprKind::MemberAccess && !static_cast<MemberAccessExpr*>(expr)->isSwizzle)
    {
        path = "." + static_cast<MemberAccessExpr*>(expr)->member + path;
        expr = static_cast<MemberAccessExpr*>(expr)->object.get();
    }
    if (expr->kind != ExprKind::Index) return {};
    auto* element = static_cast<IndexExpr*>(expr);
    if (!element->array || element->array->kind != ExprKind::Identifier || !element->index) return {};
    const auto* root = static_cast<const IdentifierExpr*>(element->array.get());
    const IRGlobal* global = globalDeclarations_.count(root->resolvedDecl) ? module_->findGlobal(root->name) : nullptr;
    if (!global || global->storage != StorageQualifier::Uniform || !structArrayElement(element->array->resolvedType.get()))
        return {};
    int32_t index = 0;
    if (exprHasSideEffects(element->index.get()) ||
        !extractIntScalar(*currentFunction_, buildExpr(element->index.get()), index) ||
        index < 0 || index >= global->type.arraySize) return {};
    return root->name + "[" + std::to_string(index) + "]" + path;
}

bool IRBuilder::uniformElementsWritten(const std::string& array) const
{
    const std::string prefix = array + "[";
    const auto within = [&](const auto& names) {
        return std::any_of(names.begin(), names.end(), [&](const auto& entry) {
            const IRGlobal* global = entry.first.compare(0, prefix.size(), prefix) == 0
                ? module_->findGlobal(entry.first) : nullptr;
            return global && global->storage == StorageQualifier::Uniform;
        });
    };
    return within(nameToValue_) || within(localArrayValues_);
}

bool IRBuilder::storageKey(ExprNode* expr, std::string& key)
{
    // A member of a call's result that is kept under a name of its own.
    if (expr && expr->kind == ExprKind::MemberAccess && !structCallNames_.empty())
    {
        std::string path;
        const ExprNode* root = expr;
        for (; root && root->kind == ExprKind::MemberAccess; root = static_cast<const MemberAccessExpr*>(root)->object.get())
            path = "." + static_cast<const MemberAccessExpr*>(root)->member + path;
        const auto call = structCallNames_.find(root);
        if (call != structCallNames_.end())
        {
            key = call->second + path;
            return true;
        }
    }
    if (std::string element = uniformElementPath(expr); !element.empty())
    {
        key = std::move(element);
        return true;
    }
    const std::function<bool(ExprNode*, int64_t&)> rowIndex = [&](ExprNode* e, int64_t& row) {
        if (!e) return false;
        int32_t v = 0;
        if (e->kind == ExprKind::Binary || e->kind == ExprKind::Unary)
        {
            // `q[i - 1]` as a row; several callers may ask for one key.
            const auto simple = [](const auto& self, const ExprNode* part) -> bool {
                if (part->kind == ExprKind::Literal || part->kind == ExprKind::Identifier) return true;
                if (part->kind == ExprKind::Unary)
                    return self(self, static_cast<const UnaryExpr*>(part)->operand.get());
                return part->kind == ExprKind::Binary && self(self, static_cast<const BinaryExpr*>(part)->left.get()) &&
                       self(self, static_cast<const BinaryExpr*>(part)->right.get());
            };
            if (!simple(simple, e) || exprHasSideEffects(e) ||
                !extractIntScalar(*currentFunction_, buildExpr(e), v)) return false;
            row = v;
            return true;
        }
        if (e->kind != ExprKind::Identifier) return false;
        const auto it = nameToValue_.find(static_cast<IdentifierExpr*>(e)->name);
        if (it == nameToValue_.end() || !extractIntScalar(*currentFunction_, it->second, v)) return false;
        row = v;
        return true;
    };
    return arrayStorageKey(expr, key, &rowIndex);
}
