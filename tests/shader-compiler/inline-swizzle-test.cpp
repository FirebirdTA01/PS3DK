// Drive the inliner with a typed body and inspect its private map before
// another operation can change it. Explicit instantiation allows access
// without changing the compiler's interface.
#include "ir_builder.h"
#include <iostream>

template<class Tag, auto Member> struct Access {
    friend auto member(Tag) { return Member; }
};
#define ACCESS(Tag, field) struct Tag { friend auto member(Tag); }; \
    template struct Access<Tag, &IRBuilder::field>
ACCESS(Function, currentFunction_);
ACCESS(Block, currentBlock_);
ACCESS(Module, module_);
ACCESS(Analyzer, semantic_);
ACCESS(Swizzles, identityPrefixSwizzleBase_);
ACCESS(Inline, inlineUserFunctionCall);
#undef ACCESS

static bool check(bool fails, bool collision, bool nested = false)
{
    SourceLocation loc{};
    auto vec = std::make_shared<TypeNode>();
    vec->baseType = BaseType::Float;
    vec->vectorSize = 4;
    auto pair = std::make_shared<TypeNode>(*vec);
    pair->vectorSize = 2;
    FunctionDecl helper(loc, "helper", pair);
    helper.parameters.push_back(std::make_unique<ParamDecl>(loc, "v", vec));
    helper.body = std::make_unique<BlockStmt>(loc);
    // v.xy; return v.xy;  The failing body produces both shuffles too,
    // then reaches the end without returning a value.
    for (int i = 0; i != 2; ++i) {
        auto v = std::make_unique<IdentifierExpr>(loc, "v");
        v->resolvedDecl = helper.parameters.front().get();
        v->resolvedType = vec;
        auto xy = std::make_unique<MemberAccessExpr>(loc, std::move(v), "xy");
        xy->isSwizzle = true;
        xy->swizzleLength = 2;
        xy->swizzleIndices[1] = 1;
        xy->resolvedType = pair;
        if (i && !fails)
            helper.body->statements.push_back(std::make_unique<ReturnStmt>(loc, std::move(xy)));
        else
            helper.body->statements.push_back(std::make_unique<ExprStmt>(loc, std::move(xy)));
    }
    // The inner call must preserve a key that the outer call saved,
    // while its new key has to survive both restores.
    FunctionDecl outer(loc, "outer", pair);
    if (nested) {
        outer.parameters.push_back(std::make_unique<ParamDecl>(loc, "arg", vec));
        outer.body = std::make_unique<BlockStmt>(loc);
        auto arg = std::make_unique<IdentifierExpr>(loc, "arg");
        arg->resolvedDecl = outer.parameters.front().get();
        arg->resolvedType = vec;
        auto inner = std::make_unique<CallExpr>(loc, helper.name);
        inner->resolvedFunction = &helper;
        inner->resolvedType = pair;
        inner->arguments.push_back(std::move(arg));
        outer.body->statements.push_back(std::make_unique<ReturnStmt>(loc, std::move(inner)));
    }
    CallExpr call(loc, nested ? outer.name : helper.name);
    call.resolvedFunction = nested ? &outer : &helper;
    call.resolvedType = pair;
    call.arguments.push_back(std::make_unique<IdentifierExpr>(loc, "x"));
    call.arguments[0]->resolvedType = vec;

    SemanticAnalyzer semantic;
    IRFunction caller("main");
    IRBuilder builder;
    builder.*member(Analyzer{}) = &semantic;
    builder.*member(Module{}) = std::make_unique<IRModule>();
    builder.*member(Function{}) = &caller;
    builder.*member(Block{}) = caller.createBlock("entry");
    // Both observed collisions were 318 -> 317 in the caller and
    // 318 -> 262 in the body. The next key, 319, is new to the caller.
    caller.parameters.push_back({"x", IRBuilder::getIRType(vec.get()), 262});
    caller.nextValueId = 318;
    auto& map = builder.*member(Swizzles{});
    if (collision) map[318] = 317;
    IRValueID result = InvalidIRValue;
    const bool ok = (builder.*member(Inline{}))(&call, {262}, result, {});
    if (ok == fails || builder.hasErrors() != fails ||
        (fails && builder.errors().back().find("no return expression") == std::string::npos) ||
        (!fails && result != 319) || caller.nextValueId != 320) {
        for (const auto& error : builder.errors()) std::cerr << error << '\n';
        std::cerr << "unexpected inline result " << result << ", next " << caller.nextValueId << '\n';
        return false;
    }
    if (collision && (!map.count(318) || map.at(318) != 317)) {
        std::cerr << "caller's key 318 was not restored\n";
        return false;
    }
    if (map.size() != 2 || !map.count(319) || map.at(319) != 262 ||
        (!collision && (!map.count(318) || map.at(318) != 262))) {
        std::cerr << "new swizzle was lost\n";
        return false;
    }
    return true;
}

int main()
{
    bool pass = true;
    for (bool fails : {false, true})
        for (bool collision : {true, false})
            if (!check(fails, collision)) pass = false;
    if (!check(false, true, true)) pass = false;
    if (pass) std::cout << "inline swizzles: 5 cases passed\n";
    return pass ? 0 : 1;
}
