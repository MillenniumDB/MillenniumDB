#pragma once

#include <memory>

#include "query/executor/binding_iter/binding_expr/binding_expr.h"
#include "query/executor/binding_iter/binding_expr/gql/binding_expr_equals.h"

namespace GQL {

class BindingExprNotEquals : public BindingExpr {
public:
    std::unique_ptr<BindingExpr> lhs;
    std::unique_ptr<BindingExpr> rhs;

    BindingExprNotEquals(std::unique_ptr<BindingExpr> lhs, std::unique_ptr<BindingExpr> rhs) :
        lhs(std::move(lhs)),
        rhs(std::move(rhs))
    { }

    ObjectId eval(const Binding& binding) override
    {
        // The opposite of =, and NULL where = is NULL: 1 <> 1.0 is false, though the ids differ
        auto equals = BindingExprEquals::equals(lhs->eval(binding), rhs->eval(binding));
        if (equals.is_null()) {
            return equals;
        }
        return GQL::Conversions::pack_bool(!GQL::Conversions::unpack_bool(equals));
    }

    void accept_visitor(BindingExprVisitor& visitor) override
    {
        visitor.visit(*this);
    }

    void print(std::ostream& os, std::vector<BindingIter*>& ops) const override
    {
        os << '(';
        lhs->print(os, ops);
        os << " != ";
        rhs->print(os, ops);
        os << ')';
    }
};
} // namespace GQL
