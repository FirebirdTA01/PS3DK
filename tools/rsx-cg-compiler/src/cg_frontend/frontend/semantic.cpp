#include "semantic.h"
#include "typed_texture_table.h"
#include <functional>
#include <algorithm>
#include <cctype>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_set>
#include <iostream>  // For debug output

namespace
{
bool glslFunctionName(const std::string& name)
{
    return name == "fract" || name == "mix" || name == "mod";
}

bool glslArgumentShape(const std::string& name, const std::vector<CgType>& args)
{
    if (!glslFunctionName(name) || args.size() != (name == "fract" ? 1u : name == "mod" ? 2u : 3u))
        return false;
    int width = 1;
    bool floating = false;
    for (const auto& type : args)
    {
        if (type.isArray() || (!type.isScalar() && !type.isVector())) return false;
        const int n = type.isVector() ? type.getNode()->vectorSize : 1;
        if (n < 1 || n > 4 || (width > 1 && n > 1 && n != width)) return false;
        width = std::max(width, n);
        floating |= type.scalarKind() == ScalarKind::Float ||
                    type.scalarKind() == ScalarKind::Half || type.scalarKind() == ScalarKind::Fixed;
    }
    // With only integer/bool operands mix has no unique floating overload.
    return name != "mix" || floating;
}

// A number for every element of a float or half matrix.
bool scalarMatrixBroadcast(const CgType& target, const CgType& source)
{
    if (!target.isMatrix() || (target.scalarKind() != ScalarKind::Float && target.scalarKind() != ScalarKind::Half) ||
        !source.isScalar() || source.isArray()) return false;
    const ScalarKind kind = source.scalarKind();
    return kind == ScalarKind::Float || kind == ScalarKind::Half || kind == ScalarKind::Fixed ||
           kind == ScalarKind::Int || kind == ScalarKind::UInt || kind == ScalarKind::Bool;
}

std::optional<int64_t> constantIntegerIndex(const ExprNode* expr)
{
    if (!expr)
        return std::nullopt;

    if (expr->kind == ExprKind::Literal)
    {
        const auto* lit = static_cast<const LiteralExpr*>(expr);
        if (lit->literalKind == LiteralExpr::LiteralKind::Int)
            return std::get<int64_t>(lit->value);
        return std::nullopt;
    }

    if (expr->kind == ExprKind::Unary)
    {
        const auto* unary = static_cast<const UnaryExpr*>(expr);
        if (unary->op != UnaryOp::Negate)
            return std::nullopt;

        std::optional<int64_t> value = constantIntegerIndex(unary->operand.get());
        if (!value || *value == std::numeric_limits<int64_t>::min())
            return std::nullopt;
        // -4294967295 is 1.
        const TypeNode* type = unary->resolvedType.get();
        return type && type->baseType == BaseType::UInt ? wrapInteger(-*value, true) : -*value;
    }

    return std::nullopt;
}

bool constantIndexInRange(int elementCount, const std::optional<int64_t>& index)
{
    if (!index)
        return true;
    if (*index >= 0 && *index < elementCount)
        return true;
    return false;
}
}

// ============================================================================
// SemanticDiagnostic Implementation
// ============================================================================

std::string SemanticDiagnostic::toString() const
{
    std::string prefix;
    switch (severity)
    {
    case Severity::Error:   prefix = "error"; break;
    case Severity::Warning: prefix = "warning"; break;
    case Severity::Note:    prefix = "note"; break;
    }
    return loc.toString() + ": " + prefix + ": " + message;
}

// ============================================================================
// SemanticAnalyzer Implementation
// ============================================================================

SemanticAnalyzer::SemanticAnalyzer(bool glslFunctions, std::string glslEnableFlag)
    : glslFunctionsEnabled_(glslFunctions), glslEnableFlag_(std::move(glslEnableFlag))
{
    // Register builtin types and functions
    symbols_.registerBuiltins();
    glslSymbols_.registerGlslFunctions();
}

SemanticAnalyzer::~SemanticAnalyzer() = default;

void SemanticAnalyzer::setShaderStage(ShaderStage stage)
{
    shaderInfo_.stage = stage;
}

void SemanticAnalyzer::setEntryPoint(const std::string& name)
{
    shaderInfo_.entryPointName = name;
}

bool SemanticAnalyzer::analyze(TranslationUnit& unit)
{
    diagnostics_.clear();
    deferredDiscardFindings_.clear();
    deferredVertexGradientFetches_.clear();
    deferredNarrowings_.clear();
    omittedArguments_.clear();
    deferredFpOnlyBuiltins_.clear();
    shaderInfo_.usesDiscard = false;

    // Pass 1: Collect all declarations into symbol table
    collectDeclarations(unit);

    if (hasErrors()) return false;

    // Pass 2: Analyze declarations (type-check function bodies, etc.)
    analyzeDeclarations(unit);

    if (hasErrors()) return false;

    // Pass 3: Validate shader-specific requirements
    validateShader();

    return !hasErrors();
}

bool SemanticAnalyzer::hasErrors() const
{
    for (const auto& diag : diagnostics_)
    {
        if (diag.isError()) return true;
    }
    return false;
}

int SemanticAnalyzer::errorCount() const
{
    int count = 0;
    for (const auto& diag : diagnostics_)
    {
        if (diag.isError()) count++;
    }
    return count;
}

int SemanticAnalyzer::warningCount() const
{
    int count = 0;
    for (const auto& diag : diagnostics_)
    {
        if (diag.isWarning()) count++;
    }
    return count;
}

void SemanticAnalyzer::error(const SourceLocation& loc, const std::string& message)
{
    diagnostics_.emplace_back(SemanticDiagnostic::Severity::Error, loc, message);
}

void SemanticAnalyzer::warning(const SourceLocation& loc, const std::string& message)
{
    diagnostics_.emplace_back(SemanticDiagnostic::Severity::Warning, loc, message);
}

void SemanticAnalyzer::note(const SourceLocation& loc, const std::string& message)
{
    diagnostics_.emplace_back(SemanticDiagnostic::Severity::Note, loc, message);
}

// ============================================================================
// Pass 1: Collect Declarations
// ============================================================================

// A struct that contains itself, directly, through another struct, an alias or
// an array, has no layout; everything that flattens structs would not end.
bool SemanticAnalyzer::refuseRecursiveStructs(const TranslationUnit& unit)
{
    std::unordered_map<std::string, const StructDecl*> structs;
    std::unordered_map<std::string, const TypeNode*> aliases;
    for (const auto& decl : unit.declarations)
        if (decl->kind == DeclKind::Struct)
            structs.emplace(decl->name, static_cast<const StructDecl*>(decl.get()));
        else if (decl->kind == DeclKind::Typedef)
            aliases.emplace(decl->name, static_cast<const TypedefDecl*>(decl.get())->aliasedType.get());

    enum class State { Open, Done };
    std::unordered_map<std::string, State> state;
    bool found = false;
    const auto visit = [&](const auto& self, const TypeNode* type) -> void {
        for (size_t steps = 0; type && steps <= aliases.size(); ++steps)
        {
            while (type->elementType)
                type = type->elementType.get();
            if (type->baseType != BaseType::Struct || type->structName.empty())
                return;
            const auto decl = structs.find(type->structName);
            if (decl == structs.end())
            {
                const auto alias = aliases.find(type->structName);
                type = alias == aliases.end() ? nullptr : alias->second;
                continue;
            }
            const auto [entry, first] = state.emplace(decl->first, State::Open);
            if (!first)
            {
                if (entry->second == State::Open && !found)
                {
                    error(decl->second->loc, "struct '" + decl->first + "' contains itself");
                    found = true;
                }
                return;
            }
            for (const auto& field : decl->second->fields)
                self(self, field.type.get());
            state[decl->first] = State::Done;
            return;
        }
    };
    for (const auto& decl : unit.declarations)
        if (decl->kind == DeclKind::Struct)
        {
            TypeNode named;
            named.baseType = BaseType::Struct;
            named.structName = decl->name;
            visit(visit, &named);
        }
    return found;
}

void SemanticAnalyzer::collectDeclarations(TranslationUnit& unit)
{
    if (refuseRecursiveStructs(unit))
        return;

    // ONE INDEX PER TOP-LEVEL DECLARATION, in parser order.  Pass 2 replays
    // the same order, so a call inside declaration #N sees exactly #0..#N -
    // its own index included, which is what makes direct recursion resolve.
    // Indices start at 1 so that 0 stays the builtins' "always visible"
    // (function-visibility).
    size_t declIndex = 0;
    for (auto& decl : unit.declarations)
    {
        symbols_.setDeclIndex(++declIndex);
        switch (decl->kind)
        {
        case DeclKind::Struct:
            collectStructDecl(static_cast<StructDecl*>(decl.get()));
            break;
        case DeclKind::Typedef:
        {
            auto* alias = static_cast<TypedefDecl*>(decl.get());
            const CgType underlying = resolveType(alias->aliasedType.get());
            // A forward `typedef struct Foo Bar;` whose Foo is defined later
            // (or never, and never used) does not resolve yet: every use was
            // handed a copy that names Foo, so it resolves at the use, and an
            // undefined Foo refuses there as an unknown type.
            const bool forwardTag = underlying.isError() && alias->aliasedType &&
                                    alias->aliasedType->baseType == BaseType::Struct &&
                                    !alias->aliasedType->structName.empty();
            if (underlying.isError() && !forwardTag)
            {
                error(alias->loc, "unknown type in typedef '" + alias->name + "'");
                break;
            }
            // The NAME is reserved in the symbol table, so a global variable
            // or function spelled the same way refuses in either order (the
            // established compiler's C1002 'the name "B" is already defined'); a LOCAL
            // of that name still shadows it through the scoped lookup.
            if (!symbols_.addSymbol(SymbolKind::Type, alias->name, underlying, alias) ||
                (!forwardTag && !symbols_.addType(alias->name, underlying)))
                error(alias->loc, "the name '" + alias->name + "' is already defined");
            break;
        }
        case DeclKind::Function:
            collectFunctionDecl(static_cast<FunctionDecl*>(decl.get()));
            break;
        case DeclKind::Variable:
            collectVarDecl(static_cast<VarDecl*>(decl.get()));
            break;
        case DeclKind::Buffer:
            collectBufferDecl(static_cast<BufferDecl*>(decl.get()));
            break;
        default:
            break;
        }
    }
    // Pass 2 must walk exactly this many; see analyzeDeclarations.
    declCountPass1_ = declIndex;

}

void SemanticAnalyzer::collectStructDecl(StructDecl* decl)
{
    // Create a CgType for this struct
    CgType structType = CgType::Struct(decl->name, decl->fields);

    // Add to type table
    if (!symbols_.addType(decl->name, structType))
    {
        // An IDENTICAL redefinition is accepted - same members, in order,
        // with the same types and semantics (crt-lottes horz3 declares
        // `struct input` twice, word for word); any difference is C1047
        // (measured: a renamed member and a changed member list both
        // refuse, "struct previously defined").  The first definition stays.
        const auto sameType = [](const auto& self, const TypeNode* a, const TypeNode* b) -> bool {
            if (!a || !b) return a == b;
            if (a->baseType != b->baseType || a->vectorSize != b->vectorSize ||
                a->matrixRows != b->matrixRows || a->matrixCols != b->matrixCols ||
                a->arraySize != b->arraySize || a->structName != b->structName)
                return false;
            return self(self, a->elementType.get(), b->elementType.get());
        };
        const std::optional<CgType> prior = symbols_.lookupType(decl->name);
        bool identical = prior && prior->isStruct() &&
                         prior->structFields().size() == decl->fields.size();
        for (size_t i = 0; identical && i < decl->fields.size(); ++i)
        {
            const StructField& a = prior->structFields()[i];
            const StructField& b = decl->fields[i];
            identical = a.name == b.name && a.storage == b.storage &&
                        a.semantic.rawName == b.semantic.rawName &&
                        sameType(sameType, a.type.get(), b.type.get());
        }
        if (!identical)
            error(decl->loc, "C1047: redefinition of struct '" + decl->name + "'");
        return;
    }

    // Also add as a symbol
    auto sym = SymbolUtils::symbolFromStructDecl(decl);
    symbols_.addSymbol(std::move(sym));
}

void SemanticAnalyzer::collectFunctionDecl(FunctionDecl* decl)
{
    // Where this NAME was first declared, for the same declaration-scope
    // binding rule the globals get.
    functionDeclIndex_.emplace(decl->name, symbols_.currentDeclIndex());

    // Get parameter types
    std::vector<CgType> paramTypes;
    std::vector<std::string> paramNames;

    for (const auto& param : decl->parameters)
    {
        paramTypes.push_back(CgType(param->type));
        paramNames.push_back(param->name);
    }

    CgType returnType(decl->returnType);

    // A type already owns this name: the established compiler refuses `typedef A B;` or
    // `struct B { ... };` followed by `float B(float x)` (C1002 'the name "B"
    // is already defined', measured 2026-10-17 for the typedef, the same-tag
    // `typedef struct S { ... } S;` and the plain struct) - struct tags share
    // one namespace with functions there, unlike C.
    if (Symbol* prior = symbols_.lookupLocal(decl->name);
        prior && prior->kind == SymbolKind::Type && prior->declaration &&
        (prior->declaration->kind == DeclKind::Typedef || prior->declaration->kind == DeclKind::Struct))
    {
        error(decl->loc, "the name '" + decl->name + "' is already defined");
        return;
    }

    // Add function to symbol table (handles overloading)
    if (!symbols_.addFunction(decl->name, returnType, paramTypes, paramNames,
                               decl, decl->isIntrinsic, decl->intrinsicOpcode))
    {
        // Not an error for overloads - addFunction handles that
    }

    // Track entry point
    if (decl->name == shaderInfo_.entryPointName)
    {
        // A prototype may come before or after the definition.  Parameters
        // and their semantics are the definition's, but the semantic of the
        // RESULT is the first declaration's, also when that has none.
        const auto first = std::find_if(allFunctions_.begin(), allFunctions_.end(),
            [&](const FunctionDecl* f) { return f->name == decl->name; });
        if (first != allFunctions_.end())
        {
            if (!sameSignature(*first, decl))
                error(decl->loc, "C5019: one program per compilation, program \"" +
                                 decl->name + "\" also defined");
            decl->returnSemantic = (*first)->returnSemantic;
        }
        if (!decl->isPrototype())
        {
            if (shaderInfo_.entryPoint != nullptr)
                error(decl->loc, "multiple definitions of entry point '" + decl->name + "'");
            else
                shaderInfo_.entryPoint = decl;
        }
    }
    if (decl->isPrototype() && !decl->isIntrinsic)
        for (const auto& p : decl->parameters)
            if (p && !p->semantic.isEmpty())
                warning(p->loc, "C7007: \"" + p->name +
                                "\" semantics in forward declaration ignored");

    // Every declaration, prototypes INCLUDED, in source order, for the C5122
    // walk in pass 3 (prototype-default-merging).  A prototype carries no body, but it can
    // carry the SEMANTIC that is judged and it is what a call resolves to.
    allFunctions_.push_back(decl);

    // WHERE A DEFAULT VALUE IS LEGAL (uniform-default-records A1).  Measured on the
    // established compiler, which has a named diagnostic for exactly this question:
    //
    //   float2 texcoord : TEXCOORD0 = {0.5, 0.25}   -> refused, C1114
    //   out float4 c : COLOR = {1,0,0,1}            -> refused, C1114
    //   float3 shade(float3 base, const bool b = true)  -> ACCEPTED
    //
    //     error C1114: only uniform parameters to the entry function can
    //     have default values: "texcoord"
    //
    // So a default is legal on a UNIFORM parameter of the ENTRY, and on any
    // parameter of a helper, and nowhere else.  This check lives here and
    // not in the parser because the parser does not know which function was
    // SELECTED - with -e the entry can be any function, and a check keyed on
    // the name "main" would refuse a legal default in the selected entry and
    // accept an illegal one in a function that merely happens to be called
    // main.  Measured control, one source compiled twice: a non-uniform
    // default on `alpha` is refused under -e alpha and accepted under
    // -e beta, where alpha is a helper.
    const bool isEntry = (decl->name == shaderInfo_.entryPointName);
    for (const auto& p : decl->parameters)
    {
        if (!p || !p->defaultValue) continue;
        if (isEntry)
        {
            if (p->storage != StorageQualifier::Uniform)
            {
                error(p->loc,
                      "only uniform parameters to the entry function can have "
                      "default values: \"" + p->name + "\"");
            }
        }
        // A default on a HELPER parameter is legal and its omitted argument
        // is materialised at the call site (function-visibility).  There is no else
        // branch: the interim refusal that used to live here is what this
        // slice removes.
    }
}

// The one default-value rule the general type checker cannot see
// (uniform-default-records A1): a BRACED initialiser must supply exactly the declared
// component count and never broadcasts, while the parenthesised constructor
// it parses into DOES broadcast from a single argument.  Measured:
//     float4 u = float4(2)   ACCEPT [2,2,2,2]
//     float4 u = {2}         REFUSE  too little data
//     float3 u = {1,2}       REFUSE  too little data
//     float4 u = {1,2,3,4,5} REFUSE  too much data
// Braces and parentheses build the SAME ConstructorExpr, so the parser marks
// which was written and only that flag distinguishes them here.
//
// Everything else - category, dimensions, nesting, narrowing - is
// analyzeExpr + checkAssignment's job, called beside this one.  An earlier
// version of this function tried to do it all with component counts and was
// wrong in both directions across three review rounds.
void SemanticAnalyzer::checkParameterDefaultShape(ParamDecl* p)
{
    if (!p || !p->defaultValue || !p->type) return;
    if (resolveType(p->type.get()).isStruct())
    {
        error(p->loc, "struct parameter defaults are not supported (local-struct-initializer)");
        return;
    }
    // ARRAYS have their own initialiser rules - one ELEMENT per array slot -
    // and componentCount() describes the ELEMENT.  The established compiler ACCEPTS
    // `uniform float4 a[2] = { float4(1,2,3,4), float4(5,6,7,8) }`; an
    // earlier version of this check refused it, which is worse than the gap.
    // Array defaults are not measured yet (array-default-records).
    if (p->type->arraySize > 0) return;
    if (p->defaultValue->kind != ExprKind::Constructor) return;
    const auto* ctor = static_cast<const ConstructorExpr*>(p->defaultValue.get());
    if (!ctor->bracedInitializer) return;

    const int declared = p->type->componentCount();
    const int args = static_cast<int>(ctor->arguments.size());
    if (declared <= 0 || args == declared) return;
    error(p->loc, std::string(args < declared ? "too little data in the "
                                                "default value for '"
                                              : "too much data in the "
                                                "default value for '") +
                  p->name + "': " + std::to_string(args) + " for a " +
                  std::to_string(declared) + "-component type");
}

void SemanticAnalyzer::analyzeParameterDefault(FunctionDecl* decl, size_t index, const CgType& type)
{
    ParamDecl* param = decl->parameters[index].get();
    const CgType given = analyzeExpr(param->defaultValue.get());
    const bool cut = isLongerVector(given, type);
    warnNarrowing(given, type, param->defaultValue->loc);
    if (!given.isError() && !cut)
        checkAssignment(type, given, param->defaultValue->loc);
    checkParameterDefaultShape(param);
    // The entry's own defaults are constants, cut where they are evaluated.
    if (cut && decl->name != shaderInfo_.entryPointName)
        cutToLanes(param->defaultValue, given, type.isVector() ? type.vectorSize() : 1);
}

void SemanticAnalyzer::collectVarDecl(VarDecl* decl)
{
    allGlobalVars_.push_back(decl);
    // The FIRST declaration of the name wins the index; a redefinition is
    // already reported below and must not move the boundary.
    globalDeclIndex_.emplace(decl->name, symbols_.currentDeclIndex());

    auto sym = SymbolUtils::symbolFromVarDecl(decl);
    if (!sym) return;

    // Resolve the type to include struct fields if it's a struct type
    sym->type = resolveType(decl->type.get());

    if (!symbols_.addSymbol(std::move(sym)))
    {
        error(decl->loc, "redefinition of variable '" + decl->name + "'");
    }

    // Check if this is a BUFFER semantic (struct uniform in named buffer)
    // e.g., "PerFrameVertexUniforms u_perVFrame : BUFFER[0]"
    if (decl->semantic.name == "BUFFER")
    {
        // Create a BufferDecl wrapper for unified handling
        auto bufferDecl = std::make_unique<BufferDecl>(decl->loc, decl->name, decl->semantic.index);
        bufferDecl->type = decl->type;
        shaderInfo_.bufferUniforms.push_back(bufferDecl.get());
        // Store ownership in a separate list to keep the pointer valid
        bufferDeclOwners_.push_back(std::move(bufferDecl));
    }
    // Track regular uniforms and attributes
    else if (decl->storage == StorageQualifier::Uniform)
    {
        shaderInfo_.uniforms.push_back(decl);
    }
}

void SemanticAnalyzer::collectBufferDecl(BufferDecl* decl)
{
    // Buffer declarations create a variable in the global scope
    auto sym = std::make_unique<Symbol>();
    sym->kind = SymbolKind::Variable;
    sym->name = decl->name;
    // Resolve the type to include struct fields if it's a struct type
    sym->type = resolveType(decl->type.get());
    sym->declaration = decl;
    sym->loc = decl->loc;

    if (!symbols_.addSymbol(std::move(sym)))
    {
        error(decl->loc, "redefinition of buffer '" + decl->name + "'");
    }

    // Track buffer declarations for parameter generation
    // Struct members will be flattened into qualified parameter names (e.g., "u_perVFrame.u_viewMatrix")
    shaderInfo_.bufferUniforms.push_back(decl);
}

// ============================================================================
// Pass 2: Analyze Declarations
// ============================================================================

void SemanticAnalyzer::analyzeDeclarations(TranslationUnit& unit)
{
    // The same walk as pass 1, so the counter reproduces the same indices.
    size_t declIndex = 0;
    for (auto& decl : unit.declarations)
    {
        visibleThrough_ = ++declIndex;
        switch (decl->kind)
        {
        case DeclKind::Struct:
            analyzeStructDecl(static_cast<StructDecl*>(decl.get()));
            break;
        case DeclKind::Function:
            analyzeFunctionDecl(static_cast<FunctionDecl*>(decl.get()));
            break;
        case DeclKind::Variable:
            analyzeVarDecl(static_cast<VarDecl*>(decl.get()));
            break;
        default:
            break;
        }
    }
    // WALK PARITY.  Pass 1 stamps a declIndex per top-level declaration and
    // pass 2 reproduces it by walking the same list the same way.  If the two
    // ever diverge - one loop filtering a declaration kind the other does not -
    // every index after the divergence is wrong and calls silently resolve
    // against the wrong set, with nothing to see.  Cheap to assert, impossible
    // to notice otherwise (review).
    if (declIndex != declCountPass1_)
    {
        SourceLocation unitLoc;
        error(unitLoc, "internal error: declaration walk parity - pass 1 "
                       "numbered " + std::to_string(declCountPass1_) +
                       " top-level declarations, pass 2 walked " +
                       std::to_string(declIndex) +
                       "; call visibility would be wrong (function-visibility)");
    }

}

void SemanticAnalyzer::analyzeStructDecl(StructDecl* decl)
{
    // Validate field types
    for (const auto& field : decl->fields)
    {
        CgType fieldType = resolveType(field.type.get());
        if (fieldType.isError())
        {
            error(decl->loc, "unknown type in struct field '" + field.name + "'");
        }
        else if (!field.semantic.isEmpty() && fieldType.isStruct())
        {
            error(decl->loc, "semantics on struct-typed members are not supported: '" + field.name + "'");
        }
    }
}

// A PROTOTYPE'S DEFAULTS ARE REAL AND HAVE TO BE RESOLVED.  Measured:
//
//     float inner(float x) { return x; }
//     float outer(float x, float k = inner(0.5));   // prototype
//     ... outer(t.x) ...                            // call
//     float outer(float x, float k) { ... }         // definition, no default
//
// the established compiler ACCEPTS this and emits the same container as passing
// inner(0.5) explicitly.  Rule 1 picks the default from the latest
// declaration VISIBLE AT THE CALL, which here is the prototype - so the
// prototype's expression is the one that gets substituted.  Skipping
// prototypes outright left that AST unanalysed and unresolved, and the IR
// builder then failed on an unresolved operand rather than diagnosing
// anything (found in review).  Only the BODY is skipped now; the parameter
// scope and the default analysis are the same code the definition runs.
void SemanticAnalyzer::analyzePrototypeDefaults(FunctionDecl* decl)
{
    bool any = false;
    for (const auto& param : decl->parameters)
        if (param && param->defaultValue) { any = true; break; }
    if (!any) return;

    FunctionDecl* saved = currentFunction_;
    currentFunction_ = decl;
    symbols_.pushScope(Scope::Kind::Function);
    for (const auto& param : decl->parameters)
    {
        if (!param) continue;
        CgType resolvedType = resolveType(param->type.get());
        if (resolvedType.isError()) continue;
        auto sym = std::make_unique<Symbol>();
        sym->kind = SymbolKind::Parameter;
        sym->name = param->name;
        sym->type = resolvedType;
        sym->declaration = param.get();
        sym->loc = param->loc;
        sym->storage = param->storage;
        sym->semantic = param->semantic;
        sym->isConst = param->isConst;
        symbols_.addSymbol(std::move(sym));
    }
    for (size_t i = 0; i < decl->parameters.size(); ++i)
    {
        const auto& param = decl->parameters[i];
        if (!param || !param->defaultValue) continue;
        const CgType resolvedType = resolveType(param->type.get());
        if (resolvedType.isError()) continue;
        prototypeParam_ = static_cast<int>(i);
        analyzeParameterDefault(decl, i, resolvedType);
        prototypeParam_ = -1;
    }
    symbols_.popScope();
    currentFunction_ = saved;
}

void SemanticAnalyzer::analyzeFunctionDecl(FunctionDecl* decl)
{
    if (decl->isIntrinsic) return;

    // A prototype and its definition share a type-only overload identity,
    // but must agree about how each parameter is passed and what comes back.
    if (!checkParameterQualifierConsistency(decl)) return;

    // A DECLARATION RULE, so it applies to a prototype as much as a body.
    checkDefaultNamesBindAtDeclaration(decl);

    if (decl->isPrototype())
    {
        analyzePrototypeDefaults(decl);
        return;
    }

    // Neither of these depends on a call, and both fire on programs that
    // never use the default at all.
    checkDuplicateDefinition(decl);

    currentFunction_ = decl;

    // Create function scope
    symbols_.pushScope(Scope::Kind::Function);

    // Add parameters to scope
    for (const auto& param : decl->parameters)
    {
        // Resolve the type (handles struct type lookup)
        CgType resolvedType = resolveType(param->type.get());
        if (resolvedType.isError())
        {
            error(param->loc, "unknown type for parameter '" + param->name + "'");
            continue;
        }

        // Create symbol with the resolved type
        auto sym = std::make_unique<Symbol>();
        sym->kind = SymbolKind::Parameter;
        sym->name = param->name;
        sym->type = resolvedType;
        sym->declaration = param.get();
        sym->loc = param->loc;
        sym->storage = param->storage;
        sym->semantic = param->semantic;
        sym->isConst = param->isConst;

        // A helper parameter annotation does not bind shader inputs, even
        // when the helper is called. Aggregate entry bindings are a separate
        // unsupported case; use the selected entry, not the spelling "main".
        if (decl == shaderInfo_.entryPoint &&
            !param->semantic.isEmpty() && resolvedType.isStruct())
        {
            // `: TEXUNITn` on a struct (measured on the established compiler): every
            // member record carries the semantic, a sampler member binds to
            // unit n, numeric members of a VARYING struct stay ordinary
            // varyings.  A UNIFORM struct with a numeric member is refused
            // as the established compiler refuses it (C5118).  Other semantics on a
            // struct - TEXCOORDn and the rest - are not lowered yet.
            std::string sem = param->semantic.name;
            for (char& c : sem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            bool hasNumeric = false, hasNested = false;
            for (const auto& f : resolvedType.structFields())
            {
                if (!f.type) { hasNested = true; continue; }
                if (f.type->baseType == BaseType::Struct || f.type->isArray()) hasNested = true;
                else if (!f.type->isSampler()) hasNumeric = true;
            }
            // An out/inout struct with a semantic WRITES its members to
            // varying outputs on the established compiler (measured: `out S p :
            // TEXUNIT2` puts p.c on COLOR1 / TEXCOORD0); only the input side
            // is lowered here, so the output side stays refused rather than
            // compiled with the member dropped (review, SP7-OUT).
            if (param->storage == StorageQualifier::Out || param->storage == StorageQualifier::InOut)
            {
                error(param->loc, "semantics on out/inout struct-typed parameters are not supported: '" +
                      param->name + "'");
            }
            else if (sem != "TEXUNIT" || hasNested)
            {
                error(param->loc, "semantics on struct-typed parameters are not supported: '" + param->name +
                      "' (only TEXUNITn on a struct without struct members is lowered)");
            }
            else if (param->storage == StorageQualifier::Uniform && hasNumeric)
            {
                error(param->loc, "C5118: variable \"" + param->name +
                      "\" type conflicts with semantics \"TEXUNIT\"");
            }
        }

        if (!symbols_.addSymbol(std::move(sym)))
        {
            error(param->loc, "duplicate parameter name '" + param->name + "'");
        }

        // A uniform entry parameter's DEFAULT is type-checked exactly like a
        // variable's initialiser (uniform-default-records A1).  This is the same
        // analyzeExpr + checkAssignment pair analyzeVarDecl uses, and using
        // it rather than hand-rolled arithmetic is the whole point: three
        // rounds of review found width-only rules wrong in both directions -
        // `float4 u = float(2)` and `float4 u = float4(float2(1,2),
        // float2(3,4))` are legal broadcasts/nestings that a component count
        // refuses, while `float4 u = float2x2(1,2,3,4)` and `float2x2 u =
        // float4(1,2,3,4)` are four components each and the established compiler refuses
        // BOTH because the CATEGORY differs.  The existing checker already
        // models category and dimensions; it just was never reached, because
        // parameters with defaults used to be refused in the parser.
        // EVERY parameter's default is analysed, not only an entry uniform's.
        // The established compiler checks a default expression when the FUNCTION IS
        // REACHED, not when the default is used - measured, three cells:
        //
        //   helper unreached, default names an undeclared id   ACCEPT
        //   helper REACHED, call supplies the argument         REFUSE C1008
        //   helper REACHED, default actually materialised      REFUSE C1102
        //
        // The middle one is the whole point: the call never uses the default
        // and the established compiler still refuses.  Analysing only on materialisation
        // (which is what the ir_builder does) accepts it, and analysing only
        // uniforms - as this did - never looked at a helper's default at all.
        //
        // The reachability gate comes free: an undeclared name in here routes
        // through deferOrEmitNameError, which holds C1008-class findings until
        // the reached set is known (function-visibility commit 1).  currentFunction_ is
        // already this declaration, so the finding is attributed correctly.
        if (param->defaultValue && !resolvedType.isError())
        {
            // The ONE rule the general checker cannot know: a BRACED
            // initialiser must supply exactly the declared component count
            // and never broadcasts, while the parenthesised constructor it
            // parses into does broadcast from one argument.  `float4 u = {2}`
            // is refused (too little data) and `float4 u = float4(2)` is
            // accepted, and the two are the same AST node apart from the flag.
            analyzeParameterDefault(decl, static_cast<size_t>(&param - decl->parameters.data()), resolvedType);
        }
    }

    // Analyze function body
    if (decl->body)
    {
        analyzeBlockStmt(decl->body.get());
    }

    symbols_.popScope();
    currentFunction_ = nullptr;
}

void SemanticAnalyzer::analyzeVarDecl(VarDecl* decl)
{
    CgType varType = resolveType(decl->type.get());
    if (varType.isError())
    {
        error(decl->loc, "unknown type for variable '" + decl->name + "'");
        return;
    }

    // Check initializer
    if (decl->initializer)
    {
        CgType initType = analyzeExpr(decl->initializer.get());
        // An unsized array declaration takes its length from the
        // initialiser: `const float c[] = float[](1.0, ...)` and
        // `float c[] = {...}` (lcd-grid-v2; the established compiler accepts both).
        // Keyed on the type RESOLVED BEFORE the initialiser: a brace list
        // shares the declaration's TypeNode, and analysing it has already
        // written the length there.
        if (decl->type && decl->type->baseType == BaseType::Array &&
            varType.arraySize() == 0 && initType.isArray())
        {
            decl->type->arraySize = initType.arraySize();
            varType = resolveType(decl->type.get());
            // The symbol was bound with the unsized type before this ran
            // (collectVarDecl for a global, analyzeDeclStmt for a local), so
            // every later use - indexing, bounds, a helper's sized-array
            // parameter - would see `array` with no length (review).
            if (Symbol* bound = symbols_.lookup(decl->name); bound && bound->declaration == decl)
                bound->type = varType;
        }
        // A local scalar initializer fills every matrix component. Keep
        // this contextual: broad conversion ranking would also admit
        // unimplemented argument/return/default and global conversions.
        const bool broadcast = currentFunction_ && scalarMatrixBroadcast(varType, initType);
        warnNarrowing(initType, varType, decl->initializer->loc);
        if (!initType.isError() && !allowsScalarNarrowing(varType, initType) && !broadcast)
        {
            checkAssignment(varType, initType, decl->initializer->loc);
        }
    }
}

// ============================================================================
// Statement Analysis
// ============================================================================

void SemanticAnalyzer::analyzeStmt(StmtNode* stmt)
{
    if (!stmt) return;

    switch (stmt->kind)
    {
    case StmtKind::Block:
        analyzeBlockStmt(static_cast<BlockStmt*>(stmt));
        break;
    case StmtKind::If:
        analyzeIfStmt(static_cast<IfStmt*>(stmt));
        break;
    case StmtKind::For:
        analyzeForStmt(static_cast<ForStmt*>(stmt));
        break;
    case StmtKind::While:
        analyzeWhileStmt(static_cast<WhileStmt*>(stmt));
        break;
    case StmtKind::DoWhile:
        analyzeDoWhileStmt(static_cast<DoWhileStmt*>(stmt));
        break;
    case StmtKind::Switch:
        analyzeSwitchStmt(static_cast<SwitchStmt*>(stmt));
        break;
    case StmtKind::Return:
        analyzeReturnStmt(static_cast<ReturnStmt*>(stmt));
        break;
    case StmtKind::Expr:
        analyzeExprStmt(static_cast<ExprStmt*>(stmt));
        break;
    case StmtKind::Decl:
        analyzeDeclStmt(static_cast<DeclStmt*>(stmt));
        break;
    case StmtKind::Break:
        if (!inLoop_ && !inSwitch_)
        {
            error(stmt->loc, "'break' statement not in loop or switch");
        }
        break;
    case StmtKind::Continue:
        if (!inLoop_)
        {
            error(stmt->loc, "'continue' statement not in loop");
        }
        break;
    case StmtKind::Discard:
        // A source can contain both vertex and fragment entry points. Keep
        // checking every body, but judge this stage restriction only after
        // calls have resolved and the selected entry's reachable set is known.
        deferredDiscardFindings_.push_back({currentFunction_, stmt->loc});
        break;
    case StmtKind::Empty:
    case StmtKind::Case:
    case StmtKind::Default:
        // These are handled in switch
        break;
    }
}

void SemanticAnalyzer::analyzeBlockStmt(BlockStmt* stmt)
{
    symbols_.pushScope(Scope::Kind::Block);

    for (auto& s : stmt->statements)
    {
        analyzeStmt(s.get());
    }

    symbols_.popScope();
}

void SemanticAnalyzer::analyzeIfStmt(IfStmt* stmt)
{
    checkCondition(stmt->condition.get());
    analyzeStmt(stmt->thenBranch.get());
    if (stmt->elseBranch)
    {
        analyzeStmt(stmt->elseBranch.get());
    }
}

void SemanticAnalyzer::analyzeForStmt(ForStmt* stmt)
{
    symbols_.pushScope(Scope::Kind::Block);

    if (stmt->init)
    {
        analyzeStmt(stmt->init.get());
    }
    if (stmt->condition)
    {
        checkCondition(stmt->condition.get());
    }
    if (stmt->increment)
    {
        analyzeExpr(stmt->increment.get());
    }

    bool wasInLoop = inLoop_;
    inLoop_ = true;
    analyzeStmt(stmt->body.get());
    inLoop_ = wasInLoop;

    symbols_.popScope();
}

void SemanticAnalyzer::analyzeWhileStmt(WhileStmt* stmt)
{
    checkCondition(stmt->condition.get());

    bool wasInLoop = inLoop_;
    inLoop_ = true;
    analyzeStmt(stmt->body.get());
    inLoop_ = wasInLoop;
}

void SemanticAnalyzer::analyzeDoWhileStmt(DoWhileStmt* stmt)
{
    bool wasInLoop = inLoop_;
    inLoop_ = true;
    analyzeStmt(stmt->body.get());
    inLoop_ = wasInLoop;

    checkCondition(stmt->condition.get());
}

void SemanticAnalyzer::analyzeSwitchStmt(SwitchStmt* stmt)
{
    CgType switchType = analyzeExpr(stmt->expr.get());
    if (!switchType.isIntegral() && !switchType.isError())
    {
        error(stmt->expr->loc, "switch expression must have integral type");
    }

    bool wasInSwitch = inSwitch_;
    inSwitch_ = true;
    if (stmt->body)
    {
        analyzeBlockStmt(stmt->body.get());
    }
    inSwitch_ = wasInSwitch;
}

void SemanticAnalyzer::analyzeReturnStmt(ReturnStmt* stmt)
{
    if (!currentFunction_)
    {
        error(stmt->loc, "'return' statement outside of function");
        return;
    }

    CgType returnType(currentFunction_->returnType);

    if (stmt->value)
    {
        CgType valueType = analyzeExpr(stmt->value.get());
        if (isLongerVector(valueType, returnType))
        {
            // The conversion of a returned value keeps lane x for a numeric
            // scalar; the shorter vectors and bool are cut here.
            warnNarrowing(valueType, returnType, stmt->value->loc);
            if (returnType.isVector() || returnType.scalarKind() == ScalarKind::Bool)
            {
                const int lanes = returnType.isVector() ? returnType.vectorSize() : 1;
                cutToLanes(stmt->value, valueType, lanes);
                valueType = valueType.swizzleType(lanes);
            }
        }
        if (!valueType.isError() && !returnType.isVoid() &&
            !allowsScalarNarrowing(returnType, valueType))
        {
            checkAssignment(returnType, valueType, stmt->value->loc);
        }
        else if (returnType.isVoid())
        {
            error(stmt->loc, "void function should not return a value");
        }
    }
    else if (!returnType.isVoid())
    {
        error(stmt->loc, "non-void function should return a value");
    }
}

void SemanticAnalyzer::analyzeExprStmt(ExprStmt* stmt)
{
    if (stmt->expr)
    {
        analyzeExpr(stmt->expr.get());
    }
}

void SemanticAnalyzer::analyzeDeclStmt(DeclStmt* stmt)
{
    // EVERY declarator, not just the first: `float a, b;` declares both, and
    // analysing only the first is what made a declared name read as
    // undeclared later (multiple-declarators).  The existing redefinition check below
    // then also does its job on `float a, a;`, which used to compile.
    for (const auto& declaration : stmt->declarations)
    {
    if (!declaration) continue;

    if (declaration->kind == DeclKind::Variable)
    {
        VarDecl* varDecl = static_cast<VarDecl*>(declaration.get());

        // Resolve the type (handles struct type lookup)
        CgType resolvedType = resolveType(varDecl->type.get());
        if (resolvedType.isError())
        {
            error(varDecl->loc, "unknown type for variable '" + varDecl->name + "'");
            return;
        }

        // Create symbol with the resolved type
        auto sym = std::make_unique<Symbol>();
        sym->kind = SymbolKind::Variable;
        sym->name = varDecl->name;
        sym->type = resolvedType;
        sym->declaration = varDecl;
        sym->loc = varDecl->loc;
        sym->storage = varDecl->storage;
        sym->semantic = varDecl->semantic;
        sym->isConst = (varDecl->storage == StorageQualifier::Const);

        // USED EARLIER IN THIS SCOPE, DECLARED HERE.  The established compiler refuses
        // that outright - "error C1002: the name X is already defined" - and
        // it does so whether or not the function is reachable, so it is not
        // the deferred C1008 class.  Keyed by the SCOPE INSTANCE: use outer /
        // declare inner, use inner / declare outer, two sibling blocks and
        // file-scope-later are all LEGAL and must stay accepted (file-scope-forward-visibility).
        if (symbols_.currentScopeHadUnresolvedUse(varDecl->name))
        {
            error(varDecl->loc, "the name '" + varDecl->name +
                                "' is already defined");
        }

        if (!symbols_.addSymbol(std::move(sym)))
        {
            error(varDecl->loc, "redefinition of variable '" + varDecl->name + "'");
        }

        // Analyze initializer
        analyzeVarDecl(varDecl);
    }
    }
}

// ============================================================================
// Expression Analysis
// ============================================================================

CgType SemanticAnalyzer::analyzeExpr(ExprNode* expr)
{
    if (!expr) return CgType::Error();

    CgType result;

    switch (expr->kind)
    {
    case ExprKind::Literal:
        result = analyzeLiteralExpr(static_cast<LiteralExpr*>(expr));
        break;
    case ExprKind::Identifier:
        result = analyzeIdentifierExpr(static_cast<IdentifierExpr*>(expr));
        break;
    case ExprKind::Binary:
        result = analyzeBinaryExpr(static_cast<BinaryExpr*>(expr));
        break;
    case ExprKind::Unary:
        result = analyzeUnaryExpr(static_cast<UnaryExpr*>(expr));
        break;
    case ExprKind::Call:
        result = analyzeCallExpr(static_cast<CallExpr*>(expr));
        break;
    case ExprKind::MemberAccess:
        result = analyzeMemberAccessExpr(static_cast<MemberAccessExpr*>(expr));
        break;
    case ExprKind::Index:
        result = analyzeIndexExpr(static_cast<IndexExpr*>(expr));
        break;
    case ExprKind::Ternary:
        result = analyzeTernaryExpr(static_cast<TernaryExpr*>(expr));
        break;
    case ExprKind::Cast:
        result = analyzeCastExpr(static_cast<CastExpr*>(expr));
        break;
    case ExprKind::Constructor:
        result = analyzeConstructorExpr(static_cast<ConstructorExpr*>(expr));
        break;
    case ExprKind::Sizeof:
        result = analyzeSizeofExpr(static_cast<SizeofExpr*>(expr));
        break;
    default:
        result = CgType::Error();
        break;
    }

    // Store resolved type in AST node
    expr->resolvedType = result.getNode();

    return result;
}

CgType SemanticAnalyzer::analyzeLiteralExpr(LiteralExpr* expr)
{
    switch (expr->literalKind)
    {
    case LiteralExpr::LiteralKind::Int:
        return expr->suffix == "u" ? CgType::UInt() : CgType::Int();
    case LiteralExpr::LiteralKind::Float:
        if (expr->suffix == "h" || expr->suffix == "H")
            return CgType::Half();
        return expr->suffix == "x" ? CgType::Fixed() : CgType::Float();
    case LiteralExpr::LiteralKind::Bool:
        return CgType::Bool();
    default:
        return CgType::Error();
    }
}

CgType SemanticAnalyzer::analyzeIdentifierExpr(IdentifierExpr* expr)
{
    Symbol* sym = symbols_.lookup(expr->name);
    if (!sym)
    {
        deferOrEmitNameError(expr->loc,
                             "use of undeclared identifier '" + expr->name + "'",
                             expr->name);
        return CgType::Error();
    }

    // Link to declaration
    expr->resolvedDecl = sym->declaration;

    return sym->type;
}

// The value of an expression that has only number literals: an int, an unsigned
// int, or a float when a literal without a suffix is one.  Nothing for anything
// else, also for a literal with the suffix f, h or x.
struct LiteralNumber
{
    bool whole = false, isUnsigned = false;
    int64_t integer = 0;
    float real = 0.0f;

    static LiteralNumber Whole(int64_t v, bool u) { LiteralNumber n; n.whole = true; n.isUnsigned = u; n.integer = v; return n; }
    static LiteralNumber Real(float v) { LiteralNumber n; n.real = v; return n; }
    float value() const { return whole ? static_cast<float>(integer) : real; }
};

static std::optional<LiteralNumber> literalNumber(const ExprNode* expr);

// A condition of literals.  A float alone is left out.
static std::optional<bool> literalCondition(const ExprNode* expr)
{
    if (expr->kind == ExprKind::Literal &&
        static_cast<const LiteralExpr*>(expr)->literalKind == LiteralExpr::LiteralKind::Bool)
        return std::get<bool>(static_cast<const LiteralExpr*>(expr)->value);
    if (expr->kind == ExprKind::Binary)
    {
        const auto* binary = static_cast<const BinaryExpr*>(expr);
        if (TypeOperations::isComparisonOp(binary->op))
        {
            const auto left = literalNumber(binary->left.get()), right = literalNumber(binary->right.get());
            if (!left || !right) return std::nullopt;
            const auto compare = [&](auto a, auto b) -> std::optional<bool> {
                switch (binary->op)
                {
                case BinaryOp::Equal: return a == b;
                case BinaryOp::NotEqual: return a != b;
                case BinaryOp::Less: return a < b;
                case BinaryOp::LessEqual: return a <= b;
                case BinaryOp::Greater: return a > b;
                case BinaryOp::GreaterEqual: return a >= b;
                default: return std::nullopt;
                }
            };
            if (!left->whole || !right->whole) return compare(left->value(), right->value());
            const bool isUnsigned = left->isUnsigned || right->isUnsigned;
            return compare(wrapInteger(left->integer, isUnsigned), wrapInteger(right->integer, isUnsigned));
        }
    }
    const auto number = literalNumber(expr);
    return number && number->whole ? std::optional<bool>(number->integer != 0) : std::nullopt;
}

static std::optional<LiteralNumber> literalNumber(const ExprNode* expr)
{
    switch (expr->kind)
    {
    case ExprKind::Literal:
    {
        const auto* literal = static_cast<const LiteralExpr*>(expr);
        if (literal->literalKind == LiteralExpr::LiteralKind::Int)
            return LiteralNumber::Whole(std::get<int64_t>(literal->value), literal->suffix == "u");
        if (literal->literalKind == LiteralExpr::LiteralKind::Float && literal->suffix.empty())
            return LiteralNumber::Real(static_cast<float>(std::get<double>(literal->value)));
        return std::nullopt;
    }
    case ExprKind::Unary:
    {
        const auto* unary = static_cast<const UnaryExpr*>(expr);
        if (unary->op != UnaryOp::Negate && unary->op != UnaryOp::BitwiseNot) return std::nullopt;
        const auto n = literalNumber(unary->operand.get());
        if (!n) return std::nullopt;
        if (n->whole)
            return LiteralNumber::Whole(wrapInteger(unary->op == UnaryOp::Negate ? -n->integer : ~n->integer, n->isUnsigned),
                                        n->isUnsigned);
        return unary->op == UnaryOp::Negate ? std::optional<LiteralNumber>(LiteralNumber::Real(-n->real)) : std::nullopt;
    }
    case ExprKind::Ternary:
    {
        const auto* ternary = static_cast<const TernaryExpr*>(expr);
        const auto condition = literalCondition(ternary->condition.get());
        const auto a = literalNumber(ternary->thenExpr.get()), b = literalNumber(ternary->elseExpr.get());
        if (!condition || !a || !b) return std::nullopt;
        const LiteralNumber& taken = *condition ? *a : *b;
        if (!a->whole || !b->whole) return LiteralNumber::Real(taken.value());
        const bool isUnsigned = a->isUnsigned || b->isUnsigned;
        return LiteralNumber::Whole(wrapInteger(taken.integer, isUnsigned), isUnsigned);
    }
    case ExprKind::Binary:
    {
        const auto* binary = static_cast<const BinaryExpr*>(expr);
        const auto a = literalNumber(binary->left.get()), b = literalNumber(binary->right.get());
        if (!a || !b) return std::nullopt;
        if (a->whole && b->whole)
        {
            const bool isShift = binary->op == BinaryOp::ShiftLeft || binary->op == BinaryOp::ShiftRight;
            const bool isUnsigned = a->isUnsigned || (b->isUnsigned && !isShift);
            std::optional<int64_t> value;
            switch (binary->op)
            {
            case BinaryOp::BitwiseAnd: value = wrapInteger(a->integer & b->integer, isUnsigned); break;
            case BinaryOp::BitwiseOr: value = wrapInteger(a->integer | b->integer, isUnsigned); break;
            case BinaryOp::BitwiseXor: value = wrapInteger(a->integer ^ b->integer, isUnsigned); break;
            case BinaryOp::ShiftLeft:
            case BinaryOp::ShiftRight:
                if (b->integer < 0 || b->integer > 31) return std::nullopt;
                value = binary->op == BinaryOp::ShiftLeft
                    ? wrapInteger(static_cast<int64_t>(static_cast<uint64_t>(a->integer) << b->integer), isUnsigned)
                    : a->integer >> b->integer;
                break;
            default: value = foldIntegers(binary->op, a->integer, b->integer, isUnsigned); break;
            }
            return value ? std::optional<LiteralNumber>(LiteralNumber::Whole(*value, isUnsigned)) : std::nullopt;
        }
        const float left = a->value(), right = b->value();
        switch (binary->op)
        {
        case BinaryOp::Add: return LiteralNumber::Real(left + right);
        case BinaryOp::Sub: return LiteralNumber::Real(left - right);
        case BinaryOp::Mul: return LiteralNumber::Real(left * right);
        case BinaryOp::Div:
            return right != 0.0f ? std::optional<LiteralNumber>(LiteralNumber::Real(left / right)) : std::nullopt;
        default: return std::nullopt;
        }
    }
    default: return std::nullopt;
    }
}

// Next to a fixed or a half a whole number and a float literal without a suffix
// take that type before the operation: h * 0.1 is h * 0.1h, and x * 3 is
// x * 3x = x * 1.999 (measured).  The same holds for an operation on such
// literals and for a ?: that chooses between them, but not for the arguments
// of a builtin.
static void takeTypeOf(const CgType& other, std::unique_ptr<ExprNode>& expr, CgType& type, bool limitsWholeArms)
{
    const bool half = other.scalarKind() == ScalarKind::Half;
    if (!half && other.scalarKind() != ScalarKind::Fixed) return;
    const CgType taken = half ? CgType::Half() : CgType::Fixed();
    const auto become = [&](std::unique_ptr<ExprNode>& e, const LiteralNumber& number) {
        e = std::make_unique<LiteralExpr>(e->loc, half ? halfValue(number.value()) : fixedValue(number.value()), half ? "h" : "x");
        e->resolvedType = taken.getNode();
    };
    if (const auto number = literalNumber(expr.get()))
        become(expr, *number);
    else if (expr->kind == ExprKind::Ternary)
    {
        auto* ternary = static_cast<TernaryExpr*>(expr.get());
        // (c ? k : 1.0) as well, with an int k, and (c ? (d ? 4.0 : 1.0) : 3).
        bool real = false;
        const auto loose = [&](const auto& self, const ExprNode* e) -> bool {
            if (const auto number = literalNumber(e)) { real = real || !number->whole; return true; }
            const TypeNode* t = e->resolvedType.get();
            if (!t || t->isVector() || t->isMatrix() || t->isArray()) return false;
            if (t->baseType == BaseType::Int || t->baseType == BaseType::UInt) return true;
            if (e->kind != ExprKind::Ternary) return false;
            const auto* inner = static_cast<const TernaryExpr*>(e);
            return self(self, inner->thenExpr.get()) && self(self, inner->elseExpr.get());
        };
        if (!loose(loose, ternary->thenExpr.get()) || !loose(loose, ternary->elseExpr.get()) || !real) return;
        ternary->limitsWholeArms = limitsWholeArms;
        expr->resolvedType = taken.getNode();
    }
    else
        return;
    type = taken;
}

CgType SemanticAnalyzer::analyzeBinaryExpr(BinaryExpr* expr)
{
    CgType leftType = analyzeExpr(expr->left.get());
    CgType rightType = analyzeExpr(expr->right.get());

    if (leftType.isError() || rightType.isError())
    {
        return CgType::Error();
    }

    // `a, b` is b; a is evaluated for its effects only.
    if (expr->op == BinaryOp::Comma)
        return rightType;

    if (expr->op != BinaryOp::Assign && !TypeOperations::isLogicalOp(expr->op))
    {
        const bool divides = expr->op == BinaryOp::Div || expr->op == BinaryOp::DivAssign;
        takeTypeOf(leftType, expr->right, rightType, divides);
        takeTypeOf(rightType, expr->left, leftType, divides);
    }

    // Check for assignment operators
    if (TypeOperations::isAssignmentOp(expr->op))
    {
        if (!isLvalue(expr->left.get()))
        {
            error(expr->left->loc, "expression is not assignable");
            return CgType::Error();
        }
        if (expr->op == BinaryOp::ModAssign && leftType.scalarKind() == ScalarKind::Bool &&
            isLongerVector(rightType, leftType) &&
            (rightType.scalarKind() == ScalarKind::Float || rightType.scalarKind() == ScalarKind::Half ||
             rightType.scalarKind() == ScalarKind::Fixed))
        {
            error(expr->loc, "C1021: operands to \"mod\" must be integral");
            return CgType::Error();
        }
        const bool narrowing = allowsScalarNarrowing(leftType, rightType);
        bool broadcast = false;
        if (expr->op == BinaryOp::Assign && currentFunction_ &&
            scalarMatrixBroadcast(leftType, rightType) &&
            expr->left->kind == ExprKind::Identifier)
        {
            const auto* id = static_cast<IdentifierExpr*>(expr->left.get());
            const Symbol* global = symbols_.globalScope()->lookupLocal(id->name);
            broadcast = id->resolvedDecl && id->resolvedDecl->kind == DeclKind::Variable &&
                (!global || global->declaration != id->resolvedDecl);
        }
        // m *= 3 needs matrix arithmetic, which is there for float only.
        const bool matrixCompound = scalarMatrixBroadcast(leftType, rightType) &&
            leftType.scalarKind() == ScalarKind::Float &&
            (expr->op == BinaryOp::AddAssign || expr->op == BinaryOp::SubAssign ||
             expr->op == BinaryOp::MulAssign || expr->op == BinaryOp::DivAssign);
        if (!narrowing && !broadcast && !matrixCompound &&
            !checkAssignment(leftType, rightType, expr->right->loc))
        {
            return CgType::Error();
        }
        if (isLongerVector(rightType, leftType))
        {
            // Measured: a vector a += v names the common type of both, a
            // scalar a its own.
            const int lanes = leftType.isVector() ? leftType.vectorSize() : 1;
            warnNarrowing(rightType, expr->op == BinaryOp::Assign || leftType.isScalar() ? leftType
                              : TypeOperations::promoteTypes(leftType, rightType.swizzleType(lanes)), expr->right->loc);
            if (expr->op == BinaryOp::Assign && leftType.isVector())
                cutToLanes(expr->right, rightType, lanes);
        }
        return leftType;
    }

    // Two vectors of different length: the longer one is cut (measured: + - *
    // / % and the comparisons cut either side, && and || only the right one;
    // a comparison of bool with a number is refused, so it is not cut).
    if (isLongerVector(leftType, rightType) || isLongerVector(rightType, leftType))
    {
        const bool leftLonger = isLongerVector(leftType, rightType);
        const auto isFloat = [](ScalarKind k) {
            return k == ScalarKind::Float || k == ScalarKind::Half || k == ScalarKind::Fixed;
        };
        const bool logical = TypeOperations::isLogicalOp(expr->op);
        const bool cuts = leftType.isVector() && rightType.isVector() &&
            (logical ? !leftLonger
                     : (TypeOperations::isComparisonOp(expr->op) &&
                        (leftType.scalarKind() == ScalarKind::Bool) ==
                            (rightType.scalarKind() == ScalarKind::Bool)) ||
                       (TypeOperations::isArithmeticOp(expr->op) &&
                        !(expr->op == BinaryOp::Mod &&
                          (isFloat(leftType.scalarKind()) || isFloat(rightType.scalarKind())))));
        if (cuts)
        {
            CgType& longer = leftLonger ? leftType : rightType;
            const CgType& shorter = leftLonger ? rightType : leftType;
            const int lanes = shorter.vectorSize();
            const CgType cut = longer.swizzleType(lanes);
            std::unique_ptr<ExprNode>& operand = leftLonger ? expr->left : expr->right;
            warnNarrowing(longer, logical ? CgType::Vec(ScalarKind::Bool, lanes)
                                          : TypeOperations::promoteTypes(cut, shorter), operand->loc);
            cutToLanes(operand, longer, lanes);
            longer = cut;
        }
    }

    // Check operator validity
    if (!TypeOperations::isBinaryOpValid(expr->op, leftType, rightType))
    {
        error(expr->loc, "invalid operands to binary '" + binaryOpToString(expr->op) +
              "' (have '" + leftType.toString() + "' and '" + rightType.toString() + "')");
        return CgType::Error();
    }

    return TypeOperations::binaryOpResultType(expr->op, leftType, rightType);
}

CgType SemanticAnalyzer::analyzeUnaryExpr(UnaryExpr* expr)
{
    CgType operandType = analyzeExpr(expr->operand.get());

    if (operandType.isError())
    {
        return CgType::Error();
    }

    // Check for increment/decrement on lvalue
    if (expr->op == UnaryOp::PreIncrement || expr->op == UnaryOp::PreDecrement ||
        expr->op == UnaryOp::PostIncrement || expr->op == UnaryOp::PostDecrement)
    {
        if (!isLvalue(expr->operand.get()))
        {
            error(expr->operand->loc, "expression is not assignable");
            return CgType::Error();
        }
    }

    if (!TypeOperations::isUnaryOpValid(expr->op, operandType))
    {
        error(expr->loc, "invalid argument type '" + operandType.toString() +
              "' to unary '" + unaryOpToString(expr->op) + "'");
        return CgType::Error();
    }

    return TypeOperations::unaryOpResultType(expr->op, operandType);
}

// v.xx names one component twice, so it cannot be written.  Neither can
// v.xyy.xy, although its outer part names each one once (measured).
static bool repeatsComponent(const ExprNode* expr)
{
    while (expr && (expr->kind == ExprKind::MemberAccess || expr->kind == ExprKind::Index))
    {
        if (expr->kind == ExprKind::Index)
        {
            expr = static_cast<const IndexExpr*>(expr)->array.get();
            continue;
        }
        const auto* member = static_cast<const MemberAccessExpr*>(expr);
        for (int i = 0; member->isSwizzle && !member->isMatrixSwizzle && i < member->swizzleLength; ++i)
            for (int k = 0; k < i; ++k)
                if (member->swizzleIndices[i] == member->swizzleIndices[k]) return true;
        expr = member->object.get();
    }
    return false;
}

CgType SemanticAnalyzer::analyzeCallExpr(CallExpr* expr)
{
    // Analyze arguments first
    std::vector<CgType> argTypes;
    for (auto& arg : expr->arguments)
    {
        CgType argType = analyzeExpr(arg.get());
        argTypes.push_back(argType);
    }

    // RECORD THE UNRESOLVED CALLEE NAME BEFORE THE ERROR-ARGUMENT RETURN.
    // Recording is not diagnosing.  `f(missing(t)); float f;` is C1002 on the
    // established compiler - the later `float f` collides with the earlier use of the
    // name f - but the inner call makes the argument error-typed, and the
    // early return below skipped the outer call entirely, so the use of f was
    // never recorded and the collision could not be seen (review).
    //
    // THE FIX IS NOT TO MOVE THE C1105 CHECK ABOVE THAT RETURN.  An
    // error-typed argument SUPPRESSES the diagnostics on its call, measured
    // both ways: `f(missing(t))` with no later declaration is ACCEPTED, and so
    // is a local f shadowing a visible function when the call's argument is
    // error-typed.  So the name is recorded here and nothing is emitted.
    // VISIBLE BINDING IDENTITY, NOT WHOLE-UNIT LOOKUP SUCCESS.  symbols_.lookup
    // has no visibility cutoff: pass 1 put every function in the table, so a
    // function declared AFTER this call is still "found" and the use went
    // unrecorded - `f(missing); float f;` with `float4 f(...)` later lost its
    // C1002 the same way the error-argument return did (review, twice,
    // on two different lookups).
    //
    // A NON-FUNCTION binding still counts as visible here.  A file-scope
    // variable declared later is the separately carded file-scope-forward-visibility case, and
    // treating it as invisible would change that behaviour inside this commit
    // rather than on its own card.
    {
        Symbol* bound = symbols_.lookup(expr->functionName);
        const bool visibleHere =
            symbols_.hasVisibleFunction(expr->functionName, visibleThrough_) ||
            (glslFunctionsEnabled_ && glslSymbols_.hasVisibleFunction(expr->functionName, SIZE_MAX)) ||
            (bound && bound->kind != SymbolKind::Function &&
                      bound->kind != SymbolKind::Builtin);
        if (!visibleHere) symbols_.noteUnresolvedUse(expr->functionName);
    }

    // Check for any error types in arguments
    for (const auto& t : argTypes)
    {
        if (t.isError()) return CgType::Error();
    }

    // A NEARER BINDING WINS OVER THE FUNCTION OF THE SAME NAME.
    // `float4 f(float4 t){...}  float4 g(float4 t){ float f = 1; return f(t); }`
    // is C1105 "cannot call a non-function" on the established compiler: the LOCAL
    // shadows the function, so the call is a call on a float.
    //
    // This has to be asked BEFORE the overload set is consulted, not in the
    // failure path below - functionOverloads is keyed by NAME and knows
    // nothing about scopes, so resolveOverload SUCCEEDS here and a check
    // inside `if (!candidate)` is never reached (review read the
    // ordering out of the source; a reviewer measured the cell).  Scope::lookup
    // already walks innermost-first, so the nearest binding is exactly what
    // symbols_.lookup returns and no scope-chain rewrite is needed.
    if (Symbol* nearest = symbols_.lookup(expr->functionName))
    {
        if (nearest->kind != SymbolKind::Function &&
            nearest->kind != SymbolKind::Builtin)
        {
            error(expr->loc, "cannot call '" + expr->functionName +
                             "': it is not a function");
            return CgType::Error();
        }
    }

    // Resolve overload
    bool ambiguousOverload = false;
    auto candidate = symbols_.resolveOverload(expr->functionName, argTypes,
                                              &ambiguousOverload, visibleThrough_);
    // Keep optional builtins outside the source global namespace. Globals and
    // structs named mod/mix/fract remain legal; a visible source function hides
    // the entire builtin overload set, including when its arity does not fit.
    const bool glslVisible = glslFunctionsEnabled_ &&
        glslSymbols_.hasVisibleFunction(expr->functionName, SIZE_MAX);
    if (!candidate && !ambiguousOverload && glslVisible &&
        !symbols_.hasVisibleSourceFunction(expr->functionName, visibleThrough_))
        candidate = glslSymbols_.resolveOverload(expr->functionName, argTypes, &ambiguousOverload);
    if (!candidate)
    {
        // THE THREE FAILURES ARE DIFFERENT THINGS AND THE ORDER MATTERS.
        //
        // AMBIGUOUS first: the call DID match, twice, so the name is plainly
        // visible and neither test below applies.  The established compiler calls this
        // C1101.
        //
        // Then NAME-NOT-FOUND versus NO-VIABLE-OVERLOAD.  The first is the
        // established compiler's C1008 class and is reachability-gated; so is a no-fit
        // call whose only visible candidates are BUILTINS (below).  A name
        // with a visible SOURCE declaration but no overload that fits is C1103
        // and is reported everywhere - measured, and it holds even
        // when a later exact overload exists, which is why this asks about
        // visibility of the NAME and never about whole-unit resolvability
        // (review).
        if (ambiguousOverload)
        {
            error(expr->loc, "ambiguous overloaded function reference '" +
                             expr->functionName + "'");
            return CgType::Error();
        }
        std::string sig = SymbolUtils::formatFunctionSignature(expr->functionName, argTypes);
        if (!symbols_.hasVisibleFunction(expr->functionName, visibleThrough_) && !glslVisible)
        {
            // THE NAME MAY EXIST AND SIMPLY NOT BE A FUNCTION.  `float missing
            // = 1; return missing(t);` is C1105 "cannot call a non-function"
            // on the established compiler and is NOT the C1008 class, so it is reported
            // unconditionally - deferring it let an unreachable body call an
            // int (review).  A function declared LATER still resolves
            // to a Function symbol here, so it falls through to the deferral
            // and this does not swallow the forward-call case.
            Symbol* named = symbols_.lookup(expr->functionName);
            if (named && named->kind != SymbolKind::Function &&
                named->kind != SymbolKind::Builtin)
            {
                error(expr->loc, "cannot call '" + expr->functionName +
                                 "': it is not a function");
                return CgType::Error();
            }
            std::string hint;
            if (!glslFunctionsEnabled_ && !glslEnableFlag_.empty() &&
                glslArgumentShape(expr->functionName, argTypes))
            {
                bool ambiguous = false;
                const auto admitted = glslSymbols_.resolveOverload(expr->functionName, argTypes, &ambiguous);
                if (admitted && !ambiguous)
                    hint = "; enable GLSL function names with " + glslEnableFlag_;
            }
            deferOrEmitNameError(expr->loc,
                                 !expr->optionalTypeEnableFlag.empty() &&
                                 !symbols_.hasVisibleSourceFunction(expr->functionName, SIZE_MAX)
                                     ? "optional GLSL type name '" + expr->functionName +
                                       "'; enable GLSL type names with " + expr->optionalTypeEnableFlag
                                     : "use of undeclared identifier '" + expr->functionName + "'" + hint,
                                 expr->functionName);
            return CgType::Error();
        }
        // Generic samplers have native overloads beyond 2D, but those need
        // dimension inference and consistency per resource. Refuse by name
        // instead of treating a failed generic call as a sampler2D fetch.
        // Keep the ordinary visibility/reachability policy for the failure.
        std::string samplerScope;
        for (const CgType& type : argTypes)
            if (type.isSampler() && type.getNode()->baseType == BaseType::SamplerGeneric)
            {
                samplerScope = "; only 2D generic sampler uses are supported (generic-sampler-dimension)";
                break;
            }
        // ONLY BUILTINS ARE VISIBLE AND NONE FITS.  The established compiler holds this
        // like the C1008 class and reports it only in entry-reachable bodies:
        // an unused helper calling tex1D(s, p, 0), tex1Dfetch(sampler1D, int4)
        // or a wrong-arity builtin compiles, and the same call from main is
        // refused (measured, t_a287040c).  libretro's gamma-management.h
        // wrappers are exactly that shape.  A visible SOURCE declaration that
        // does not fit stays C1103 everywhere (fp_reach_unreached_arity_refuse_f).
        if (!symbols_.hasVisibleSourceFunction(expr->functionName, visibleThrough_))
        {
            deferOrEmitNameError(expr->loc,
                                 "no matching function for call to '" + sig + "'" + samplerScope,
                                 std::string());
            return CgType::Error();
        }
        error(expr->loc, "no matching function for call to '" + sig + "'" + samplerScope);
        return CgType::Error();
    }

    // Link to resolved function
    expr->resolvedFunction = candidate->symbol->declaration;
    if (glslFunctionsEnabled_ && !expr->resolvedFunction &&
        glslFunctionName(expr->functionName) && !glslArgumentShape(expr->functionName, argTypes))
    {
        deferOrEmitNameError(expr->loc, "no matching GLSL scalar/vector function for '" +
                            SymbolUtils::formatFunctionSignature(expr->functionName, argTypes) + "'", std::string());
        return CgType::Error();
    }

    // An ARRAY argument takes no element conversion: an int[3] or half[3]
    // into a float[3] parameter is C1102 on the established compiler (measured, both),
    // and accepting it passed the elements over unconverted (review).
    {
        const auto& paramTypes = candidate->symbol->parameterTypes;
        for (size_t i = 0; i < argTypes.size() && i < paramTypes.size(); ++i)
        {
            const CgType& arg = argTypes[i];
            const CgType& param = paramTypes[i];
            if (arg.isArray() && param.isArray() &&
                arg.elementType().scalarKind() != param.elementType().scalarKind())
            {
                error(expr->arguments[i]->loc, "C1102: incompatible type for parameter #" +
                      std::to_string(i + 1) + " (an array argument takes no element conversion)");
                return CgType::Error();
            }
        }
    }

    // AN OMITTED out/inout ARGUMENT IS REFUSED AFTER RANKING, NOT BEFORE IT.
    //
    // Measured on the established compiler (the review's six cells; review retracted the
    // viability exclusion on them; reproduced here): a defaulted out/inout
    // parameter does NOT make its candidate non-viable.  It ranks normally and
    // ties with a plain overload of the supplied arity - `void f(float4)`
    // beside `void f(float4, out float k=.5)` called `f(t)` is C1101 in BOTH
    // declaration orders, exactly as a plain `float k=.5` second parameter is.
    // So the restriction cannot live in viability: excluding the candidate
    // there leaves `f(float4)` the unique winner and ACCEPTS four programs the
    // established compiler refuses (measured on the interim build that did exclude it).
    //
    // What the established compiler objects to is the ARGUMENT, not the arity: the
    // default expression it would substitute is not an lvalue, so it cannot
    // bind to an out parameter.  Its wording is reproduced verbatim, as the
    // two C1033 sites already do:
    //
    //     error C1111: non-lvalue actual parameter #2 cannot be out parameter ("o")
    //
    // That is a DIFFERENT refusal from C1103 "too few parameters" - a call
    // omitting an out parameter with no default fails arity above and never
    // reaches here - which is what lets the two rows tell each other apart.
    if (expr->resolvedFunction &&
        expr->resolvedFunction->kind == DeclKind::Function)
    {
        auto* resolved = static_cast<FunctionDecl*>(expr->resolvedFunction);
        if (expr->arguments.size() < resolved->parameters.size())
            omittedArguments_.emplace_back(resolved, expr->arguments.size());
        // Copy-out writes the caller's actual argument. A const parameter
        // (including a member or indexed lane) cannot be its destination,
        // even in an uncalled helper. Query the bound declaration so a
        // nested mutable shadow of that name remains writable.
        for (size_t i = 0; i < expr->arguments.size() && i < resolved->parameters.size(); ++i)
        {
            const auto& param = resolved->parameters[i];
            if (param && (param->storage == StorageQualifier::Out ||
                          param->storage == StorageQualifier::InOut) &&
                isConstLvalue(expr->arguments[i].get()))
            {
                error(expr->arguments[i]->loc,
                      "C1112: const qualified actual parameter #" + std::to_string(i + 1) +
                      " cannot be out parameter (\"" + param->name + "\")");
                return CgType::Error();
            }
            if (param && (param->storage == StorageQualifier::Out ||
                          param->storage == StorageQualifier::InOut) &&
                !isLvalue(expr->arguments[i].get()))
            {
                // m._m00 is an lvalue, but a write through it is not lowered yet.
                error(expr->arguments[i]->loc,
                      "C1111: non-lvalue actual parameter #" + std::to_string(i + 1) +
                      " cannot be out parameter (\"" + param->name + "\")");
                return CgType::Error();
            }
            // Truncation is ranked like any conversion, but an out/inout
            // parameter cannot take a wider vector: the established compiler picks the
            // candidate and then refuses it (C1113), it does not copy back
            // into the leading lanes.
            if (param && (param->storage == StorageQualifier::Out ||
                          param->storage == StorageQualifier::InOut) &&
                i < argTypes.size() && i < candidate->symbol->parameterTypes.size())
            {
                const CgType& argType = argTypes[i];
                const CgType& paramType = candidate->symbol->parameterTypes[i];
                if (argType.isVector() && !argType.isArray() && !paramType.isArray() &&
                    !paramType.isMatrix() && (paramType.isScalar() || paramType.isVector()) &&
                    argType.vectorSize() > paramType.vectorSize())
                {
                    error(expr->arguments[i]->loc,
                          "C1113: actual parameter #" + std::to_string(i + 1) +
                          " must be same type as formal out parameter (\"" + param->name + "\")");
                    return CgType::Error();
                }
                // Any other difference is C1113 there too (measured: all pairs
                // of scalar types, a width and a matrix). It compiles here, with
                // the value converted on the way in and out, until a later
                // version refuses it (docs/known-issues.md).
                const auto isNumber = [](const CgType& t) { return !t.isArray() && (t.isScalar() || t.isVector() || t.isMatrix()); };
                if (isNumber(argType) && isNumber(paramType) && !argType.equals(paramType))
                    warning(expr->arguments[i]->loc,
                            "C1113: actual parameter #" + std::to_string(i + 1) + " is " + argType.toString() +
                            ", but the formal out parameter (\"" + param->name + "\") is " + paramType.toString() +
                            "; a later version refuses this call");
            }
            else if (param && i < argTypes.size() && i < candidate->symbol->parameterTypes.size())
                warnNarrowing(argTypes[i], candidate->symbol->parameterTypes[i], expr->arguments[i]->loc);
        }
        for (size_t i = argTypes.size(); i < resolved->parameters.size(); ++i)
        {
            const auto& param = resolved->parameters[i];
            if (!param) continue;
            if (param->storage != StorageQualifier::Out &&
                param->storage != StorageQualifier::InOut)
            {
                continue;
            }
            error(expr->loc,
                  "error C1111: non-lvalue actual parameter #" +
                  std::to_string(i + 1) + " cannot be out parameter (\"" +
                  param->name + "\")");
            return CgType::Error();
        }
    }

    // modf, frexp and sincos write to arguments.  Each must be assignable and
    // have exactly the type of the chosen version's parameter (measured: a
    // half x with a float ip is fine, a float x with a half ip is not).
    if (!expr->resolvedFunction &&
        (expr->functionName == "modf" || expr->functionName == "frexp" || expr->functionName == "sincos"))
    {
        const auto& paramTypes = candidate->symbol->parameterTypes;
        for (size_t i = 1; i < argTypes.size() && i < paramTypes.size(); ++i)
        {
            const std::string actual = "actual parameter #" + std::to_string(i + 1);
            if (isConstLvalue(expr->arguments[i].get()))
                error(expr->arguments[i]->loc, "C1112: const qualified " + actual + " cannot be out parameter");
            else if (!isLvalue(expr->arguments[i].get()))
                error(expr->arguments[i]->loc, "C1111: non-lvalue " + actual + " cannot be out parameter");
            else if (!(argTypes[i] == paramTypes[i]))
                error(expr->arguments[i]->loc, "C1113: " + actual + " must be same type as formal out parameter");
            else
                continue;
            return CgType::Error();
        }
    }

    // A builtin chosen with a wider vector argument reads its leading lanes:
    // min(t.xyz, t.xy) is min(t.xyz.xy, t.xy).  The swizzle is written into the
    // call, so everything after this sees arguments of the parameter's width.
    // (A source function's argument is cut where its parameter is bound.)
    if (!expr->resolvedFunction)
    {
        bool narrows = false;
        for (size_t i = 0; i < argTypes.size() && i < candidate->symbol->parameterTypes.size(); ++i)
        {
            const CgType& arg = argTypes[i];
            const CgType& param = candidate->symbol->parameterTypes[i];
            if (!arg.isVector() || arg.isArray() || param.isArray() || param.isMatrix() ||
                !(param.isScalar() || param.isVector()) || arg.vectorSize() <= param.vectorSize())
                continue;
            const int lanes = param.isScalar() ? 1 : param.vectorSize();
            warnNarrowing(arg, param, expr->arguments[i]->loc);
            cutToLanes(expr->arguments[i], arg, lanes);
            narrows = true;
        }
        // Only such a call takes an int version for a float argument, which is
        // cut to whole numbers: clamp(float3, float3, int2) is an int2.
        for (size_t i = 0; narrows && i < argTypes.size() && i < candidate->symbol->parameterTypes.size(); ++i)
        {
            const CgType& param = candidate->symbol->parameterTypes[i];
            const auto isInt = [](ScalarKind k) { return k == ScalarKind::Int || k == ScalarKind::UInt; };
            if (!argTypes[i].isNumeric() || !param.isNumeric() || !isInt(param.scalarKind()) ||
                isInt(argTypes[i].scalarKind()))
                continue;
            const SourceLocation loc = expr->arguments[i]->loc;
            const CgType whole = argTypes[i].isScalar() ? CgType::Scalar(param.scalarKind()) : param;
            auto cast = std::make_unique<CastExpr>(loc, whole.getNode(), std::move(expr->arguments[i]));
            cast->resolvedType = whole.getNode();
            expr->arguments[i] = std::move(cast);
        }
    }

    if (!expr->resolvedFunction && expr->functionName == "tex2D" && expr->arguments.size() == 4)
        deferredVertexGradientFetches_.push_back({currentFunction_, expr->loc});
    if (!expr->resolvedFunction)
    {
        if (auto tex = lookupTypedTexture(expr->functionName); tex && tex->fpOnly)
        {
            // A default in a prototype counts only where a call uses it; the
            // IR builder refuses it there.
            if (!currentFunction_)
            {
                if (shaderInfo_.stage == ShaderStage::Vertex)
                    error(expr->loc, "error C1115: '" + expr->functionName + "' is only supported in fragment shaders");
            }
            else if (currentFunction_->body)
                deferredFpOnlyBuiltins_.push_back({currentFunction_, expr->loc, expr->functionName});
        }
    }

    // lit is a float4 in every vertex program, whichever version is taken.
    if (!expr->resolvedFunction && expr->functionName == "lit" && shaderInfo_.stage == ShaderStage::Vertex)
        return CgType::Float4();

    // A struct-returning function's type is a bare reference (baseType Struct,
    // name only, no fields); resolve it so a member access off the call finds
    // the fields (shape B: `return helper(uv).colour;`).
    return resolveType(candidate->symbol->type.getNode().get());
}

CgType SemanticAnalyzer::analyzeMemberAccessExpr(MemberAccessExpr* expr)
{
    CgType objectType = analyzeExpr(expr->object.get());

    if (objectType.isError())
    {
        return CgType::Error();
    }

    // Check for struct field access
    if (objectType.isStruct())
    {
        auto fieldType = objectType.getFieldType(expr->member);
        if (!fieldType)
        {
            error(expr->loc, "no member named '" + expr->member + "' in '" +
                  objectType.structName() + "'");
            return CgType::Error();
        }
        if (fieldType->getNode())
        {
            CgType resolved = resolveType(fieldType->getNode().get());
            if (!resolved.isError())
                return resolved;
        }
        return *fieldType;
    }

    // Check for swizzle on vector or scalar
    if (objectType.isVector() || objectType.isScalar())
    {
        validateSwizzle(expr, objectType);
        if (expr->swizzleLength > 0)
        {
            return objectType.swizzleType(expr->swizzleLength);
        }
        return CgType::Error();
    }

    // A matrix element selector: `_mRC` (zero-based) or `_RC` (one-based)
    // repeated one to four times, one form per selector.  Measured: elements
    // may repeat; an element outside the matrix is C1031; mixing the forms
    // is C1048.
    if (objectType.isMatrix() && !expr->member.empty() && expr->member[0] == '_')
    {
        const std::string& m = expr->member;
        const bool zeroBased = m.size() > 1 && m[1] == 'm';
        const size_t step = zeroBased ? 4 : 3;
        const int base = zeroBased ? 0 : 1;
        std::vector<std::pair<int, int>> picks;
        bool wellFormed = m.size() % step == 0 && m.size() / step >= 1 && m.size() / step <= 4;
        for (size_t i = 0; wellFormed && i < m.size(); i += step)
        {
            if (m[i] != '_' || (zeroBased && m[i + 1] != 'm')) { wellFormed = false; break; }
            const char r = m[i + step - 2], c = m[i + step - 1];
            if (r < '0' || r > '9' || c < '0' || c > '9') { wellFormed = false; break; }
            picks.emplace_back(r - '0' - base, c - '0' - base);
        }
        if (!wellFormed)
        {
            error(expr->loc, "C1048: invalid character '_' in swizzle \"" + m + "\"");
            return CgType::Error();
        }
        for (const auto& rc : picks)
            if (rc.first < 0 || rc.second < 0 ||
                rc.first >= objectType.matrixRows() || rc.second >= objectType.matrixCols())
            {
                error(expr->loc, "C1031: swizzle mask element not present in operand \"" + m + "\"");
                return CgType::Error();
            }
        expr->isMatrixSwizzle = true;
        expr->matrixSwizzle = picks;
        return picks.size() == 1 ? CgType::Scalar(objectType.scalarKind())
                                 : CgType::Vec(objectType.scalarKind(), static_cast<int>(picks.size()));
    }

    error(expr->loc, "member reference base type '" + objectType.toString() +
          "' is not a structure or vector");
    return CgType::Error();
}

CgType SemanticAnalyzer::analyzeIndexExpr(IndexExpr* expr)
{
    CgType arrayType = analyzeExpr(expr->array.get());
    CgType indexType = analyzeExpr(expr->index.get());

    if (arrayType.isError() || indexType.isError())
    {
        return CgType::Error();
    }

    // An integral index, or a FLOATING one: the established compiler accepts a
    // float or half index with int() semantics - a constant truncates
    // toward zero (u[1.7] is u[1], u[-0.5] is u[0], u[4.0] on four
    // elements is C1068), and a run-time float index is the same address
    // register load as u[int(idx)] (float-array-index-conversion).  The builder inserts the
    // truncation; the constant evaluator applies it.
    if (!indexType.isIntegral() && !indexType.isFloatingPoint())
    {
        error(expr->index->loc, "array index must have integral type");
        return CgType::Error();
    }

    std::optional<int64_t> constantIndex = constantIntegerIndex(expr->index.get());

    // Check array/vector indexing
    if (arrayType.isArray())
    {
        return arrayType.elementType();
    }
    else if (arrayType.isVector())
    {
        if (!constantIndexInRange(arrayType.vectorSize(), constantIndex))
        {
            error(expr->index->loc, "array index out of bounds for type '" +
                  arrayType.toString() + "'");
            return CgType::Error();
        }
        // Indexing a vector returns a scalar
        return CgType::Scalar(arrayType.scalarKind());
    }
    else if (arrayType.isMatrix())
    {
        // Indexing a matrix returns a column vector
        // M[i] is a ROW: a vector as wide as the matrix has COLUMNS.  Rows
        // and columns only coincide for square matrices (rectangular-matrices).
        return CgType::Vec(arrayType.scalarKind(), arrayType.matrixCols());
    }

    error(expr->array->loc, "subscripted value is not an array, vector, or matrix");
    return CgType::Error();
}

CgType SemanticAnalyzer::analyzeTernaryExpr(TernaryExpr* expr)
{
    // A vector condition selects per lane (Cg ?: is component-wise).  The
    // established compiler takes a bool or numeric vector condition of width N only
    // when the arms' common type is an N-wide vector; two scalar arms or a
    // width mismatch are refused.  if/while conditions stay scalar.
    int condWidth = 1;
    if (expr->condition)
    {
        CgType condType = analyzeExpr(expr->condition.get());
        if (condType.isError()) return CgType::Error();
        if (condType.isVector() && condType.isNumeric())  // isNumeric() includes bool
            condWidth = condType.vectorSize();
        else if (!condType.isScalar())
        {
            error(expr->condition->loc, "condition must be a scalar expression");
            return CgType::Error();
        }
    }

    CgType thenType = analyzeExpr(expr->thenExpr.get());
    CgType elseType = analyzeExpr(expr->elseExpr.get());

    if (thenType.isError() || elseType.isError())
    {
        return CgType::Error();
    }

    takeTypeOf(thenType, expr->elseExpr, elseType, true);
    takeTypeOf(elseType, expr->thenExpr, thenType, true);

    auto commonType = TypeOperations::commonType(thenType, elseType);
    if (!commonType)
    {
        error(expr->loc, "incompatible operand types in conditional expression ('" +
              thenType.toString() + "' and '" + elseType.toString() + "')");
        return CgType::Error();
    }

    if (condWidth > 1 && !(commonType->isVector() && commonType->vectorSize() == condWidth))
    {
        error(expr->loc, "a " + std::to_string(condWidth) +
              "-component condition needs " + std::to_string(condWidth) +
              "-component operands in a conditional expression (got '" + commonType->toString() + "')");
        return CgType::Error();
    }

    return *commonType;
}

bool SemanticAnalyzer::checkOptionalTypeUse(const TypeNode* type, const SourceLocation& loc)
{
    while (type && type->baseType == BaseType::Array) type = type->elementType.get();
    if (!type || type->optionalTypeName.empty()) return true;
    // Source-order parser bindings handle ordinary shadowing. Pass 1 also
    // knows late file-scope values: never reinterpret one as an optional cast.
    const auto* named = symbols_.lookup(type->optionalTypeName);
    if ((named && named->kind != SymbolKind::Function && named->kind != SymbolKind::Builtin) ||
        symbols_.hasVisibleSourceFunction(type->optionalTypeName, visibleThrough_))
    {
        error(loc, "source binding hides optional type name '" + type->optionalTypeName + "'");
        return false;
    }
    return true;
}

CgType SemanticAnalyzer::analyzeCastExpr(CastExpr* expr)
{
    if (!checkOptionalTypeUse(expr->targetType.get(), expr->loc)) return CgType::Error();
    CgType targetType = resolveType(expr->targetType.get());
    CgType operandType = analyzeExpr(expr->operand.get());

    if (targetType.isError() || operandType.isError())
    {
        return CgType::Error();
    }

    // A STRUCT FILL'S SOURCE KIND IS BOUNDED LIKE ITS LEAVES, and this check
    // has to sit OUTSIDE the conversion fallback below: a struct whose leaves
    // are all admitted answers TRUE from canExplicitlyConvert, so anything
    // placed in that fallback is skipped for exactly the shapes it is meant
    // to judge (review).  A fixed, narrow-integer or UNSIGNED source carries
    // its own conversion - the established compiler reads (S)((fixed)3.0) as
    // 1.9990234375, (S)((short)65537) as 1, and an unsigned 2147483648 into a
    // signed leaf as -2147483648 - and this fill would write it through.
    // Those scalar casts are already wrong outside any struct, so the repair
    // is on their own card; what this refuses is EXPOSING them through a new
    // acceptance.
    if (targetType.isStruct() && operandType.isNumeric())
    {
        const ScalarKind kind = operandType.scalarKind();
        if (kind != ScalarKind::Float && kind != ScalarKind::Half &&
            kind != ScalarKind::Int)
        {
            error(expr->loc, "cannot cast from '" + operandType.toString() +
                  "' to '" + targetType.toString() + "'");
            return CgType::Error();
        }
    }

    // A SCALAR CAST TO A STRUCT fills every leaf - `OUT o = (OUT)0;`.  The
    // type rules answer it for a flat struct, but a NESTED field's TypeNode
    // may carry only the struct's name, and resolving that needs the symbol
    // table, which lives here rather than in types.cpp.
    if (!operandType.isExplicitlyConvertibleTo(targetType) &&
        operandType.isNumeric() && targetType.isStruct())
    {
        std::function<bool(const CgType&, int)> leavesAreNumeric =
            [&](const CgType& type, int depth) -> bool {
            if (depth > 8) return false;
            const auto& fields = type.structFields();
            if (fields.empty()) return false;
            for (const auto& field : fields)
            {
                if (!field.type) return false;
                const CgType resolved = resolveType(field.type.get());
                if (resolved.isError()) return false;
                if (resolved.isStruct())
                {
                    if (!leavesAreNumeric(resolved, depth + 1)) return false;
                    continue;
                }
                if (resolved.isArray()) return false;
                if (resolved.isMatrix()) return false;
                // Matrix leaves are refused with the rest of the boundary -
                // the fill converted through the matrix's base type rather
                // than its element type (review).
                if (!resolved.isNumeric() && !resolved.isVector())
                    return false;
                // Only the leaf types the fill can convert - see the same
                // switch in types.cpp: bool, fixed and the narrow integers
                // each need their own conversion and are refused by name
                // rather than written through unchanged.
                switch (resolved.scalarKind())
                {
                case ScalarKind::Float:
                case ScalarKind::Half:
                case ScalarKind::Int:
                    break;
                default:
                    // UInt too: `(S)(-1)` into an unsigned leaf emitted -1
                    // where the established compiler wraps (review).  The signedness
                    // conversion is as missing as bool's truth test.
                    return false;
                }
            }
            return true;
        };
        if (leavesAreNumeric(targetType, 0))
            return targetType;
    }

    if (!operandType.isExplicitlyConvertibleTo(targetType))
    {
        error(expr->loc, "cannot cast from '" + operandType.toString() +
              "' to '" + targetType.toString() + "'");
        return CgType::Error();
    }

    return targetType;
}

CgType SemanticAnalyzer::analyzeConstructorExpr(ConstructorExpr* expr)
{
    // Braces inherit the declaration/field type resolved earlier; they do not
    // look up a type spelling at the initializer's point of declaration.
    if (!expr->bracedInitializer && !checkOptionalTypeUse(expr->constructedType.get(), expr->loc))
        return CgType::Error();
    if (!expr->constructedType)
    {
        error(expr->loc, "nested braces require a struct field context (local-struct-initializer)");
        return CgType::Error();
    }
    // `float[](...)` has no extent of its own: it takes the argument count,
    // before the type is resolved (an extent of 0 is not an array type).
    if (expr->constructedType && expr->constructedType->baseType == BaseType::Array &&
        expr->constructedType->arraySize == 0)
        expr->constructedType->arraySize = static_cast<int>(expr->arguments.size());
    CgType constructedType = resolveType(expr->constructedType.get());

    if (constructedType.isError())
    {
        return CgType::Error();
    }

    // Struct initializers supply one argument per field, with exact aggregate
    // shape. Unlike ordinary assignment, a scalar does not splat and a vector
    // does not narrow here (measured against the established compiler).
    if (constructedType.isStruct())
    {
        const auto& fields = constructedType.structFields();
        if (!currentFunction_)
        {
            error(expr->loc, "file-scope struct constructors are not supported (local-struct-initializer)");
            return CgType::Error();
        }
        if (expr->arguments.size() != fields.size())
        {
            error(expr->loc, "struct initializer requires one argument per field (local-struct-initializer)");
            return CgType::Error();
        }
        bool failed = false;
        for (size_t i = 0; i < fields.size(); ++i)
        {
            const CgType fieldType = resolveType(fields[i].type.get());
            auto* arg = expr->arguments[i].get();
            const CgType elementType = fieldType.isArray() ? fieldType.elementType() : fieldType;
            if (fieldType.isSampler() || elementType.isSampler() || elementType.isArray() ||
                (fieldType.isArray() && !elementType.isNumeric()))
            {
                error(expr->loc, "array or sampler struct initializer field is not supported (local-struct-initializer)");
                failed = true;
                continue;
            }
            if (arg && arg->kind == ExprKind::Constructor)
            {
                auto* nested = static_cast<ConstructorExpr*>(arg);
                if (nested->bracedInitializer && !nested->constructedType)
                    nested->constructedType = std::make_shared<TypeNode>(*fields[i].type);
            }
            const CgType argType = analyzeExpr(arg);
            if (argType.isError()) { failed = true; continue; }
            const bool sameStruct = fieldType.isStruct() && argType.isStruct() &&
                                    fieldType.structName() == argType.structName();
            const bool sameNumericShape = fieldType.isNumeric() && argType.isNumeric() &&
                !fieldType.isArray() && !argType.isArray() &&
                fieldType.vectorSize() == argType.vectorSize() &&
                fieldType.matrixRows() == argType.matrixRows() &&
                fieldType.matrixCols() == argType.matrixCols();
            const bool sameArray = fieldType.isArray() && argType.isArray() &&
                fieldType.arraySize() == argType.arraySize() && argType.elementType().isNumeric() &&
                !argType.elementType().isArray() && fieldType.elementType().scalarKind() == argType.elementType().scalarKind() &&
                elementType.vectorSize() == argType.elementType().vectorSize() &&
                elementType.matrixRows() == argType.elementType().matrixRows() &&
                elementType.matrixCols() == argType.elementType().matrixCols();
            if (!sameStruct && !sameNumericShape && !sameArray)
            {
                error(arg->loc, "unsupported or mismatched struct field '" + fields[i].name +
                      "' (local-struct-initializer)");
                failed = true;
            }
        }
        return failed ? CgType::Error() : constructedType;
    }

    // A local array of structs: one struct for each element.
    if (constructedType.isArray() && constructedType.elementType().isStruct() && currentFunction_)
    {
        const CgType element = constructedType.elementType();
        bool failed = static_cast<int>(expr->arguments.size()) != constructedType.arraySize();
        if (failed)
            error(expr->loc, "an array of structs needs an initializer for each of its " +
                  std::to_string(constructedType.arraySize()) + " elements (local-struct-initializer)");
        for (size_t i = 0; i < expr->arguments.size() && !failed; ++i)
        {
            auto* arg = expr->arguments[i].get();
            if (arg->kind == ExprKind::Constructor)
            {
                auto* nested = static_cast<ConstructorExpr*>(arg);
                if (nested->bracedInitializer && !nested->constructedType)
                    nested->constructedType = std::make_shared<TypeNode>(*element.getNode());
            }
            const CgType argType = analyzeExpr(arg);
            failed = argType.isError();
            if (!failed && (!argType.isStruct() || argType.structName() != element.structName()))
            {
                error(arg->loc, "an element of an array of structs needs a value of that struct "
                                "(local-struct-initializer)");
                failed = true;
            }
        }
        return failed ? CgType::Error() : constructedType;
    }

    // Analyze all arguments
    int totalComponents = 0;
    bool hasError = false;
    CgType singleArgType;
    std::vector<CgType> argTypes;

    for (auto& arg : expr->arguments)
    {
        // The parser leaves inner brace lists untyped. Their type comes from
        // the destination array element or matrix row, not from a numeric
        // constructor spelling in the source. Preserve the grouping: unlike
        // an explicit constructor, {x} must not splat and {xyzw} must not
        // narrow to fill a float2 element.
        ConstructorExpr* nested = arg->kind == ExprKind::Constructor
            ? static_cast<ConstructorExpr*>(arg.get()) : nullptr;
        const bool contextualBrace = nested && nested->bracedInitializer;
        if (contextualBrace)
        {
            CgType context = CgType::Error();
            if (constructedType.isArray())
                context = constructedType.elementType();
            else if (constructedType.isMatrix())
                context = CgType::Vec(constructedType.scalarKind(), constructedType.matrixCols());
            if (!context.isVector() && !context.isMatrix() && !context.isArray())
            {
                error(arg->loc, "nested braces require a numeric vector element or matrix row (aggregate-brace-initializer)");
                hasError = true;
                continue;
            }
            if (!nested->constructedType)
                nested->constructedType = std::make_shared<TypeNode>(*context.getNode());
        }
        CgType argType = analyzeExpr(arg.get());
        argTypes.push_back(argType);
        if (argType.isError())
        {
            hasError = true;
            continue;
        }

        // A row of an array of arrays: counted like an array of its own.
        if (contextualBrace && argType.isArray()) continue;

        if (contextualBrace)
        {
            int components = 0;
            for (const auto& part : nested->arguments)
                components += CgType(part->resolvedType).componentCount();
            if (components != argType.componentCount())
            {
                error(arg->loc, "nested brace initializer requires exactly " +
                      std::to_string(argType.componentCount()) + " components, but " +
                      std::to_string(components) + " were provided (aggregate-brace-initializer)");
                hasError = true;
            }
        }

        if (!argType.isNumeric())
        {
            error(arg->loc, "constructor argument must be numeric type");
            hasError = true;
            continue;
        }

        if (expr->arguments.size() == 1)
        {
            singleArgType = argType;
        }

        totalComponents += argType.componentCount();
    }

    if (hasError) return CgType::Error();

    // An ARRAY constructor - `float[](0.0, 1.0, ...)`, `float[5](...)` - or a
    // brace list for an array: one argument per element, each convertible
    // to the element type; an empty extent takes the argument count
    // (measured: libretro gb-pass-2's float offsets[5] = float[](...)).
    if (constructedType.isArray())
    {
        const CgType element = constructedType.elementType();
        const int declared = constructedType.arraySize();
        const int count = static_cast<int>(argTypes.size());
        // An array of arrays has either one brace list for each row or one
        // flat list for all of it (measured; a mixture is C1060).
        if (element.isArray())
        {
            int rows = 0, lanes = 0, needed = declared;
            for (const auto& a : argTypes)
            {
                if (a.isArray()) ++rows;
                else lanes += a.isMatrix() ? 0 : a.componentCount();
            }
            CgType leaf = element;
            for (; leaf.isArray(); leaf = leaf.elementType()) needed *= leaf.arraySize();
            // One value for each element: each has the width of an element.
            // `{float3(1,2,3), 4, ...}` for float2 is not a list of lanes.
            if (rows == 0 && count == needed)
                for (size_t k = 0; k < argTypes.size(); ++k)
                    if (argTypes[k].componentCount() != leaf.componentCount())
                    {
                        error(expr->arguments[k]->loc, "array constructor element " + std::to_string(k) +
                              " does not have the width of the element type (aggregate-brace-initializer)");
                        return CgType::Error();
                    }
            needed *= leaf.componentCount();
            if (leaf.isStruct() || (rows != 0 && rows != count))
            {
                error(expr->loc, "incompatible types in the initializer of an array of arrays "
                                 "(aggregate-brace-initializer)");
                return CgType::Error();
            }
            if (rows != 0 ? (declared > 0 && rows != declared) : (declared == 0 || lanes != needed))
            {
                error(expr->loc, "the initializer of an array of arrays has " +
                      (rows != 0 ? std::to_string(rows) + " rows for " + std::to_string(declared)
                                 : std::to_string(lanes) + " components for " + std::to_string(needed)) +
                      " (aggregate-brace-initializer)");
                return CgType::Error();
            }
            if (declared == 0) expr->constructedType->arraySize = count;
            return CgType::Array(element, rows != 0 ? rows : declared);
        }
        // A FLATTENED list fills the elements lane by lane: `const float2
        // o[4] = {x0, y0, x1, y1, ...}` and mixes like `{float2(1,2), 3, 4}`
        // (measured: accepted with warning C1058; ogre HeatVision, mudlord
        // blur).  Only numeric scalar/vector arguments, and their lanes
        // must exactly fill the declared elements.
        if (declared > 0 && declared != count && element.isNumeric() &&
            !element.isArray() && !element.isStruct() && !element.isMatrix())
        {
            int lanes = 0;
            bool flat = true;
            for (const auto& a : argTypes)
            {
                if (!a.isNumeric() || a.isArray() || a.isMatrix() || a.isStruct()) { flat = false; break; }
                lanes += a.componentCount();
            }
            if (flat && lanes == declared * element.componentCount())
                return CgType::Array(element, declared);
        }
        if (declared > 0 && declared != count)
        {
            error(expr->loc, "array constructor has " + std::to_string(count) +
                  " elements for an array of " + std::to_string(declared));
            return CgType::Error();
        }
        for (size_t k = 0; k < argTypes.size(); ++k)
        {
            if (!(argTypes[k] == element) && !argTypes[k].isImplicitlyConvertibleTo(element))
            {
                error(expr->arguments[k]->loc, "array constructor element " + std::to_string(k) +
                      " does not convert to the element type");
                return CgType::Error();
            }
        }
        if (declared == 0 && expr->constructedType)
            expr->constructedType->arraySize = count;   // `float[](...)` takes its length here
        return CgType::Array(element, count);
    }

    // Check component count.  A brace list initialising an ARRAY constructs
    // arraySize elements of the element type: `static const float2 taps[2] =
    // { float2(1,2), float2(3,4) }` needs 4 components, not 2, and the
    // established compiler accepts the constructor, nested and flat spellings
    // byte-identically (aggregate-constructor-component-count, measured; nested braces are still the
    // parser's gap).
    int requiredComponents = constructedType.componentCount();
    if (constructedType.isArray())
        requiredComponents = constructedType.elementType().componentCount() * constructedType.arraySize();

    // Single-argument constructors in Cg are casts: narrowing is accepted,
    // widening is refused with "error C1033: cast not allowed" (narrowing-aggregate-casts).
    bool allowSingleArg = false;
    if (expr->arguments.size() == 1 && !singleArgType.isError())
    {
        if (totalComponents == 1)
        {
            allowSingleArg = true;
        }
        else if (singleArgType.isVector() && (constructedType.isVector() || constructedType.isScalar()) &&
                 singleArgType.vectorSize() >= constructedType.vectorSize())
        {
            allowSingleArg = true;
        }
        else if (singleArgType.isMatrix() && constructedType.isMatrix() &&
                 singleArgType.matrixRows() >= constructedType.matrixRows() &&
                 singleArgType.matrixCols() >= constructedType.matrixCols())
        {
            allowSingleArg = true;
        }
        else if ((singleArgType.isVector() && constructedType.isVector() &&
                  singleArgType.vectorSize() < constructedType.vectorSize()) ||
                 (singleArgType.isMatrix() && constructedType.isMatrix() &&
                  (singleArgType.matrixRows() < constructedType.matrixRows() ||
                   singleArgType.matrixCols() < constructedType.matrixCols())))
        {
            error(expr->loc, "error C1033: cast not allowed");
            return CgType::Error();
        }
    }

    // A matrix constructor packs its arguments ROW-MAJOR, and a VECTOR
    // argument may not straddle a row boundary.  Measured on the established compiler
    // (2026-09-15, rectangular-matrices, probes m1-m11): float2x2(float2, s, s),
    // float2x2(s, s, float2), float3x3(float3, s, s, s, float3),
    // float3x4(float2, float2, float4, float4) and float4x4(eight float2) all
    // ACCEPT; float2x2(s, float2, s), float4x3(float2, float2, ...) and
    // float3x4(float3, float4, ...) are C5204, as are float3x4(f3,f3,f3,f3) and
    // float4x3(f4,f4,f4).  Mixed spellings are common in the SDK's static
    // const globals, so the rule is the cursor, not "one vector per row".
    if (constructedType.isMatrix() && expr->arguments.size() > 1)
    {
        const int cols = constructedType.matrixCols();
        int cursor = 0;
        for (const CgType& argType : argTypes)
        {
            const int width = argType.isVector() ? argType.vectorSize() : 1;
            if (width > 1 && (cursor % cols) + width > cols)
            {
                error(expr->loc, "error C5204: expression cannot be used to construct a " +
                      std::to_string(constructedType.matrixRows()) + "x" +
                      std::to_string(cols) + " matrix: a " + std::to_string(width) +
                      "-wide argument at component " + std::to_string(cursor) +
                      " would straddle a row of " + std::to_string(cols));
                return CgType::Error();
            }
            cursor += width;
        }
    }

    // Allow single scalar to broadcast, single narrowing, exact match, or any count for struct
    if (totalComponents != requiredComponents &&
        !allowSingleArg &&
        !constructedType.isStruct())
    {
        error(expr->loc, "constructor requires " + std::to_string(requiredComponents) +
              " components, but " + std::to_string(totalComponents) + " were provided");
        return CgType::Error();
    }

    return constructedType;
}

CgType SemanticAnalyzer::analyzeSizeofExpr(SizeofExpr* expr)
{
    // sizeof always returns int
    if (std::holds_alternative<std::shared_ptr<TypeNode>>(expr->operand))
    {
        CgType type = resolveType(std::get<std::shared_ptr<TypeNode>>(expr->operand).get());
        if (type.isError())
        {
            error(expr->loc, "sizeof applied to unknown type");
        }
    }
    else
    {
        analyzeExpr(std::get<std::unique_ptr<ExprNode>>(expr->operand).get());
    }

    return CgType::Int();
}

// ============================================================================
// Helper Methods
// ============================================================================

CgType SemanticAnalyzer::resolveType(TypeNode* typeNode) const
{
    if (!typeNode) return CgType::Error();

    // Check for struct types
    if (typeNode->baseType == BaseType::Struct && !typeNode->structName.empty())
    {
        auto type = symbols_.lookupType(typeNode->structName);
        if (!type)
        {
            return CgType::Error();
        }
        return *type;
    }

    // An array of structs (`uniform TexUnit u[8]; u[i].matrix`): the parser's
    // element node names the struct but carries no fields, so resolve the
    // element too, or every member access on an element is refused.
    if (typeNode->arraySize > 0 && typeNode->elementType)
    {
        CgType element = resolveType(typeNode->elementType.get());
        if (element.isError())
            return CgType::Error();
        auto copy = std::make_shared<TypeNode>(*typeNode);
        copy->elementType = element.getNode();
        return CgType(copy);
    }

    return CgType(std::make_shared<TypeNode>(*typeNode));
}

// A numeric VECTOR stored into a numeric SCALAR - by a declaration's
// initialiser, an assignment (compound included: a op= v is a op v.x) or a
// return - keeps lane x, converted to the scalar's type.
// Measured on the established compiler (C7011 warning, accepted): float a = t.xyz is
// t.x, a = t.yz is t.y, half a = t.zw is t.z, int a = t.xy truncates t.x.
// libretro's ddt-waterpaint / 2xbr / oldtv and ogre HeatVision rely on it.
// Function ARGUMENTS are not widened by this (overload resolution).
bool SemanticAnalyzer::allowsScalarNarrowing(const CgType& target, const CgType& value) const
{
    return !target.isError() && !value.isError() &&
           target.isScalar() && value.isVector() &&
           target.isNumeric() && value.isNumeric();
}

bool SemanticAnalyzer::checkAssignment(const CgType& target, const CgType& value,
                                        const SourceLocation& loc)
{
    if (target.isError() || value.isError())
    {
        return false;
    }

    // Cg permits implicit vector narrowing on assignment, truncating
    // from the left (float4 -> float2 keeps xy).  Keep this local to
    // assignment checking so overload resolution and arithmetic do not
    // gain silent narrowing.
    if (target.isVector() && value.isVector() &&
        target.isNumeric() && value.isNumeric() &&
        value.vectorSize() > target.vectorSize())
    {
        return true;
    }

    if (!value.isAssignableTo(target))
    {
        error(loc, "cannot assign '" + value.toString() + "' to '" + target.toString() + "'");
        return false;
    }

    return true;
}

bool SemanticAnalyzer::checkCondition(ExprNode* expr)
{
    if (!expr) return false;

    CgType condType = analyzeExpr(expr);
    if (condType.isError()) return false;

    // Condition should be scalar (any numeric type is ok in Cg)
    if (!condType.isScalar())
    {
        error(expr->loc, "condition must be a scalar expression");
        return false;
    }

    return true;
}

bool SemanticAnalyzer::isConstLvalue(ExprNode* expr)
{
    if (!expr) return false;
    switch (expr->kind)
    {
    case ExprKind::Identifier:
    {
        const auto* id = static_cast<IdentifierExpr*>(expr);
        const Symbol* sym = symbols_.lookup(id->name);
        return sym && sym->isConst;
    }
    case ExprKind::MemberAccess:
        return isConstLvalue(static_cast<MemberAccessExpr*>(expr)->object.get());
    case ExprKind::Index:
        return isConstLvalue(static_cast<IndexExpr*>(expr)->array.get());
    default:
        return false;
    }
}

bool SemanticAnalyzer::isLvalue(ExprNode* expr)
{
    if (!expr) return false;

    switch (expr->kind)
    {
    case ExprKind::Identifier:
        {
            IdentifierExpr* id = static_cast<IdentifierExpr*>(expr);
            Symbol* sym = symbols_.lookup(id->name);
            if (sym && sym->isConst)
            {
                return false;  // const variables are not assignable
            }
            return true;
        }
    case ExprKind::MemberAccess:
        {
            MemberAccessExpr* ma = static_cast<MemberAccessExpr*>(expr);
            if (ma->isMatrixSwizzle)
                for (size_t i = 0; i < ma->matrixSwizzle.size(); ++i)
                    for (size_t k = 0; k < i; ++k)
                        if (ma->matrixSwizzle[k] == ma->matrixSwizzle[i]) return false;
            if (repeatsComponent(ma)) return false;
            return isLvalue(ma->object.get());
        }
    case ExprKind::Index:
        {
            IndexExpr* idx = static_cast<IndexExpr*>(expr);
            return isLvalue(idx->array.get());
        }
    case ExprKind::Unary:
        {
            UnaryExpr* unary = static_cast<UnaryExpr*>(expr);
            // Dereference would be an lvalue, but Cg doesn't have pointers
            return false;
        }
    default:
        return false;
    }
}

void SemanticAnalyzer::validateSwizzle(MemberAccessExpr* expr, const CgType& objectType)
{
    int maxComponents = objectType.vectorSize();
    if (maxComponents == 1) maxComponents = 1;  // Scalar has 1 component

    // The established compiler refuses ANY uppercase letter among the
    // swizzle alphabet (XYZW/RGBA/STPQ), in both read and write positions,
    // with C1048 naming the FIRST offending letter and the swizzle exactly as
    // written:  invalid character 'X' in swizzle "XYZ"
    // A mixed spelling like "xYxx" is refused on its first uppercase ('Y');
    // lowercase xyz/rgb/stp all compile.  Reported here at the semantic layer,
    // not downstream at IR reconstruction where it used to surface by accident.
    for (char c : expr->member)
    {
        if (c == 'X' || c == 'Y' || c == 'Z' || c == 'W' ||
            c == 'R' || c == 'G' || c == 'B' || c == 'A' ||
            c == 'S' || c == 'T' || c == 'P' || c == 'Q')
        {
            error(expr->loc, std::string("invalid character '") + c +
                  "' in swizzle \"" + expr->member + "\"");
            expr->swizzleLength = 0;
            return;
        }
    }

    if (!SemanticUtils::isValidSwizzle(expr->member, maxComponents))
    {
        error(expr->loc, "invalid swizzle '" + expr->member +
              "' for type '" + objectType.toString() + "'");
        expr->swizzleLength = 0;
        return;
    }

    if (!SemanticUtils::parseSwizzle(expr->member, expr->swizzleIndices, expr->swizzleLength))
    {
        error(expr->loc, "invalid swizzle pattern '" + expr->member + "'");
        expr->swizzleLength = 0;
        return;
    }

    expr->isSwizzle = true;
}

// ============================================================================
// Shader Validation
// ============================================================================

void SemanticAnalyzer::validateShader()
{
    validateEntryPoint();

    // Held C1008-class findings, now that the entry is known and the call
    // graph is fully resolved.  Before checkNonEntrySemantics only so that a
    // name error inside a function reads before that function's semantic
    // error, which is the established compiler's order.
    emitDeferredNameFindings();
    emitDeferredNarrowings();
    emitDeferredDiscardFindings();

    checkNonEntrySemantics();

    if (!shaderInfo_.entryPoint)   // validateEntryPoint already reported it
        return;

    if (shaderInfo_.stage == ShaderStage::Vertex)
    {
        validateVertexShader();
    }
    else
    {
        validateFragmentShader();
    }
}

// A function REACHED FROM THE SELECTED ENTRY may not carry a RETURN semantic
// (prototype-default-merging).  MEASURED, because the diagnostic's own text is wrong about its
// rule - it says "semantics not allowed on functions other than the entry
// function", and the established compiler accepts two shapes that sentence forbids:
//
//   called helper, RETURN semantic                    REFUSE  C5122
//   called helper, RETURN + PARAMETER semantics       REFUSE  C5122
//   called helper, PARAMETER semantic only            ACCEPT
//   declared but never called, full semantics         ACCEPT
//   called only by a function the entry never calls   ACCEPT
//   transitively reachable through an intermediate    REFUSE  C5122
//   called only inside `if (false) ...`               REFUSE  C5122
//   called from a default-argument expression         ACCEPT
//
// So the rule is transitive reachability from the SELECTED entry, over the
// SYNTACTIC call graph, WITHOUT branch pruning - and default-argument
// expressions do not create edges.  Two consequences for the implementation:
//
//  - it cannot reuse a reachability pass that runs after constant folding.
//    The `if (false)` row is REFUSED by the established compiler, so the edge has to be
//    seen in the AST before anything prunes it.  ir_passes' m_reachableBlocks
//    is a different notion entirely: basic blocks within one function.
//  - it must walk EVERY container.  A missed node kind under-approximates
//    reachability, and under-approximating means ACCEPTING a program the
//    established compiler refuses - this check's own defect, reintroduced by its fix and
//    invisible to any fixture that happens to use a handled kind.  The
//    switches below therefore carry NO `default:` label, so an enum addition
//    is a compiler warning rather than a silent hole, and twelve container
//    fixtures cover it behaviourally.
// THE ONE REACHABILITY WALK.  Transitive and syntactic from the selected
// entry, with no branch pruning - a call inside `if (false)` still reaches,
// measured on the established compiler (prototype-default-merging, and again for the C1008 class here).
// It runs AFTER pass 2 so CallExpr::resolvedFunction is fully populated;
// deciding reachability from a partly-resolved graph would under-approximate
// the reached set, and under-approximating means SUPPRESSING a diagnostic the
// established compiler emits (review).
std::unordered_set<const FunctionDecl*> SemanticAnalyzer::reachedFunctions() const
{
    std::unordered_set<const FunctionDecl*> reached;
    FunctionDecl* entry = shaderInfo_.entryPoint;
    if (!entry) return reached;

    // The reached set holds the FIRST declaration of each function, because
    // that is the one the established compiler judges and the one a call resolves to.
    std::vector<FunctionDecl*> work;
    auto seed = [&](FunctionDecl* fn)
    {
        if (!fn) return;
        FunctionDecl* first = firstDeclarationOf(fn);
        if (!first) first = fn;
        if (reached.insert(first).second) work.push_back(first);
    };

    seed(entry);

    // A FILE-SCOPE INITIALISER IS A ROOT TOO.  `static float g = f(0.25);`
    // reaches f's body even though the entry never mentions f, and the
    // established compiler name-checks it there: that program is C1008 when f's body has
    // an undeclared name, where rooting only at the entry dropped the finding
    // AND skipped lowering f (review).
    //
    // C5122 SHARES THIS ROOT SET - measured, not assumed, because widening a
    // separately-measured graph on a hunch is how the prototype hole got into
    // prototype-default-merging.  A helper carrying a return semantic and called ONLY from a
    // static initialiser is refused C5122 by the established compiler, while the same
    // helper never called at all is accepted.  So one walk serves both.
    for (VarDecl* global : allGlobalVars_)
    {
        if (!global || !global->initializer) continue;
        std::vector<FunctionDecl*> callees;
        collectCallEdges(global->initializer.get(), callees);
        for (FunctionDecl* callee : callees) seed(callee);
    }

    while (!work.empty())
    {
        FunctionDecl* fn = work.back();
        work.pop_back();

        // WALK THE DEFINITION'S BODY, not this declaration's.  A call resolves
        // to the first declaration, which is usually a bodyless prototype;
        // stopping there under-approximates reachability.
        FunctionDecl* def = definitionOf(fn);
        if (!def || !def->body) continue;

        std::vector<FunctionDecl*> callees;
        collectCallEdges(def->body.get(), callees);
        for (FunctionDecl* callee : callees) seed(callee);
    }
    return reached;
}

// A NAME THE UNIT DOES NOT DECLARE AT THIS POINT.  The established compiler reports this
// class - C1008, covering an undeclared identifier, an undeclared function and
// a forward call - ONLY inside functions reachable from the selected entry.
// Measured, helper never called from main:
//
//     undeclared identifier / function / forward call   established ACCEPTS
//     a type error (C1056) / a wrong arity (C1103)      established REFUSES
//
// so the body IS analysed and only this class is gated.  Outside a function
// body there is nothing to be unreachable: a file-scope initialiser and an
// entry-parameter default are checked unconditionally, which the established compiler
// agrees with (it refuses a later name in both, C1002).
void SemanticAnalyzer::deferOrEmitNameError(const SourceLocation& loc,
                                            const std::string& message,
                                            const std::string& name)
{
    // Remember it against THIS scope instance: if the same scope later
    // declares the name, the established compiler calls that C1002 and refuses
    // regardless of reachability, so the deferral must not swallow it.
    if (!name.empty()) symbols_.noteUnresolvedUse(name);

    if (!currentFunction_)
    {
        error(loc, message);
        return;
    }
    deferredNameFindings_.push_back({currentFunction_, loc, message});
}

void SemanticAnalyzer::emitDeferredNameFindings()
{
    if (deferredNameFindings_.empty()) return;

    // No entry means validateEntryPoint has already refused; emitting every
    // held finding there would bury that diagnostic under a cascade.
    if (!shaderInfo_.entryPoint)
    {
        deferredNameFindings_.clear();
        return;
    }

    std::unordered_set<const FunctionDecl*> reached = reachedFunctions();
    for (const DeferredNameFinding& finding : deferredNameFindings_)
    {
        FunctionDecl* first = firstDeclarationOf(finding.function);
        if (!first) first = finding.function;
        if (reached.find(first) == reached.end()) continue;
        error(finding.loc, finding.message);
    }
    deferredNameFindings_.clear();
}

bool SemanticAnalyzer::isLongerVector(const CgType& from, const CgType& to)
{
    return !from.isError() && !to.isError() && from.isVector() && !from.isArray() && !to.isArray() &&
           !to.isMatrix() && (to.isScalar() || to.isVector()) && from.isNumeric() && to.isNumeric() &&
           from.vectorSize() > (to.isScalar() ? 1 : to.vectorSize());
}

void SemanticAnalyzer::warnNarrowing(const CgType& from, const CgType& to, const SourceLocation& loc)
{
    if (isLongerVector(from, to))
        deferredNarrowings_.push_back({currentFunction_, loc, "C7011: implicit cast from \"" + from.toString() +
                                                              "\" to \"" + to.toString() + "\"", prototypeParam_});
}

void SemanticAnalyzer::cutToLanes(std::unique_ptr<ExprNode>& expr, const CgType& type, int lanes)
{
    const SourceLocation loc = expr->loc;
    auto leading = std::make_unique<MemberAccessExpr>(loc, std::move(expr), std::string("xyzw").substr(0, lanes));
    leading->isSwizzle = true;
    leading->swizzleLength = lanes;
    for (int lane = 0; lane < lanes; ++lane) leading->swizzleIndices[lane] = lane;
    leading->resolvedType = type.swizzleType(lanes).getNode();
    expr = std::move(leading);
}

// Only for functions the entry reaches.  The established compiler also warns
// in unused functions for initialisers, assignments, binary operators and
// arguments of source functions, but not for return, built-in arguments and
// compound assignments (measured); we do not follow that.
void SemanticAnalyzer::emitDeferredNarrowings()
{
    if (deferredNarrowings_.empty() || !shaderInfo_.entryPoint) return;
    const auto reached = reachedFunctions();
    std::set<std::tuple<std::string, int, int, std::string>> seen;
    for (const DeferredNarrowing& finding : deferredNarrowings_)
    {
        // A prototype's default counts where a call takes it (measured: also
        // in a function that is never called).
        if (finding.prototypeParam >= 0)
        {
            if (std::none_of(omittedArguments_.begin(), omittedArguments_.end(), [&](const auto& call) {
                    return call.first == finding.function &&
                           call.second <= static_cast<size_t>(finding.prototypeParam);
                }))
                continue;
        }
        else if (finding.function)
        {
            FunctionDecl* first = firstDeclarationOf(finding.function);
            if (reached.find(first ? first : finding.function) == reached.end()) continue;
        }
        if (seen.insert({finding.loc.filename, finding.loc.line, finding.loc.column, finding.message}).second)
            warning(finding.loc, finding.message);
    }
    deferredNarrowings_.clear();
}

void SemanticAnalyzer::emitDeferredDiscardFindings()
{
    if (deferredDiscardFindings_.empty() && deferredVertexGradientFetches_.empty() &&
        deferredFpOnlyBuiltins_.empty())
        return;
    if (!shaderInfo_.entryPoint)
    {
        deferredDiscardFindings_.clear();
        deferredVertexGradientFetches_.clear();
        deferredFpOnlyBuiltins_.clear();
        return;
    }

    const auto reached = reachedFunctions();
    for (const DeferredDiscardFinding& finding : deferredDiscardFindings_)
    {
        // Calls may resolve to a prototype. Match its definition through
        // the same signature-aware identity used by deferred name findings.
        FunctionDecl* first = firstDeclarationOf(finding.function);
        if (!first) first = finding.function;
        if (reached.find(first) == reached.end()) continue;
        shaderInfo_.usesDiscard = true;
        if (shaderInfo_.stage != ShaderStage::Fragment)
            error(finding.loc, "'discard' can only be used in fragment shaders");
    }
    deferredDiscardFindings_.clear();

    // The established compiler has no such call in a vertex program (C1115).
    // It compiles here as a fetch of level 0 until a later version refuses it
    // (docs/known-issues.md).
    if (shaderInfo_.stage == ShaderStage::Vertex)
        for (const DeferredDiscardFinding& finding : deferredVertexGradientFetches_)
        {
            FunctionDecl* first = firstDeclarationOf(finding.function);
            if (!first) first = finding.function;
            if (reached.find(first) != reached.end())
                warning(finding.loc, "C1115: the derivatives of tex2D have no effect in a vertex shader; "
                                     "a later version refuses this call");
        }
    deferredVertexGradientFetches_.clear();

    if (shaderInfo_.stage == ShaderStage::Vertex)
        for (const DeferredFpOnlyBuiltinFinding& finding : deferredFpOnlyBuiltins_)
        {
            FunctionDecl* first = firstDeclarationOf(finding.function);
            if (!first) first = finding.function;
            if (reached.find(first) != reached.end())
                error(finding.loc, "error C1115: '" + finding.name + "' is only supported in fragment shaders");
        }
    deferredFpOnlyBuiltins_.clear();
}

std::unordered_set<const FunctionDecl*>
SemanticAnalyzer::entryReachableDefinitions() const
{
    std::unordered_set<const FunctionDecl*> defs;
    for (const FunctionDecl* fn : reachedFunctions())
    {
        FunctionDecl* def = definitionOf(const_cast<FunctionDecl*>(fn));
        if (def) defs.insert(def);
    }
    return defs;
}

void SemanticAnalyzer::checkNonEntrySemantics()
{
    FunctionDecl* entry = shaderInfo_.entryPoint;
    if (!entry) return;   // already diagnosed by validateEntryPoint

    std::unordered_set<const FunctionDecl*> reached = reachedFunctions();

    // Source order, not hash order: deterministic diagnostics.
    for (FunctionDecl* fn : allFunctions_)
    {
        if (reached.find(fn) == reached.end()) continue;
        if (!fn || fn == entry) continue;
        if (fn->isIntrinsic) continue;          // builtin header, not user source
        if (fn->name == shaderInfo_.entryPointName) continue;
        if (fn->returnSemantic.name.empty()) continue;
        error(fn->loc,
              "semantics not allowed on functions other than the entry "
              "function: '" + fn->name + "'");
    }
}

// Two declared types.  `typedef struct T S;` may name a struct that is never
// defined: it has no type to resolve, and is the same as itself by its tag.
bool SemanticAnalyzer::sameDeclaredType(TypeNode* a, TypeNode* b) const
{
    if (!a || !b) return false;
    const CgType ta = resolveType(a);
    const CgType tb = resolveType(b);
    if (!ta.isError() || !tb.isError()) return ta.equals(tb);
    return CgType(std::make_shared<TypeNode>(*a)).equals(CgType(std::make_shared<TypeNode>(*b)));
}

bool SemanticAnalyzer::sameSignature(const FunctionDecl* a,
                                     const FunctionDecl* b) const
{
    if (!a || !b) return false;
    if (a->name != b->name) return false;
    if (a->parameters.size() != b->parameters.size()) return false;
    for (size_t i = 0; i < a->parameters.size(); ++i)
    {
        const auto& pa = a->parameters[i];
        const auto& pb = b->parameters[i];
        if (!pa || !pb) return false;
        if (!pa->type || !pb->type) return false;
        // RESOLVE AND COMPARE WHOLE TYPES.  A field-by-field comparison of the
        // TypeNode is a trap: an ARRAY carries its real type in elementType,
        // so `float[2]` and `float4[2]` agree on baseType, vectorSize,
        // matrixRows/Cols and arraySize and differ only underneath.  Comparing
        // the flat fields merged those two overloads, which made the semantic
        // of one apply to a call that resolved to the other - measured as BOTH
        // a new over-refusal and a missed refusal (prototype-default-merging, found in review).
        // CgType::equals is the tree-walking identity the rest of the analyser
        // already uses; a second, shallower notion of "same type" living only
        // in this check is exactly how the two drift apart.
        if (!sameDeclaredType(pa->type.get(), pb->type.get())) return false;
    }
    return true;
}

// TWO DEFINITIONS OF ONE SIGNATURE IS C1106, and it has nothing to do with
// defaults or with where the call sits.  Measured on the established compiler:
//
//     def(k=.25) ; call ; def(k=.5)      C1106
//     def(k=.25) ; def(k=.5) ; call      C1106
//     def(k=.25) ; def(no default)       C1106, even with no call at all
//     PROTOTYPE(k=.25) ; def(no default) ; call(one argument)   C1103
//
// so it is the second BODY that is refused, not the second default, and a
// prototype/definition pair stays legal - the last cell is rule 1 doing its
// job (the latest visible declaration has no default, so the call is short an
// argument).  The established compiler reports it at the FIRST definition, which is what
// the location below reproduces.  Its wording is kept verbatim, as the C1033
// and C1111 sites already do.
void SemanticAnalyzer::checkDuplicateDefinition(FunctionDecl* decl)
{
    if (!decl || !decl->body) return;
    FunctionDecl* first = definitionOf(decl);
    if (!first || first == decl) return;
    error(first->loc, "error C1106: overloaded function declaration \"" +
                      decl->name + "\" differs only in parameter qualifiers");
}

bool SemanticAnalyzer::checkParameterQualifierConsistency(FunctionDecl* decl)
{
    if (!decl) return true;
    // `in` is the default.
    const auto passing = [](StorageQualifier q) {
        return q == StorageQualifier::None ? StorageQualifier::In : q;
    };
    for (FunctionDecl* previous : allFunctions_)
    {
        if (previous == decl) break;
        if (!previous || previous->isIntrinsic || !sameSignature(previous, decl)) continue;
        // Applies to repeated prototypes and unused helpers too. Do not make
        // qualifiers part of overload identity: that would change definition
        // lookup and visible default arguments.
        for (size_t i = 0; i < decl->parameters.size(); ++i)
        {
            const auto before = passing(previous->parameters[i]->storage);
            const auto after = passing(decl->parameters[i]->storage);
            if (before != after || previous->parameters[i]->isConst != decl->parameters[i]->isConst)
            {
                error(decl->loc, "error C1106: overloaded function declaration \"" +
                                 decl->name + "\" differs only in parameter qualifiers");
                return false;
            }
        }
        if (previous->returnType && decl->returnType &&
            !sameDeclaredType(previous->returnType.get(), decl->returnType.get()))
        {
            error(decl->loc, "error C1107: overloaded function declaration \"" +
                             decl->name + "\" differs only in return type");
            return false;
        }
    }
    return true;
}

// A DEFAULT'S NAMES BIND AT THE HELPER'S DECLARATION, not at the call and not
// at the end of the unit.  Measured:
//
//     f(x, k = K) {...}  then  static const float K = .75;  ->  C1002
//                              "the name K is already defined", reported at f
//     static const float K = .75;  then  f(x, k = K) {...}  ->  ACCEPT
//
// and the refusal does NOT depend on the default ever being used: supplying
// the argument at every call site still refuses, and a plain (non-const)
// global collides the same way.  So this is a binding rule, not a
// materialisation rule - which is why it is checked here, at the declaration,
// rather than anywhere near a call.
void SemanticAnalyzer::checkDefaultNamesBindAtDeclaration(FunctionDecl* decl)
{
    if (!decl) return;
    auto checkName = [&](const std::string& name, const SourceLocation&)
    {
        auto it = globalDeclIndex_.find(name);
        if (it != globalDeclIndex_.end() && it->second > visibleThrough_)
        {
            error(decl->loc, "error C1002: the name \"" + name +
                             "\" is already defined");
            return;
        }
        // A FUNCTION NAME IS NOT VISIBLE INSIDE ITS OWN DECLARATION, hence
        // >= rather than >.  `float f(float x = f()) {...}` is C1002 on the
        // established compiler - the declaration is not complete while its own default
        // is being read - and without this the call-edge walk expands that
        // default forever.  A MUTUAL pair still resolves: each names the
        // other, whose first declaration has a strictly smaller index.
        auto fn = functionDeclIndex_.find(name);
        if (fn != functionDeclIndex_.end() && fn->second >= visibleThrough_)
        {
            error(decl->loc, "error C1002: the name \"" + name +
                             "\" is already defined");
        }
    };
    std::function<void(const ExprNode*)> walk = [&](const ExprNode* expr)
    {
        if (!expr) return;
        if (expr->kind == ExprKind::Identifier)
        {
            checkName(static_cast<const IdentifierExpr*>(expr)->name, expr->loc);
            return;
        }
        switch (expr->kind)
        {
        case ExprKind::Binary:
        {
            const auto* b = static_cast<const BinaryExpr*>(expr);
            walk(b->left.get()); walk(b->right.get());
            break;
        }
        case ExprKind::Unary:
            walk(static_cast<const UnaryExpr*>(expr)->operand.get());
            break;
        case ExprKind::Call:
        {
            // THE CALLEE NAME IS A NAME TOO.  Walking only the arguments let
            // `f(x, k = inner(.5))` with inner declared LATER through, which
            // the established compiler refuses C1002 - and it only showed when the helper
            // was never reached, because a reached one is caught later by the
            // ordinary resolution path (found in review).
            const auto* call = static_cast<const CallExpr*>(expr);
            checkName(call->functionName, expr->loc);
            for (const auto& a : call->arguments) walk(a.get());
            break;
        }
        case ExprKind::MemberAccess:
            walk(static_cast<const MemberAccessExpr*>(expr)->object.get());
            break;
        case ExprKind::Index:
        {
            const auto* i = static_cast<const IndexExpr*>(expr);
            walk(i->array.get()); walk(i->index.get());
            break;
        }
        case ExprKind::Ternary:
        {
            const auto* t = static_cast<const TernaryExpr*>(expr);
            walk(t->condition.get()); walk(t->thenExpr.get()); walk(t->elseExpr.get());
            break;
        }
        case ExprKind::Cast:
            walk(static_cast<const CastExpr*>(expr)->operand.get());
            break;
        case ExprKind::Constructor:
            for (const auto& a : static_cast<const ConstructorExpr*>(expr)->arguments)
                walk(a.get());
            break;
        case ExprKind::Literal:
        case ExprKind::Identifier:
        case ExprKind::Sizeof:
            break;
        // NO SILENT ARM.  A kind this switch does not list would simply not be
        // walked, and the rule would go unchecked inside it with nothing to
        // see (review).  ExprKind has exactly the eleven members above;
        // if one is added, this stops compiling rather than quietly skipping.
        }
    };
    for (const auto& param : decl->parameters)
    {
        if (param && param->defaultValue) walk(param->defaultValue.get());
    }
}

FunctionDecl* SemanticAnalyzer::firstDeclarationOf(const FunctionDecl* fn) const
{
    for (FunctionDecl* cand : allFunctions_)
        if (sameSignature(cand, fn)) return cand;
    return nullptr;
}

FunctionDecl* SemanticAnalyzer::definitionOf(const FunctionDecl* fn) const
{
    for (FunctionDecl* cand : allFunctions_)
        if (sameSignature(cand, fn) && cand->body) return cand;
    return nullptr;
}

// The two halves of the SYNTACTIC walk.  Deliberately exhaustive and
// deliberately without a `default:` - see checkNonEntrySemantics.
void SemanticAnalyzer::collectCallEdges(const StmtNode* stmt,
                                        std::vector<FunctionDecl*>& out) const
{
    if (!stmt) return;
    switch (stmt->kind)
    {
    case StmtKind::Expr:
        collectCallEdges(static_cast<const ExprStmt*>(stmt)->expr.get(), out);
        break;
    case StmtKind::Decl:
        for (const auto& d : static_cast<const DeclStmt*>(stmt)->declarations)
        {
            const auto* v = dynamic_cast<const VarDecl*>(d.get());
            if (v) collectCallEdges(v->initializer.get(), out);
        }
        break;
    case StmtKind::Block:
        for (const auto& st : static_cast<const BlockStmt*>(stmt)->statements)
            collectCallEdges(st.get(), out);
        break;
    case StmtKind::If:
    {
        const auto* node = static_cast<const IfStmt*>(stmt);
        collectCallEdges(node->condition.get(), out);
        collectCallEdges(node->thenBranch.get(), out);
        collectCallEdges(node->elseBranch.get(), out);
        break;
    }
    case StmtKind::For:
    {
        const auto* node = static_cast<const ForStmt*>(stmt);
        collectCallEdges(node->init.get(), out);
        collectCallEdges(node->condition.get(), out);
        collectCallEdges(node->increment.get(), out);
        collectCallEdges(node->body.get(), out);
        break;
    }
    case StmtKind::While:
    {
        const auto* node = static_cast<const WhileStmt*>(stmt);
        collectCallEdges(node->condition.get(), out);
        collectCallEdges(node->body.get(), out);
        break;
    }
    case StmtKind::DoWhile:
    {
        const auto* node = static_cast<const DoWhileStmt*>(stmt);
        collectCallEdges(node->body.get(), out);
        collectCallEdges(node->condition.get(), out);
        break;
    }
    case StmtKind::Switch:
    {
        const auto* node = static_cast<const SwitchStmt*>(stmt);
        collectCallEdges(node->expr.get(), out);
        collectCallEdges(node->body.get(), out);
        break;
    }
    case StmtKind::Case:
        collectCallEdges(static_cast<const CaseStmt*>(stmt)->value.get(), out);
        break;
    case StmtKind::Return:
        collectCallEdges(static_cast<const ReturnStmt*>(stmt)->value.get(), out);
        break;
    case StmtKind::Default:
    case StmtKind::Break:
    case StmtKind::Continue:
    case StmtKind::Discard:
    case StmtKind::Empty:
        break;   // carry no sub-statement and no sub-expression
    }
}

void SemanticAnalyzer::collectCallEdges(const ExprNode* expr,
                                        std::vector<FunctionDecl*>& out) const
{
    if (!expr) return;
    switch (expr->kind)
    {
    case ExprKind::Call:
    {
        const auto* node = static_cast<const CallExpr*>(expr);
        // Resolved by pass 2.  Keyed on the DECLARATION, never the spelling:
        // overloads share a name.
        if (node->resolvedFunction)
        {
            auto* fn = dynamic_cast<FunctionDecl*>(node->resolvedFunction);
            if (fn)
            {
                out.push_back(fn);
                // A MATERIALISED DEFAULT IS CODE AT THIS CALL SITE, so the
                // calls inside it are call edges OF THIS CALL - and only when
                // the argument is actually OMITTED.  Measured (the review's cells,
                // reproduced here):
                //
                //   float inner(float x) : COLOR { return x; }
                //   float outer(float x, float k = inner(1.0)) { return x*k; }
                //   outer(t.x)        established REFUSES C5122 - inner is
                //                     reached, and a reached helper may not
                //                     carry a return semantic
                //   outer(t.x, 2.0)   established ACCEPTS - the default is never
                //                     substituted, so inner is never reached
                //
                // That second cell is what stops the obvious over-fix: rooting
                // every call named in every default of every reached helper
                // would refuse a program the established compiler compiles.  The edge
                // belongs to the CALL SITE, not to the declaration.
                //
                // Transitive without extra machinery: the recursion below
                // walks the default expression, so a call inside it seeds its
                // own callee and omits its own defaults in turn, and the
                // seeded function's body is walked by the caller's work list -
                // which is how the relay cell (inner has no semantic, but
                // calls a leaf that does) is refused.
                // AND IT CAN BE CYCLIC.  `float f(float x = f()) {...}`
                // expands its own default forever; the established compiler refuses that
                // program outright (C1002/C1014) but we must not blow the
                // stack deciding so - and MUTUAL defaults that do terminate
                // (`f(x = g(1))` beside `g(x = f(1))`, called with an
                // argument) are ACCEPTED by the established compiler, so the guard has
                // to be an active set and not a depth limit or a
                // "seen once" set.
                for (size_t i = node->arguments.size();
                     i < fn->parameters.size(); ++i)
                {
                    const auto& param = fn->parameters[i];
                    if (!param || !param->defaultValue) continue;
                    const ExprNode* d = param->defaultValue.get();
                    if (!defaultsBeingWalked_.insert(d).second) continue;
                    collectCallEdges(d, out);
                    defaultsBeingWalked_.erase(d);
                }
            }
        }
        for (const auto& a : node->arguments) collectCallEdges(a.get(), out);
        break;
    }
    case ExprKind::Binary:
    {
        const auto* node = static_cast<const BinaryExpr*>(expr);
        collectCallEdges(node->left.get(), out);
        collectCallEdges(node->right.get(), out);
        break;
    }
    case ExprKind::Unary:
        collectCallEdges(static_cast<const UnaryExpr*>(expr)->operand.get(), out);
        break;
    case ExprKind::MemberAccess:
        collectCallEdges(static_cast<const MemberAccessExpr*>(expr)->object.get(), out);
        break;
    case ExprKind::Index:
    {
        const auto* node = static_cast<const IndexExpr*>(expr);
        collectCallEdges(node->array.get(), out);
        collectCallEdges(node->index.get(), out);
        break;
    }
    case ExprKind::Ternary:
    {
        const auto* node = static_cast<const TernaryExpr*>(expr);
        collectCallEdges(node->condition.get(), out);
        collectCallEdges(node->thenExpr.get(), out);
        collectCallEdges(node->elseExpr.get(), out);
        break;
    }
    case ExprKind::Cast:
        collectCallEdges(static_cast<const CastExpr*>(expr)->operand.get(), out);
        break;
    case ExprKind::Constructor:
        for (const auto& a : static_cast<const ConstructorExpr*>(expr)->arguments)
            collectCallEdges(a.get(), out);
        break;
    case ExprKind::Literal:
    case ExprKind::Identifier:
    case ExprKind::Sizeof:
        break;   // carry no sub-expression
    }
}

void SemanticAnalyzer::validateEntryPoint()
{
    if (!shaderInfo_.entryPoint)
    {
        error(SourceLocation{}, "entry point '" + shaderInfo_.entryPointName + "' not found");
        return;
    }

    checkEntrySemantics(shaderInfo_.entryPoint);
    collectShaderIO(shaderInfo_.entryPoint);
}

// The semantic names the established compiler knows, per stage (measured:
// 100 names, 10 places, both stages).  Compared without case and without a
// trailing digit run, so TEXCOORD3 and texcoord are TEXCOORD.  Everything
// else - SV_POSITION, SV_TARGET, FOO, and the stage-crossing names - is
// unknown on the entry function and refused there.  The codes noted in the
// measurement table come from that table; the wording below is ours.
//
// Each table also carries, per name, the places the established compiler
// accepts it in and the highest number it accepts there (measured with
// numbers 0 to 17, scalar/vector parameters of the entry function).  A name
// not allowed in a place is not in that place; -1 means "not allowed".  No
// number is the same as 0.  An inout parameter has to pass both the input
// and the output limit.  Arrays and matrices are not measured: they take any
// name, as before.
struct SemanticEntry
{
    const char* name;
    int maxInput;    // highest number accepted as an input; -1 = not allowed
    int maxOutput;   // highest number accepted as an output; -1 = not allowed
};

// Vertex.  Input: ATTR 15, TEXCOORD 7, COLOR 1, every other accepted name 0;
// the names the stage refuses as an input (HPOS COL BCOL FOG FOGC FOGP PSIZ
// TEX TEXUNIT WPOS CLP C) carry -1.  Output: TEXCOORD and TEX 9, CLP 5,
// COLOR COL BCOL 1, every other accepted name 0; the names the stage refuses
// as an output (DIFFUSE SPECULAR FOGCOORD TEXUNIT NORMAL TANGENT BINORMAL
// BLENDWEIGHT BLENDINDICES TESSFACTOR ATTR C) carry -1.
static const SemanticEntry kVertexSemantics[] = {
    {"POSITION", 0, 0}, {"HPOS", -1, 0}, {"COLOR", 1, 1}, {"COL", -1, 1},
    {"BCOL", -1, 1}, {"DIFFUSE", 0, -1}, {"SPECULAR", 0, -1}, {"FOG", -1, 0},
    {"FOGC", -1, 0}, {"FOGCOORD", 0, -1}, {"FOGP", -1, 0}, {"PSIZE", 0, 0},
    {"PSIZ", -1, 0}, {"TEXCOORD", 7, 9}, {"TEX", -1, 9}, {"TEXUNIT", -1, -1},
    {"NORMAL", 0, -1}, {"TANGENT", 0, -1}, {"BINORMAL", 0, -1},
    {"BLENDWEIGHT", 0, -1}, {"BLENDINDICES", 0, -1}, {"TESSFACTOR", 0, -1},
    {"ATTR", 15, -1}, {"WPOS", -1, 0}, {"CLP", -1, 5}, {"C", -1, -1},
};

// Fragment.  Input: TEXCOORD and TEX 9, CLP 5, COLOR COL BCOL 1, every other
// accepted name 0; the names the stage refuses as an input (DEPTH DEPR TEXUNIT
// C) carry -1.  Output: COLOR and COL 3, DEPTH and DEPR 0; the names the
// stage refuses as an output (POSITION HPOS BCOL FOG FOGC FOGFRAC FOGP PSIZE
// PSIZ TEXCOORD TEX TEXUNIT WPOS FACE CLP C) carry -1.
static const SemanticEntry kFragmentSemantics[] = {
    {"POSITION", 0, -1}, {"HPOS", 0, -1}, {"COLOR", 1, 3}, {"COL", 1, 3},
    {"BCOL", 1, -1}, {"DEPTH", -1, 0}, {"DEPR", -1, 0}, {"FOG", 0, -1},
    {"FOGC", 0, -1}, {"FOGFRAC", 0, -1}, {"FOGP", 0, -1}, {"PSIZE", 0, -1},
    {"PSIZ", 0, -1}, {"TEXCOORD", 9, -1}, {"TEX", 9, -1}, {"TEXUNIT", -1, -1},
    {"WPOS", 0, -1}, {"FACE", 0, -1}, {"CLP", 5, -1}, {"C", -1, -1},
};

template <size_t N>
static const SemanticEntry* findSemanticEntry(const SemanticEntry (&table)[N],
                                              const std::string& base)
{
    for (const auto& entry : table)
        if (base == entry.name)
            return &entry;
    return nullptr;
}

// The names the established compiler knows on each stage, for the unknown
// check; derived from the tables above so a name is never in one and not the
// other.
static const std::vector<std::string> semanticNamesOf(const SemanticEntry* table, size_t count)
{
    std::vector<std::string> names;
    names.reserve(count);
    for (size_t i = 0; i < count; ++i)
        names.emplace_back(table[i].name);
    return names;
}

static const std::vector<std::string> kVertexSemanticsNames =
    semanticNamesOf(kVertexSemantics, sizeof(kVertexSemantics) / sizeof(kVertexSemantics[0]));
static const std::vector<std::string> kFragmentSemanticsNames =
    semanticNamesOf(kFragmentSemantics, sizeof(kFragmentSemantics) / sizeof(kFragmentSemantics[0]));

// The place a semantic is checked against: an input, an output, or both (an
// inout parameter).  A parameter's storage says which; the function result
// and the members of a struct RESULT are outputs, the members of a struct
// parameter inputs.
enum class SemanticPlace { Input, Output, Both };

// The upper-case base name a semantic is compared by: without case and
// without a trailing digit run, so TEXCOORD3 and texcoord are TEXCOORD.
static std::string semanticBaseName(const std::string& name)
{
    std::string up;
    up.reserve(name.size());
    for (char c : name)
        up.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    size_t cut = up.size();
    while (cut > 0 && std::isdigit(static_cast<unsigned char>(up[cut - 1])))
        --cut;
    return up.substr(0, cut);
}

// The trailing digit run of a semantic's source spelling: "TEXCOORD8" -> 8,
// "TEXCOORD" -> 0.  No number is the same as 0.
static int semanticTrailingNumber(const std::string& rawName)
{
    size_t cut = rawName.size();
    while (cut > 0 && std::isdigit(static_cast<unsigned char>(rawName[cut - 1])))
        --cut;
    if (cut == rawName.size())
        return 0;
    return std::stoi(rawName.substr(cut));
}

// The highest number the established compiler accepts for a scalar or a
// vector of this stage in this place, or -1 when the name is not allowed
// there at all.  An inout parameter has to pass both the input and the
// output limit.
static int semanticMaxNumber(const std::string& base, ShaderStage stage, SemanticPlace place)
{
    const SemanticEntry* entry = (stage == ShaderStage::Vertex)
        ? findSemanticEntry(kVertexSemantics, base)
        : findSemanticEntry(kFragmentSemantics, base);
    if (!entry)
        return -1;
    if (place == SemanticPlace::Both)
    {
        if (entry->maxInput < 0 || entry->maxOutput < 0)
            return -1;
        return std::min(entry->maxInput, entry->maxOutput);
    }
    return place == SemanticPlace::Output ? entry->maxOutput : entry->maxInput;
}

static bool semanticInTable(const std::vector<std::string>& table, const std::string& base)
{
    return std::find(table.begin(), table.end(), base) != table.end();
}

static bool isKnownSemanticName(const std::string& name, ShaderStage stage)
{
    const std::string base = semanticBaseName(name);
    return semanticInTable(stage == ShaderStage::Vertex ? kVertexSemanticsNames
                                                         : kFragmentSemanticsNames, base);
}

// A struct member is a uniform when declared `uniform`, and always when it
// is a sampler: a sampler cannot be a varying (measured: struct prev {
// float2 tex_coord; sampler2D texture; } passed as a plain fragment
// parameter lists P.texture as a sampler on the next free texture unit).
static bool uniformMember(const StructField& field)
{
    return field.storage == StorageQualifier::Uniform || (field.type && field.type->isSampler());
}

// One error per unknown name on the ENTRY function: parameters (in, out,
// inout), the function result, and the members of a struct parameter or
// struct result.  A uniform parameter and a helper function's parameters
// are NOT refused - those are accepted.  An unused entry parameter
// with an unknown semantic is refused too.  Samplers are uniforms without
// the keyword.  Only a scalar or a vector is checked: the established
// compiler takes any name on an array, a matrix or a whole struct.
//
// A semantic that IS known on the stage can still be in the wrong place: a
// vertex INPUT, a vertex OUTPUT, a fragment INPUT or a fragment OUTPUT
// (measured on the established compiler).  An inout parameter is both an
// input and an output.  The place tables above list the names each stage
// refuses in each place; POSITION as a fragment input and the too-large
// numbers and the twice-bound output are left out for now.
void SemanticAnalyzer::checkEntrySemantics(FunctionDecl* entryPoint)
{
    if (!entryPoint)
        return;

    // One error per semantic on the entry function: unknown on the stage, or
    // known but used in a place the stage refuses, or known with a number too
    // large for that place.  `: register(C5)` binds a register and is not a
    // semantic; an array, a matrix or a whole struct takes any name.  The
    // tables above carry, per name, the places the stage accepts it in and the
    // highest number it accepts there; an inout parameter is named by the
    // direction whose table has it, and by the input when both have it.
    auto refuse = [&](const Semantic& sem, const CgType& type, const SourceLocation& loc,
                      const std::string& onName, SemanticPlace place) {
        if (sem.isEmpty() || sem.hasExplicitRegister() || type.isArray() || type.isMatrix() ||
            type.isStruct())
            return;
        const std::string shown = sem.rawName.empty() ? sem.name : sem.rawName;
        const std::string base = semanticBaseName(sem.name);
        const SemanticEntry* entry = (shaderInfo_.stage == ShaderStage::Vertex)
            ? findSemanticEntry(kVertexSemantics, base)
            : findSemanticEntry(kFragmentSemantics, base);
        if (!entry)
        {
            error(loc, "unknown semantic '" + shown + "' on '" + onName + "'");
            return;
        }
        const int asInput = entry->maxInput;
        const int asOutput = entry->maxOutput;
        const bool badInput = place != SemanticPlace::Output && asInput < 0;
        const bool badOutput = place != SemanticPlace::Input && asOutput < 0;
        if (badInput || badOutput)
        {
            error(loc, "semantic '" + shown + "' cannot be used for an " +
                  (badInput ? "input" : "output") + ", on '" + onName + "'");
            return;
        }
        // A number too large for the place: no number is the same as 0.
        const int number = semanticTrailingNumber(sem.rawName.empty() ? sem.name : sem.rawName);
        const int highest = (place == SemanticPlace::Both)
            ? std::min(asInput, asOutput)
            : (place == SemanticPlace::Output ? asOutput : asInput);
        if (number > highest)
            error(loc, "semantic '" + shown + "' has a number that is too large for an " +
                  (place == SemanticPlace::Output ? "output" : "input") + " (highest " +
                  std::to_string(highest) + "), on '" + onName + "'");
    };

    // The place a parameter's storage names: an inout parameter is both.
    auto placeOf = [](StorageQualifier storage) {
        return storage == StorageQualifier::InOut ? SemanticPlace::Both
             : storage == StorageQualifier::Out ? SemanticPlace::Output
             : SemanticPlace::Input;
    };

    // The members of a struct, or of the structs in an array, with their full
    // path: 's.i.k'.  A struct cannot contain itself, that is refused before.
    const std::function<void(CgType, const std::string&, const SourceLocation&, SemanticPlace)> checkMembers =
        [&](CgType type, const std::string& path, const SourceLocation& loc, SemanticPlace place) {
            while (type.isArray()) type = CgType(type.elementType());
            if (!type.isStruct()) return;
            for (const auto& field : type.structFields())
            {
                if (uniformMember(field)) continue;
                const std::string name = path + "." + field.name;
                const CgType member = resolveType(field.type.get());
                CgType element = member;
                while (element.isArray()) element = CgType(element.elementType());
                if (element.isStruct()) checkMembers(member, name, loc, place);
                else refuse(field.semantic, member, loc, name, place);
            }
        };

    for (const auto& param : entryPoint->parameters)
    {
        if (!param)
            continue;
        CgType paramType = resolveType(param->type.get());
        // A uniform parameter is skipped whole, members included.  A sampler
        // parameter is uniform domain even without the `uniform` keyword
        // (collectShaderIO normalizes it the same way), so it is skipped too.
        if (param->storage == StorageQualifier::Uniform || paramType.isSampler())
            continue;
        const SemanticPlace place = placeOf(param->storage);
        refuse(param->semantic, paramType, param->loc, param->name, place);
        checkMembers(paramType, param->name, param->loc, place);
    }

    // The function result: the established compiler names the function itself.
    if (entryPoint->returnType)
    {
        const CgType returnType = resolveType(entryPoint->returnType.get());
        refuse(entryPoint->returnSemantic, returnType, entryPoint->loc, entryPoint->name, SemanticPlace::Output);
        checkMembers(returnType, entryPoint->name, entryPoint->loc, SemanticPlace::Output);
    }
}

void SemanticAnalyzer::collectShaderIO(FunctionDecl* entryPoint)
{
    // A selected entry's direct sampler inputs have uniform domain even
    // without `uniform` (including `in` and `const`, measured on the established compiler).
    // Normalize before reserving or assigning varying slots, so the sampler
    // consumes only a texture unit and IR/reflection agree on its storage.
    // Helper parameters and output/inout samplers keep their declared storage.
    for (const auto& param : entryPoint->parameters)
    {
        if ((param->storage == StorageQualifier::None ||
             param->storage == StorageQualifier::In) &&
            resolveType(param->type.get()).isSampler())
            param->storage = StorageQualifier::Uniform;
    }

    // Counter for assigning default semantics to undecorated parameters
    int defaultAttrIndex = 0;

    // Fragment-stage default-binding rule (matches established compiler):
    // each non-uniform input parameter without an explicit semantic gets
    // the next-available TEXCOORD<N> slot — skipping any TEXCOORD<N>
    // already explicitly used by a sibling. Verified via byte probes of
    // unbound / mixed-binding shapes; resource code 0x0c94+N is written
    // but the semantic *string* is suppressed in the .fpo container.
    std::set<int> usedTexCoordIndices;
    if (shaderInfo_.stage == ShaderStage::Fragment)
    {
        // Explicit TEXCOORDs anywhere among the inputs are reserved first,
        // struct members included and wherever they are declared: measured,
        // struct { float b; float2 a : TEXCOORD0; } gives b TEX1.
        const auto isTexCoordSem = [](const std::string& raw) {
            std::string up = raw;
            for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return up == "TEXCOORD" || up == "TEX";
        };
        // An array takes one index per element, a matrix one per row, read or not.
        const auto explicitSlots = [](CgType type) {
            int slots = 1;
            for (; type.isArray(); type = type.elementType()) slots *= std::max(1, type.arraySize());
            return type.isMatrix() ? slots * std::max(1, type.matrixRows()) : slots;
        };
        auto reserveMembers = [&](auto& self, const CgType& sType) -> void {
            for (const auto& field : sType.structFields())
            {
                if (uniformMember(field)) continue;
                CgType fieldType = resolveType(field.type.get());
                if (field.semantic.isEmpty())
                {
                    if (fieldType.isStruct()) self(self, fieldType);
                    continue;
                }
                if (!field.semantic.inferred && isTexCoordSem(field.semantic.name))
                {
                    const int slots = explicitSlots(fieldType);
                    for (int r = 0; r < slots; ++r)
                        usedTexCoordIndices.insert(field.semantic.index + r);
                }
            }
        };
        for (const auto& param : entryPoint->parameters)
        {
            if (param->storage == StorageQualifier::Uniform ||
                param->storage == StorageQualifier::Out || param->storage == StorageQualifier::InOut)
                continue;
            CgType pt = resolveType(param->type.get());
            if (param->semantic.isEmpty())
            {
                if (pt.isStruct()) reserveMembers(reserveMembers, pt);
                continue;
            }
            if (isTexCoordSem(param->semantic.name))
            {
                const int slots = explicitSlots(pt);
                for (int r = 0; r < slots; ++r)
                    usedTexCoordIndices.insert(param->semantic.index + r);
            }
        }
    }
    shaderInfo_.explicitTexCoords = usedTexCoordIndices;

    // DEBUG: Enable to trace parameter collection (keep commented when not debugging)
    #define DEBUG_SHADER_IO_COLLECTION 0
    #if DEBUG_SHADER_IO_COLLECTION
    std::cout << "[DEBUG] collectShaderIO: Entry point '" << entryPoint->name
              << "' has " << entryPoint->parameters.size() << " parameters\n";
    #endif

    bool flatteningUniformParam = false;   // a `uniform` struct parameter's members are never varyings
    auto flattenStructParams = [&](auto& self, const std::string& prefix, const CgType& sType, bool isOut) -> void {
        for (const auto& field : sType.structFields())
        {
            std::string fullName = prefix + "." + field.name;
            CgType fieldType = resolveType(field.type.get());
            // A member whose TEXCOORD was INFERRED for an earlier input of the
            // same struct type: the inference lives on the shared struct
            // field, so this second input would bind the same TEXn.  The
            // established compiler binds each instance separately (struct S { float2
            // uv; }; main(S a, S b): a.uv TEX0, b.uv TEX1 - review);
            // refused by name until bindings are per instance.
            // Each instance is bound on its own after dead-code elimination
            // (bindImplicitTexCoords, measured: S a, S b, S c reading b.uv and
            // c.uv gives a.uv UNDEFINED, b.uv TEX0, c.uv TEX1), so a second
            // instance only records its qualified name here.
            if (field.semantic.inferred && !isOut && !flatteningUniformParam &&
                shaderInfo_.stage == ShaderStage::Fragment && !uniformMember(field))
            {
                shaderInfo_.implicitTexCoordOrder.push_back(fullName);
                shaderInfo_.inputParams.push_back(
                    ShaderIOParam(fullName, "TEXCOORD", field.semantic.index, fieldType, false));
                continue;
            }
            if (!field.semantic.isEmpty())
            {
                if (fieldType.isStruct())
                {
                    error(entryPoint->loc, "semantics on struct-typed members are not supported: '" + fullName + "'");
                    return;
                }
                ShaderIOParam ioParam(fullName, field.semantic.name,
                                      field.semantic.index, fieldType, isOut);
                if (isOut)
                {
                    shaderInfo_.outputParams.push_back(ioParam);
                    if (field.semantic.name == "POSITION")
                        shaderInfo_.hasPositionOutput = true;
                    if (field.semantic.name == "COLOR")
                        shaderInfo_.hasColorOutput = true;
                }
                else
                {
                    shaderInfo_.inputParams.push_back(ioParam);
                }
            }
            else
            {
                if (fieldType.isStruct())
                {
                    self(self, fullName, fieldType, isOut);
                }
                else if (!isOut && !flatteningUniformParam && shaderInfo_.stage == ShaderStage::Fragment &&
                         !uniformMember(field))
                {
                    // A fragment input member with no semantic takes the
                    // lowest TEXCOORD<N> no explicit input claims, in
                    // declaration order across parameters and members, and
                    // its record carries no semantic string - exactly the
                    // rule for a bare parameter above (measured: struct {
                    // float2 a : TEXCOORD1; float b; float c; } binds b TEX0,
                    // c TEX2; the records read in.UNDEFINED).  Written into
                    // the struct's own field, so every reader of the member
                    // sees it; a second input of the same struct type would
                    // see it already inferred and is refused by name.
                    const int slots = (fieldType.isMatrix() && !fieldType.isArray())
                        ? std::max(1, fieldType.matrixRows()) : 1;
                    int index = 0;
                    for (;; ++index)
                    {
                        bool free = true;
                        for (int r = 0; r < slots; ++r)
                            if (usedTexCoordIndices.count(index + r)) { free = false; break; }
                        if (free) break;
                    }
                    for (int r = 0; r < slots; ++r)
                        usedTexCoordIndices.insert(index + r);
                    auto& mutableField = const_cast<StructField&>(field);
                    mutableField.semantic.name     = "TEXCOORD";
                    mutableField.semantic.rawName  = "TEXCOORD" + std::to_string(index);
                    mutableField.semantic.index    = index;
                    mutableField.semantic.inferred = true;
                    shaderInfo_.implicitTexCoordOrder.push_back(fullName);
                    shaderInfo_.inputParams.push_back(
                        ShaderIOParam(fullName, "TEXCOORD", index, fieldType, false));
                }
            }
        }
    };

    // Collect input parameters (attributes for vertex, varyings for fragment)
    // and output parameters
    for (const auto& param : entryPoint->parameters)
    {
        bool isOutput = (param->storage == StorageQualifier::Out ||
                         param->storage == StorageQualifier::InOut);

        #if DEBUG_SHADER_IO_COLLECTION
        std::cout << "[DEBUG]   Param '" << param->name << "': storage=";
        switch(param->storage) {
            case StorageQualifier::None: std::cout << "None"; break;
            case StorageQualifier::In: std::cout << "In"; break;
            case StorageQualifier::Out: std::cout << "Out"; break;
            case StorageQualifier::InOut: std::cout << "InOut"; break;
            case StorageQualifier::Uniform: std::cout << "Uniform"; break;
            default: std::cout << "?"; break;
        }
        std::cout << ", semantic=" << (param->semantic.isEmpty() ? "(empty)" : param->semantic.name)
                  << param->semantic.index << ", isOutput=" << isOutput << "\n";
        #endif

        // Resolve the parameter type
        CgType paramType = resolveType(param->type.get());

        if (paramType.isStruct())
        {
            flatteningUniformParam = param->storage == StorageQualifier::Uniform;
            flattenStructParams(flattenStructParams, param->name, paramType, isOutput);
            flatteningUniformParam = false;
        }
        else if (!param->semantic.isEmpty())
        {
            // Non-struct parameter with semantic
            ShaderIOParam ioParam(param->name, param->semantic.name,
                                  param->semantic.index, paramType, isOutput);

            if (isOutput)
            {
                shaderInfo_.outputParams.push_back(ioParam);

                if (param->semantic.name == "POSITION")
                    shaderInfo_.hasPositionOutput = true;
                if (param->semantic.name == "COLOR")
                    shaderInfo_.hasColorOutput = true;
            }
            else
            {
                shaderInfo_.inputParams.push_back(ioParam);
                #if DEBUG_SHADER_IO_COLLECTION
                std::cout << "[DEBUG]   -> Added to inputParams, count=" << shaderInfo_.inputParams.size() << "\n";
                #endif
            }
        }
        else if (param->storage == StorageQualifier::Uniform)
        {
            // Uniform function parameter - track it for GXP parameter table
            shaderInfo_.uniformParams.push_back(param.get());
        }
        else if (!isOutput)
        {
            // Non-struct input parameter without explicit semantic.
            // Assign a default binding the IR builder + emitter can
            // recognise:
            //   - fragment stage: TEXCOORD<N>, skipping any TEXCOORD<N>
            //     already used by a sibling parameter. Matches the
            //     established compiler.
            //   - vertex stage: ATTR<N> in declaration order (existing
            //     behaviour, no test shader exercises it but kept).
            // The inferred semantic is written back into the AST so the
            // IR builder picks it up via param->semantic, and marked
            // `inferred = true` so the .fpo container emitter suppresses
            // the semantic *string* (the resource code carries enough
            // for the runtime to bind the slot).
            std::string defaultSemantic;
            int defaultIndex = 0;
            if (shaderInfo_.stage == ShaderStage::Fragment)
            {
                const int slots = (paramType.isMatrix() && !paramType.isArray())
                    ? std::max(1, paramType.matrixRows()) : 1;
                int index = 0;
                for (;; ++index)
                {
                    bool free = true;
                    for (int r = 0; r < slots; ++r)
                        if (usedTexCoordIndices.count(index + r)) { free = false; break; }
                    if (free) break;
                }
                for (int r = 0; r < slots; ++r)
                    usedTexCoordIndices.insert(index + r);
                defaultSemantic = "TEXCOORD";
                defaultIndex    = index;
            }
            else
            {
                defaultSemantic = "ATTR";
                defaultIndex    = defaultAttrIndex++;
            }

            param->semantic.name     = defaultSemantic;
            param->semantic.rawName  = defaultSemantic + std::to_string(defaultIndex);
            param->semantic.index    = defaultIndex;
            param->semantic.inferred = true;
            if (shaderInfo_.stage == ShaderStage::Fragment)
                shaderInfo_.implicitTexCoordOrder.push_back(param->name);

            ShaderIOParam ioParam(param->name, defaultSemantic, defaultIndex, paramType, false);
            shaderInfo_.inputParams.push_back(ioParam);
        }
    }

    // Check return type for semantics (common for simple shaders)
    if (!entryPoint->returnSemantic.isEmpty())
    {
        CgType returnType = resolveType(entryPoint->returnType.get());
        ShaderIOParam ioParam("return", entryPoint->returnSemantic.name,
                              entryPoint->returnSemantic.index, returnType, true);
        shaderInfo_.outputParams.push_back(ioParam);

        if (entryPoint->returnSemantic.name == "POSITION")
            shaderInfo_.hasPositionOutput = true;
        else if (entryPoint->returnSemantic.name == "COLOR")
            shaderInfo_.hasColorOutput = true;
    }

    // C5029: a program that returns a value must return a struct or give it a
    // varying output semantic - whatever out parameters it also has.
    // Measured on the established compiler (both profiles): `float4 f(float4 x :
    // TEXCOORD0) { return x; }` and `float4 f(..., out float4 c : COLOR)`
    // both refuse with C5029; a void program and a struct return do not.
    // (ogre's DualQuaternionSkinning_Shadow.cg helpers compiled as entries.)
    // The RESOLVED type decides both tests: a typedef name parses as a named
    // type, so `typedef void V; V main(..., out float4 c : COLOR)` is a void
    // program (accepted by the established compiler) - review.
    // Typedefs are registered and their uses carry the underlying type, so a
    // void alias is genuinely void rather than an unresolved error type.
    const CgType resolvedReturn = resolveType(entryPoint->returnType.get());
    if (entryPoint->returnType && entryPoint->returnSemantic.isEmpty() &&
        !resolvedReturn.isError() && !resolvedReturn.isVoid() && !resolvedReturn.isStruct())
    {
        error(entryPoint->loc, "C5029: program \"" + entryPoint->name +
              "\" must return a struct or have a varying output semantic");
    }

    // If return type is a struct, check for semantic annotations on its fields
    if (entryPoint->returnType && entryPoint->returnType->baseType == BaseType::Struct)
    {
        CgType returnStructType = resolveType(entryPoint->returnType.get());
        flattenStructParams(flattenStructParams, "return", returnStructType, true);
    }
}

void SemanticAnalyzer::validateVertexShader()
{
    // Vertex shaders must output POSITION
    if (!shaderInfo_.hasPositionOutput)
    {
        warning(shaderInfo_.entryPoint->loc,
                "vertex shader does not output POSITION - this may cause linking errors");
    }
}

void SemanticAnalyzer::validateFragmentShader()
{
    // Fragment shaders typically output COLOR, but it's not strictly required
    // if they use discard for all fragments
}

// ============================================================================
// SemanticUtils Implementation
// ============================================================================

namespace SemanticUtils
{

bool isValidSemantic(const Semantic& sem, ShaderStage stage, bool isInput)
{
    // Most semantics are valid in most contexts
    // This could be expanded with more specific validation
    return true;
}

SemanticCategory getSemanticCategory(const Semantic& sem)
{
    if (sem.name == "POSITION" || sem.name == "SV_POSITION") return SemanticCategory::Position;
    if (sem.name == "COLOR" || sem.name == "SV_TARGET") return SemanticCategory::Color;
    if (sem.name == "TEXCOORD") return SemanticCategory::TexCoord;
    if (sem.name == "NORMAL") return SemanticCategory::Normal;
    if (sem.name == "TANGENT") return SemanticCategory::Tangent;
    if (sem.name == "BINORMAL") return SemanticCategory::Binormal;
    if (sem.name == "BLENDWEIGHT") return SemanticCategory::BlendWeight;
    if (sem.name == "BLENDINDICES") return SemanticCategory::BlendIndices;
    if (sem.name == "DEPTH" || sem.name == "SV_DEPTH") return SemanticCategory::Depth;
    if (sem.name == "FOG") return SemanticCategory::Fog;
    if (sem.name == "PSIZE" || sem.name == "SV_POINTSIZE") return SemanticCategory::PointSize;
    // PSP2/Vita additional semantics
    if (sem.name == "INDEX" || sem.name == "SV_VERTEXID") return SemanticCategory::VertexIndex;
    if (sem.name == "INSTANCE" || sem.name == "SV_INSTANCEID") return SemanticCategory::InstanceIndex;
    if (sem.name == "SPRITECOORD" || sem.name == "POINTCOORD") return SemanticCategory::SpriteCoord;
    if (sem.name == "FRAGCOLOR") return SemanticCategory::FragColor;
    if (sem.name == "FACE" || sem.name == "VFACE" || sem.name == "SV_ISFRONTFACE") return SemanticCategory::Face;
    if (sem.name == "WPOS" || sem.name == "VPOS") return SemanticCategory::WorldPosition;
    // Clip planes CLP0-CLP7
    if (sem.name.length() >= 3 && sem.name.substr(0, 3) == "CLP") return SemanticCategory::ClipPlane;
    // Handle _HALF and _CENTROID suffixes
    if (sem.name.find("_HALF") != std::string::npos) return SemanticCategory::TexCoord;
    if (sem.name.find("_CENTROID") != std::string::npos)
    {
        // Extract base semantic before _CENTROID
        std::string base = sem.name.substr(0, sem.name.find("_CENTROID"));
        if (base == "COLOR") return SemanticCategory::Color;
        if (base == "TEXCOORD") return SemanticCategory::TexCoord;
        if (base == "FOG") return SemanticCategory::Fog;
        if (base == "WPOS") return SemanticCategory::WorldPosition;
    }
    return SemanticCategory::Other;
}

bool isValidSwizzle(const std::string& swizzle, int maxComponents)
{
    if (swizzle.empty() || swizzle.length() > 4)
    {
        return false;
    }

    // Check for valid swizzle characters
    bool usesXYZW = false;
    bool usesRGBA = false;
    bool usesSTPQ = false;

    for (char c : swizzle)
    {
        int index = -1;
        switch (c)
        {
        case 'x': index = 0; usesXYZW = true; break;
        case 'y': index = 1; usesXYZW = true; break;
        case 'z': index = 2; usesXYZW = true; break;
        case 'w': index = 3; usesXYZW = true; break;
        case 'r': index = 0; usesRGBA = true; break;
        case 'g': index = 1; usesRGBA = true; break;
        case 'b': index = 2; usesRGBA = true; break;
        case 'a': index = 3; usesRGBA = true; break;
        case 's': index = 0; usesSTPQ = true; break;
        case 't': index = 1; usesSTPQ = true; break;
        case 'p': index = 2; usesSTPQ = true; break;
        case 'q': index = 3; usesSTPQ = true; break;
        default:
            return false;
        }

        if (index >= maxComponents)
        {
            return false;
        }
    }

    // Can't mix swizzle sets
    int setsUsed = (usesXYZW ? 1 : 0) + (usesRGBA ? 1 : 0) + (usesSTPQ ? 1 : 0);
    if (setsUsed > 1)
    {
        return false;
    }

    return true;
}

bool parseSwizzle(const std::string& swizzle, int swizzleIndices[4], int& length)
{
    length = static_cast<int>(swizzle.length());
    if (length == 0 || length > 4)
    {
        return false;
    }

    for (int i = 0; i < length; ++i)
    {
        char c = std::tolower(swizzle[i]);
        switch (c)
        {
        case 'x': case 'r': case 's': swizzleIndices[i] = 0; break;
        case 'y': case 'g': case 't': swizzleIndices[i] = 1; break;
        case 'z': case 'b': case 'p': swizzleIndices[i] = 2; break;
        case 'w': case 'a': case 'q': swizzleIndices[i] = 3; break;
        default:
            return false;
        }
    }

    return true;
}

} // namespace SemanticUtils
