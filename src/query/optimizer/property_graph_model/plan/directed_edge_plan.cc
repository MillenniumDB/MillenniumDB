#include "directed_edge_plan.h"

#include <algorithm>

#include "graph_models/gql/gql_model.h"
#include "query/exceptions.h"
#include "query/executor/binding_iter/edge_direction_left.h"
#include "query/executor/binding_iter/edge_direction_right.h"
#include "query/executor/binding_iter/edge_lookup.h"
#include "query/executor/binding_iter/index_scan.h"
#include "query/optimizer/property_graph_model/plan/leapfrog_columns.h"

using namespace GQL;

DirectedEdgePlan::DirectedEdgePlan(
    Id edge,
    Id from,
    Id to,
    VarId direction_var,
    ObjectId direction,
    bool skip_loops
) :
    edge(edge),
    from(from),
    to(to),
    direction_var(direction_var),
    edge_assigned(edge.is_OID()),
    from_assigned(from.is_OID()),
    to_assigned(to.is_OID()),
    direction(direction),
    skip_loops(skip_loops)
{ }

double DirectedEdgePlan::estimate_cost() const
{
    return estimate_output_size();
}

double DirectedEdgePlan::estimate_output_size() const
{
    if (edge_assigned) {
        return 1;
    }
    const double edges = gql_model.catalog.directed_edges_count;
    if (from_assigned || to_assigned) {
        // about the edges of one node
        return edges / std::max<double>(gql_model.catalog.nodes_count, 1);
    }
    return edges;
}

std::set<VarId> DirectedEdgePlan::get_vars() const
{
    std::set<VarId> result;
    if (from.is_var() && !from_assigned) {
        result.insert(from.get_var());
    }
    if (to.is_var() && !to_assigned) {
        result.insert(to.get_var());
    }
    if (edge.is_var() && !edge_assigned) {
        result.insert(edge.get_var());
    }
    return result;
}

void DirectedEdgePlan::set_input_vars(const std::set<VarId>& input_vars)
{
    set_input_var(input_vars, from, &from_assigned);
    set_input_var(input_vars, to, &to_assigned);
    set_input_var(input_vars, edge, &edge_assigned);
}

// from     edge    to      index
// 1        0       1       tfe
// 1        0       0       fte
// 0        0       1       tfe
// 0        0       0       fte

std::unique_ptr<BindingIter> DirectedEdgePlan::get_binding_iter() const
{
    std::array<std::unique_ptr<ScanRange>, 3> ranges;
    if (edge_assigned) {
        std::vector<EdgeLookup<3>::IdAssigned> ends;
        ends.emplace_back(from, from_assigned);
        ends.emplace_back(to, to_assigned);
        return add_direction_iter(
            std::make_unique<EdgeLookup<3>>(*gql_model.edge_from_to, edge, std::move(ends))
        );
    }

    if (from == to) {
        std::array<std::unique_ptr<ScanRange>, 2> ranges;
        ranges[0] = ScanRange::get(from, from_assigned);
        ranges[1] = ScanRange::get(edge, edge_assigned);
        return add_direction_iter(std::make_unique<IndexScan<2>>(*gql_model.equal_d_edge, std::move(ranges)));
    }

    if (to_assigned) {
        ranges[0] = ScanRange::get(to, to_assigned);
        ranges[1] = ScanRange::get(from, from_assigned);
        ranges[2] = ScanRange::get(edge, edge_assigned);
        return add_direction_iter(std::make_unique<IndexScan<3>>(*gql_model.to_from_edge, std::move(ranges)));
    } else {
        ranges[0] = ScanRange::get(from, from_assigned);
        ranges[1] = ScanRange::get(to, to_assigned);
        ranges[2] = ScanRange::get(edge, edge_assigned);
        return add_direction_iter(std::make_unique<IndexScan<3>>(*gql_model.from_to_edge, std::move(ranges)));
    }
}

std::unique_ptr<BindingIter> DirectedEdgePlan::add_direction_iter(std::unique_ptr<BindingIter> iter) const
{
    if (direction.id == ObjectId::DIRECTION_RIGHT) {
        return std::make_unique<EdgeDirectionRight>(std::move(iter), direction_var);
    } else if (direction.id == ObjectId::DIRECTION_LEFT) {
        const auto loops = skip_loops ? EdgeDirectionLeft::Loops::Skip : EdgeDirectionLeft::Loops::Forward;
        return std::make_unique<EdgeDirectionLeft>(std::move(iter), direction_var, from, to, loops);
    }
    throw LogicException("DirectedEdgePlan must have a valid direction.");
}

bool DirectedEdgePlan::get_leapfrog_iter(
    std::vector<std::unique_ptr<LeapfrogIter>>& leapfrog_iters,
    std::vector<VarId>& var_order,
    uint_fast32_t& enumeration_level
) const
{
    // a loop has one variable in two columns: it is read from equal_d_edge, in the greedy order
    if (from == to) {
        return false;
    }
    const auto f = leapfrog_place(from, from_assigned, var_order, enumeration_level);
    const auto t = leapfrog_place(to, to_assigned, var_order, enumeration_level);
    const auto e = leapfrog_place(edge, edge_assigned, var_order, enumeration_level);
    return add_leapfrog_iter(leapfrog_iters, *gql_model.from_to_edge, { from, to, edge }, { f, t, e })
        || add_leapfrog_iter(leapfrog_iters, *gql_model.to_from_edge, { to, from, edge }, { t, f, e })
        || add_leapfrog_iter(leapfrog_iters, *gql_model.edge_from_to, { edge, from, to }, { e, f, t });
}

void DirectedEdgePlan::print(std::ostream& os, int indent) const
{
    os << std::string(indent, ' ');
    os << "DirectedEdge(";
    os << "from: " << from;
    os << ", to: " << to;
    os << ", edge: " << edge;
    os << ")";
}
