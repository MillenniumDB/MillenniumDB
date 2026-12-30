#pragma once

#include <array>
#include <memory>
#include <set>
#include <vector>

#include "path_binding_iter.h"
#include "query/executor/binding_iter/binding_expr/binding_expr.h"
#include "query/executor/binding_iter/index_scan.h"
#include "query/parser/expr/gql/expr_property.h"

namespace GQL {

// Filters the child's paths by a WHERE inside a quantifier (per iteration) or a union branch
class PathFilter : public PathBindingIter {
public:
    // read_vars: the variables that the filters read: for a property the one that has it, and for the
    // end of an edge the edge
    PathFilter(
        std::unique_ptr<PathBindingIter> child_iter,
        std::vector<std::unique_ptr<BindingExpr>>&& filters,
        std::set<VarId>&& read_vars,
        const std::vector<ExprProperty>& properties,
        const std::vector<VarId>& endpoint_edges = {}
    );

    void begin(Binding& binding) override;
    void reset() override;
    void set_left_boundary(const PathElement& boundary) override;
    void set_right_boundary(ObjectId boundary) override;
    std::unique_ptr<PathBinding> next() override;
    void assign_nulls() override;
    void assign_empty() override;
    bool depends_on_boundary_alone(std::set<VarId>& vars) const override;

    void print(std::ostream& os, int indent, bool stats) override;

    const PathBindingIter& child() const
    {
        return *child_iter;
    }

    PathBindingIter& child()
    {
        return *child_iter;
    }

    const std::vector<std::unique_ptr<BindingExpr>>& get_filters() const
    {
        return filters;
    }

    // The element whose property or end a variable of the filters holds, or the variable itself
    VarId owner_of(VarId var) const;

    // Leaves out one condition, a filter or a conjunct of one, or none if condition is null
    void skip_condition(const BindingExpr* condition)
    {
        skipped = condition;
    }

private:
    std::unique_ptr<PathBindingIter> child_iter;
    const std::set<VarId> read_vars;
    std::vector<std::unique_ptr<BindingExpr>> filters;
    const BindingExpr* skipped = nullptr;

    // whether a filter is true, but for the condition that is left out
    bool is_true(BindingExpr& filter) const;

    // fetch the ends of the edges used by the filters (SOURCE(e), DESTINATION(e)): they come first,
    // as a property may be that of an end
    std::vector<IndexScan<3>> endpoint_scans;

    // fetch the properties used by the filters (x.key) for the current values of the variables
    std::vector<IndexScan<3>> prop_scans;

    // What each scan read, by element, in a slot that another element may take: the graph does
    // not change during a query, and the filter sees an element again on every path through it
    static constexpr int SLOT_BITS = 12;

    // Fibonacci hashing: the top bits of the id times 2^64 divided by the golden ratio
    static size_t slot(ObjectId element)
    {
        return (element.id * 0x9E3779B97F4A7C15) >> (64 - SLOT_BITS);
    }

    // A slot starts as zeros: the null element, whose ends and properties are null
    struct EndsRead {
        VarId edge, source, destination;
        std::vector<std::array<ObjectId, 3>> slots; // edge, source and destination
    };
    std::vector<EndsRead> ends_read; // one for each endpoint scan

    struct PropertyRead {
        VarId object, value;
        std::vector<std::array<ObjectId, 2>> slots; // element and value
    };
    std::vector<PropertyRead> properties_read; // one for each property scan

    Binding* parent_binding;

    uint64_t results_checked = 0;
    uint64_t results_passed = 0;
};

} // namespace GQL
