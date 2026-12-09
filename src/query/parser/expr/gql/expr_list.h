#pragma once

#include <vector>

#include "query/parser/expr/gql/expr.h"

namespace GQL {
// A list value constructor with an element that is not a constant, as [x.name, 1]: it is built for
// each row. A list of constants is built once, by the parser
class ExprList : public Expr {
public:
    std::vector<std::unique_ptr<Expr>> exprs;

    ExprList(std::vector<std::unique_ptr<Expr>> expressions) :
        exprs(std::move(expressions))
    { }

    virtual std::unique_ptr<Expr> clone() const override
    {
        std::vector<std::unique_ptr<Expr>> cloned_expressions;

        for (const auto& expr : exprs) {
            cloned_expressions.push_back(expr->clone());
        }

        return std::make_unique<ExprList>(std::move(cloned_expressions));
    }

    void accept_visitor(ExprVisitor& visitor) override
    {
        visitor.visit(*this);
    }

    bool has_aggregation() const override
    {
        for (const auto& expr : exprs) {
            if (expr->has_aggregation()) {
                return true;
            }
        }
        return false;
    }

    std::set<VarId> get_all_vars() const override
    {
        std::set<VarId> res;
        for (const auto& expr : exprs) {
            for (auto& var : expr->get_all_vars()) {
                res.insert(var);
            }
        }
        return res;
    }
};
} // namespace GQL
