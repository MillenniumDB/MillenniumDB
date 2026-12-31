#pragma once

#include "query/parser/expr/gql/expr.h"

namespace GQL {
// PATH_LENGTH(p): the number of edges of a path
class ExprPathLength : public Expr {
public:
    std::unique_ptr<Expr> expr;

    ExprPathLength(std::unique_ptr<Expr> expr) :
        expr(std::move(expr))
    { }

    virtual std::unique_ptr<Expr> clone() const override
    {
        return std::make_unique<ExprPathLength>(expr->clone());
    }

    void accept_visitor(ExprVisitor& visitor) override
    {
        visitor.visit(*this);
    }

    bool has_aggregation() const override
    {
        return expr->has_aggregation();
    }

    std::set<VarId> get_all_vars() const override
    {
        return expr->get_all_vars();
    }
};
} // namespace GQL
