#pragma once

#include "ir.h"
#include "ast.h"
#include "semantic.h"
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <stack>
#include <vector>
#include <optional>
#include <functional>

// ============================================================================
// IR Builder - Converts AST to IR
// ============================================================================

class IRBuilder
{
public:
    IRBuilder();
    ~IRBuilder();

    // Build IR from a translation unit after semantic analysis
    std::unique_ptr<IRModule> build(TranslationUnit& unit, const SemanticAnalyzer& semantic);

    // Get errors during IR generation
    const std::vector<std::string>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }

    // A fixed-count fragment loop whose expansion would be large is kept as
    // a hardware loop (static-loop-regions).  The driver turns this off and
    // builds again when a program that kept one fails to compile, so keeping
    // a loop never costs acceptance.
    void setKeepStaticLoops(bool keep) { keepStaticLoops_ = keep; }
    // A fragment entry that returns from inside an if (entry-early-returns):
    // when set, its body is built as an inlined helper's is, so the returns
    // merge into one result through selects.  The driver sets it only after
    // the ordinary build failed to emit.
    void setMergeEntryReturns(bool merge) { mergeEntryReturns_ = merge; }
    bool entryReturnsInsideIf() const { return entryReturnsInsideIf_; }
    int staticLoopsKept() const { return staticLoopsKept_; }
    // Notes for the person who compiles ("[ir_builder] ..."), one line each
    // without its line end.  The builder does not print them: the driver may
    // build one source several times and shows a line once.
    const std::vector<std::string>& notes() const { return notes_; }

    // Type conversion helpers
    static IRTypeInfo getIRType(const CgType& cgType);
    static IRTypeInfo getIRType(TypeNode* typeNode);

private:
    std::unique_ptr<IRModule> module_;
    IRFunction* currentFunction_ = nullptr;
    FunctionDecl* currentFunctionDecl_ = nullptr;
    IRBasicBlock* currentBlock_ = nullptr;
    const SemanticAnalyzer* semantic_ = nullptr;
    // Narrow evaluator for a file-scope const's initialiser.  False means
    // the value could not be computed, which the call site REFUSES rather
    // than compiling as zero.
    static bool evaluateConstInitializer(const ExprNode* init,
                                         std::vector<float>& out);
    static bool evaluateConstIntInitializer(const ExprNode* init,
                                            std::vector<int64_t>& out);
    // `module` lets an identifier in the initialiser resolve to a file-scope
    // const that was already folded (file-scope-initializer-fold); without it identifiers are
    // not constants.
    static bool evaluateConstInitializerTyped(const ExprNode* init,
                                              const TypeNode* declType,
                                              std::vector<float>& floatOut,
                                              std::vector<int64_t>& intOut,
                                              IRModule* module = nullptr,
                                              bool allowBuiltinCalls = true);

    // Value mapping from AST to IR
    std::unordered_map<DeclNode*, IRValueID> declToValue_;
    // ================================================================
    // PER-SCOPE STATE, in ONE place (inline-scope-state).  Every map that binds a
    // NAME to a value lives in ScopeState, and every scope boundary handles
    // the whole struct - the three boundaries are the rows of this table,
    // and a new map is wrong until it has an answer in every cell (block exit
    // is keyed on the names the block DECLARED, never on the keys it touched):
    //
    //   map                   function entry  if-join (buildIfStmt)   inline call                 block exit (buildBlockStmt)
    //   names                 clear()         snapshot/restore/join   save/restore + propagate    declared names restored/unbound
    //   arrays                clear()         join PER ELEMENT "a[i]" save/restore + propagate    declared names restored/unbound
    //   shadowedGlobals       clear()         join "G@"               save/restore + propagate    entries the block created UNSTASHED
    //   shadowedGlobalArrays  clear()         join "B@[i]"            save/restore + propagate    entries the block created UNSTASHED
    //
    // History: nameToValue_ was joined from the start; localArrayValues_
    // was not snapshotted, restored or joined for as long as it existed
    // (local-array-conditional-store - a conditional element store applied unconditionally);
    // the two stash maps were added and missed the SAME way within an hour
    // (user-function-inlining review).  The aliases below keep the historical member
    // names so the ~60 binding sites read unchanged; the struct is what the
    // boundaries copy, so a fifth map added HERE is carried everywhere, and
    // one added anywhere else is the bug this comment exists to prevent.
    struct ScopeState
    {
        std::unordered_map<std::string, IRValueID> names;
        std::unordered_map<std::string, std::vector<IRValueID>> arrays;
        // A file-scope variable a caller-local SHADOWS keeps its own binding
        // here while the local owns the name in `names` / `arrays`: an
        // inlined helper that names the global is bound to these for its
        // body, and its writes come back here, not to the local.
        // InvalidIRValue / an empty vector means "shadowed, never assigned"
        // - the helper's read must then fall through to the global load.
        std::unordered_map<std::string, IRValueID> shadowedGlobals;
        std::unordered_map<std::string, std::vector<IRValueID>> shadowedGlobalArrays;
        // An inlined helper's array PARAMETER bound to a file-scope uniform
        // array by name: indexing the parameter reads the global's element.
        // Valid only while the parameter still holds the value it was bound
        // to (a write or a shadowing local ends it).  param -> (global, value).
        std::unordered_map<std::string, std::pair<std::string, IRValueID>> uniformArrayAliases;
        // The elements that a parameter given a uniform array starts with, in
        // a helper that writes to it, and the value it is bound to.  Until
        // one of them changes the parameter is read as the uniform, which
        // also takes a run-time index.
        std::unordered_map<std::string, std::pair<std::vector<IRValueID>, IRValueID>> uniformElements;
        bool uniformElementsKept(const std::string& name) const;
        bool uniformElementsChanged(const std::string& name) const;

        void clear()
        {
            names.clear(); arrays.clear();
            shadowedGlobals.clear(); shadowedGlobalArrays.clear();
            uniformArrayAliases.clear(); uniformElements.clear();
        }
        // The if-join works over ONE flat map of join keys: a name is its
        // own key, an array element is "a[i]", a stashed global "G@" and a
        // stashed element "B@[i]" ('[' and '@' cannot occur in identifiers).
        // Only bound values fold; unfold() puts the joined values back.
        std::unordered_map<std::string, IRValueID> fold() const;
        void unfold(std::unordered_map<std::string, IRValueID>& joined);
    };
    ScopeState scope_;
    std::unordered_map<std::string, IRValueID>& nameToValue_ = scope_.names;
    // Immutable, function-local identities of unwritten vector-field bases.
    // Assignments replace nameToValue_ bindings; this set needs no branch snapshot.
    std::unordered_set<IRValueID> undefinedFieldBases_;
    // Implicit {provisionalBase, slotCount} of each semantic-less member of the
    // entry's returned struct that a return writes (TEXCOORD in a vertex program,
    // COLOR in a fragment program), fixed at its first return so every return agrees.
    std::unordered_map<std::string, std::pair<int, int>> implicitOutputIndex_;
    int nextProvisionalOutputIndex_ = 0;
    // Uniform struct ENTRY parameters flattened into one uniform per member
    // (uniform-struct-entry-parameter): the name has no whole-struct value,
    // only `name.member...` bindings, so a whole-struct copy copies those.
    std::unordered_set<std::string> flattenedUniformStructParams_;
    // Helper parameters currently bound to a struct VALUE rather than to
    // (a path into) an entry struct input (struct-value-argument): set or
    // cleared at every binding of the parameter, read while its body is built.
    std::unordered_set<const ParamDecl*> valueStructParams_;
    // Values an inlined call returns (t_8c4a982e): the inputs they depend
    // on claim an implicit TEXCOORD even when the call's result is dead.
    std::vector<IRValueID> implicitClaimRoots_;
    // Argument i of the call is a flattened uniform struct parameter passed
    // whole to a struct-typed in parameter: bound member by member.
    bool flattenedStructArgument(const CallExpr* call, size_t i);
    // The expression an expression STATEMENT is evaluating: a whole-struct
    // copy of a flattened parameter has no value, so it is accepted only
    // there (or as a link of that statement's assignment chain).
    const ExprNode* statementExpr_ = nullptr;
    std::unordered_map<std::string, std::vector<IRValueID>>& localArrayValues_ = scope_.arrays;
    std::unordered_map<std::string, IRValueID>& shadowedGlobals_ = scope_.shadowedGlobals;
    std::unordered_map<std::string, std::vector<IRValueID>>& shadowedGlobalArrays_ = scope_.shadowedGlobalArrays;
    // Move a file-scope variable's binding into the stash when the current
    // function binds that name itself (a local or a parameter); no-op if
    // the name is not a global or is already stashed.
    void stashShadowedGlobal(const std::string& name);
    // BLOCK EXIT (dead-branch-local-predication): the names each open block DECLARED, one set per
    // block, pushed by buildBlockStmt and filled by buildDeclStmt as it reaches
    // each declarator - never pre-scanned, so a use before the declaration still
    // names the outer binding (measurement: `float4 r = G; float4 G = ...` reads the
    // global).  At block exit exactly these names are undone; every other key
    // the block touched (assignments to outer names, struct-field bases, loop
    // counters, join-time loads) is the block's effect on its enclosing scope
    // and survives.  An inlined helper pushes its own frame so its top-level
    // locals never land in the caller's block.
    std::vector<std::unordered_set<std::string>> blockDeclared_;
    void exitBlockBinding(const std::string& name, const ScopeState& pre);
    std::unordered_map<IRValueID, IRValueID> identityPrefixSwizzleBase_;
    std::vector<FunctionDecl*> inlineStack_;
    int inlineReturnDepth_ = 0;   // nested run-time returns being lowered (runInlineStatements)
    // Statements an enclosing arm / constant branch still runs after the
    // current list (a nested run-time return runs them inside its arms),
    // and whether that happened.  Per inlined helper.
    std::vector<StmtNode*> inlineContinuation_;
    bool inlineContinuationRun_ = false;
    size_t inlineContinuationFrame_ = 0;   // blockDeclared_ depth the continuation was captured at
    // A helper that RETURNED A STRUCT BY VALUE carries its tracked fields
    // (the per-element arrays and leaf bindings of `return p;`) back to the
    // caller instead of losing them at the scope restore below the call.
    //
    // `inlineStructReturnBaseSet_` is the CUMULATIVE set of struct-local
    // names this inliner body RETURNS BY VALUE across every return statement
    // it builds (single-`return p;` shape: one name; `if (c) return p;
    // return r;` shape: two).  Each inlining frame snapshots the set before
    // building its body, and takes the difference with the set after, to
    // scope this body's base names.  A nested helper called from a body
    // (e.g. `compute` inside `computePlan`) has its own snapshot boundary
    // and never leaks into the outer callee's base set.
    //
    // The remap under the caller's destination is installed ONLY when this
    // body's base set has exactly ONE name AND the frame built ZERO non-local
    // returns (see inlineStructReturnNonlocalCount_) - the callee returns
    // exactly one struct local, and no other arm (a call, a constructor, a
    // member, a ternary, or a parameter) is being picked at run time.
    // When the set has MORE THAN ONE name (a per-arm choice the runtime
    // makes), each arm names a DIFFERENT local and the caller cannot know
    // which arm the inliner's `result` corresponds to; in that case the
    // inliner must NOT remap (leaving the caller's copy to fire the correct
    // member-array-storage refusal), never installing one arm's storage on
    // top of the other's.
    //
    // `structReturnDest_` binds the caller's destination local (`q` in
    // `Plan q = compute(...)`) to the EXACT CallExpr being initialised.
    // buildDeclStmt records it, keyed by the CallExpr it is evaluating; an
    // inlining frame reads it only for its own `expr`.  A nested inliner -
    // a helper called from a body, or a call that is an ARGUMENT (e.g.
    // compute in `Plan q = wrap(compute(t))`, inlined while wrap's argument
    // is being built, ahead of wrap's own frame) - looks its own CallExpr
    // up and finds nothing, so it can never claim the caller's
    // destination.  A single global name (the earlier design) would let
    // that nested inliner run first, consume the name, and install ITS
    // returned struct's storage onto the caller's `q` - a silent wrong
    // value.
    // `structReturnInstalled_` records which CallExprs had their struct
    // return installed, so buildDeclStmt skips the caller-side copy for
    // exactly that call.
    // `inlineStructReturnNonlocalCount_` counts every struct return a frame
    // builds that does NOT name a local (a call, a constructor, a member, a
    // ternary, or a parameter).  Such a return adds no base name, yet it is
    // one of "the struct returns this frame builds" - the arm the caller
    // cannot see.  The remap is installed only when the frame built exactly
    // ONE base-name return AND ZERO non-locals (inlineStructReturnBaseSet
    // size one, this counter zero).  A mixed frame like `if (c) return mk(a);
    // return r;` (one base name, one non-local) refuses instead of installing
    // r on top of the mk(a) arm.
    std::unordered_set<std::string> inlineStructReturnBaseSet_;
    std::unordered_map<const CallExpr*, std::string> structReturnDest_;
    std::unordered_set<const CallExpr*> structReturnInstalled_;
    size_t inlineStructReturnNonlocalCount_ = 0;
    // A unique-per-call-expression counter for the synthetic destination name
    // claimed by a member read directly off a struct-returning call (shape B).
    // A counter, not the CallExpr address, so the name is the same string on
    // every host and every run.
    size_t structReturnSerial_ = 0;
    // A struct-returning call as an argument or as the value of an assignment,
    // and the name the members of its result have until that is done.
    std::unordered_map<const ExprNode*, std::string> structCallNames_;
    class KeptStructCalls
    {
    public:
        explicit KeptStructCalls(IRBuilder& builder) : builder_(builder) {}
        KeptStructCalls(const KeptStructCalls&) = delete;
        KeptStructCalls& operator=(const KeptStructCalls&) = delete;
        ~KeptStructCalls();
        static bool returnsStruct(IRBuilder& builder, const ExprNode* expr);
        ExprNode* memberOf(ExprNode* expr) const;
        IRValueID build(ExprNode* call);
    private:
        IRBuilder& builder_;
        std::vector<std::pair<const ExprNode*, std::string>> calls_;
    };
    // The blockDeclared_ index of the inlining frame being built: its callee's
    // top-level block.  A struct return counts as returning a LOCAL only when
    // that local is declared at this level (see the return statement).
    size_t inlineFrameTopBlock_ = 0;
    // Declaration identity prevents a local shadow from using a global's initializer.
    std::unordered_set<const DeclNode*> globalDeclarations_;
    // Mutable statics whose initialiser the constant evaluator could not
    // fold; built at the entry's start instead (buildFunction).
    std::vector<VarDecl*> runtimeStaticInits_;
    // Where the start value of an element of a static array of structs is.
    std::unordered_map<const VarDecl*, std::unique_ptr<ExprNode>*> startValueSlots_;
    class BorrowedStartValue
    {
    public:
        BorrowedStartValue(IRBuilder& builder, VarDecl& element);
        ~BorrowedStartValue();
        BorrowedStartValue(const BorrowedStartValue&) = delete;
        BorrowedStartValue& operator=(const BorrowedStartValue&) = delete;
    private:
        VarDecl& element_;
        std::unique_ptr<ExprNode>* slot_ = nullptr;
    };
    std::vector<std::string> depthDecodeUniforms_;
    // Source text is the wrong boundary for short-circuit hazards:
    // a precomputed sqrt predicate is already eager, while an inlined
    // helper called from a logical RHS is still protected by the RHS.
    // Tag instructions by where they are emitted so lowering can refuse
    // only work source semantics would have skipped.
    int shortCircuitRhsDepth_ = 0;

    // Break/continue targets for loops
    struct LoopContext
    {
        IRBasicBlock* continueTarget;
        IRBasicBlock* breakTarget;
        // A statically expanded loop has no blocks to branch to: its break
        // and continue set these bool bindings, and the statements they
        // skip are built under a guard on them (static-loop-early-exit).
        bool flagged = false;
        std::string breakFlag;
        std::string continueFlag;
    };
    std::stack<LoopContext> loopStack_;
    int earlyExitCounter_ = 0;
    void buildUnderExitFlags(std::unique_ptr<StmtNode>& slot, bool continueToo);

    // Label counter for unique block names
    int labelCounter_ = 0;

    // Errors
    std::vector<std::string> errors_;

    // Error reporting
    void error(const std::string& msg);
    void error(const SourceLocation& loc, const std::string& msg);

    // Label generation
    std::string makeLabel(const std::string& prefix);

    // Module building
    void buildGlobals(TranslationUnit& unit);
    void buildFunction(FunctionDecl* decl);

    // True for a FRAGMENT entry's `out` parameter declared with no
    // semantic, which binds to COLOR the way the established compiler binds
    // it (implicit-colour-output).  Consulted wherever a parameter's semantic decides
    // whether a store is emitted.
    bool isDefaultedFragmentOutput(const ParamDecl* param) const;
    void bindImplicitOutputs(FunctionDecl* decl);
    void checkEntryOutputSemantics(const FunctionDecl* decl);

    // Statement building
    void buildStmt(StmtNode* stmt);
    void buildBlockStmt(BlockStmt* stmt);
    void buildIfStmt(IfStmt* stmt);
    void buildForStmt(ForStmt* stmt);
    // Static-count for-loop unroll. Returns true if the loop was fully
    // unrolled into straight-line IR — caller skips the real-branch path.
    bool tryUnrollStaticFor(ForStmt* stmt);
    bool tryExpandConstantLoop(StmtNode* init, ExprNode* condition, ExprNode* increment, StmtNode* body, bool testFirst);
    int constantLoopDepth_ = 0;        // loops being expanded round by round
    // The half sums and differences made in such a loop: result, operands and
    // their values.  They tell the step of a half counter.
    struct HalfSum { IRValueID left, right; double leftValue, rightValue; bool difference; };
    std::unordered_map<IRValueID, HalfSum> halfSums_;
    bool constantLoopFailed_ = false;  // one loop could not be expanded: the program is refused anyway
    // A fragment `for` that cannot be expanded becomes a hardware loop
    // region (IROp::LoopCarry .. LoopOut, ir.h).  Returns false, having
    // built nothing, when the loop is outside the admitted shape.
    // With a plan the trip count is already proven (tryUnrollStaticFor):
    // LOOP {trips, 0, 1} with no header test, and `headBreak` - the body's
    // leading `if (c) break;` - as the BRK at the head of every iteration.
    struct StaticLoopPlan { int trips = 0; IfStmt* headBreak = nullptr; };
    bool tryBuildHardwareLoop(ForStmt* stmt, const StaticLoopPlan* plan = nullptr);
    bool keepStaticLoops_ = true;
    bool mergeEntryReturns_ = false;
    bool entryReturnsInsideIf_ = false;
    int staticLoopsKept_ = 0;
    std::vector<std::string> notes_;
    void note(std::string line) { notes_.push_back(std::move(line)); }
    // arrayStorageKey resolving a row index bound to an integer constant.
    bool storageKey(ExprNode* expr, std::string& key);

    // A local array of structs is one struct variable for each element, named
    // "z#1": brackets in a name stand for tracked array elements (fold()).
    // While a statement is built, StructElements puts those variables in the
    // place of `z[1]`, so that everything known about structs holds for them.
    class StructElements;
    std::unordered_map<const DeclNode*, std::vector<std::unique_ptr<VarDecl>>> structArrays_;
    // The `z[i]` a variable stands for: a loop's body, or the rest of a
    // helper, can be built again while an outer replacement is in place.
    std::unordered_map<const ExprNode*, IndexExpr*> elementOrigins_;
    // Replaced nodes stay alive; other maps are keyed by their address.
    std::vector<std::unique_ptr<ExprNode>> spentElements_;
    std::vector<std::unique_ptr<VarDecl>> unknownElements_;   // z[i] with no known i
    TypeNode* structArrayElement(TypeNode* type);
    void makeStructElements(const DeclNode* declaration, TypeNode* type);
    void declareStaticStructArray(VarDecl& decl);
    static std::string structElementPrefix(const std::vector<std::unique_ptr<VarDecl>>& elements);
    IRValueID buildStartValue(VarDecl& decl);
    std::vector<const ExprNode*> memberDefaults(const ExprNode* value, const std::vector<StructField>& members,
                                                const std::string& name);
    void setUniformDefault(IRGlobal& global, TypeNode* type, const ExprNode* value);
    void declareStructElements(const DeclNode* declaration, TypeNode* type, ExprNode* initializer);
    std::vector<std::unique_ptr<VarDecl>>* structElementsOf(const ExprNode* expr);
    std::unique_ptr<ExprNode> structElementName(VarDecl* element, const SourceLocation& loc);
    bool structElementIndex(IndexExpr* expr, const ExprNode* whole, size_t count, size_t& index);
    bool statementWrites(const ExprNode* whole, const std::set<const DeclNode*>& variables) const;
    VarDecl* declareUnknownElement(const VarDecl* like, const SourceLocation& loc);
    void forgetStructValues(const std::string& name, TypeNode* type);
    bool assignStructArray(ExprNode* expr);
    // The value of a uniform struct that has no plain member names, `l[1]` or
    // one with arrays, is read into a hidden variable before the statement.
    std::vector<std::unique_ptr<VarDecl>> uniformSnapshots_;
    std::unique_ptr<ExprNode> uniformStructSnapshot(ExprNode* source, const ExprNode* whole);
    // Values bound to names a hardware loop's body assigned without
    // carrying them: reading one after the loop is refused by name.
    std::unordered_set<IRValueID> loopPoison_;
    int hardwareLoopDepth_ = 0;
    // The run-time conditions of the if-arms being built, innermost last,
    // with the arm's polarity (then = true).  A flattened if executes both
    // arms, so a vertex branch loop inside one ANDs these into its exit
    // test (VP-CF, review S3-CONTROL): an untaken arm's loop takes zero trips
    // instead of running - unboundedly - for a result the join discards.
    std::vector<std::pair<IRValueID, bool>> armConditions_;
    void buildWhileStmt(WhileStmt* stmt);
    void buildDoWhileStmt(DoWhileStmt* stmt);
    void buildSwitchStmt(SwitchStmt* stmt);
    void buildReturnStmt(ReturnStmt* stmt);
    void buildBreakStmt(BreakStmt* stmt);
    void buildContinueStmt(ContinueStmt* stmt);
    void buildDiscardStmt(DiscardStmt* stmt);
    void buildExprStmt(ExprStmt* stmt);
    void buildDeclStmt(DeclStmt* stmt);

    // Expression building - returns the IR value ID for the expression result
    IRValueID buildExpr(ExprNode* expr);
    IRValueID buildLiteralExpr(LiteralExpr* expr);
    IRValueID buildIdentifierExpr(IdentifierExpr* expr);
    IRValueID materialiseInitialiser(const IRTypeInfo& type, const std::vector<float>& values,
                                     const std::vector<int64_t>& intValues);
    IRValueID foldStaticConstArrayElement(const IRGlobal& global, int index);
    IRValueID loadUniformElement(const IRGlobal& array, int index, SourceLocation loc);
    void ownUniformElements(ParamDecl* param);
    void forgetRows(ExprNode* row);
    bool aliasesUniformArray(const ExprNode* array) const;
    std::string uniformMemberArray(ExprNode* array);
    // h[1], h[1].p or h[1].q of a file-scope array of uniform structs, by the
    // name of its uniform; empty for anything else and for a run-time index.
    std::string uniformElementPath(ExprNode* expr);
    // Whether the program has written to an element of that array.
    bool uniformElementsWritten(const std::string& array) const;
    bool storeMatrixElements(ExprNode* target, IRValueID value);
    bool matrixElements(ExprNode* target, ExprNode*& matrix, std::vector<std::pair<int, int>>& elements);
    IRValueID constructedLane(IRValueID vector, int lane, const IRTypeInfo& laneType) const;
    bool isMatrixRow(ExprNode* expr);
    bool holdsUnwritten(IRValueID value) const;
    bool insertsIntoUnwritten(IRValueID value) const;
    IRValueID insertedLane(IRValueID vector, int lane, const IRTypeInfo& laneType) const;
    IRValueID joinPartlyWritten(IRValueID condition, IRValueID thenValue, IRValueID elseValue, bool zeroUnwritten);
    bool copyArrayValue(std::unique_ptr<ExprNode>& target, std::unique_ptr<ExprNode>& source);
    std::vector<IRValueID> buildArrayElements(const VarDecl& decl, TypeNode* element, int size,
                                              ConstructorExpr& ctor);
    IRValueID buildBinaryExpr(BinaryExpr* expr);
    IRValueID buildUnaryExpr(UnaryExpr* expr);
    IRValueID buildCallExpr(CallExpr* expr);
    IRValueID buildCallExprImpl(CallExpr* expr);
    bool buildsHelperAlone() const;
    IRValueID floatArgument(ExprNode* argument, const IRTypeInfo& type);
    std::optional<IRValueID> buildExponentialCall(CallExpr* expr);
    void computeClaimedImplicitInputs();
    using StructLeafBindings = std::vector<std::pair<std::string, IRValueID>>;
    bool inlineUserFunctionCall(CallExpr* expr, const std::vector<IRValueID>& args,
                                IRValueID& result,
                                const std::vector<StructLeafBindings>& structArguments);
    bool buildInlineFunctionBody(FunctionDecl* callee, IRValueID& result);
    void buildConditional(ExprNode* condition, SourceLocation loc,
                          const std::function<void()>& thenArm,
                          const std::function<void()>* elseArm);
    // The truth of an if-condition that is a compile-time constant, by the
    // file-scope initialiser evaluator (typed values, static consts only),
    // when no name in it is shadowed by a local or parameter.  nullopt for
    // anything else.
    std::optional<bool> constCondition(const ExprNode* e);
    // True when a constant-evaluable part of a run-time condition is one
    // constCondition declines to fold (precision the established compiler does not use).
    bool conditionFoldHazard(const ExprNode* e);
    bool runInlineStatements(FunctionDecl* callee, const std::vector<StmtNode*>& statements,
                             IRValueID& result, bool& sawReturn);
    IRValueID buildMemberAccessExpr(MemberAccessExpr* expr);
    bool emitInputMemberLoad(const ParamDecl* param, const std::string& member, IRValueID valueId);
    IRValueID buildIndexExpr(IndexExpr* expr);
    IRValueID buildTernaryExpr(TernaryExpr* expr);
    IRValueID buildCastExpr(CastExpr* expr);
    IRValueID wholeNumberInFloat(const IRTypeInfo& from, const IRTypeInfo& to, IRValueID value);
    // Set for the cast to float inside a cast to a whole number only.
    bool wholeThroughFloat_ = false;
    IRValueID buildConstructorExpr(ConstructorExpr* expr);

    // Assignment building (separate because it modifies lvalues)
    IRValueID buildAssignment(ExprNode* target, IRValueID value, const ExprNode* from = nullptr);
    // Index expressions a literal stands in for; put back at the end.
    struct FixedIndices
    {
        std::vector<std::pair<std::unique_ptr<ExprNode>*, std::unique_ptr<ExprNode>>> saved;
        FixedIndices() = default;
        FixedIndices(const FixedIndices&) = delete;
        FixedIndices& operator=(const FixedIndices&) = delete;
        ~FixedIndices() { for (auto& [place, index] : saved) *place = std::move(index); }
    };
    bool fixTargetIndices(ExprNode* target, const std::string& function, FixedIndices& fixed);
    // The index of an element that only the build at a call knows.
    static constexpr int32_t kUnknownElement = -1;
    bool resolveTrackedArrayElement(IndexExpr* expr, std::string& key, int32_t& index);
    void writeTrackedArrayElement(IndexExpr* expr, const std::string& key, int32_t index, IRValueID value);
    IRValueID readTrackedArrayElement(IndexExpr* expr, const std::string& key, int32_t index);
    bool copyArrayAggregate(const std::string& destination, ExprNode* source, TypeNode* type);
    bool buildLocalStructInitializer(const std::string& destination, TypeNode* type, ExprNode* source,
                                     bool replaceExisting = false,
                                     StructLeafBindings* captured = nullptr);
    void emitEntryStructOutputs(ExprNode* target);
    bool hasPlainLeaves(TypeNode* type);
    void bindStaticStructs();
    void buildStaticStruct(VarDecl& decl);
    const ExprNode* scalarOfStructCast(const ExprNode* value);
    bool isFileScopeName(const std::string& key) const;
    bool isFileScopeArray(const std::string& key) const;
    // File-scope `static` struct variables without an initialiser.
    std::unordered_map<std::string, TypeNode*> staticStructs_;
    bool readStructLeaves(TypeNode* type, ExprNode* source, StructLeafBindings& leaves);
    void installStructLeaves(const std::string& destination, TypeNode* type, const StructLeafBindings& leaves);
    void bindUndefinedLeaves(const std::string& destination, TypeNode* type);
    bool assignStructValue(BinaryExpr* expr);
    void storeOutStructs(const SourceLocation& loc);
    // `out` struct parameters of the entry function that are stored at its end.
    std::unordered_set<const ParamDecl*> deferredOutStructs_;
    IRValueID emitScalarNarrowing(const IRTypeInfo& sourceType, const IRTypeInfo& targetType,
                                  IRValueID value, const SourceLocation& loc);
    IRValueID narrowToScalar(TypeNode* declared, ExprNode* valueExpr, IRValueID value);
    IRValueID emitScalarConversion(const IRTypeInfo& fromType, const IRTypeInfo& targetType,
                                   IRValueID lane, const SourceLocation& loc);
    IRValueID coerceAssignmentValue(ExprNode* target, IRValueID value, const ExprNode* from = nullptr);
    IRTypeInfo valueType(IRValueID value) const;
    bool holdsWholeNumbers(IRValueID value, std::unordered_set<IRValueID>& open, bool signedZero) const;
    // A comparison of two integer constants, or nothing when it is left as it is.
    bool integerLanes(IRValueID id, std::vector<int64_t>& out) const;
    bool knownIntegerLanes(IRValueID id, std::vector<int64_t>& out) const;
    // The vector that `v[1] = x` has just built for v: it has v's type and x is
    // converted, so storing it must not convert (and fold) it once more.
    IRValueID elementStore_ = InvalidIRValue;
    // What one search for known numbers has found so far.
    struct LaneSearch
    {
        std::unordered_map<IRValueID, const IRInstruction*> definitions;
        std::unordered_map<uint64_t, std::optional<double>> numbers;
        std::unordered_map<uint64_t, IRValueID> writers;
        // Whole numbers with all their digits (the lanes of an integer vector are
        // rounded floats, with the integers beside them), and + - * of them.
        bool exact = false;
        // The search follows operands by recursion.  A number behind a longer
        // chain than this counts as unknown.
        size_t depth = 0;
        struct Step
        {
            explicit Step(LaneSearch& s) : search(s) { ++search.depth; }
            ~Step() { --search.depth; }
            Step(const Step&) = delete;
            Step& operator=(const Step&) = delete;
            bool tooDeep() const { return search.depth > 1000; }
            LaneSearch& search;
        };
    };
    const IRInstruction* definitionOf(IRValueID id, LaneSearch& search) const;
    size_t laneCount(IRValueID id, LaneSearch& search) const;
    IRValueID laneWriter(IRValueID id, size_t lane, LaneSearch& search) const;
    std::optional<double> numberLane(IRValueID id, size_t lane, LaneSearch& search) const;
    bool numberLanes(IRValueID id, std::vector<double>& out) const;
    IRValueID constantToFixed(IRValueID value);
    IRValueID choiceToFixed(IRValueID value, const ExprNode* from);
    IRValueID knownToNarrow(const ExprNode* expr, const ExprNode* other, IRValueID value);
    IRValueID foldNarrowArithmetic(IROp op, BaseType type, const IRTypeInfo& resultType, IRValueID left,
                                   IRValueID right, bool narrowOperands = true);
    IRValueID foldIntegerNumbers(IROp op, const IRTypeInfo& resultType, IRValueID left, IRValueID right,
                                 bool unsignedOperand = false);
    IRValueID foldBitOperation(IROp op, TypeNode* result, BinaryExpr* expr, IRValueID left, IRValueID right);
    IRValueID compareIntegerConstants(IROp op, const IRTypeInfo& resultType, IRType leftType, IRType rightType,
                                      IRValueID left, IRValueID right);
    // A negative constant int as the unsigned int it converts to.
    IRValueID constantToUnsigned(IRValueID value);
    IRValueID changeSignedness(const IRTypeInfo& sourceType, const IRTypeInfo& targetType, IRValueID value);
    bool exactLanes(IRValueID id, std::vector<double>& out) const;
    IRValueID foldSmallIntegers(IROp op, const IRTypeInfo& type, IRValueID lhs, IRValueID rhs);
    IRValueID smallIntegerConstant(TypeNode* target, IRValueID value, bool fromFloat);
    IRValueID constantAsSmall(const ExprNode* side, BaseType common, IRValueID value);
    IRValueID wholeConstantVector(IRType element, const IRTypeInfo& type, IRValueID value);
    IRValueID convertToInteger(const IRTypeInfo& targetType, IRValueID value, const SourceLocation& loc,
                               bool fromFloat = false);
    IRValueID convertComponents(BaseType target, IRTypeInfo& type, IRValueID value, const SourceLocation& loc);
    IRValueID foldNarrowConstantConversion(TypeNode* target, IRValueID value, const ExprNode* from = nullptr);
    const ExprNode* returnedBy(const CallExpr* call, const FunctionDecl*& function) const;
    const TernaryExpr* choiceBehind(const ExprNode* from) const;
    IRValueID emitScalarVectorBroadcast(const IRTypeInfo& sourceType, const IRTypeInfo& targetType,
                                        IRValueID value, const SourceLocation& loc,
                                        std::optional<BaseType> targetBase = std::nullopt);
    IRValueID emitScalarMatrixBroadcast(const IRTypeInfo& sourceType, const IRTypeInfo& targetType,
                                        IRValueID value, const SourceLocation& loc);
    IRValueID emitMatrixComponents(const IRTypeInfo& sourceType, const IRTypeInfo& targetType,
                                   IRValueID value, const SourceLocation& loc);
    IRValueID prepareFloatMatrixScalar(const IRTypeInfo& sourceType, IRValueID value,
                                      const SourceLocation& loc);

    // Helper to get address/location for lvalue expressions
    struct LValueInfo
    {
        enum class Kind { Local, Global, MemberAccess, ArrayIndex };
        Kind kind;
        IRValueID baseValue;
        std::string memberName;
        int memberIndex;
        IRValueID indexValue;
    };
    LValueInfo getLValueInfo(ExprNode* expr);

    // Instruction emission helpers
    IRValueID constructedInteger(IRValueID vector, int lane, const IRTypeInfo& type);
    IRValueID constructedNumbers(const ExprNode* from, IRValueID vector, const std::vector<int>& lanes, const IRTypeInfo& type);
    IRValueID constructedMatrixRow(IRValueID matrix, int row,
                                    const IRTypeInfo& rowType) const;
    IRValueID emitInstruction(IROp op, const IRTypeInfo& resultType,
                              const std::vector<IRValueID>& operands = {},
                              const SourceLocation& loc = {});
    IRValueID boolFromSum(IRValueID value, IROp compare, const SourceLocation& loc);
    IRValueID emitBinaryOp(IROp op, const IRTypeInfo& resultType,
                           IRValueID left, IRValueID right,
                           const SourceLocation& loc = {});
    IRValueID emitUnaryOp(IROp op, const IRTypeInfo& resultType, IRValueID operand,
                          const SourceLocation& loc = {});
    IRValueID emitNumericToBool(const IRTypeInfo& sourceType, const IRTypeInfo& targetType,
                               IRValueID operand, const SourceLocation& loc);
    IRValueID normalizeCondition(ExprNode* expr, IRValueID value);

    // Constant-folding helpers — return a fresh IRConstant id when
    // both operands are IRConstants, else InvalidIRValue.  Handle
    // float scalars + float vectors with implicit scalar→vector
    // broadcast.  See ir_builder.cpp for the supported op set.
    IRValueID tryFoldBinaryOp(IROp op, const IRTypeInfo& resultType,
                               IRValueID lhs, IRValueID rhs);
    IRValueID tryFoldUnaryOp(IROp op, const IRTypeInfo& resultType,
                              IRValueID operand);
    IRValueID tryFoldVecConstruct(const IRTypeInfo& resultType,
                                   const std::vector<IRValueID>& args,
                                   std::optional<BaseType> baseTypeOverride = std::nullopt);
    IRValueID emitCall(const std::string& funcName, const IRTypeInfo& resultType,
                       const std::vector<IRValueID>& args);

    void emitBranch(IRBasicBlock* target);
    void emitCondBranch(IRValueID condition, IRBasicBlock* trueTarget, IRBasicBlock* falseTarget);
    void emitReturn(IRValueID value);
    void emitStore(IRValueID address, IRValueID value);

    // Get IR type for an expression
    IRTypeInfo getExprType(ExprNode* expr);

    // Struct field resolution helper (looks up struct fields from semantic analyzer)
    const std::vector<StructField>* getStructFields(TypeNode* typeNode);
    bool containsMatrixField(TypeNode* typeNode);
    const IRGlobal* uniformStructSourceRoot(ExprNode* source);
    bool hasBoundStructLeaves(TypeNode* type, ExprNode* source);
    bool captureUniformStructElement(TypeNode* type, IndexExpr* source,
                                     IRValueID index, StructLeafBindings& leaves);

    // Emit StoreOutput instructions for all output struct fields
    void emitStructOutputs(ExprNode* structExpr, const std::vector<StructField>& fields);

    // Map binary AST operator to IR operator
    IROp binaryOpToIROp(BinaryOp op);

    // Map unary AST operator to IR operator
    IROp unaryOpToIROp(UnaryOp op);

    // Map function call to IR operation (for built-in functions)
    std::optional<IROp> builtinToIROp(const std::string& name);

    // Create a constant value
    IRValueID createConstant(bool value);
    IRValueID createConstant(int32_t value);
    IRValueID createConstant(uint32_t value);
    IRValueID createConstant(float value);
    IRValueID createConstant(const IRTypeInfo& type, float value);
    IRValueID createConstant(const IRTypeInfo& type, const std::vector<float>& values, const std::vector<int64_t>& intValues = {});

    // Narrowing helpers for vector and matrix casts and constructors (narrowing-aggregate-casts)
    IRValueID emitVectorNarrowing(const IRTypeInfo& sourceType, const IRTypeInfo& targetType, IRValueID operandValue, SourceLocation loc, std::optional<BaseType> baseTypeOverride = std::nullopt);
    IRValueID emitMatrixNarrowing(const IRTypeInfo& sourceType, const IRTypeInfo& targetType, IRValueID operandValue, SourceLocation loc);
};
