#pragma once

#include "lexer.h"
#include "ast.h"
#include <vector>
#include <string>
#include <memory>
#include <set>
#include <unordered_set>
#include <unordered_map>
#include <optional>
#include <functional>

// Parser error information
struct ParseError
{
    SourceLocation loc;
    std::string message;
    bool isWarning = false;
};

// Parser configuration
struct ParserConfig
{
    bool verboseErrors = true;
    bool continueOnError = true;  // Try to recover and continue parsing
    int maxErrors = 50;
    // --extension=declarator-types: a later declarator in a list keeps the
    // declared type instead of the established compiler's last-named-type rule.
    bool standardDeclaratorTypes = false;
    // Driver-owned dialect policy. The hint is composed from its extension
    // registry; other users of this frontend need not expose that extension.
    bool helperStaticParameters = false;
    std::string staticParameterEnableFlag;
    std::string entryPointName = "main";
    bool glslTypes = false;
    std::string glslTypeEnableFlag;
};

// Recursive descent parser for Cg shader language
class Parser
{
public:
    explicit Parser(const std::vector<Token>& tokens, const std::string& filename = "<input>");

    // Main entry point - parse entire translation unit
    std::unique_ptr<TranslationUnit> parse();

    // Configuration
    void setConfig(const ParserConfig& config) { this->config = config; }

    // Error access
    bool hasErrors() const { return !errors.empty(); }
    const std::vector<ParseError>& getErrors() const { return errors; }
    void printErrors() const;

private:
    // Token stream
    std::vector<Token> tokens;
    size_t current = 0;
    std::string filename;

    // Configuration and state
    ParserConfig config;
    std::vector<ParseError> errors;
    bool panicMode = false;
    // Set once the error cap is reached; error() then unwinds to parse().
    bool abandoned = false;

    // Known type names (built-in + user-defined structs/typedefs)
    std::unordered_set<std::string> typeNames;
    // Source-order aliases are expanded at each use for all AST/IR consumers.
    std::unordered_map<std::string, std::shared_ptr<TypeNode>> typeAliases_;
    // Optional spellings are fallback names, never injected into typeNames.
    // Track lexical value/function bindings separately from constant extents.
    std::vector<std::unordered_set<std::string>> optionalTypeShadows_{1};
    std::unordered_set<std::string> globalValueNames_;
    void collectGlobalValueNames();
    int afterOptionalTypeSuffix() const;
    std::shared_ptr<TypeNode> optionalType(const std::string& name) const;

    // ========================================================================
    // Token utilities
    // ========================================================================

    bool isAtEnd() const;
    const Token& peek(int offset = 0) const;
    const Token& previous() const;
    const Token& advance();
    bool check(TokenType type) const;
    bool match(TokenType type);
    bool match(std::initializer_list<TokenType> types);
    Token consume(TokenType type, const std::string& message);
    SourceLocation currentLocation() const;
    SourceLocation tokenLocation(const Token& token) const;

    // ========================================================================
    // Error handling
    // ========================================================================

    void error(const std::string& message);
    void error(const SourceLocation& loc, const std::string& message);
    void warning(const std::string& message);
    void synchronize();  // Error recovery - skip to next statement/declaration boundary

    // ========================================================================
    // Type parsing
    // ========================================================================

    bool isTypeName(bool expressionContext = false) const;
    bool isTypeStart() const;
    std::shared_ptr<TypeNode> parseType();
    std::shared_ptr<TypeNode> parseBaseType();
    std::shared_ptr<TypeNode> parseArrayType(std::shared_ptr<TypeNode> elementType);
    std::shared_ptr<TypeNode> parseArraySuffixes(std::shared_ptr<TypeNode> type);
    void retypeShadowedTypeNames();
    void moveStructDefinitions();
    std::set<size_t> shadowedTypeTokens_;
    BaseType tokenToBaseType(TokenType type) const;

    // ========================================================================
    // Declaration parsing
    // ========================================================================

    std::unique_ptr<DeclNode> parseDeclaration();
    // `extraDeclarations`, when given, receives the SECOND and later
    // declarators of a comma-separated declaration - `float g1, g2;` is
    // one declaration with two names and both are declared.  Returning
    // only the first is what made the second read as undeclared
    // (multiple-declarators).
    std::unique_ptr<DeclNode> parseTopLevelDeclaration(
        std::vector<std::unique_ptr<DeclNode>>* extraDeclarations = nullptr);
    std::unique_ptr<StructDecl> parseStructDeclaration(
        std::vector<std::unique_ptr<DeclNode>>* extraDeclarations);
    bool atStructTypeName() const;
    // `struct` [name] `{` fields `}` and nothing after it, so the two
    // spellings that differ only in what FOLLOWS the body can share it.
    std::unique_ptr<StructDecl> parseStructBody();
    // Returns a StructDecl for `typedef struct { ... } Name;` and a
    // TypedefDecl otherwise, so the return type is the common base.
    // `extraDeclarations` receives the alias of a tagged `typedef struct Tag
    // { ... } Name;` (the struct itself is the returned declaration).
    std::unique_ptr<DeclNode> parseTypedefDeclaration(
        std::vector<std::unique_ptr<DeclNode>>* extraDeclarations = nullptr);
    std::unique_ptr<DeclNode> parseVariableOrFunctionDeclaration(
        std::vector<std::unique_ptr<DeclNode>>* extraDeclarations = nullptr);
    std::unique_ptr<FunctionDecl> parseFunctionDeclaration(
        SourceLocation loc,
        std::shared_ptr<TypeNode> returnType,
        const std::string& name,
        StorageQualifier storage);
    std::unique_ptr<VarDecl> parseVariableDeclaration(
        SourceLocation loc,
        std::shared_ptr<TypeNode> type,
        const std::string& name,
        StorageQualifier storage);
    std::vector<std::unique_ptr<VarDecl>> parseMultipleVariableDeclarations(
        SourceLocation loc,
        std::shared_ptr<TypeNode> type,
        const std::string& firstName,
        StorageQualifier storage);
    std::unique_ptr<ParamDecl> parseParameter(bool selectedEntry);
    std::vector<std::unique_ptr<ParamDecl>> parseParameterList(bool selectedEntry);

    // Storage qualifiers and attributes
    // `sawInline`, when given, reports whether an `inline` keyword was
    // swallowed; `inline` has no storage meaning, so the caller rules on
    // whether it is legal (a function ignores it, anything else refuses).
    StorageQualifier parseStorageQualifier(bool* sawInline = nullptr);
    struct DeclQualifiers
    {
        bool isConst = false, isStatic = false, isUniform = false, isExtern = false, isInline = false;
        StorageQualifier direction = StorageQualifier::None;
        bool any() const
        {
            return isConst || isStatic || isUniform || isExtern || direction != StorageQualifier::None;
        }
        StorageQualifier storage() const
        {
            return isConst ? StorageQualifier::Const
                 : isStatic ? StorageQualifier::Static
                 : isUniform ? StorageQualifier::Uniform
                 : isExtern ? StorageQualifier::Extern : direction;
        }
    };
    // Of the declaration being parsed: set by parseStorageQualifier and
    // swallowAfterTypeQualifiers, read by parseVariableDeclaration.
    DeclQualifiers qualifiers_;
    void readQualifiers();
    // Qualifiers after the type; returns whether there was an inline.
    bool swallowAfterTypeQualifiers(StorageQualifier& storage);
    // Integral compile-time constants visible to array extents, innermost
    // scope last: a `static const int` with a constant initialiser maps to
    // its value and whether it is unsigned; any other declaration of the name maps to nullopt so it
    // shadows an outer constant.
    std::vector<std::unordered_map<std::string, std::optional<std::pair<long long, bool>>>> constScopes_{1};
    enum class ConstEval { Ok, NotConstant, NotIntegral };
    ConstEval evalConstInt(const ExprNode* e, long long& out, bool& isUnsigned) const;
    // Every type parseType() produces, counted: a declarator list takes the
    // LAST type named in an earlier initializer (parseMultipleVariableDeclarations).
    std::shared_ptr<TypeNode> lastParsedType_;
    unsigned typesParsed_ = 0;
    Semantic parseSemantic();
    VitaAttributes parseVitaAttributes();
    void skipGccAttributes();  // Skip __attribute__((...)) clauses

    // ========================================================================
    // Statement parsing
    // ========================================================================

    std::unique_ptr<StmtNode> parseStatement();
    std::unique_ptr<BlockStmt> parseBlock();
    std::unique_ptr<StmtNode> parseIfStatement();
    std::unique_ptr<StmtNode> parseForStatement();
    std::unique_ptr<StmtNode> parseWhileStatement();
    std::unique_ptr<StmtNode> parseDoWhileStatement();
    std::unique_ptr<StmtNode> parseSwitchStatement();
    std::unique_ptr<StmtNode> parseReturnStatement();
    std::unique_ptr<StmtNode> parseBreakStatement();
    std::unique_ptr<StmtNode> parseContinueStatement();
    std::unique_ptr<StmtNode> parseDiscardStatement();
    std::unique_ptr<StmtNode> parseExpressionOrDeclStatement();

    // ========================================================================
    // Expression parsing (precedence climbing)
    // ========================================================================

    std::unique_ptr<ExprNode> parseExpression();
    std::unique_ptr<ExprNode> parseAssignmentExpression();
    std::unique_ptr<ExprNode> parseTernaryExpression();
    std::unique_ptr<ExprNode> parseLogicalOrExpression();
    std::unique_ptr<ExprNode> parseLogicalAndExpression();
    std::unique_ptr<ExprNode> parseBitwiseOrExpression();
    std::unique_ptr<ExprNode> parseBitwiseXorExpression();
    std::unique_ptr<ExprNode> parseBitwiseAndExpression();
    std::unique_ptr<ExprNode> parseEqualityExpression();
    std::unique_ptr<ExprNode> parseRelationalExpression();
    std::unique_ptr<ExprNode> parseShiftExpression();
    std::unique_ptr<ExprNode> parseAdditiveExpression();
    std::unique_ptr<ExprNode> parseMultiplicativeExpression();
    std::unique_ptr<ExprNode> parseUnaryExpression();
    std::unique_ptr<ExprNode> parsePostfixExpression();
    std::unique_ptr<ExprNode> parsePrimaryExpression();

    // Expression helpers
    std::unique_ptr<ExprNode> parseCallExpression(SourceLocation loc, const std::string& name);
    std::unique_ptr<ExprNode> parseConstructorExpression(std::shared_ptr<TypeNode> type);
    std::unique_ptr<ExprNode> parseBracedInitializerExpression(std::shared_ptr<TypeNode> type);
    std::vector<std::unique_ptr<ExprNode>> parseArgumentList();

    // ========================================================================
    // Literal parsing
    // ========================================================================

    std::unique_ptr<LiteralExpr> parseNumberLiteral();
    std::unique_ptr<LiteralExpr> parseIntegerLiteral(const SourceLocation& loc, std::string digits);
    std::unique_ptr<LiteralExpr> parseBoolLiteral(bool value);

    // ========================================================================
    // Initialization
    // ========================================================================

    void initBuiltinTypes();
};

// Convenience function to parse source code directly
std::unique_ptr<TranslationUnit> parseShaderSource(
    const std::string& source,
    const std::string& filename = "<input>",
    std::vector<ParseError>* outErrors = nullptr,
    const ParserConfig& config = ParserConfig{});
