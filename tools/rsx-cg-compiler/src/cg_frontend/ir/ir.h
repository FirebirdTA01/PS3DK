#pragma once

#include "types.h"
#include "ast.h"
#include "semantic.h"  // For ShaderStage
#include <cstdint>
#include <cstring>
#include <cmath>
#include <set>
#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include <variant>
#include <optional>

// Forward declarations
class IRValue;
class IRInstruction;
class IRBasicBlock;
class IRFunction;
class IRModule;

// ============================================================================
// IR Types
// ============================================================================

// IR-level type representation (simpler than CgType)
enum class IRType
{
    Void,
    Bool,
    Int32,
    UInt32,
    Float32,
    Float16,

    // Vector types (component count encoded separately)
    Vec2,
    Vec3,
    Vec4,

    // Matrix types
    Mat2x2,
    Mat3x3,
    Mat4x4,

    // Sampler types
    SamplerGeneric,
    Sampler1D,
    Sampler2D,
    Sampler3D,
    SamplerRect,
    SamplerCube,

    // Pointer type (for memory operations)
    Ptr
};

// A sampler binds a TEXTURE UNIT and never a constant slot.  The FP
// emitter and the container writer both number their file-scope globals
// on this predicate and must agree, or the two numberings drift and each
// global's metadata is attached to a different global's parameter.  They
// disagreed on SamplerRect - the emitter counted it, the container did
// not - so it lives here now rather than being spelled out at each of the
// four sites that need it (fragment-global-uniform-order).
inline bool isSamplerIRType(IRType t)
{
    return t == IRType::SamplerGeneric ||
           t == IRType::Sampler1D ||
           t == IRType::Sampler2D ||
           t == IRType::Sampler3D ||
           t == IRType::SamplerRect ||
           t == IRType::SamplerCube;
}

struct IRTypeInfo
{
    IRType baseType = IRType::Void;
    int vectorSize = 1;         // 1 for scalar, 2-4 for vectors
    int matrixRows = 0;         // For matrices
    int matrixCols = 0;
    IRType elementType = IRType::Float32;  // For vectors/matrices
    int arraySize = 0;              // 0 for non-array, >0 for fixed-size arrays
    std::vector<int> innerSizes;    // of a flattened array of arrays (TypeNode::innerSizes)

    bool isScalar() const { return vectorSize == 1 && matrixRows == 0 && arraySize == 0; }
    bool isVector() const { return vectorSize > 1 && matrixRows == 0; }
    bool isMatrix() const { return matrixRows > 0; }
    bool isArray() const { return arraySize > 0; }

    int componentCount() const {
        if (matrixRows > 0) return matrixRows * matrixCols;
        return vectorSize;
    }

    std::string toString() const;

    static IRTypeInfo fromCgType(const CgType& cgType);
    static IRTypeInfo Void() { return {IRType::Void, 1, 0, 0}; }
    static IRTypeInfo Bool() { return {IRType::Bool, 1, 0, 0}; }
    static IRTypeInfo Int() { return {IRType::Int32, 1, 0, 0}; }
    static IRTypeInfo UInt() { return {IRType::UInt32, 1, 0, 0}; }
    static IRTypeInfo Float() { return {IRType::Float32, 1, 0, 0}; }
    static IRTypeInfo Half() { return {IRType::Float16, 1, 0, 0}; }
    static IRTypeInfo Float2() { return {IRType::Vec2, 2, 0, 0, IRType::Float32}; }
    static IRTypeInfo Float3() { return {IRType::Vec3, 3, 0, 0, IRType::Float32}; }
    static IRTypeInfo Float4() { return {IRType::Vec4, 4, 0, 0, IRType::Float32}; }
    static IRTypeInfo Float4x4() { return {IRType::Mat4x4, 1, 4, 4, IRType::Float32}; }
};

// ============================================================================
// IR Operations
// ============================================================================

enum class IROp
{
    // Constants
    Const,          // Constant value
    Undef,          // Undefined value

    // Arithmetic (scalar and vector)
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Neg,            // Unary negation
    Mad,            // Multiply-add: a * b + c

    // Bitwise operations
    And,
    Or,
    Xor,
    Not,
    Shl,            // Shift left
    Shr,            // Shift right (arithmetic)
    UShr,           // Shift right (logical)

    // Comparison (returns bool/bvec)
    CmpEq,
    CmpNe,
    CmpLt,
    CmpLe,
    CmpGt,
    CmpGe,

    // Logical operations
    LogicalAnd,
    LogicalOr,
    LogicalNot,

    // Type conversions
    IntToFloat,
    FloatToInt,
    FloatToHalf,
    HalfToFloat,
    Bitcast,

    // Vector operations
    VecConstruct,   // Construct vector from scalars
    VecExtract,     // Extract scalar from vector (with index)
    VecInsert,      // Insert scalar into vector
    VecShuffle,     // Swizzle/shuffle components

    // Math functions
    Abs,
    Sign,
    Floor,
    Ceil,
    Frac,
    Round,
    Trunc,
    Min,
    Max,
    Clamp,
    Saturate,
    Ddx,
    Ddy,
    // Pack/unpack builtins (pack-unpack-intrinsics): one NV40 instruction each,
    // fragment-only.  A pack reads a vector and yields one float whose bits
    // hold the packed lanes; an unpack reads that float.
    PackHalf2,
    UnpackHalf2,
    PackUByte4,
    UnpackUByte4,
    PackByte4,
    UnpackByte4,
    PackUShort2,
    UnpackUShort2,
    Lerp,
    Step,
    SmoothStep,
    Lit,

    // Trigonometric
    Sin,
    Cos,
    Tan,
    Asin,
    Acos,
    Atan,
    Atan2,

    // Exponential
    Pow,
    Exp,
    Exp2,
    Log,
    Log2,
    Log10,
    Sqrt,
    RSqrt,          // 1/sqrt(x)

    // Vector math
    Dot,
    Cross,
    Length,
    Distance,
    Normalize,
    Reflect,
    Refract,
    FaceForward,

    // Matrix operations
    MatMul,         // Matrix multiplication
    MatVecMul,      // Matrix * vector
    VecMatMul,      // Vector * matrix (row vector)
    Transpose,
    MatConstruct,   // Construct matrix from row/column vectors

    // Control flow
    Phi,            // SSA phi node
    Select,         // Ternary select (condition ? a : b)
    Branch,         // Unconditional branch
    CondBranch,     // Conditional branch
    Return,
    Discard,        // Fragment shader discard

    // Memory operations
    Load,
    Store,

    // Shader I/O
    LoadAttribute,  // Load vertex attribute
    LoadUniform,    // Load uniform value
    LoadVarying,    // Load varying (fragment shader input)
    StoreOutput,    // Store shader output
    StoreVarying,   // Store varying (vertex shader output)

    // Texture operations
    TexSample,      // tex2D, texCUBE
    TexSampleLod,   // tex2Dlod
    TexSampleGrad,  // tex2Dgrad
    TexSampleProj,  // tex2Dproj
    TexSampleBias,  // tex2Dbias
    TexFetch,       // texelFetch

    // Function calls
    Call,           // User function call

    // Special
    Nop,            // No operation
    Comment,        // Debug comment (not emitted)

    // Predicated execution — emitted by nv40_if_convert for multi-
    // instruction THEN blocks of an if-only diamond with explicit
    // default value.  Each PredCarry represents one THEN-block step
    // and lowers to two NV40 FP instructions: an unconditional
    // MOVR carrying the default into the chain dst, then the inner
    // op (encoded in `predOp`) re-executed against `dst(NE.x)` so
    // the conditional only commits when the predicate fires.
    //
    // Operand layout: [cond, defaultVal, op_arg0, op_arg1, ...].
    // `predOp` carries the inner op (Add / Mul / Mad / etc.) that
    // would have run unconditionally inside the THEN block.
    PredCarry,

    // A hardware loop region (fragment only), built by the IR builder for a
    // `for` it cannot expand.  The region is a contiguous run of one
    // block's instructions, straight-line inside:
    //   %c = loopcarry %init      one per loop-carried variable, before
    //   loopbegin                 componentIndex = trip count (LOOP count)
    //   loopbreakif %cond         break when %cond is false (guardIsNegated)
    //                             or true; no carry has been written before it
    //   <body>
    //   looplatch %c1, %n1, ...   every carry takes its next value, in PARALLEL
    //   loopend
    //   %o = loopout %c           a carry's value after the loop
    // A value defined inside the region is not visible after it; every
    // pass treats these as barriers (not pure, never merged or moved over).
    LoopCarry,
    LoopBegin,
    LoopBreakIf,
    LoopLatch,
    LoopEnd,
    LoopOut
};

inline bool isLoopRegionOp(IROp op)
{
    return op == IROp::LoopCarry || op == IROp::LoopBegin ||
           op == IROp::LoopBreakIf || op == IROp::LoopLatch ||
           op == IROp::LoopEnd || op == IROp::LoopOut;
}

const char* irOpToString(IROp op);

// ============================================================================
// IR Values
// ============================================================================

// Unique ID for IR values
using IRValueID = uint32_t;
constexpr IRValueID InvalidIRValue = 0;

// Base class for all IR values
class IRValue
{
public:
    IRValueID id;
    IRTypeInfo type;
    std::string name;       // Optional debug name

    IRValue(IRValueID i, const IRTypeInfo& t, const std::string& n = "")
        : id(i), type(t), name(n) {}
    virtual ~IRValue() = default;

    std::string toString() const;
};

// Constant value
class IRConstant : public IRValue
{
public:
    std::variant<bool, int32_t, uint32_t, float, std::vector<float>> value;
    std::vector<int64_t> intValues;

    IRConstant(IRValueID id, const IRTypeInfo& type, bool v)
        : IRValue(id, type), value(v) {}
    IRConstant(IRValueID id, const IRTypeInfo& type, int32_t v)
        : IRValue(id, type), value(v) {}
    IRConstant(IRValueID id, const IRTypeInfo& type, uint32_t v)
        : IRValue(id, type), value(v) {}
    IRConstant(IRValueID id, const IRTypeInfo& type, float v)
        : IRValue(id, type), value(v) {}
    IRConstant(IRValueID id, const IRTypeInfo& type, const std::vector<float>& v)
        : IRValue(id, type), value(v) {}
    IRConstant(IRValueID id, const IRTypeInfo& type, const std::vector<float>& v, const std::vector<int64_t>& iv)
        : IRValue(id, type), value(v), intValues(iv) {}

    std::string valueToString() const;
};

// ============================================================================
// IR Instructions
// ============================================================================

// Uniform struct-array reads retain their declaration and leaf identity across
// inlining. Physical registers are assigned only by the vertex backend.
struct UniformStructRead {
    uint32_t leaf = 0;
    uint32_t row = 0;
};

struct IRUniformStructMemberOrigin {
    IRValueID root = InvalidIRValue;
    uint32_t element = 0;
    uint32_t leaf = 0;
    std::string path;
};

struct IRUniformStructRootInfo {
    uint32_t extent = 0;
    uint32_t leafCount = 0;
    std::string dynamicRefusalReason;
};

class IRInstruction
{
public:
    IROp op;
    IRValueID result;               // Result value ID (0 if no result)
    IRTypeInfo resultType;
    std::vector<IRValueID> operands;

    // Additional data for specific instructions
    int swizzleMask = 0;            // For VecShuffle: encoded swizzle pattern
    int componentIndex = 0;          // For VecExtract/VecInsert
    // For the VecConstruct that `v[componentIndex] = x` builds: v before it.
    IRValueID elementStoreBase = InvalidIRValue;

    // LoadUniform of an ARRAY uniform: how the element was chosen.  Explicit
    // so a lowering can never mistake element 0 for the bare array, nor a
    // run-time index for a lane selector (constant-uniform-array-index).
    //   None      the bare array (no index) - only meaningful to a caller
    //             that consumes whole arrays, and refused by the lowering
    //   Constant  componentIndex holds the element, already bounds-checked
    //             by the builder against the declared count
    //   Dynamic   operands[0] holds the integral index value; the element
    //             is chosen at run time
    enum class ArrayIndexKind { None, Constant, Dynamic };
    ArrayIndexKind arrayIndexKind = ArrayIndexKind::None;
    // Owner of a uniform load. A global and an entry parameter may have the
    // same name; binding/use classification must not merge those declarations.
    IRValueID uniformSource = InvalidIRValue;
    std::optional<UniformStructRead> uniformStructRead;
    IROp predOp = IROp::Nop;         // For PredCarry: the inner op (Add/Mul/Mad/...)
    // For Discard: the guard operand is the condition on the path that
    // REACHES the discard, and this flag says the kill fires where that
    // condition is FALSE.  The established compiler folds a negated guard into the
    // KIL's condition-code test (NE becomes EQ) and leaves the
    // comparison alone rather than inverting it, so the flag has to
    // travel with the instruction (CF-2, general-path-discard).
    bool guardIsNegated = false;
    bool shortCircuitRhs = false;
    // Normalize only: the argument EXPRESSION is half-typed in the source.
    // The value alone does not say so: `float3 f = h;` gives f the half
    // value's id (the promotion emits nothing), and normalize(f) is a
    // full-precision normalize while normalize(h) is a half one.
    bool halfArgument = false;
    // Typed fixed-point texture fetches (x1..x4tex*): emit NVFX_FP_PRECISION_FX12.
    bool texFixedResult = false;
    std::string targetName;          // For branch targets, function calls
    int semanticIndex = 0;           // For shader I/O operations
    std::string semanticName;        // For shader I/O operations (digit-stripped)
    std::string rawSemanticName;     // For shader I/O operations (source spelling, e.g. "POSITION0")
    bool inferredSemantic = false;   // an input member bound by the implicit-TEXCOORD rule: no semantic string
    SourceLocation loc;              // Source expression/statement for diagnostics.
    // Struct-flattened entry params:
    //   LoadAttribute  for `input.pos` carries structParamName="input", fieldName="pos"
    //   StoreOutput    for `o.pos = ...` carries fieldName="pos" (parent struct name is
    //                  implicit — the established compiler names outputs `<entry-func>.<field>`,
    //                  not `<struct-instance>.<field>`)
    std::string structParamName;     // Source struct-instance name (input side only)
    std::string fieldName;           // Struct member name (input + output)

    IRBasicBlock* parentBlock = nullptr;

    IRInstruction(IROp o, IRValueID res, const IRTypeInfo& resType)
        : op(o), result(res), resultType(resType) {}

    void addOperand(IRValueID op) { operands.push_back(op); }

    std::string toString() const;
};

// ============================================================================
// IR Basic Block
// ============================================================================

class IRBasicBlock
{
public:
    std::string name;
    std::vector<std::unique_ptr<IRInstruction>> instructions;
    IRFunction* parentFunction = nullptr;

    // Predecessors and successors for CFG
    std::vector<IRBasicBlock*> predecessors;
    std::vector<IRBasicBlock*> successors;

    explicit IRBasicBlock(const std::string& n) : name(n) {}

    IRInstruction* addInstruction(std::unique_ptr<IRInstruction> inst);

    // Check if block ends with a terminator
    bool hasTerminator() const;
    IRInstruction* getTerminator() const;

    std::string toString() const;
};

// ============================================================================
// IR Function
// ============================================================================

// One member of a varying entry-point STRUCT parameter, flattened: nested
// struct members by their path ("in1.t"), array members one per element
// ("arr[1]").  The established compiler declares every member in struct order, read or
// not, so the containers need the whole list, not just the loads.
struct IRInputMember
{
    std::string path;
    IRTypeInfo type;
    std::string semanticName;
    std::string rawSemanticName;  // empty if absent
    int semanticIndex = 0;
    bool inferredSemantic = false;
    bool uniform = false;  // a uniform or sampler member: its own IRParameter carries the record
};

struct IRParameter
{
    std::string name;
    IRTypeInfo type;
    IRValueID valueId;

    // Shader parameter info
    StorageQualifier storage = StorageQualifier::None;
    std::string semanticName;
    std::string rawSemanticName;  // original source spelling (e.g. "TEXCOORD0"); empty if absent
    int semanticIndex = 0;
    bool inferredSemantic = false;  // semantic was assigned by the unbound-input default pass
    // An input array without a semantic: the slot of each element, -1 for an
    // element that has none because nothing reads it.  Set by the binding pass.
    std::vector<int> elementSlots;
    // Preserve entry-parameter register(sN) bindings for sampler lowering.
    char explicitRegisterBank = 0;
    int explicitRegisterIndex = 0;
    // Compiled DEFAULT of a uniform entry parameter, evaluated from the
    // source's `= ...` (uniform-default-records A1).  Same shape and meaning as
    // IRGlobal::initialValue below: empty when the parameter has no default.
    // The established compiler records it in the parameter table and writes it into the
    // inline const block, exactly as it does for a file-scope uniform.
    std::vector<float>   initialValue;
    std::vector<int64_t> initialIntValues;
    // The parameter's position in the SOURCE parameter list - its Cg
    // paramno.  It differs from its index here when an earlier uniform
    // struct parameter was flattened into one parameter per member
    // (uniform-struct-entry-parameter), and every flattened member keeps its
    // struct's ordinal, as the established compiler records them.  -1: use the index.
    int sourceOrdinal = -1;
    // A varying struct entry parameter's members in struct order (see
    // IRInputMember).  Empty when the struct holds a member shape this list
    // does not model; the containers then list only the loaded members.
    std::vector<IRInputMember> inputMembers;
    // Declaration shape for the vertex-input guard. Unlike inputMembers,
    // this survives an unmodelled aggregate (notably a matrix member).
    // Empty path denotes a bare matrix parameter; other paths are members.
    std::vector<std::string> varyingMatrixPaths;
    bool hasImplicitVaryingInput = false;
    bool hasImplicitVaryingMatrix = false;
    // A `: TEXUNITn` on a struct entry parameter (measured: mdapt's
    // `prev PASSPREV4 : TEXUNIT1`): every member's record carries this
    // spelling as its semantic, its sampler members bind to unit n, and its
    // numeric members are ordinary unbound varyings.  Record text only; the
    // binding itself is on the sampler members' own parameters.
    std::string structRecordSemantic;
};

// The Cg paramno of entry parameter `index` (see IRParameter::sourceOrdinal).
inline uint32_t irParamOrdinal(const IRParameter& p, size_t index)
{
    return p.sourceOrdinal >= 0 ? static_cast<uint32_t>(p.sourceOrdinal)
                                : static_cast<uint32_t>(index);
}

class IRFunction
{
public:
    std::string name;
    IRTypeInfo returnType;
    // Declared struct return fields, including those never stored. The
    // fragment colour bank depends on all declarations, not just writes.
    std::vector<IRParameter> returnOutputs;
    // Every member of the returned struct by path, in declaration order:
    // the order the output records are declared in.
    std::vector<std::string> returnMemberOrder;
    // Semantic-less members of the returned struct the program never
    // writes.  The established compiler declares them with no resource and binds no
    // implicit index to them; a written one is stored like any output.
    std::vector<IRParameter> unwrittenImplicitOutputs;
    std::vector<IRParameter> parameters;
    std::vector<std::unique_ptr<IRBasicBlock>> blocks;

    // Entry block is always blocks[0]
    IRBasicBlock* entryBlock = nullptr;

    // Value storage
    std::unordered_map<IRValueID, std::unique_ptr<IRValue>> values;
    IRValueID nextValueId = 1;

    IRModule* parentModule = nullptr;
    bool isEntryPoint = false;
    // Implicit (semantic-less) inputs that CLAIM a TEXCOORD although the
    // program may never read them (t_8c4a982e).  Measured on the established compiler:
    // an input that flows into the return value of an inlined call - a user
    // helper, or a standard-library function implemented as one (sin, lerp,
    // mul, ...; not the hardware primitives dot, abs, pow, tex2D, ...) -
    // takes its slot even when that call's result is dead; dead code inside
    // the entry itself does not.  Names as bindImplicitTexCoords keys them:
    // a bare parameter by name, a struct member as "param.field".  Filled
    // before any dead-code elimination, by the IR builder.
    std::set<std::string> claimedImplicitInputs;

    // The semantic family of outputs without a semantic (empty: there are
    // none) and the indices explicit outputs claim in it (implicit_output.h).
    std::string implicitOutputFamily;
    int implicitOutputLimit = 0;   // indices the family has
    std::set<int> explicitOutputs;

    explicit IRFunction(const std::string& n) : name(n) {}

    // Block management
    IRBasicBlock* createBlock(const std::string& name);
    IRBasicBlock* getBlock(const std::string& name);

    // Value management
    IRValueID allocateValueId() { return nextValueId++; }
    IRValue* getValue(IRValueID id) const;
    IRConstant* createConstant(const IRTypeInfo& type, bool value);
    IRConstant* createConstant(const IRTypeInfo& type, int32_t value);
    IRConstant* createConstant(const IRTypeInfo& type, uint32_t value);
    IRConstant* createConstant(const IRTypeInfo& type, float value);
    IRConstant* createConstant(const IRTypeInfo& type, const std::vector<float>& value, const std::vector<int64_t>& intValues = {});

    std::string toString() const;
};

// ============================================================================
// IR Module
// ============================================================================

// Global variable/uniform
struct IRGlobal
{
    std::string name;
    IRTypeInfo type;
    IRValueID valueId;
    std::optional<IRUniformStructMemberOrigin> uniformStructMember;
    std::optional<IRUniformStructRootInfo> uniformStructRoot;

    StorageQualifier storage = StorageQualifier::None;
    bool declaredStatic = false;   // `static` was written: a true constant, not a defaulted uniform
    std::string semanticName;
    std::string rawSemanticName;  // Preserve :C009 for reflection, as parameters do.
    int semanticIndex = 0;

    // For uniforms: buffer index and offset
    int bufferIndex = -1;
    int bufferOffset = 0;

    // HLSL/Cg `: register(BANK<N>)` explicit binding.  Bank is 'C' for
    // const, 'S' for sampler, 'V' for varying; 0 means no binding and
    // the const allocator picks the slot.
    char explicitRegisterBank  = 0;
    int  explicitRegisterIndex = 0;

    // A file-scope `const`'s initialiser, evaluated when the global is
    // built.  Every reference to the const folds to an IRConstant made
    // from this, so a global without it is one whose value the backend
    // would have to invent rather than read from the source - which is
    // exactly what used to happen (file-scope-const-initializer).  Empty means the global is
    // not a file-scope const with an evaluable initialiser; ordinary
    // uniforms leave it empty.
    std::vector<float> initialValue;
    std::vector<int64_t> initialIntValues;
};

class IRModule
{
public:
    std::string name;
    std::vector<std::unique_ptr<IRFunction>> functions;
    std::vector<IRGlobal> globals;

    // Shader-specific info
    ShaderStage shaderStage = ShaderStage::Vertex;
    std::string entryPointName = "main";
    IRFunction* entryPoint = nullptr;

    // Global value ID allocation.
    //
    // Globals and per-function values are both IRValueID and are looked up
    // from the SAME maps in the backends - the general path's
    // valueToSource is keyed by the id with no namespace - so the two
    // spaces must not overlap.  Both used to start at 1, so a file-scope
    // uniform's global id landed on an entry value's id and resolved to
    // whatever that value was: a varying.  `uniform float K;` read a
    // texcoord, silently, in a well-formed container (fragment-global-uniform-order).
    //
    // Disjoint by base rather than by a shared counter, because the IR
    // builder identifies a just-allocated value as `nextValueId - 1` in a
    // dozen places and a shared counter would make every one of those
    // wrong the moment a global were allocated mid-function.  The base is
    // far past any reachable per-function value count.
    static constexpr IRValueID kGlobalIdBase = 0x40000000u;
    IRValueID nextGlobalId = kGlobalIdBase;

    IRModule() = default;
    explicit IRModule(const std::string& n) : name(n) {}

    IRFunction* createFunction(const std::string& name);
    IRFunction* getFunction(const std::string& name);

    IRValueID allocateGlobalId() { return nextGlobalId++; }

    void addGlobal(const IRGlobal& global) { globals.push_back(global); }
    IRGlobal* findGlobal(const std::string& name);

    std::string toString() const;
};

// ============================================================================
// IR Utilities
// ============================================================================

namespace IRUtils
{
    // Encode swizzle pattern (e.g., "xyz" -> 0x210 for indices 0,1,2)
    int encodeSwizzle(const std::string& swizzle);

    // Decode swizzle pattern to string
    std::string decodeSwizzle(int mask, int count);

    // Check if instruction is a terminator
    bool isTerminator(IROp op);

    // Check if instruction has side effects
    bool hasSideEffects(IROp op);

    // Get number of operands for an operation
    int getOperandCount(IROp op);

    // Round float to 16-bit half precision (ties round toward +infinity to match Cg hardware target semantics;
    // NV40 half supports normal exponent range up to 2^16, overflowing to infinity at 2^17 / exp >= 32)
    inline float roundToHalf(float f)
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
}
