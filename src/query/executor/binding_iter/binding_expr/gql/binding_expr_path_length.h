#pragma once

#include <memory>

#include "graph_models/gql/conversions.h"
#include "query/executor/binding_iter/binding_expr/binding_expr.h"

namespace GQL {
// The number of edges of a path, and null for what is not a path
class BindingExprPathLength : public BindingExpr {
public:
    std::unique_ptr<BindingExpr> expr;

    BindingExprPathLength(std::unique_ptr<BindingExpr> expr) :
        expr(std::move(expr))
    { }

    ObjectId eval(const Binding& binding) override
    {
        auto expr_oid = expr->eval(binding);

        if (GQL_OID::get_generic_type(expr_oid) != GQL_OID::GenericType::PATH) {
            return ObjectId::get_null();
        }
        // a path value is node, (edge, direction, node)*
        return GQL::Conversions::pack_int(GQL::Conversions::unpack_path(expr_oid).size() / 3);
    }

    void accept_visitor(BindingExprVisitor& visitor) override
    {
        visitor.visit(*this);
    }

    void print(std::ostream& os, std::vector<BindingIter*>& ops) const override
    {
        os << "PATH_LENGTH(";
        expr->print(os, ops);
        os << ")";
    }
};
} // namespace GQL
