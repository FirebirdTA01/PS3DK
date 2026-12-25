#include "nested_arrays.h"

#include <map>
#include <optional>

namespace
{

bool isNestedArray(const TypeNode* type)
{
    return type && type->isArray() && type->elementType && type->elementType->isArray();
}

std::optional<int64_t> literalIndex(const ExprNode* expr)
{
    if (!expr || expr->kind != ExprKind::Literal) return std::nullopt;
    const auto* literal = static_cast<const LiteralExpr*>(expr);
    if (literal->literalKind == LiteralExpr::LiteralKind::Int) return std::get<int64_t>(literal->value);
    if (literal->literalKind == LiteralExpr::LiteralKind::Float)
        return static_cast<int64_t>(std::get<double>(literal->value));
    return std::nullopt;
}

class Flattener
{
public:
    std::vector<NestedArrayError> errors;

    void run(TranslationUnit& unit, FunctionDecl* entry)
    {
        for (auto& decl : unit.declarations)
            if (decl && decl->kind == DeclKind::Variable)
            {
                auto* var = static_cast<VarDecl*>(decl.get());
                const bool constant = var->isStatic || var->storage == StorageQualifier::Static;
                if (!constant) flattenType(var, var->type);
            }
        if (entry)
            for (auto& param : entry->parameters)
                if (param->storage != StorageQualifier::Out && param->storage != StorageQualifier::InOut)
                    flattenType(param.get(), param->type);

        for (auto& decl : unit.declarations)
        {
            if (!decl) continue;
            if (decl->kind == DeclKind::Variable) visit(static_cast<VarDecl*>(decl.get())->initializer);
            if (decl->kind == DeclKind::Function)
            {
                auto* function = static_cast<FunctionDecl*>(decl.get());
                for (auto& param : function->parameters) visit(param->defaultValue);
                visit(function->body.get());
            }
        }
    }

private:
    // The sizes of every flattened declaration, outermost first.
    std::map<const DeclNode*, std::vector<int>> sizes_;

    void flattenType(const DeclNode* decl, std::shared_ptr<TypeNode>& type)
    {
        if (!isNestedArray(type.get())) return;
        std::vector<int> sizes;
        std::shared_ptr<TypeNode> element = type;
        int count = 1;
        for (; element->isArray() && element->elementType; element = element->elementType)
        {
            sizes.push_back(element->arraySize);
            count *= element->arraySize;
        }
        // The node may be shared with other declarations.
        auto flat = std::make_shared<TypeNode>(*type);
        flat->elementType = element;
        flat->arraySize = count;
        flat->innerSizes.assign(sizes.begin() + 1, sizes.end());
        type = flat;
        sizes_[decl] = std::move(sizes);
    }

    void visitIndex(std::unique_ptr<ExprNode>& slot)
    {
        // The chain v[a][b]..., outermost index last.
        std::vector<IndexExpr*> chain;
        ExprNode* root = slot.get();
        for (; root && root->kind == ExprKind::Index; root = static_cast<IndexExpr*>(root)->array.get())
            chain.insert(chain.begin(), static_cast<IndexExpr*>(root));
        for (auto* index : chain) visit(index->index);

        const auto found = root && root->kind == ExprKind::Identifier
            ? sizes_.find(static_cast<IdentifierExpr*>(root)->resolvedDecl) : sizes_.end();
        if (found == sizes_.end())
        {
            if (root && root->kind == ExprKind::MemberAccess && isNestedArray(root->resolvedType.get()))
                errors.push_back({root->loc, "a struct member that is an array of arrays is not supported "
                                             "(nested-array-member)"});
            visit(chain.front()->array);
            return;
        }
        const std::vector<int>& sizes = found->second;
        if (chain.size() < sizes.size())
        {
            rowError(root);
            return;
        }

        const SourceLocation loc = chain.front()->index->loc;
        std::unique_ptr<ExprNode> flat;
        for (size_t level = 0; level < sizes.size(); ++level)
        {
            std::unique_ptr<ExprNode> index = std::move(chain[level]->index);
            const auto literal = literalIndex(index.get());
            if (literal && (*literal < 0 || *literal >= sizes[level]))
                errors.push_back({index->loc, "array index out of bounds: " + std::to_string(*literal) +
                                              " for a dimension of " + std::to_string(sizes[level])});
            if (literal) index = number(index->loc, *literal);
            else
            {
                // The conversion a single index gets, with the limit of this
                // dimension: after the sum below an index past the end of a
                // row would name an element of the next one.
                auto cast = std::make_unique<CastExpr>(index->loc, TypeNode::makeInt(), std::move(index));
                cast->resolvedType = TypeNode::makeInt();
                cast->indexBound = sizes[level];
                index = std::move(cast);
            }
            flat = flat ? combine(BinaryOp::Add,
                                  combine(BinaryOp::Mul, std::move(flat), number(loc, sizes[level])),
                                  std::move(index))
                        : std::move(index);
        }
        const auto elementType = chain[sizes.size() - 1]->resolvedType;
        auto element = std::make_unique<IndexExpr>(loc, std::move(chain.front()->array), std::move(flat));
        element->resolvedType = elementType;
        retype(element->array.get());
        if (chain.size() == sizes.size()) slot = std::move(element);
        else chain[sizes.size()]->array = std::move(element);
    }

    static std::unique_ptr<ExprNode> number(const SourceLocation& loc, int64_t value)
    {
        auto literal = std::make_unique<LiteralExpr>(loc, value);
        literal->resolvedType = TypeNode::makeInt();
        return literal;
    }

    static std::unique_ptr<ExprNode> combine(BinaryOp op, std::unique_ptr<ExprNode> left,
                                             std::unique_ptr<ExprNode> right)
    {
        const auto a = literalIndex(left.get()), b = literalIndex(right.get());
        const SourceLocation loc = left->loc;
        if (a && b) return number(loc, op == BinaryOp::Mul ? *a * *b : *a + *b);
        auto result = std::make_unique<BinaryExpr>(loc, op, std::move(left), std::move(right));
        result->resolvedType = TypeNode::makeInt();
        return result;
    }

    static void retype(ExprNode* identifier)
    {
        DeclNode* decl = static_cast<IdentifierExpr*>(identifier)->resolvedDecl;
        identifier->resolvedType = decl->kind == DeclKind::Parameter ? static_cast<ParamDecl*>(decl)->type
                                                                     : static_cast<VarDecl*>(decl)->type;
    }

    void rowError(const ExprNode* identifier)
    {
        errors.push_back({identifier->loc, "'" + static_cast<const IdentifierExpr*>(identifier)->name +
                          "' is an array of arrays; only single elements of an input or a uniform can be used "
                          "(nested-array-row)"});
    }

    void visit(std::unique_ptr<ExprNode>& slot)
    {
        if (!slot) return;
        switch (slot->kind)
        {
        case ExprKind::Identifier:
            if (sizes_.count(static_cast<IdentifierExpr*>(slot.get())->resolvedDecl)) rowError(slot.get());
            break;
        case ExprKind::Index: visitIndex(slot); break;
        case ExprKind::Binary:
        {
            auto* e = static_cast<BinaryExpr*>(slot.get());
            visit(e->left);
            visit(e->right);
            break;
        }
        case ExprKind::Unary: visit(static_cast<UnaryExpr*>(slot.get())->operand); break;
        case ExprKind::Call:
            for (auto& argument : static_cast<CallExpr*>(slot.get())->arguments) visit(argument);
            break;
        case ExprKind::MemberAccess: visit(static_cast<MemberAccessExpr*>(slot.get())->object); break;
        case ExprKind::Ternary:
        {
            auto* e = static_cast<TernaryExpr*>(slot.get());
            visit(e->condition);
            visit(e->thenExpr);
            visit(e->elseExpr);
            break;
        }
        case ExprKind::Cast: visit(static_cast<CastExpr*>(slot.get())->operand); break;
        case ExprKind::Constructor:
            for (auto& argument : static_cast<ConstructorExpr*>(slot.get())->arguments) visit(argument);
            break;
        default: break;   // a literal; sizeof does not read its operand
        }
    }

    void visit(StmtNode* stmt)
    {
        if (!stmt) return;
        switch (stmt->kind)
        {
        case StmtKind::Expr: visit(static_cast<ExprStmt*>(stmt)->expr); break;
        case StmtKind::Decl:
            for (auto& decl : static_cast<DeclStmt*>(stmt)->declarations)
                if (decl && decl->kind == DeclKind::Variable) visit(static_cast<VarDecl*>(decl.get())->initializer);
            break;
        case StmtKind::Block:
            for (auto& child : static_cast<BlockStmt*>(stmt)->statements) visit(child.get());
            break;
        case StmtKind::If:
        {
            auto* s = static_cast<IfStmt*>(stmt);
            visit(s->condition);
            visit(s->thenBranch.get());
            visit(s->elseBranch.get());
            break;
        }
        case StmtKind::For:
        {
            auto* s = static_cast<ForStmt*>(stmt);
            visit(s->init.get());
            visit(s->condition);
            visit(s->increment);
            visit(s->body.get());
            break;
        }
        case StmtKind::While:
            visit(static_cast<WhileStmt*>(stmt)->condition);
            visit(static_cast<WhileStmt*>(stmt)->body.get());
            break;
        case StmtKind::DoWhile:
            visit(static_cast<DoWhileStmt*>(stmt)->body.get());
            visit(static_cast<DoWhileStmt*>(stmt)->condition);
            break;
        case StmtKind::Switch:
            visit(static_cast<SwitchStmt*>(stmt)->expr);
            visit(static_cast<SwitchStmt*>(stmt)->body.get());
            break;
        case StmtKind::Case: visit(static_cast<CaseStmt*>(stmt)->value); break;
        case StmtKind::Return: visit(static_cast<ReturnStmt*>(stmt)->value); break;
        default: break;
        }
    }
};

} // namespace

std::vector<NestedArrayError> flattenNestedArrays(TranslationUnit& unit, FunctionDecl* entry)
{
    Flattener flattener;
    flattener.run(unit, entry);
    return std::move(flattener.errors);
}
