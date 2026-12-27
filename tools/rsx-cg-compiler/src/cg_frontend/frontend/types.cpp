#include "types.h"
#include <algorithm>
#include <unordered_map>

// ============================================================================
// CgType Implementation
// ============================================================================

CgType::CgType() : node(TypeNode::makeVoid()), errorType(false) {}

CgType::CgType(std::shared_ptr<TypeNode> n) : node(n), errorType(false) {}

// Static factory methods
CgType CgType::Void()
{
    return CgType(TypeNode::makeVoid());
}

CgType CgType::Error()
{
    CgType t;
    t.errorType = true;
    return t;
}

std::shared_ptr<TypeNode> CgType::makeScalarNode(BaseType bt)
{
    auto node = std::make_shared<TypeNode>();
    node->baseType = bt;
    node->vectorSize = 1;
    node->matrixRows = 0;
    node->matrixCols = 0;
    node->arraySize = 0;
    return node;
}

std::shared_ptr<TypeNode> CgType::makeVectorNode(BaseType bt, int size)
{
    auto node = std::make_shared<TypeNode>();
    node->baseType = bt;
    node->vectorSize = size;
    node->matrixRows = 0;
    node->matrixCols = 0;
    node->arraySize = 0;
    return node;
}

std::shared_ptr<TypeNode> CgType::makeMatrixNode(BaseType bt, int rows, int cols)
{
    auto node = std::make_shared<TypeNode>();
    node->baseType = bt;
    node->vectorSize = 1;
    node->matrixRows = rows;
    node->matrixCols = cols;
    node->arraySize = 0;
    return node;
}

CgType CgType::Bool() { return CgType(makeScalarNode(BaseType::Bool)); }
CgType CgType::Int() { return CgType(makeScalarNode(BaseType::Int)); }
CgType CgType::UInt() { return CgType(makeScalarNode(BaseType::UInt)); }
CgType CgType::Float() { return CgType(makeScalarNode(BaseType::Float)); }
CgType CgType::Half() { return CgType(makeScalarNode(BaseType::Half)); }
CgType CgType::Fixed() { return CgType(makeScalarNode(BaseType::Fixed)); }
CgType CgType::Char() { return CgType(makeScalarNode(BaseType::Char)); }
CgType CgType::UChar() { return CgType(makeScalarNode(BaseType::UChar)); }
CgType CgType::Short() { return CgType(makeScalarNode(BaseType::Short)); }
CgType CgType::UShort() { return CgType(makeScalarNode(BaseType::UShort)); }

// Scalar factory from ScalarKind
CgType CgType::Scalar(ScalarKind kind)
{
    switch (kind)
    {
    case ScalarKind::Bool:   return Bool();
    case ScalarKind::Int:    return Int();
    case ScalarKind::UInt:   return UInt();
    case ScalarKind::Float:  return Float();
    case ScalarKind::Half:   return Half();
    case ScalarKind::Fixed:  return Fixed();
    case ScalarKind::Char:   return Char();
    case ScalarKind::UChar:  return UChar();
    case ScalarKind::Short:  return Short();
    case ScalarKind::UShort: return UShort();
    default: return Float();
    }
}

// Vector factory methods
CgType CgType::Vec(ScalarKind scalar, int size)
{
    BaseType bt;
    switch (scalar)
    {
    case ScalarKind::Bool:   bt = BaseType::Bool; break;
    case ScalarKind::Int:    bt = BaseType::Int; break;
    case ScalarKind::UInt:   bt = BaseType::UInt; break;
    case ScalarKind::Float:  bt = BaseType::Float; break;
    case ScalarKind::Half:   bt = BaseType::Half; break;
    case ScalarKind::Fixed:  bt = BaseType::Fixed; break;
    case ScalarKind::Char:   bt = BaseType::Char; break;
    case ScalarKind::UChar:  bt = BaseType::UChar; break;
    case ScalarKind::Short:  bt = BaseType::Short; break;
    case ScalarKind::UShort: bt = BaseType::UShort; break;
    default: bt = BaseType::Float; break;
    }
    return CgType(makeVectorNode(bt, size));
}

CgType CgType::Float2() { return Vec(ScalarKind::Float, 2); }
CgType CgType::Float3() { return Vec(ScalarKind::Float, 3); }
CgType CgType::Float4() { return Vec(ScalarKind::Float, 4); }
CgType CgType::Int2() { return Vec(ScalarKind::Int, 2); }
CgType CgType::Int3() { return Vec(ScalarKind::Int, 3); }
CgType CgType::Int4() { return Vec(ScalarKind::Int, 4); }
CgType CgType::Half2() { return Vec(ScalarKind::Half, 2); }
CgType CgType::Half3() { return Vec(ScalarKind::Half, 3); }
CgType CgType::Half4() { return Vec(ScalarKind::Half, 4); }
CgType CgType::Bool2() { return Vec(ScalarKind::Bool, 2); }
CgType CgType::Bool3() { return Vec(ScalarKind::Bool, 3); }
CgType CgType::Bool4() { return Vec(ScalarKind::Bool, 4); }

// Matrix factory methods
CgType CgType::Mat(ScalarKind scalar, int rows, int cols)
{
    BaseType bt;
    switch (scalar)
    {
    case ScalarKind::Bool:  bt = BaseType::Bool; break;
    case ScalarKind::Float: bt = BaseType::Float; break;
    case ScalarKind::Half:  bt = BaseType::Half; break;
    case ScalarKind::Fixed: bt = BaseType::Fixed; break;
    default: bt = BaseType::Float; break;
    }
    return CgType(makeMatrixNode(bt, rows, cols));
}

CgType CgType::Float2x2() { return Mat(ScalarKind::Float, 2, 2); }
CgType CgType::Float3x3() { return Mat(ScalarKind::Float, 3, 3); }
CgType CgType::Float4x4() { return Mat(ScalarKind::Float, 4, 4); }

// Sampler factory methods
CgType CgType::SamplerGeneric() { return CgType(makeScalarNode(BaseType::SamplerGeneric)); }
CgType CgType::Sampler1D() { return CgType(makeScalarNode(BaseType::Sampler1D)); }
CgType CgType::Sampler2D() { return CgType(makeScalarNode(BaseType::Sampler2D)); }
CgType CgType::Sampler3D() { return CgType(makeScalarNode(BaseType::Sampler3D)); }
CgType CgType::SamplerCube() { return CgType(makeScalarNode(BaseType::SamplerCube)); }
CgType CgType::SamplerRect() { return CgType(makeScalarNode(BaseType::SamplerRect)); }
CgType CgType::ISampler2D() { return CgType(makeScalarNode(BaseType::ISampler2D)); }
CgType CgType::USampler2D() { return CgType(makeScalarNode(BaseType::USampler2D)); }

// Array factory
CgType CgType::Array(const CgType& elementType, int size)
{
    auto node = std::make_shared<TypeNode>();
    node->baseType = BaseType::Array;
    node->arraySize = size;
    node->elementType = elementType.getNode();
    return CgType(node);
}

// Struct factory
CgType CgType::Struct(const std::string& name, const std::vector<StructField>& fields)
{
    auto node = std::make_shared<TypeNode>();
    node->baseType = BaseType::Struct;
    node->structName = name;
    node->structFields = fields;
    return CgType(node);
}

// Type queries
TypeCategory CgType::category() const
{
    if (errorType) return TypeCategory::Error;
    if (!node) return TypeCategory::Error;

    if (node->baseType == BaseType::Void) return TypeCategory::Void;
    if (node->isSampler()) return TypeCategory::Sampler;
    if (node->baseType == BaseType::Struct) return TypeCategory::Struct;
    if (node->arraySize > 0) return TypeCategory::Array;
    if (node->matrixRows > 0) return TypeCategory::Matrix;
    if (node->vectorSize > 1) return TypeCategory::Vector;
    return TypeCategory::Scalar;
}

bool CgType::isVoid() const { return category() == TypeCategory::Void; }
bool CgType::isError() const { return category() == TypeCategory::Error; }
bool CgType::isScalar() const { return category() == TypeCategory::Scalar; }
bool CgType::isVector() const { return category() == TypeCategory::Vector; }
bool CgType::isMatrix() const { return category() == TypeCategory::Matrix; }
bool CgType::isSampler() const { return category() == TypeCategory::Sampler; }
bool CgType::isStruct() const { return category() == TypeCategory::Struct; }
bool CgType::isArray() const { return category() == TypeCategory::Array; }

bool CgType::isNumeric() const
{
    if (!node) return false;
    switch (node->baseType)
    {
    case BaseType::Bool:
    case BaseType::Int:
    case BaseType::UInt:
    case BaseType::Float:
    case BaseType::Half:
    case BaseType::Fixed:
    case BaseType::Char:
    case BaseType::UChar:
    case BaseType::Short:
    case BaseType::UShort:
        return true;
    default:
        return false;
    }
}

bool CgType::isIntegral() const
{
    if (!node) return false;
    switch (node->baseType)
    {
    case BaseType::Int:
    case BaseType::UInt:
    case BaseType::Char:
    case BaseType::UChar:
    case BaseType::Short:
    case BaseType::UShort:
        return true;
    default:
        return false;
    }
}

bool CgType::isFloatingPoint() const
{
    if (!node) return false;
    switch (node->baseType)
    {
    case BaseType::Float:
    case BaseType::Half:
    case BaseType::Fixed:
        return true;
    default:
        return false;
    }
}

bool CgType::isSigned() const
{
    if (!node) return false;
    switch (node->baseType)
    {
    case BaseType::Int:
    case BaseType::Char:
    case BaseType::Short:
    case BaseType::Float:
    case BaseType::Half:
    case BaseType::Fixed:
        return true;
    default:
        return false;
    }
}

bool CgType::isUnsigned() const
{
    if (!node) return false;
    switch (node->baseType)
    {
    case BaseType::Bool:
    case BaseType::UInt:
    case BaseType::UChar:
    case BaseType::UShort:
        return true;
    default:
        return false;
    }
}

int CgType::vectorSize() const
{
    if (!node) return 0;
    return node->vectorSize;
}

int CgType::matrixRows() const
{
    if (!node) return 0;
    return node->matrixRows;
}

int CgType::matrixCols() const
{
    if (!node) return 0;
    return node->matrixCols;
}

int CgType::componentCount() const
{
    if (!node) return 0;
    if (node->matrixRows > 0)
        return node->matrixRows * node->matrixCols;
    return node->vectorSize;
}

int CgType::arraySize() const
{
    if (!node) return 0;
    return node->arraySize;
}

ScalarKind CgType::scalarKind() const
{
    if (!node) return ScalarKind::Float;
    switch (node->baseType)
    {
    case BaseType::Bool:   return ScalarKind::Bool;
    case BaseType::Int:    return ScalarKind::Int;
    case BaseType::UInt:   return ScalarKind::UInt;
    case BaseType::Float:  return ScalarKind::Float;
    case BaseType::Half:   return ScalarKind::Half;
    case BaseType::Fixed:  return ScalarKind::Fixed;
    case BaseType::Char:   return ScalarKind::Char;
    case BaseType::UChar:  return ScalarKind::UChar;
    case BaseType::Short:  return ScalarKind::Short;
    case BaseType::UShort: return ScalarKind::UShort;
    default:               return ScalarKind::Float;
    }
}

const std::string& CgType::structName() const
{
    static const std::string empty;
    if (!node) return empty;
    return node->structName;
}

const std::vector<StructField>& CgType::structFields() const
{
    static const std::vector<StructField> empty;
    if (!node) return empty;
    return node->structFields;
}

std::optional<CgType> CgType::getFieldType(const std::string& fieldName) const
{
    if (!node || node->baseType != BaseType::Struct) return std::nullopt;

    for (const auto& field : node->structFields)
    {
        if (field.name == fieldName)
        {
            return CgType(field.type);
        }
    }
    return std::nullopt;
}

CgType CgType::elementType() const
{
    if (!node || !node->elementType) return Error();
    return CgType(node->elementType);
}

CgType CgType::swizzleType(int resultSize) const
{
    if (!isVector() && !isScalar()) return Error();
    if (resultSize < 1 || resultSize > 4) return Error();

    if (resultSize == 1)
    {
        // Single component swizzle returns scalar
        return CgType(makeScalarNode(node->baseType));
    }
    else
    {
        // Multi-component swizzle returns vector
        return CgType(makeVectorNode(node->baseType, resultSize));
    }
}

bool CgType::equals(const CgType& other) const
{
    if (errorType || other.errorType) return false;
    if (!node || !other.node) return false;

    if (node->baseType != other.node->baseType) return false;
    if (node->vectorSize != other.node->vectorSize) return false;
    if (node->matrixRows != other.node->matrixRows) return false;
    if (node->matrixCols != other.node->matrixCols) return false;
    if (node->arraySize != other.node->arraySize) return false;

    if (node->baseType == BaseType::Struct)
    {
        return node->structName == other.node->structName;
    }

    if (node->arraySize > 0 && node->elementType && other.node->elementType)
    {
        CgType elemA(node->elementType);
        CgType elemB(other.node->elementType);
        return elemA.equals(elemB);
    }

    return true;
}

bool CgType::isAssignableTo(const CgType& target) const
{
    // Same types are always assignable
    if (equals(target)) return true;

    // Can implicitly convert?
    return isImplicitlyConvertibleTo(target);
}

bool CgType::isImplicitlyConvertibleTo(const CgType& target) const
{
    return TypeConversion::canImplicitlyConvert(*this, target);
}

bool CgType::isExplicitlyConvertibleTo(const CgType& target) const
{
    return TypeConversion::canExplicitlyConvert(*this, target);
}

std::string CgType::toString() const
{
    if (errorType) return "<error>";
    if (!node) return "<null>";
    return node->toString();
}

// ============================================================================
// TypeOperations Implementation
// ============================================================================

bool TypeOperations::isArithmeticOp(BinaryOp op)
{
    switch (op)
    {
    case BinaryOp::Add:
    case BinaryOp::Sub:
    case BinaryOp::Mul:
    case BinaryOp::Div:
    case BinaryOp::Mod:
        return true;
    default:
        return false;
    }
}

bool TypeOperations::isComparisonOp(BinaryOp op)
{
    switch (op)
    {
    case BinaryOp::Equal:
    case BinaryOp::NotEqual:
    case BinaryOp::Less:
    case BinaryOp::LessEqual:
    case BinaryOp::Greater:
    case BinaryOp::GreaterEqual:
        return true;
    default:
        return false;
    }
}

bool TypeOperations::isLogicalOp(BinaryOp op)
{
    switch (op)
    {
    case BinaryOp::LogicalAnd:
    case BinaryOp::LogicalOr:
        return true;
    default:
        return false;
    }
}

bool TypeOperations::isBitwiseOp(BinaryOp op)
{
    switch (op)
    {
    case BinaryOp::BitwiseAnd:
    case BinaryOp::BitwiseOr:
    case BinaryOp::BitwiseXor:
    case BinaryOp::ShiftLeft:
    case BinaryOp::ShiftRight:
        return true;
    default:
        return false;
    }
}

bool TypeOperations::isAssignmentOp(BinaryOp op)
{
    switch (op)
    {
    case BinaryOp::Assign:
    case BinaryOp::AddAssign:
    case BinaryOp::SubAssign:
    case BinaryOp::MulAssign:
    case BinaryOp::DivAssign:
    case BinaryOp::ModAssign:
    case BinaryOp::AndAssign:
    case BinaryOp::OrAssign:
    case BinaryOp::XorAssign:
    case BinaryOp::ShiftLeftAssign:
    case BinaryOp::ShiftRightAssign:
        return true;
    default:
        return false;
    }
}

ScalarKind TypeOperations::promoteScalars(ScalarKind a, ScalarKind b)
{
    // Promotion order: bool < char < short < int < float < half (for Cg)
    // Note: In Cg, float is preferred over half for most operations

    int rankA = TypeConversion::scalarRank(a);
    int rankB = TypeConversion::scalarRank(b);

    // If one is unsigned and one is signed, prefer unsigned if same rank
    if (rankA == rankB)
    {
        // int + unsigned int is an unsigned int in either order.
        return b == ScalarKind::UInt || b == ScalarKind::UShort || b == ScalarKind::UChar ? b : a;
    }

    return (rankA > rankB) ? a : b;
}

bool TypeOperations::areComponentWiseCompatible(const CgType& a, const CgType& b)
{
    // Both must be numeric
    if (!a.isNumeric() || !b.isNumeric()) return false;

    // Scalars are compatible with anything
    if (a.isScalar() || b.isScalar()) return true;

    // Vectors must have same size
    if (a.isVector() && b.isVector())
    {
        return a.vectorSize() == b.vectorSize();
    }

    // Matrices must have same dimensions
    if (a.isMatrix() && b.isMatrix())
    {
        return a.matrixRows() == b.matrixRows() &&
               a.matrixCols() == b.matrixCols();
    }

    return false;
}

CgType TypeOperations::promoteTypes(const CgType& a, const CgType& b)
{
    if (a.isError() || b.isError()) return CgType::Error();

    // Same types - no promotion needed
    if (a.equals(b)) return a;

    // Determine the promoted scalar type
    ScalarKind promotedScalar = promoteScalars(a.scalarKind(), b.scalarKind());

    // Determine the promoted vector/matrix size
    int vecSize = std::max(a.vectorSize(), b.vectorSize());
    int matRows = std::max(a.matrixRows(), b.matrixRows());
    int matCols = std::max(a.matrixCols(), b.matrixCols());

    if (matRows > 0)
    {
        return CgType::Mat(promotedScalar, matRows, matCols);
    }
    else if (vecSize > 1)
    {
        return CgType::Vec(promotedScalar, vecSize);
    }
    else
    {
        // Return scalar of promoted type
        switch (promotedScalar)
        {
        case ScalarKind::Bool:   return CgType::Bool();
        case ScalarKind::Int:    return CgType::Int();
        case ScalarKind::UInt:   return CgType::UInt();
        case ScalarKind::Float:  return CgType::Float();
        case ScalarKind::Half:   return CgType::Half();
        case ScalarKind::Fixed:  return CgType::Fixed();
        case ScalarKind::Char:   return CgType::Char();
        case ScalarKind::UChar:  return CgType::UChar();
        case ScalarKind::Short:  return CgType::Short();
        case ScalarKind::UShort: return CgType::UShort();
        default:                 return CgType::Float();
        }
    }
}

CgType TypeOperations::binaryOpResultType(BinaryOp op, const CgType& left, const CgType& right)
{
    if (!isBinaryOpValid(op, left, right))
    {
        return CgType::Error();
    }

    // Comparison operators always return bool (or bool vector)
    if (isComparisonOp(op))
    {
        int size = std::max(left.vectorSize(), right.vectorSize());
        if (size > 1)
        {
            return CgType::Vec(ScalarKind::Bool, size);
        }
        return CgType::Bool();
    }

    // Logical operators return bool, component-wise for vectors
    if (isLogicalOp(op))
    {
        if (left.isVector())
            return CgType::Vec(ScalarKind::Bool, left.vectorSize());
        return CgType::Bool();
    }

    // Assignment operators return the left type
    if (isAssignmentOp(op))
    {
        return left;
    }

    // Comma operator returns right type
    if (op == BinaryOp::Comma)
    {
        return right;
    }

    // A shift has the type of its left side: -8 >> 1u is -4, and a short stays
    // a short, so 65535 << 16 of an unsigned short is 0 (measured).
    if (op == BinaryOp::ShiftLeft || op == BinaryOp::ShiftRight)
        return right.isVector() && right.vectorSize() > left.vectorSize()
            ? CgType::Vec(left.scalarKind(), right.vectorSize()) : left;

    // Arithmetic and bitwise operators: promote types
    return promoteTypes(left, right);
}

CgType TypeOperations::unaryOpResultType(UnaryOp op, const CgType& operand)
{
    if (!isUnaryOpValid(op, operand))
    {
        return CgType::Error();
    }

    switch (op)
    {
    case UnaryOp::LogicalNot:
        // !x returns bool, component-wise for a vector
        if (operand.isVector())
            return CgType::Vec(ScalarKind::Bool, operand.vectorSize());
        return CgType::Bool();

    case UnaryOp::Negate:
        // -b is an int, although b + b is a bool (measured through overloads):
        // bool s = -b; stores 1 for a true b.
        if (operand.scalarKind() == ScalarKind::Bool && !operand.isArray())
        {
            if (operand.isVector()) return CgType::Vec(ScalarKind::Int, operand.vectorSize());
            if (operand.isScalar()) return CgType::Int();
        }
        return operand;

    case UnaryOp::BitwiseNot:
    case UnaryOp::PreIncrement:
    case UnaryOp::PreDecrement:
    case UnaryOp::PostIncrement:
    case UnaryOp::PostDecrement:
        // These return the same type as operand
        return operand;

    default:
        return CgType::Error();
    }
}

bool TypeOperations::isBinaryOpValid(BinaryOp op, const CgType& left, const CgType& right)
{
    if (left.isError() || right.isError()) return false;
    if (left.isVoid() || right.isVoid()) return false;

    // Assignment requires compatible types
    if (isAssignmentOp(op))
    {
        return right.isAssignableTo(left);
    }

    // Arithmetic operations require numeric types
    if (isArithmeticOp(op))
    {
        if (!left.isNumeric() || !right.isNumeric()) return false;
        return areComponentWiseCompatible(left, right);
    }

    // Comparison operations
    if (isComparisonOp(op))
    {
        // Cg comparisons operate on scalar/vector components, not whole matrices.
        if (left.isMatrix() || right.isMatrix()) return false;
        // Can compare numerics
        if (left.isNumeric() && right.isNumeric())
        {
            return areComponentWiseCompatible(left, right);
        }
        // Can compare structs for equality/inequality
        if (left.isStruct() && right.isStruct() &&
            (op == BinaryOp::Equal || op == BinaryOp::NotEqual))
        {
            return left.equals(right);
        }
        return false;
    }

    // Logical operations require bool-convertible operands
    if (isLogicalOp(op))
    {
        // Any scalar can be used in logical ops
        if (left.isScalar() && right.isScalar())
            return true;
        // Cg applies && and || component-wise to two vectors of one width
        // (measured, t_19e8402f: bool4 && bool4, bool3, float4 && float4 all
        // compile).  A scalar is NOT broadcast: the established compiler refuses
        // bool && bool4.  Mixed bool/numeric vectors are unmeasured and stay
        // refused rather than risk accepting what the established compiler refuses.
        if (left.isVector() && right.isVector() && left.vectorSize() == right.vectorSize())
        {
            const bool lb = left.scalarKind() == ScalarKind::Bool;
            const bool rb = right.scalarKind() == ScalarKind::Bool;
            return (lb && rb) || (left.isNumeric() && right.isNumeric());
        }
        return false;
    }

    // Bitwise operations require integral types
    if (isBitwiseOp(op))
    {
        // A bool is 0 or 1 here, but nothing shifts a bool.  1.9 as the count
        // of a shift is 1 (measured).
        const auto whole = [](const CgType& type) { return type.isIntegral() || type.scalarKind() == ScalarKind::Bool; };
        const bool shift = op == BinaryOp::ShiftLeft || op == BinaryOp::ShiftRight;
        return (shift ? left.isIntegral() : whole(left)) && (whole(right) || (shift && right.isNumeric())) &&
               areComponentWiseCompatible(left, right);
    }

    // Comma is always valid
    if (op == BinaryOp::Comma)
    {
        return true;
    }

    return false;
}

bool TypeOperations::isUnaryOpValid(UnaryOp op, const CgType& operand)
{
    if (operand.isError() || operand.isVoid()) return false;

    switch (op)
    {
    case UnaryOp::Negate:
        // Negate requires numeric type
        return operand.isNumeric();

    case UnaryOp::LogicalNot:
        // Logical not works on any scalar, and component-wise on a bool or
        // numeric vector (measured, t_19e8402f: !bool4, !float4, float4(!b4))
        return operand.isScalar() ||
               (operand.isVector() &&
                (operand.scalarKind() == ScalarKind::Bool || operand.isNumeric()));

    case UnaryOp::BitwiseNot:
        // Bitwise not requires integral type
        return operand.isIntegral();

    case UnaryOp::PreIncrement:
    case UnaryOp::PreDecrement:
    case UnaryOp::PostIncrement:
    case UnaryOp::PostDecrement:
        // Increment/decrement require numeric lvalue; a bool is none here
        // (C1022), although b += 1 is accepted.
        return operand.isNumeric() && operand.scalarKind() != ScalarKind::Bool;

    default:
        return false;
    }
}

std::optional<CgType> TypeOperations::commonType(const CgType& a, const CgType& b)
{
    if (a.isError() || b.isError()) return std::nullopt;
    if (a.equals(b)) return a;

    // Try to find common type through promotion
    if (a.isNumeric() && b.isNumeric() && areComponentWiseCompatible(a, b))
    {
        return promoteTypes(a, b);
    }

    return std::nullopt;
}

// ============================================================================
// TypeConversion Implementation
// ============================================================================

namespace TypeConversion
{

int scalarRank(ScalarKind kind)
{
    switch (kind)
    {
    case ScalarKind::Bool:   return 1;
    case ScalarKind::Char:   return 2;
    case ScalarKind::UChar:  return 2;
    case ScalarKind::Short:  return 3;
    case ScalarKind::UShort: return 3;
    case ScalarKind::Int:    return 4;
    case ScalarKind::UInt:   return 4;
    case ScalarKind::Fixed:  return 5;   // fixed + half is a half (measured)
    case ScalarKind::Half:   return 6;
    case ScalarKind::Float:  return 7;
    default:                 return 0;
    }
}

bool canImplicitlyConvert(const CgType& from, const CgType& to)
{
    if (from.equals(to)) return true;
    if (from.isError() || to.isError()) return false;

    // Generic samplers are distinct overload types. The measured 2D slice
    // permits both directions across helper parameters, while other sampler
    // dimensions remain incompatible here until their resource-use rules
    // and lowering are implemented (generic-sampler-dimension).
    if (from.isSampler() && to.isSampler())
    {
        const BaseType a = from.getNode()->baseType;
        const BaseType b = to.getNode()->baseType;
        return (a == BaseType::SamplerGeneric && b == BaseType::Sampler2D) ||
               (a == BaseType::Sampler2D && b == BaseType::SamplerGeneric);
    }

    // Numeric conversions
    if (from.isNumeric() && to.isNumeric())
    {
        // Scalar to scalar: always allowed implicitly in Cg
        if (from.isScalar() && to.isScalar())
        {
            return true;
        }

        // Scalar to vector: scalar is broadcast
        if (from.isScalar() && to.isVector())
        {
            return true;
        }

        // Vector to vector: same size required
        if (from.isVector() && to.isVector())
        {
            return from.vectorSize() == to.vectorSize();
        }

        // A float matrix narrows to its first scalar, or a leading vector
        // when it has only one row/column. General 2D matrices do not flatten.
        if (from.isMatrix() && from.scalarKind() == ScalarKind::Float &&
            to.scalarKind() == ScalarKind::Float)
        {
            if (to.isScalar()) return true;
            if (to.isVector())
                return (from.matrixRows() == 1 || from.matrixCols() == 1) &&
                       to.vectorSize() <= std::max(from.matrixRows(), from.matrixCols());
        }

        // Matrix to matrix: same dimensions required
        if (from.isMatrix() && to.isMatrix())
        {
            // Bool matrix conversion is implemented by explicit row-wise
            // constructors/casts; assignment must not bypass normalization.
            if (to.scalarKind() == ScalarKind::Bool && from.scalarKind() != ScalarKind::Bool)
                return false;
            return from.matrixRows() == to.matrixRows() &&
                   from.matrixCols() == to.matrixCols();
        }
    }

    // Array conversions: only if element types are compatible
    if (from.isArray() && to.isArray())
    {
        // Element-wise matrix component conversion is not an array copy.
        if (from.elementType().isMatrix() && !to.elementType().isMatrix())
            return false;
        return from.arraySize() == to.arraySize() &&
               canImplicitlyConvert(from.elementType(), to.elementType());
    }

    return false;
}

// Every leaf of a struct is a number, a vector or a matrix of numbers - no
// samplers, no arrays.  `(OUT)0` fills each of them, so it is only a cast
// the language allows when there is nothing in the struct that a number
// cannot initialise.
static bool structLeavesAreNumeric(const CgType& type, int depth = 0)
{
    if (depth > 8) return false;            // a malformed cycle, not a struct
    const auto& fields = type.structFields();
    if (fields.empty()) return false;
    for (const auto& field : fields)
    {
        const auto fieldType = type.getFieldType(field.name);
        if (!fieldType) return false;
        if (fieldType->isStruct())
        {
            // A NESTED field's TypeNode may carry only the struct's NAME
            // here - resolving it needs the symbol table, which this file
            // does not have - so an unpopulated nested struct is answered
            // by the caller in semantic analysis, which does.
            if (fieldType->structFields().empty()) return false;
            if (!structLeavesAreNumeric(*fieldType, depth + 1)) return false;
            continue;
        }
        if (fieldType->isArray()) return false;
        if (fieldType->isMatrix()) return false;
        // A MATRIX leaf is out too: the fill picks the leaf's element type
        // to convert through, and the matrix path selected the matrix's own
        // base type instead, so a half2x2 filled from 1.00048828125 kept the
        // float value where the established compiler rounds to 1.0009765625 (review).
        // Refused with the rest of the conversion boundary.
        if (!fieldType->isNumeric() && !fieldType->isVector())
            return false;
        // ONLY THE LEAF TYPES THIS SLICE ACTUALLY CONVERTS.  The fill has to
        // apply the LEAF's conversion, and bool (truth), fixed (clamp to
        // [-2, 2 - 2^-10]) and the narrow integers (short/char wrap) each
        // have their own; leaving them to a generic float/int dispatch
        // writes the scalar through unchanged, which is a WRONG VALUE:
        // measured (S)0.5 into a bool leaf as 0.5 where the established compiler says
        // 1, (S)3.0 into a fixed leaf as 3 where the established compiler says
        // 1.9990234375, and (S)65537 into a short leaf as 65537 where the
        // established compiler says 1 (review of this commit).  Refusing them by
        // name is the bounded answer; the conversions belong with the typed
        // constant evaluator, not in a second table here.
        switch (fieldType->scalarKind())
        {
        case ScalarKind::Float:
        case ScalarKind::Half:
        case ScalarKind::Int:
            break;
        default:
            // UInt is here with bool and the narrow integers because the
            // SIGNEDNESS conversion is missing too: `(S)(-1)` into an
            // unsigned leaf emitted -1 where the established compiler wraps
            // (review).  Same class, same answer - refuse until the typed
            // evaluator owns the conversion.
            return false;
        }
    }
    return true;
}

bool canExplicitlyConvert(const CgType& from, const CgType& to)
{
    // Everything that can be implicitly converted can be explicitly converted
    if (canImplicitlyConvert(from, to)) return true;

    if (from.isError() || to.isError()) return false;

    // Numeric to numeric: always allowed with explicit cast
    if (from.isNumeric() && to.isNumeric())
    {
        return true;
    }

    // Vector size change with explicit cast
    if (from.isVector() && to.isVector())
    {
        // Can truncate or extend vectors
        return true;
    }

    // A SCALAR CAST TO A STRUCT initialises every leaf with that scalar.
    // `OUT o = (OUT)0;` is how the platform ABI's own shaders clear an
    // output struct, and it is 16 rows of the Cell OS sweep; we
    // refused it in semantic analysis with "cannot cast from 'int' to
    // 'struct'".  Only a struct whose leaves are all numeric qualifies -
    // there is no meaning for `(S)0` when S holds a sampler or an array.
    if (from.isNumeric() && to.isStruct() && structLeavesAreNumeric(to))
    {
        return true;
    }

    return false;
}

namespace {

// char and the 16-bit integers rank together.
bool isShortKind(ScalarKind kind)
{
    return kind == ScalarKind::Char || kind == ScalarKind::UChar ||
           kind == ScalarKind::Short || kind == ScalarKind::UShort;
}

bool isWordKind(ScalarKind kind)
{
    return kind == ScalarKind::Int || kind == ScalarKind::UInt;
}

// What the established compiler counts as a conversion that keeps the value.
// Not what a format can hold: short to half counts as kept, int to half and
// everything from bool do not.
bool conversionKeepsValue(ScalarKind from, ScalarKind to)
{
    if (isShortKind(from)) return to != ScalarKind::Fixed;
    if (isWordKind(from)) return isWordKind(to) || to == ScalarKind::Float;
    if (from == ScalarKind::Fixed) return to == ScalarKind::Half || to == ScalarKind::Float;
    return from == ScalarKind::Half && to == ScalarKind::Float;
}

// Among conversions that lose something, the order of the targets.
int lossOrder(ScalarKind to)
{
    switch (to)
    {
    case ScalarKind::Float: return 1;
    case ScalarKind::Half:  return 2;
    case ScalarKind::Fixed: return 3;
    case ScalarKind::Int:
    case ScalarKind::UInt:  return 4;
    default:                return 0;   // bool, short, char
    }
}

constexpr int keptBase = 12;
constexpr int lossBase = 1000;

} // namespace

int conversionCost(const CgType& from, const CgType& to)
{
    if (from.equals(to)) return 0;
    if (!canImplicitlyConvert(from, to)) return -1;

    // Do not tie a generic/2D conversion with an exact sampler overload.
    if (from.isSampler() && to.isSampler()) return 1;
    if (!from.isNumeric() || !to.isNumeric()) return 0;

    const ScalarKind source = from.scalarKind();
    const ScalarKind target = to.scalarKind();
    const bool keeps = source == target || conversionKeepsValue(source, target);
    const int width = from.isScalar() && to.isVector() ? to.vectorSize() : 0;   // a broadcast
    int cost = 0;
    if (!keeps)
        cost = lossBase + lossOrder(target) + width;
    else if (source != target || width)
        cost = keptBase + width;   // whatever the kept type is

    // An exact matrix overload must win over component conversion.
    if (from.isMatrix() && !to.isMatrix()) cost += 2000;

    return cost;
}

int droppedLanesCost(int lanes)
{
    return lossBase + 10 * lanes;
}

} // namespace TypeConversion
