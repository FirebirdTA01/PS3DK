#pragma once

#include "ast.h"
#include "types.h"
#include "symbol_table.h"
#include <set>
#include <vector>
#include <string>
#include <memory>
#include <functional>
#include <unordered_set>

// ============================================================================
// Semantic Error/Warning
// ============================================================================

struct SemanticDiagnostic
{
    enum class Severity
    {
        Error,
        Warning,
        Note
    };

    Severity severity;
    SourceLocation loc;
    std::string message;

    SemanticDiagnostic(Severity sev, const SourceLocation& l, const std::string& msg)
        : severity(sev), loc(l), message(msg) {}

    bool isError() const { return severity == Severity::Error; }
    bool isWarning() const { return severity == Severity::Warning; }

    std::string toString() const;
};

// ============================================================================
// Shader Profile Information
// ============================================================================

enum class ShaderStage
{
    Vertex,
    Fragment
};

// Represents a shader input/output with semantic binding
struct ShaderIOParam
{
    std::string name;           // Full name (e.g., "input.position" or "position")
    std::string semanticName;   // Semantic name (e.g., "POSITION", "TEXCOORD")
    int semanticIndex = 0;      // Semantic index (e.g., 0 for TEXCOORD0)
    CgType type;                // The type of the parameter
    bool isOutput = false;      // true for outputs, false for inputs

    ShaderIOParam() = default;
    ShaderIOParam(const std::string& n, const std::string& sem, int semIdx, const CgType& t, bool out = false)
        : name(n), semanticName(sem), semanticIndex(semIdx), type(t), isOutput(out) {}
};

struct ShaderInfo
{
    ShaderStage stage = ShaderStage::Vertex;
    std::string entryPointName = "main";
    FunctionDecl* entryPoint = nullptr;

    // Collected shader inputs/outputs (flattened, with semantics)
    std::vector<ShaderIOParam> inputParams;    // Vertex attributes / Fragment varyings
    std::vector<ShaderIOParam> outputParams;   // Vertex varyings / Fragment outputs
    // Fragment inputs bound by the implicit-TEXCOORD rule, qualified per
    // instance ("uv", "P.tc"), in declaration order, and the TEXCOORD
    // indices explicit inputs claim.  The final index is assigned after
    // dead-code elimination from the inputs actually read
    // (bindImplicitTexCoords): an unread one takes no index.
    std::vector<std::string> implicitTexCoordOrder;
    std::set<int> explicitTexCoords;

    // Global uniforms
    std::vector<VarDecl*> uniforms;            // Uniform variables
    std::vector<ParamDecl*> uniformParams;     // Uniform function parameters
    std::vector<BufferDecl*> bufferUniforms;   // Buffer declarations (BUFFER[N] structs)

    // Legacy pointers (for backwards compatibility)
    std::vector<VarDecl*> attributes;          // Vertex inputs (deprecated, use inputParams)
    std::vector<VarDecl*> varyings;            // (deprecated, use outputParams)

    // Validation flags
    bool hasPositionOutput = false;
    bool hasColorOutput = false;
    bool usesDiscard = false;
};

// ============================================================================
// Semantic Analyzer
// ============================================================================

class SemanticAnalyzer
{
public:
    SemanticAnalyzer(bool glslFunctions = false, std::string glslEnableFlag = {});
    ~SemanticAnalyzer();

    // Configure the analyzer
    void setShaderStage(ShaderStage stage);
    void setEntryPoint(const std::string& name);

    // Main analysis entry point
    bool analyze(TranslationUnit& unit);

    // Get diagnostics
    const std::vector<SemanticDiagnostic>& diagnostics() const { return diagnostics_; }
    bool hasErrors() const;
    int errorCount() const;
    int warningCount() const;

    // Get shader info after analysis
    const ShaderInfo& shaderInfo() const { return shaderInfo_; }

    // Get the symbol table (for later phases)
    SymbolTable& symbolTable() { return symbols_; }
    const SymbolTable& symbolTable() const { return symbols_; }

    // Type resolution (needed by IR builder for buffer struct flattening)
    CgType resolveType(TypeNode* typeNode) const;

    // The declaration with a body whose name and parameter types are fn's.
    FunctionDecl* definitionOf(const FunctionDecl* fn) const;

private:
    SymbolTable symbols_;
    SymbolTable glslSymbols_; // Detector signatures never enter the disabled namespace.
    bool glslFunctionsEnabled_ = false;
    std::string glslEnableFlag_;
    // The top-level declaration pass 2 is currently inside.  Calls resolve
    // only against declarations with declIndex <= this, which is how "visible
    // at the call" survives a two-pass frontend (function-visibility).
    //
    // IT IS SIZE_MAX OUTSIDE analyzeDeclarations, ON PURPOSE: anything
    // resolving from another pass - shader validation, pass 1 itself - keeps
    // the old whole-unit view.  Nothing resolves a CALL from there today
    // (review), so the value is unobservable; if something ever does,
    // it will see the pre-function-visibility behaviour and this comment is the reason
    // why.
    size_t visibleThrough_ = SIZE_MAX;
    // Pass 1's declaration count, checked against pass 2's at the end.  The
    // two walks must enumerate identically or every index is off and
    // resolution silently shifts; see analyzeDeclarations (review).
    size_t declCountPass1_ = 0;
    std::vector<SemanticDiagnostic> diagnostics_;
    ShaderInfo shaderInfo_;
    std::vector<std::unique_ptr<BufferDecl>> bufferDeclOwners_;  // Owns BufferDecl created from VarDecl+BUFFER semantic

    // Current context during analysis
    FunctionDecl* currentFunction_ = nullptr;
    bool uniformDefault_ = false;   // in the default of a uniform

    // EVERY function declaration seen, in source order - prototypes INCLUDED.
    // The symbol table does not expose a name->FunctionDecl list and could not
    // answer this anyway: overloads share a name, so the C5122 check keys on
    // the DECLARATION a call resolved to (prototype-default-merging).  Prototypes must be in
    // here because the semantic that is judged is the one on the FIRST
    // declaration, which is frequently a prototype, and because a call resolves
    // to the prototype - walking stops there unless the definition is found.
    std::vector<FunctionDecl*> allFunctions_;
    // File-scope variables, in declaration order.  Their INITIALISERS are
    // reachability roots: a call from one reaches its callee's body even
    // though the entry never mentions it (review).
    std::vector<VarDecl*> allGlobalVars_;

    // WHERE each file-scope name was declared, in the same one-per-top-level
    // declaration counting the call-visibility index uses.  A default
    // expression's names bind at the HELPER'S DECLARATION, so a global
    // declared after it is not a binding - it is a collision.
    std::unordered_map<std::string, size_t> globalDeclIndex_;

    // The same, for FUNCTION names: a default may call one, and a callee
    // declared after the helper is the same collision.
    std::unordered_map<std::string, size_t> functionDeclIndex_;

    void checkDefaultNamesBindAtDeclaration(FunctionDecl* decl);
    void analyzePrototypeDefaults(FunctionDecl* decl);

    // The defaults currently being expanded by collectCallEdges.  A default
    // may call the function that declares it; without this the walk recurses
    // on the same CallExpr forever.
    mutable std::unordered_set<const ExprNode*> defaultsBeingWalked_;
    void checkDuplicateDefinition(FunctionDecl* decl);
    bool checkParameterQualifierConsistency(FunctionDecl* decl);
    bool inLoop_ = false;
    bool inSwitch_ = false;

    // Error/warning reporting
    void error(const SourceLocation& loc, const std::string& message);
    void warning(const SourceLocation& loc, const std::string& message);
    void note(const SourceLocation& loc, const std::string& message);

    // Analysis passes
    void collectDeclarations(TranslationUnit& unit);
    void analyzeDeclarations(TranslationUnit& unit);
    void validateShader();

    // Declaration analysis
    void collectStructDecl(StructDecl* decl);
    bool refuseRecursiveStructs(const TranslationUnit& unit);
    void collectFunctionDecl(FunctionDecl* decl);
    void collectVarDecl(VarDecl* decl);
    // Validates the SHAPE of a uniform entry parameter's default value
    // against the established compiler's rules (uniform-default-records A1).
    void checkParameterDefaultShape(ParamDecl* p);
    // A function REACHED from the selected entry may not carry a return
    // semantic (prototype-default-merging).  Runs in pass 3, after every call has resolved.
    void checkNonEntrySemantics();
public:
    // The entry-reachable set, for the IR builder: the established compiler emits no code
    // for a function the entry cannot reach and reports no name error from
    // inside one, so lowering skips them (function-visibility).
    // Returns DEFINITIONS, not first declarations: the IR builder walks
    // definitions, and reachedFunctions() keys on the first declaration
    // because that is what a call resolves to.
    std::unordered_set<const FunctionDecl*> entryReachableDefinitions() const;
private:
    // The entry-reachable function set: transitive, syntactic, no branch
    // pruning.  One walk, shared by checkNonEntrySemantics (prototype-default-merging),
    // deferred name findings and discard validation, so there is a single notion of reachable
    // and a single place it can be wrong.
    std::unordered_set<const FunctionDecl*> reachedFunctions() const;
    // A NAME-NOT-FOUND diagnostic held back until reachability is known.  The
    // established compiler reports the C1008 class only inside functions reachable from
    // the selected entry; it reports C1056 type errors and C1103 arity errors
    // everywhere, so only this class is deferred.
    struct DeferredNameFinding
    {
        FunctionDecl* function;
        SourceLocation loc;
        std::string message;
    };
    std::vector<DeferredNameFinding> deferredNameFindings_;
    // Record it against the enclosing function, or emit now when there is no
    // enclosing function - a file-scope initialiser or an entry-parameter
    // default is not a body and keeps the check unconditionally.
    void deferOrEmitNameError(const SourceLocation& loc, const std::string& message,
                              const std::string& name = std::string());
    void emitDeferredNameFindings();
    // C7011, once for each place and only for functions the entry reaches.
    void warnNarrowing(const CgType& from, const CgType& to, const SourceLocation& loc);
    // Writes the implicit cast to the first `lanes` components into the tree.
    void cutToLanes(std::unique_ptr<ExprNode>& expr, const CgType& type, int lanes);
    void emitDeferredNarrowings();
    static bool isLongerVector(const CgType& from, const CgType& to);
    struct DeferredNarrowing
    {
        FunctionDecl* function;
        SourceLocation loc;
        std::string message;
        int prototypeParam;   // the parameter whose default holds it in a prototype, or -1
    };
    std::vector<DeferredNarrowing> deferredNarrowings_;
    // Type check, C7011 and cut of a parameter's default.
    void analyzeParameterDefault(FunctionDecl* decl, size_t index, const CgType& type);
    int prototypeParam_ = -1;
    // Calls that take defaults: the declaration they come from and the first one.
    std::vector<std::pair<const FunctionDecl*, size_t>> omittedArguments_;
    // Stage legality belongs to the selected entry's reachable functions.
    // Record discard locations while still type-checking every function body.
    struct DeferredDiscardFinding
    {
        FunctionDecl* function;
        SourceLocation loc;
    };
    std::vector<DeferredDiscardFinding> deferredDiscardFindings_;
    // tex2D calls with derivatives: a vertex shader gets a warning for them.
    std::vector<DeferredDiscardFinding> deferredVertexGradientFetches_;
    // FP-only typed texture built-ins: refused when reachable from a vertex entry.
    struct DeferredFpOnlyBuiltinFinding
    {
        FunctionDecl* function;
        SourceLocation loc;
        std::string name;
    };
    std::vector<DeferredFpOnlyBuiltinFinding> deferredFpOnlyBuiltins_;
    void emitDeferredDiscardFindings();
    void collectCallEdges(const StmtNode* stmt, std::vector<FunctionDecl*>& out) const;
    void collectCallEdges(const ExprNode* expr, std::vector<FunctionDecl*>& out) const;
    // Same name AND same parameter signature - never name alone, overloads.
    bool sameDeclaredType(TypeNode* a, TypeNode* b) const;
    bool sameSignature(const FunctionDecl* a, const FunctionDecl* b) const;
    // The FIRST declaration in source order: the one whose return semantic the
    // established compiler judges.  The DEFINITION: the one whose body is walked.
    FunctionDecl* firstDeclarationOf(const FunctionDecl* fn) const;
    void collectBufferDecl(BufferDecl* decl);

    void analyzeStructDecl(StructDecl* decl);
    void analyzeFunctionDecl(FunctionDecl* decl);
    void analyzeVarDecl(VarDecl* decl);

    // Statement analysis
    void analyzeStmt(StmtNode* stmt);
    void analyzeBlockStmt(BlockStmt* stmt);
    void analyzeIfStmt(IfStmt* stmt);
    void analyzeForStmt(ForStmt* stmt);
    void analyzeWhileStmt(WhileStmt* stmt);
    void analyzeDoWhileStmt(DoWhileStmt* stmt);
    void analyzeSwitchStmt(SwitchStmt* stmt);
    void analyzeReturnStmt(ReturnStmt* stmt);
    void analyzeExprStmt(ExprStmt* stmt);
    void analyzeDeclStmt(DeclStmt* stmt);

    // Expression analysis - returns the resolved type
    CgType analyzeExpr(ExprNode* expr);
    CgType analyzeLiteralExpr(LiteralExpr* expr);
    CgType analyzeIdentifierExpr(IdentifierExpr* expr);
    CgType analyzeBinaryExpr(BinaryExpr* expr);
    CgType analyzeUnaryExpr(UnaryExpr* expr);
    CgType analyzeCallExpr(CallExpr* expr);
    CgType analyzeMemberAccessExpr(MemberAccessExpr* expr);
    CgType analyzeIndexExpr(IndexExpr* expr);
    CgType analyzeTernaryExpr(TernaryExpr* expr);
    CgType analyzeCastExpr(CastExpr* expr);
    bool checkOptionalTypeUse(const TypeNode* type, const SourceLocation& loc);
    CgType analyzeConstructorExpr(ConstructorExpr* expr);
    CgType analyzeSizeofExpr(SizeofExpr* expr);

    // Helper methods
    bool checkAssignment(const CgType& target, const CgType& value, const SourceLocation& loc);
    // A vector stored into a scalar keeps lane x (reference: C7011 warning).
    bool allowsScalarNarrowing(const CgType& target, const CgType& value) const;
    bool checkCondition(ExprNode* expr);
    bool isLvalue(ExprNode* expr);
    bool isConstLvalue(ExprNode* expr);
    void validateSwizzle(MemberAccessExpr* expr, const CgType& objectType);

    // Shader-specific validation
    void validateEntryPoint();
    void validateVertexShader();
    void validateFragmentShader();
    void collectShaderIO(FunctionDecl* entryPoint);
    void checkEntrySemantics(FunctionDecl* entryPoint);
};

// ============================================================================
// Utility Functions
// ============================================================================

namespace SemanticUtils
{
    // Check if a semantic is valid for the given shader stage
    bool isValidSemantic(const Semantic& sem, ShaderStage stage, bool isInput);

    // Get semantic category
    enum class SemanticCategory
    {
        Position,
        Color,
        TexCoord,
        Normal,
        Tangent,
        Binormal,
        BlendWeight,
        BlendIndices,
        Depth,
        Fog,
        PointSize,
        // Additional PSP2/Vita semantics
        VertexIndex,        // INDEX - vertex ID
        InstanceIndex,      // INSTANCE - instance ID
        SpriteCoord,        // SPRITECOORD/POINTCOORD - point sprite coordinates
        FragColor,          // FRAGCOLOR - programmable blending input
        Face,               // FACE - front/back facing
        ClipPlane,          // CLP0-CLP7 - user clip planes
        WorldPosition,      // WPOS - window position
        Varyings,           // Generic varying
        Other
    };

    SemanticCategory getSemanticCategory(const Semantic& sem);

    // Check if identifier is a valid swizzle pattern
    bool isValidSwizzle(const std::string& swizzle, int maxComponents);

    // Parse swizzle pattern into component indices
    bool parseSwizzle(const std::string& swizzle, int swizzleIndices[4], int& length);
}
