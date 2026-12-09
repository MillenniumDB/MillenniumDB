#pragma once

#include <memory>
#include <vector>

#include "graph_models/gql/conversions.h"
#include "query/executor/binding_iter/binding_expr/binding_expr.h"

namespace GQL {
// The list of the values of its elements, built for each row
class BindingExprList : public BindingExpr {
public:
    std::vector<std::unique_ptr<BindingExpr>> expressions;

    BindingExprList(std::vector<std::unique_ptr<BindingExpr>> expressions) :
        expressions(std::move(expressions))
    { }

    ObjectId eval(const Binding& binding) override
    {
        std::vector<ObjectId> list;
        list.reserve(expressions.size());
        for (const auto& expr : expressions) {
            list.push_back(expr->eval(binding));
        }
        return Conversions::pack_list(list);
    }

    void accept_visitor(BindingExprVisitor& visitor) override
    {
        visitor.visit(*this);
    }

    void print(std::ostream& os, std::vector<BindingIter*>& ops) const override
    {
        os << '[';
        for (size_t i = 0; i < expressions.size(); i++) {
            if (i > 0) {
                os << ", ";
            }
            expressions[i]->print(os, ops);
        }
        os << ']';
    }
};
} // namespace GQL
