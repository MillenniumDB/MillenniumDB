#include "linear_pattern_path.h"

#include <cassert>

#include "graph_models/gql/conversions.h"
#include "query/executor/binding_iter/single_result_binding_iter.h"

namespace GQL {

LinearPatternPath::LinearPatternPath(
    std::unique_ptr<BindingIter>&& iter,
    std::vector<VarId>&& variables_in_pattern
) :
    child_iter(std::move(iter)),
    variables_in_pattern(variables_in_pattern),
    pattern_size(variables_in_pattern.size())
{ }

void LinearPatternPath::begin(Binding& binding)
{
    parent_binding = &binding;
    child_iter->begin(binding);
    if (edge_join_iter) {
        edge_join_iter->begin(binding);
    }
    first_edge_begun = false;
}

void LinearPatternPath::reset()
{
    scan().reset();
}

void LinearPatternPath::set_left_boundary(const PathElement& boundary)
{
    if (boundary.is_edge && off_path_vars.count(variables_in_pattern.front())) {
        // edge·edge join: the pattern starts with the edge on the left
        parent_binding->add(variables_in_pattern.front(), boundary.start_node());
        required_first_edge = boundary;
        if (edge_join_iter) {
            // the edge is known: it is looked up, not searched among the edges of its node
            parent_binding->add(variables_in_pattern[1], boundary.id);
        }
    } else {
        // the pattern starts with a node: the node at which the path on the left ends
        parent_binding->add(variables_in_pattern.front(), boundary.end_node());
        required_first_edge.reset();
    }
    // we call reset here, so that the child iter sets the ranges of the bpt iter and
    // the assign nulls function can be called safely
    scan().reset();
}

void LinearPatternPath::set_right_boundary(ObjectId boundary)
{
    parent_binding->add(variables_in_pattern.back(), boundary);
    // we call reset here, so that the child iter sets the ranges of the bpt iter and
    // the assign nulls function can be called safely
    scan().reset();
}

BindingIter& LinearPatternPath::scan()
{
    return required_first_edge && edge_join_iter ? *edge_join_iter : *child_iter;
}

PathElement LinearPatternPath::node_at(size_t i) const
{
    return PathElement::node((*parent_binding)[variables_in_pattern[i]]);
}

PathElement LinearPatternPath::edge_at(size_t i) const
{
    // the variables around i are: node before the edge, edge, direction, node after the edge
    return PathElement::edge(
        (*parent_binding)[variables_in_pattern[i]],
        (*parent_binding)[variables_in_pattern[i + 1]],
        (*parent_binding)[variables_in_pattern[i - 1]],
        (*parent_binding)[variables_in_pattern[i + 2]]
    );
}

std::unique_ptr<PathBinding> LinearPatternPath::next()
{
    // an edge·edge join only takes the results that start with the edge on the left
    do {
        if (!scan().next()) {
            return nullptr;
        }
    } while (required_first_edge && edge_at(1) != *required_first_edge);

    auto path = std::make_unique<PathBinding>();
    path->elements.reserve(pattern_size); // every element has a variable in the pattern
    auto push_node = [&](size_t i) {
        if (off_path_at.empty() || !off_path_at[i]) {
            path->push_right(node_at(i), variables_in_pattern[i]);
        }
    };
    push_node(0);
    for (size_t i = 1; i < pattern_size; i += 3) {
        path->push_right(edge_at(i), variables_in_pattern[i]);
        push_node(i + 2);
    }
    return path;
}

void LinearPatternPath::assign_nulls()
{
    for (auto& var : variables_in_pattern) {
        if (!outer_vars.count(var)) {
            parent_binding->add(var, ObjectId::get_null());
        }
    }
}

void LinearPatternPath::set_outer_vars(std::set<VarId>&& vars)
{
    outer_vars = std::move(vars);
}

bool LinearPatternPath::depends_on_boundary_alone(std::set<VarId>& vars) const
{
    vars.insert(variables_in_pattern.begin(), variables_in_pattern.end());
    return outer_vars.empty();
}

bool LinearPatternPath::is_any_node() const
{
    assert(pattern_size > 1 || off_path_vars.empty());
    return pattern_size == 1 && dynamic_cast<const SingleResultBindingIter*>(child_iter.get()) != nullptr;
}

void LinearPatternPath::set_off_path_vars(std::set<VarId>&& vars)
{
    off_path_vars = std::move(vars);
    off_path_at.assign(pattern_size, 0);
    for (size_t i = 0; i < pattern_size; i++) {
        off_path_at[i] = off_path_vars.count(variables_in_pattern[i]) != 0;
    }
}

void LinearPatternPath::set_edge_join_iter(std::unique_ptr<BindingIter>&& iter)
{
    edge_join_iter = std::move(iter);
}

void LinearPatternPath::set_first_edge_iter(std::unique_ptr<BindingIter>&& iter)
{
    first_edge_iter = std::move(iter);
}

void LinearPatternPath::begin_first_edges(ObjectId node)
{
    parent_binding->add(variables_in_pattern.front(), node);
    if (first_edge_begun) {
        first_edge_iter->reset();
    } else {
        first_edge_iter->begin(*parent_binding);
        first_edge_begun = true;
    }
}

std::optional<PathElement> LinearPatternPath::next_first_edge()
{
    // Between two calls, the edge·edge join after the edge binds the first node to the same node,
    // which a union of scans reads again as it starts its next scan
    if (!first_edge_iter->next()) {
        return std::nullopt;
    }
    return edge_at(1);
}

void LinearPatternPath::assign_empty()
{
    for (auto& var : variables_in_pattern) {
        parent_binding->add(var, Conversions::pack_list({}));
    }
}

void LinearPatternPath::print(std::ostream& os, int indent, bool stats)
{
    os << std::string(indent, ' ') << "LinearPatternPath(vars: ";
    bool first = true;
    for (auto& var : variables_in_pattern) {
        if (first) {
            os << var;
            first = false;
        } else {
            os << " " << var;
        }
    }

    os << ")\n";
    child_iter->print(os, indent + 2, stats);
    if (edge_join_iter) {
        edge_join_iter->print(os, indent + 2, stats);
    }
    if (first_edge_iter) {
        first_edge_iter->print(os, indent + 2, stats);
    }
}

} // namespace GQL
