#pragma once

#include "graph_models/quad_model/comparisons.h"
#include "query/executor/binding_iter/aggregation/agg.h"
#include "query/executor/binding_iter/binding_expr/binding_expr_printer.h"

namespace MQL {
class AggMin : public Agg {
public:
    using Agg::Agg;

    void begin() override
    {
        // null until a value comes: any start value would hide the values that sort after it
        min = ObjectId::get_null();
    }

    void process() override
    {
        auto oid = expr->eval(*binding);
        if (!oid.is_null()) {
            // null sorts first here, so the first value is taken without comparing
            if (min.is_null() || Comparisons::compare(oid, min) < 0) {
                min = oid;
            }
        }
    }

    // indicates the end of a group
    ObjectId get() override
    {
        return min;
    }

    std::ostream& print(std::ostream& os) const override
    {
        os << "MIN(";
        BindingExprPrinter printer(os);
        printer.print(*expr);
        os << ")";
        return os;
    }

private:
    ObjectId min;
};
} // namespace MQL
