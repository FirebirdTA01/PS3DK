#pragma once

#include "ast.h"

// Calls `use` for every expression in a statement or an expression, outer
// expressions first.  A sizeof does not evaluate its operand and has none here.
template <typename Use>
void walkExpressions(const ExprNode* expr, const Use& use)
{
    if (!expr) return;
    use(*expr);
    switch (expr->kind)
    {
    case ExprKind::Binary:
        walkExpressions(static_cast<const BinaryExpr*>(expr)->left.get(), use);
        walkExpressions(static_cast<const BinaryExpr*>(expr)->right.get(), use);
        break;
    case ExprKind::Unary: walkExpressions(static_cast<const UnaryExpr*>(expr)->operand.get(), use); break;
    case ExprKind::Call:
        for (const auto& argument : static_cast<const CallExpr*>(expr)->arguments)
            walkExpressions(argument.get(), use);
        break;
    case ExprKind::MemberAccess: walkExpressions(static_cast<const MemberAccessExpr*>(expr)->object.get(), use); break;
    case ExprKind::Index:
        walkExpressions(static_cast<const IndexExpr*>(expr)->array.get(), use);
        walkExpressions(static_cast<const IndexExpr*>(expr)->index.get(), use);
        break;
    case ExprKind::Ternary:
        walkExpressions(static_cast<const TernaryExpr*>(expr)->condition.get(), use);
        walkExpressions(static_cast<const TernaryExpr*>(expr)->thenExpr.get(), use);
        walkExpressions(static_cast<const TernaryExpr*>(expr)->elseExpr.get(), use);
        break;
    case ExprKind::Cast: walkExpressions(static_cast<const CastExpr*>(expr)->operand.get(), use); break;
    case ExprKind::Constructor:
        for (const auto& argument : static_cast<const ConstructorExpr*>(expr)->arguments)
            walkExpressions(argument.get(), use);
        break;
    default: break;
    }
}

template <typename Use>
void walkExpressions(const StmtNode* stmt, const Use& use)
{
    if (!stmt) return;
    switch (stmt->kind)
    {
    case StmtKind::Expr: walkExpressions(static_cast<const ExprStmt*>(stmt)->expr.get(), use); break;
    case StmtKind::Decl:
        for (const auto& decl : static_cast<const DeclStmt*>(stmt)->declarations)
            if (decl && decl->kind == DeclKind::Variable)
                walkExpressions(static_cast<const VarDecl*>(decl.get())->initializer.get(), use);
        break;
    case StmtKind::Block:
        for (const auto& child : static_cast<const BlockStmt*>(stmt)->statements) walkExpressions(child.get(), use);
        break;
    case StmtKind::If:
        walkExpressions(static_cast<const IfStmt*>(stmt)->condition.get(), use);
        walkExpressions(static_cast<const IfStmt*>(stmt)->thenBranch.get(), use);
        walkExpressions(static_cast<const IfStmt*>(stmt)->elseBranch.get(), use);
        break;
    case StmtKind::For:
        walkExpressions(static_cast<const ForStmt*>(stmt)->init.get(), use);
        walkExpressions(static_cast<const ForStmt*>(stmt)->condition.get(), use);
        walkExpressions(static_cast<const ForStmt*>(stmt)->increment.get(), use);
        walkExpressions(static_cast<const ForStmt*>(stmt)->body.get(), use);
        break;
    case StmtKind::While:
        walkExpressions(static_cast<const WhileStmt*>(stmt)->condition.get(), use);
        walkExpressions(static_cast<const WhileStmt*>(stmt)->body.get(), use);
        break;
    case StmtKind::DoWhile:
        walkExpressions(static_cast<const DoWhileStmt*>(stmt)->body.get(), use);
        walkExpressions(static_cast<const DoWhileStmt*>(stmt)->condition.get(), use);
        break;
    case StmtKind::Switch:
        walkExpressions(static_cast<const SwitchStmt*>(stmt)->expr.get(), use);
        walkExpressions(static_cast<const SwitchStmt*>(stmt)->body.get(), use);
        break;
    case StmtKind::Case: walkExpressions(static_cast<const CaseStmt*>(stmt)->value.get(), use); break;
    case StmtKind::Return: walkExpressions(static_cast<const ReturnStmt*>(stmt)->value.get(), use); break;
    default: break;
    }
}
