#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <memory>
#include <variant>
#include <optional>

// Forward declarations
struct AstNode;
struct ExprNode;
struct StmtNode;
struct DeclNode;
struct TypeNode;

// Source location for error reporting
// A message with the names as in the source: Parser::moveStructDefinitions
// calls the struct V of a block V$1.
inline std::string withSourceNames(std::string message)
{
    for (size_t at = message.find('$'); at != std::string::npos; at = message.find('$', at + 1))
    {
        size_t end = at + 1;
        while (end < message.size() && message[end] >= '0' && message[end] <= '9') ++end;
        if (at > 0 && end > at + 1 && message[at - 1] != '\'') message.erase(at, end - at);
    }
    return message;
}

struct SourceLocation
{
    std::string filename;
    int line = 0;
    int column = 0;

    std::string toString() const
    {
        return filename + ":" + std::to_string(line) + ":" + std::to_string(column);
    }
};

// Storage qualifiers for variables/parameters
enum class StorageQualifier
{
    None,
    Uniform,
    In,
    Out,
    InOut,
    Const,
    Static,
    Extern
};

// Semantic annotations (POSITION, TEXCOORD0, etc.)
struct Semantic
{
    std::string name;      // e.g., "POSITION", "TEXCOORD", "COLOR" — digit suffix stripped
    std::string rawName;   // original source spelling, e.g., "TEXCOORD0" — preserved for byte-exact .vpo/.fpo emit
    std::string bracket;   // the number of TEXCOORD[010] as written, "010"; for messages only
    int index = 0;         // e.g., 0 for TEXCOORD0, 1 for TEXCOORD1
    // True when assigned by the front-end's default-binding pass for an
    // entry-point parameter the user left unbound. The established compiler
    // resolves the resource code (e.g. TEXCOORD0 → 0x0c94) but writes a
    // *zero* semantic-string offset into the .fpo/.vpo container — the
    // container emitter consults this flag to suppress the string.
    bool inferred = false;

    // HLSL/Cg explicit binding: `: register(CN)` on a file-scope uniform
    // pins the constant to a specific register bank + index instead of
    // the auto-allocator (matrices growing up from c[256], scalars
    // growing down from c[467]).  Empty bank means no explicit binding.
    char explicitRegisterBank = 0;  // 'C' for const, 'S' for sampler, 'V' for varying; 0 = none
    int  explicitRegisterIndex = 0;

    bool hasExplicitRegister() const { return explicitRegisterBank != 0; }
    bool isEmpty() const { return name.empty(); }
};

// Vita-specific attributes
struct VitaAttributes
{
    bool noStrip = false;
    bool nativeColor = false;
    std::string regFormat;      // __regformat value
    int msaaLevel = 0;          // 0=none, 2=2x, 4=4x
};

// ============================================================================
// Type Nodes
// ============================================================================

enum class BaseType
{
    Void,
    Bool,
    Int,
    UInt,
    Float,
    Half,
    Fixed,
    Char,
    UChar,
    Short,
    UShort,
    // Sampler types
    SamplerGeneric,
    Sampler1D,
    Sampler2D,
    Sampler3D,
    SamplerCube,
    SamplerRect,
    ISampler1D,
    ISampler2D,
    ISampler3D,
    ISamplerCube,
    ISamplerRect,
    USampler1D,
    USampler2D,
    USampler3D,
    USamplerCube,
    USamplerRect,
    // Composite
    Struct,
    Array
};

struct StructField
{
    std::string name;
    std::shared_ptr<TypeNode> type;
    Semantic semantic;
    // A member may carry a storage/interface qualifier - the established compiler
    // SDK's own headers write `uniform sampler2D t : TEXUNIT0;` and
    // `in float4 position : POSITION;` inside structs.  RECORDED rather
    // than dropped: nothing reads it yet, because the SEMANTIC is what
    // binds the member today, but a qualifier that is parsed and thrown
    // away is indistinguishable from one that was never written.
    StorageQualifier storage = StorageQualifier::None;
};

struct TypeNode
{
    BaseType baseType = BaseType::Void;
    int vectorSize = 1;        // 1 for scalar, 2-4 for vectors
    int matrixRows = 0;        // 0 for non-matrix, 2-4 for matrices
    int matrixCols = 0;
    int arraySize = 0;         // 0 for non-array, >0 for fixed-size arrays
    bool isRowMajor = false;   // Matrix layout
    bool isPacked = false;     // Cg packed arrays
    // Preserve an optional spelling for source-binding validation on casts and
    // constructors; it does not change the canonical type or its storage.
    std::string optionalTypeName;

    // For struct types
    std::string structName;
    std::vector<StructField> structFields;

    // For array types
    std::shared_ptr<TypeNode> elementType;
    // A flattened array of arrays (nested_arrays.h): the sizes of all
    // dimensions but the first; arraySize counts all elements.
    std::vector<int> innerSizes;

    // Utility methods
    bool isScalar() const { return vectorSize == 1 && matrixRows == 0 && arraySize == 0; }
    bool isVector() const { return vectorSize > 1 && matrixRows == 0; }
    bool isMatrix() const { return matrixRows > 0; }
    bool isArray() const { return arraySize > 0; }
    bool isSampler() const;
    bool isNumeric() const;
    bool isIntegral() const;
    bool isFloatingPoint() const;
    int componentCount() const;

    std::string toString() const;

    // Factory methods for common types
    static std::shared_ptr<TypeNode> makeVoid();
    static std::shared_ptr<TypeNode> makeBool();
    static std::shared_ptr<TypeNode> makeInt();
    static std::shared_ptr<TypeNode> makeUInt();
    static std::shared_ptr<TypeNode> makeFloat();
    static std::shared_ptr<TypeNode> makeFloat2();
    static std::shared_ptr<TypeNode> makeFloat3();
    static std::shared_ptr<TypeNode> makeFloat4();
    static std::shared_ptr<TypeNode> makeFloat4x4();
    static std::shared_ptr<TypeNode> makeHalf();
    static std::shared_ptr<TypeNode> makeHalf4();
    static std::shared_ptr<TypeNode> makeSampler2D();
};

// ============================================================================
// Expression Nodes
// ============================================================================

enum class ExprKind
{
    Literal,
    Identifier,
    Binary,
    Unary,
    Call,
    MemberAccess,
    Index,
    Ternary,
    Cast,
    Constructor,
    Sizeof
};

struct ExprNode
{
    ExprKind kind;
    SourceLocation loc;
    std::shared_ptr<TypeNode> resolvedType;  // Filled during semantic analysis

    virtual ~ExprNode() = default;

protected:
    ExprNode(ExprKind k, SourceLocation l) : kind(k), loc(l) {}
};

// Literal values: int, float, bool
struct LiteralExpr : ExprNode
{
    enum class LiteralKind { Int, Float, Bool };
    LiteralKind literalKind;
    std::variant<int64_t, double, bool> value;
    std::string suffix;  // "f", "h" for half, "u" for an unsigned int, "x" for fixed

    LiteralExpr(SourceLocation loc, int64_t v)
        : ExprNode(ExprKind::Literal, loc), literalKind(LiteralKind::Int), value(v) {}
    LiteralExpr(SourceLocation loc, double v, const std::string& suf = "")
        : ExprNode(ExprKind::Literal, loc), literalKind(LiteralKind::Float), value(v), suffix(suf) {}
    LiteralExpr(SourceLocation loc, bool v)
        : ExprNode(ExprKind::Literal, loc), literalKind(LiteralKind::Bool), value(v) {}
};

// Variable/function references
struct IdentifierExpr : ExprNode
{
    std::string name;
    DeclNode* resolvedDecl = nullptr;  // Filled during semantic analysis

    IdentifierExpr(SourceLocation loc, const std::string& n)
        : ExprNode(ExprKind::Identifier, loc), name(n) {}
};

// Binary operations
enum class BinaryOp
{
    Add, Sub, Mul, Div, Mod,
    Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual,
    LogicalAnd, LogicalOr,
    BitwiseAnd, BitwiseOr, BitwiseXor,
    ShiftLeft, ShiftRight,
    Assign, AddAssign, SubAssign, MulAssign, DivAssign, ModAssign,
    AndAssign, OrAssign, XorAssign, ShiftLeftAssign, ShiftRightAssign,
    Comma
};

struct BinaryExpr : ExprNode
{
    BinaryOp op;
    std::unique_ptr<ExprNode> left;
    std::unique_ptr<ExprNode> right;

    BinaryExpr(SourceLocation loc, BinaryOp o, std::unique_ptr<ExprNode> l, std::unique_ptr<ExprNode> r)
        : ExprNode(ExprKind::Binary, loc), op(o), left(std::move(l)), right(std::move(r)) {}
};

// A number as a constant of type fixed: taken as a float, clamped to
// [-2, 2 - 1/1024] and rounded to steps of 1/1024, halves upward (measured).
inline double fixedValue(double value)
{
    const double largest = 2.0 - 1.0 / 1024.0;
    value = static_cast<float>(value);
    value = value > largest ? largest : value < -2.0 ? -2.0 : value;
    return std::floor(value * 1024.0 + 0.5) / 1024.0;
}

// Round float to 16-bit half precision (ties round toward +infinity to match Cg hardware target semantics;
// NV40 half supports normal exponent range up to 2^16, overflowing to infinity at 2^17 / exp >= 32)
inline float halfValue(float f)
{
    if (std::isnan(f) || std::isinf(f)) return f;

    uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    uint32_t sign = u & 0x80000000u;
    int32_t exp = static_cast<int32_t>((u >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = u & 0x7FFFFFu;

    uint32_t u_out;
    if (exp >= 32)
    {
        u_out = sign | 0x7F800000u;
    }
    else if (exp <= 0)
    {
        u_out = 0;
    }
    else
    {
        uint32_t rem = mant & 0x1FFFu;
        // Round ties toward +infinity:
        // For positive (sign == 0), tie rounds to larger magnitude (roundUp = true).
        // For negative (sign != 0), tie rounds toward zero / +infinity (roundUp = false).
        bool roundUp = (rem > 0x1000u) || (rem == 0x1000u && sign == 0);
        if (roundUp)
        {
            mant += 0x2000u - rem;
            if (mant & 0x800000u)
            {
                mant = 0;
                exp++;
            }
        }
        if (exp >= 32)
        {
            u_out = sign | 0x7F800000u;
        }
        else
        {
            uint32_t h_mant = (mant >> 13) & 0x3FFu;
            u_out = sign | ((static_cast<uint32_t>(exp) + 127 - 15) << 23) | (h_mant << 13);
        }
    }

    float res;
    std::memcpy(&res, &u_out, sizeof(res));
    return res;
}

// The value of an int or unsigned int after it wraps at 32 bits.
inline int64_t wrapInteger(int64_t value, bool isUnsigned)
{
    const auto bits = static_cast<uint32_t>(static_cast<uint64_t>(value));
    return isUnsigned ? static_cast<int64_t>(bits) : static_cast<int64_t>(static_cast<int32_t>(bits));
}

// + - * / % of two constants, both converted to the type of the result.
// Nothing for another operator or a division by zero.
inline std::optional<int64_t> foldIntegers(BinaryOp op, int64_t left, int64_t right, bool isUnsigned)
{
    left = wrapInteger(left, isUnsigned);
    right = wrapInteger(right, isUnsigned);
    switch (op)
    {
    case BinaryOp::Add: return wrapInteger(left + right, isUnsigned);
    case BinaryOp::Sub: return wrapInteger(left - right, isUnsigned);
    case BinaryOp::Mul:
        return wrapInteger(static_cast<int64_t>(static_cast<uint64_t>(left) * static_cast<uint64_t>(right)), isUnsigned);
    case BinaryOp::Div: if (right == 0) return std::nullopt; return wrapInteger(left / right, isUnsigned);
    case BinaryOp::Mod: if (right == 0) return std::nullopt; return left % right;
    default: return std::nullopt;
    }
}

// & | ^ << >> of two constants.  A shift has the type of its left side and uses
// the low five bits of the count (measured: 5 << 33 is 10, -8 >> 1u is -4).
inline std::optional<int64_t> foldBits(BinaryOp op, int64_t left, int64_t right, bool isUnsigned)
{
    left = wrapInteger(left, isUnsigned);
    right = wrapInteger(right, isUnsigned);
    switch (op)
    {
    case BinaryOp::BitwiseAnd: return left & right;
    case BinaryOp::BitwiseOr:  return left | right;
    case BinaryOp::BitwiseXor: return left ^ right;
    case BinaryOp::ShiftLeft:
        return wrapInteger(static_cast<int64_t>(static_cast<uint64_t>(left) << (right & 31)), isUnsigned);
    case BinaryOp::ShiftRight: return left >> (right & 31);
    default: return std::nullopt;
    }
}

// Unary operations
enum class UnaryOp
{
    Negate,         // -x
    LogicalNot,     // !x
    BitwiseNot,     // ~x
    PreIncrement,   // ++x
    PreDecrement,   // --x
    PostIncrement,  // x++
    PostDecrement   // x--
};

struct UnaryExpr : ExprNode
{
    UnaryOp op;
    std::unique_ptr<ExprNode> operand;

    UnaryExpr(SourceLocation loc, UnaryOp o, std::unique_ptr<ExprNode> operand)
        : ExprNode(ExprKind::Unary, loc), op(o), operand(std::move(operand)) {}
};

// Function calls
struct CallExpr : ExprNode
{
    std::string functionName;
    // Disabled optional constructor spellings remain ordinary calls. The
    // driver-owned hint follows existing name-resolution/reachability rules.
    std::string optionalTypeEnableFlag;
    std::vector<std::unique_ptr<ExprNode>> arguments;
    DeclNode* resolvedFunction = nullptr;  // Filled during semantic analysis

    CallExpr(SourceLocation loc, const std::string& name)
        : ExprNode(ExprKind::Call, loc), functionName(name) {}
};

// Member access: a.x, a.xyz (swizzle)
struct MemberAccessExpr : ExprNode
{
    std::unique_ptr<ExprNode> object;
    std::string member;
    bool isSwizzle = false;
    int swizzleIndices[4] = {0, 0, 0, 0};  // Filled during semantic analysis
    int swizzleLength = 0;
    // A matrix element selector (`m._m00_m11`, zero-based, or `m._11_22`,
    // one-based): the (row, column) of each selected element, in order.
    // Kept apart from the vector swizzle fields, which store paths key on.
    bool isMatrixSwizzle = false;
    std::vector<std::pair<int, int>> matrixSwizzle;

    MemberAccessExpr(SourceLocation loc, std::unique_ptr<ExprNode> obj, const std::string& mem)
        : ExprNode(ExprKind::MemberAccess, loc), object(std::move(obj)), member(mem) {}
};

// Array indexing: a[i]
struct IndexExpr : ExprNode
{
    std::unique_ptr<ExprNode> array;
    std::unique_ptr<ExprNode> index;

    IndexExpr(SourceLocation loc, std::unique_ptr<ExprNode> arr, std::unique_ptr<ExprNode> idx)
        : ExprNode(ExprKind::Index, loc), array(std::move(arr)), index(std::move(idx)) {}
};

// Ternary conditional: cond ? a : b
struct TernaryExpr : ExprNode
{
    std::unique_ptr<ExprNode> condition;
    std::unique_ptr<ExprNode> thenExpr;
    std::unique_ptr<ExprNode> elseExpr;
    // Beside a fixed in a division or in another ?:, where a vertex program
    // limits the numbers of a whole (d ? 3 : 1) inside this one too.
    bool limitsWholeArms = false;

    TernaryExpr(SourceLocation loc, std::unique_ptr<ExprNode> cond,
                std::unique_ptr<ExprNode> then_, std::unique_ptr<ExprNode> else_)
        : ExprNode(ExprKind::Ternary, loc), condition(std::move(cond)),
          thenExpr(std::move(then_)), elseExpr(std::move(else_)) {}
};

// Type cast: (float4)x
struct CastExpr : ExprNode
{
    std::shared_ptr<TypeNode> targetType;
    std::unique_ptr<ExprNode> operand;
    // Set by nested_arrays.h on an index of an array of arrays: the size of
    // its dimension, checked where the value is known.  0: no limit.
    int indexBound = 0;

    CastExpr(SourceLocation loc, std::shared_ptr<TypeNode> type, std::unique_ptr<ExprNode> op)
        : ExprNode(ExprKind::Cast, loc), targetType(type), operand(std::move(op)) {}
};

// Type constructor: float4(1, 2, 3, 4)
struct ConstructorExpr : ExprNode
{
    // True when the source wrote BRACES - `float4 u = {1,2,3,4}` - rather
    // than a parenthesised constructor.  The parser builds the same node for
    // both, but the established compiler applies DIFFERENT rules: a braced initialiser
    // must supply exactly the declared component count (C1057 too little /
    // C1058 too much), while a parenthesised constructor with ONE argument
    // broadcasts.  `float4 u = {2}` is refused and `float4 u = float4(2)` is
    // accepted, so the two cannot share a check (uniform-default-records A1).
    bool bracedInitializer = false;

    std::shared_ptr<TypeNode> constructedType;
    std::vector<std::unique_ptr<ExprNode>> arguments;

    ConstructorExpr(SourceLocation loc, std::shared_ptr<TypeNode> type)
        : ExprNode(ExprKind::Constructor, loc), constructedType(type) {}
};

// sizeof expression
struct SizeofExpr : ExprNode
{
    std::variant<std::shared_ptr<TypeNode>, std::unique_ptr<ExprNode>> operand;

    SizeofExpr(SourceLocation loc, std::shared_ptr<TypeNode> type)
        : ExprNode(ExprKind::Sizeof, loc), operand(type) {}
    SizeofExpr(SourceLocation loc, std::unique_ptr<ExprNode> expr)
        : ExprNode(ExprKind::Sizeof, loc), operand(std::move(expr)) {}
};

// ============================================================================
// Statement Nodes
// ============================================================================

enum class StmtKind
{
    Expr,
    Decl,
    Block,
    If,
    For,
    While,
    DoWhile,
    Switch,
    Case,
    Default,
    Return,
    Break,
    Continue,
    Discard,
    Empty
};

struct StmtNode
{
    StmtKind kind;
    SourceLocation loc;

    virtual ~StmtNode() = default;

protected:
    StmtNode(StmtKind k, SourceLocation l) : kind(k), loc(l) {}
};

// Expression statement
struct ExprStmt : StmtNode
{
    std::unique_ptr<ExprNode> expr;

    ExprStmt(SourceLocation loc, std::unique_ptr<ExprNode> e)
        : StmtNode(StmtKind::Expr, loc), expr(std::move(e)) {}
};

// Declaration statement (variable declaration inside function)
struct DeclStmt : StmtNode
{
    // ONE STATEMENT CAN DECLARE SEVERAL NAMES: `float a, b;` is one
    // declaration statement with two declarators, and every one of them is
    // declared.  This was a single pointer, so the parser - which has always
    // parsed the whole comma list correctly - had its result truncated to the
    // first name here, and using the second was then refused as an UNDECLARED
    // IDENTIFIER (multiple-declarators).  A vector rather than a first-plus-extras pair
    // deliberately: nothing about the first declarator is special, and a
    // shape that makes it special is how the truncation happened.
    //
    // NOT a synthetic block: wrapping the declarators in a BlockStmt would
    // introduce a scope and hide them from the rest of the enclosing one.
    std::vector<std::unique_ptr<DeclNode>> declarations;

    DeclStmt(SourceLocation loc, std::unique_ptr<DeclNode> decl)
        : StmtNode(StmtKind::Decl, loc)
    {
        declarations.push_back(std::move(decl));
    }

    DeclStmt(SourceLocation loc, std::vector<std::unique_ptr<DeclNode>> decls)
        : StmtNode(StmtKind::Decl, loc), declarations(std::move(decls)) {}
};

// Block statement { ... }
struct BlockStmt : StmtNode
{
    std::vector<std::unique_ptr<StmtNode>> statements;

    BlockStmt(SourceLocation loc) : StmtNode(StmtKind::Block, loc) {}
};

// If statement
struct IfStmt : StmtNode
{
    std::unique_ptr<ExprNode> condition;
    std::unique_ptr<StmtNode> thenBranch;
    std::unique_ptr<StmtNode> elseBranch;  // nullable

    IfStmt(SourceLocation loc, std::unique_ptr<ExprNode> cond,
           std::unique_ptr<StmtNode> then_, std::unique_ptr<StmtNode> else_ = nullptr)
        : StmtNode(StmtKind::If, loc), condition(std::move(cond)),
          thenBranch(std::move(then_)), elseBranch(std::move(else_)) {}
};

// For loop
struct ForStmt : StmtNode
{
    std::unique_ptr<StmtNode> init;        // DeclStmt or ExprStmt, nullable
    std::unique_ptr<ExprNode> condition;    // nullable
    std::unique_ptr<ExprNode> increment;    // nullable
    std::unique_ptr<StmtNode> body;

    ForStmt(SourceLocation loc) : StmtNode(StmtKind::For, loc) {}
};

// While loop
struct WhileStmt : StmtNode
{
    std::unique_ptr<ExprNode> condition;
    std::unique_ptr<StmtNode> body;

    WhileStmt(SourceLocation loc, std::unique_ptr<ExprNode> cond, std::unique_ptr<StmtNode> body)
        : StmtNode(StmtKind::While, loc), condition(std::move(cond)), body(std::move(body)) {}
};

// Do-while loop
struct DoWhileStmt : StmtNode
{
    std::unique_ptr<StmtNode> body;
    std::unique_ptr<ExprNode> condition;

    DoWhileStmt(SourceLocation loc, std::unique_ptr<StmtNode> body, std::unique_ptr<ExprNode> cond)
        : StmtNode(StmtKind::DoWhile, loc), body(std::move(body)), condition(std::move(cond)) {}
};

// Switch statement
struct SwitchStmt : StmtNode
{
    std::unique_ptr<ExprNode> expr;
    std::unique_ptr<BlockStmt> body;

    SwitchStmt(SourceLocation loc, std::unique_ptr<ExprNode> e)
        : StmtNode(StmtKind::Switch, loc), expr(std::move(e)) {}
};

// Case label
struct CaseStmt : StmtNode
{
    std::unique_ptr<ExprNode> value;  // Must be constant expression

    CaseStmt(SourceLocation loc, std::unique_ptr<ExprNode> v)
        : StmtNode(StmtKind::Case, loc), value(std::move(v)) {}
};

// Default label
struct DefaultStmt : StmtNode
{
    DefaultStmt(SourceLocation loc) : StmtNode(StmtKind::Default, loc) {}
};

// Return statement
struct ReturnStmt : StmtNode
{
    std::unique_ptr<ExprNode> value;  // nullable for void returns

    ReturnStmt(SourceLocation loc, std::unique_ptr<ExprNode> v = nullptr)
        : StmtNode(StmtKind::Return, loc), value(std::move(v)) {}
};

// Break statement
struct BreakStmt : StmtNode
{
    BreakStmt(SourceLocation loc) : StmtNode(StmtKind::Break, loc) {}
};

// Continue statement
struct ContinueStmt : StmtNode
{
    ContinueStmt(SourceLocation loc) : StmtNode(StmtKind::Continue, loc) {}
};

// Discard statement (fragment shader only)
struct DiscardStmt : StmtNode
{
    DiscardStmt(SourceLocation loc) : StmtNode(StmtKind::Discard, loc) {}
};

// Empty statement (just semicolon)
struct EmptyStmt : StmtNode
{
    EmptyStmt(SourceLocation loc) : StmtNode(StmtKind::Empty, loc) {}
};

// ============================================================================
// Declaration Nodes
// ============================================================================

enum class DeclKind
{
    Variable,
    Parameter,
    Function,
    Struct,
    Typedef,
    Buffer
};

struct DeclNode
{
    DeclKind kind;
    SourceLocation loc;
    std::string name;

    virtual ~DeclNode() = default;

protected:
    DeclNode(DeclKind k, SourceLocation l, const std::string& n)
        : kind(k), loc(l), name(n) {}
};

// Variable declaration
struct VarDecl : DeclNode
{
    std::shared_ptr<TypeNode> type;
    std::unique_ptr<ExprNode> initializer;  // nullable
    StorageQualifier storage = StorageQualifier::None;
    // "static const" / "const static" both canonicalize to Const; this keeps
    // whether `static` was written, because the established compiler folds a static
    // const as a true constant but treats a non-static file-scope const as a
    // uniform with a default - so only a STATIC const may feed another
    // initialiser (file-scope-initializer-fold: `const float W; const float2 D = {1/W}` is
    // C1059 on the established compiler).
    bool isStatic = false;
    Semantic semantic;
    VitaAttributes vitaAttrs;

    VarDecl(SourceLocation loc, const std::string& name, std::shared_ptr<TypeNode> type)
        : DeclNode(DeclKind::Variable, loc, name), type(type) {}
};

// Function parameter (extends VarDecl concept)
struct ParamDecl : DeclNode
{
    std::shared_ptr<TypeNode> type;
    StorageQualifier storage = StorageQualifier::In;  // default is 'in'
    bool isConst = false;  // `const`; the storage stays In or Uniform
    Semantic semantic;
    std::unique_ptr<ExprNode> defaultValue;  // nullable

    ParamDecl(SourceLocation loc, const std::string& name, std::shared_ptr<TypeNode> type)
        : DeclNode(DeclKind::Parameter, loc, name), type(type) {}
};

// Function declaration/definition
struct FunctionDecl : DeclNode
{
    std::shared_ptr<TypeNode> returnType;
    std::vector<std::unique_ptr<ParamDecl>> parameters;
    std::unique_ptr<BlockStmt> body;  // nullptr for prototypes
    Semantic returnSemantic;

    // Intrinsic info (from builtin header)
    bool isIntrinsic = false;
    std::string intrinsicOpcode;  // From __attribute__((OpcodeName(...)))

    bool isPrototype() const { return body == nullptr; }

    FunctionDecl(SourceLocation loc, const std::string& name, std::shared_ptr<TypeNode> retType)
        : DeclNode(DeclKind::Function, loc, name), returnType(retType) {}
};

// Struct declaration
struct StructDecl : DeclNode
{
    std::vector<StructField> fields;

    StructDecl(SourceLocation loc, const std::string& name)
        : DeclNode(DeclKind::Struct, loc, name) {}
};

// Typedef declaration
struct TypedefDecl : DeclNode
{
    std::shared_ptr<TypeNode> aliasedType;

    TypedefDecl(SourceLocation loc, const std::string& name, std::shared_ptr<TypeNode> type)
        : DeclNode(DeclKind::Typedef, loc, name), aliasedType(type) {}
};

// Buffer declaration: BUFFER[N] declarations
struct BufferDecl : DeclNode
{
    int bufferIndex;
    std::shared_ptr<TypeNode> type;

    BufferDecl(SourceLocation loc, const std::string& name, int index)
        : DeclNode(DeclKind::Buffer, loc, name), bufferIndex(index) {}
};

// ============================================================================
// Translation Unit (top-level AST root)
// ============================================================================

struct TranslationUnit
{
    std::vector<std::unique_ptr<DeclNode>> declarations;
    FunctionDecl* entryPoint = nullptr;  // Points to the entry function (main or specified)

    std::string filename;
};

// ============================================================================
// AST Printer (for debugging)
// ============================================================================

class AstPrinter
{
public:
    void print(const TranslationUnit& unit);
    void print(const DeclNode* decl, int indent = 0);
    void print(const StmtNode* stmt, int indent = 0);
    void print(const ExprNode* expr, int indent = 0);
    void print(const TypeNode* type);

private:
    void indent(int level);
};

// ============================================================================
// Helper functions
// ============================================================================

std::string binaryOpToString(BinaryOp op);
std::string unaryOpToString(UnaryOp op);
std::string storageQualifierToString(StorageQualifier sq);
std::string baseTypeToString(BaseType bt);
