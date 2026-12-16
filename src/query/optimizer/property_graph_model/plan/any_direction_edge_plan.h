#pragma once

#include "query/optimizer/plan/plan.h"
#include "query/query_context.h"

namespace GQL {

class AnyDirectionEdgePlan : public Plan {
public:
    AnyDirectionEdgePlan(Id edge, Id from, Id to, VarId direction_var);

    AnyDirectionEdgePlan(const AnyDirectionEdgePlan& other) :
        edge(other.edge),
        from(other.from),
        to(other.to),
        direction_var(other.direction_var),
        edge_assigned(other.edge_assigned),
        from_assigned(other.from_assigned),
        to_assigned(other.to_assigned)
    { }

    std::unique_ptr<Plan> clone() const override
    {
        return std::make_unique<AnyDirectionEdgePlan>(*this);
    }

    int relation_size() const override
    {
        return 3;
    }

    double estimate_cost() const override;
    double estimate_output_size() const override;

    // whether the edge is bound before the plan, which then reads at most one row in each direction
    bool edge_is_bound() const
    {
        return edge_assigned;
    }

    std::set<VarId> get_vars() const override;
    void set_input_vars(const std::set<VarId>& input_vars) override;

    std::unique_ptr<BindingIter> get_binding_iter() const override;

    bool get_leapfrog_iter(
        std::vector<std::unique_ptr<LeapfrogIter>>& leapfrog_iters,
        std::vector<VarId>& var_order,
        uint_fast32_t& enumeration_level
    ) const override;

    void print(std::ostream& os, int indent) const override;

    // The plans whose union this plan is, with the same elements bound: those of the edge pointing
    // right, (from)-[edge]->(to), and left, (from)<-[edge]-(to), unless both ends are one variable,
    // as both would then read the same loops; and undirected, (from)~[edge]~(to), where the graph
    // has an undirected edge. Unlike this plan, the directed ones have leapfrog iterators
    std::vector<std::unique_ptr<Plan>> forms() const;

private:
    Id edge;
    Id from;
    Id to;
    VarId direction_var;

    bool edge_assigned;
    bool from_assigned;
    bool to_assigned;
};
} // namespace GQL
