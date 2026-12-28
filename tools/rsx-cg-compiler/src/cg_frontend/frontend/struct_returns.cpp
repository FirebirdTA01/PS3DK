#include "struct_returns.h"

#include <utility>
#include <vector>

namespace
{
// No name in a source has a space.
const char* const kReturned = "returned struct";

struct Rewriter
{
    const FunctionDecl& function;

    bool needsCopy(const StmtNode* stmt) const
    {
        if (!stmt || stmt->kind != StmtKind::Return)
            return false;
        const ExprNode* value = static_cast<const ReturnStmt*>(stmt)->value.get();
        if (value && (value->kind == ExprKind::Call || value->kind == ExprKind::MemberAccess))
            return true;
        if (!value || value->kind != ExprKind::Identifier)
            return false;
        for (const auto& param : function.parameters)
            if (param && param->type && param->name == static_cast<const IdentifierExpr*>(value)->name)
                return param->type->baseType == BaseType::Struct && !param->type->elementType &&
                       param->type->arraySize == 0 && param->type->structName == function.returnType->structName;
        return false;
    }

    std::unique_ptr<StmtNode> copyOf(ReturnStmt& ret) const
    {
        auto copy = std::make_unique<VarDecl>(ret.loc, kReturned, std::make_shared<TypeNode>(*function.returnType));
        copy->initializer = std::move(ret.value);
        ret.value = std::make_unique<IdentifierExpr>(ret.loc, kReturned);
        std::vector<std::unique_ptr<DeclNode>> declarations;
        declarations.push_back(std::move(copy));
        return std::make_unique<DeclStmt>(ret.loc, std::move(declarations));
    }

    void list(std::vector<std::unique_ptr<StmtNode>>& statements) const
    {
        for (size_t i = 0; i < statements.size(); ++i)
        {
            if (needsCopy(statements[i].get()))
            {
                auto copy = copyOf(static_cast<ReturnStmt&>(*statements[i]));
                statements.insert(statements.begin() + static_cast<std::ptrdiff_t>(i), std::move(copy));
                return;   // what follows never runs, but it is still checked
            }
            single(statements[i]);
        }
    }

    // A statement that is not in a list: `if (c) return p;` needs a block.
    void single(std::unique_ptr<StmtNode>& stmt) const
    {
        if (!stmt)
            return;
        if (needsCopy(stmt.get()))
        {
            auto block = std::make_unique<BlockStmt>(stmt->loc);
            block->statements.push_back(copyOf(static_cast<ReturnStmt&>(*stmt)));
            block->statements.push_back(std::move(stmt));
            stmt = std::move(block);
            return;
        }
        switch (stmt->kind)
        {
        case StmtKind::Block:
            list(static_cast<BlockStmt&>(*stmt).statements);
            break;
        case StmtKind::If:
            single(static_cast<IfStmt&>(*stmt).thenBranch);
            single(static_cast<IfStmt&>(*stmt).elseBranch);
            break;
        case StmtKind::For:
            single(static_cast<ForStmt&>(*stmt).body);
            break;
        case StmtKind::While:
            single(static_cast<WhileStmt&>(*stmt).body);
            break;
        case StmtKind::DoWhile:
            single(static_cast<DoWhileStmt&>(*stmt).body);
            break;
        default:
            break;
        }
    }
};
}

void copyReturnedStructParameters(TranslationUnit& unit, const std::string& entryName)
{
    for (auto& decl : unit.declarations)
    {
        if (!decl || decl->kind != DeclKind::Function)
            continue;
        auto& function = static_cast<FunctionDecl&>(*decl);
        if (function.name == entryName || !function.body || !function.returnType ||
            function.returnType->baseType != BaseType::Struct || function.returnType->structName.empty())
            continue;
        Rewriter{function}.list(function.body->statements);
    }
}
