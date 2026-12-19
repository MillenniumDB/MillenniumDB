#pragma once

#include "query/optimizer/plan/plan.h"
#include "query/query_context.h"

namespace GQL {

class DirectedEdgePlan : public Plan {
public:
    // skip_loops: the plan walks the edges of -[e]- or <-[e]-> against their direction, and the
    // loops are listed with the edges walked forward (see EdgeDirectionLeft)
    DirectedEdgePlan(
        Id edge,
        Id from,
        Id to,
        VarId direction_var,
        ObjectId direction,
        bool skip_loops = false
    );

    DirectedEdgePlan(const DirectedEdgePlan& other) :
        edge(other.edge),
        from(other.from),
        to(other.to),
        direction_var(other.direction_var),
        edge_assigned(other.edge_assigned),
        from_assigned(other.from_assigned),
        to_assigned(other.to_assigned),
        direction(other.direction),
        skip_loops(other.skip_loops)
    { }

    std::unique_ptr<Plan> clone() const override
    {
        return std::make_unique<DirectedEdgePlan>(*this);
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

    std::unique_ptr<BindingIter> add_direction_iter(std::unique_ptr<BindingIter> iter) const;

    bool get_leapfrog_iter(
        std::vector<std::unique_ptr<LeapfrogIter>>& leapfrog_iters,
        std::vector<VarId>& var_order,
        uint_fast32_t& enumeration_level
    ) const override;

    void print(std::ostream& os, int indent) const override;

private:
    Id edge;
    Id from;
    Id to;
    VarId direction_var;

    bool edge_assigned;
    bool from_assigned;
    bool to_assigned;

    ObjectId direction;
    bool skip_loops;
};
} // namespace GQL
