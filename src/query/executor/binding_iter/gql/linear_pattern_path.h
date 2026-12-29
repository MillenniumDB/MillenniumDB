#pragma once

#include <cassert>
#include <optional>
#include <set>

#include "path_binding_iter.h"
#include "query/executor/binding_iter.h"

namespace GQL {

class LinearPatternPath : public PathBindingIter {
public:
    // variables_in_pattern: node, (edge, direction, node)*
    LinearPatternPath(std::unique_ptr<BindingIter>&& iter, std::vector<VarId>&& variables_in_pattern);

    void begin(Binding& binding) override;
    void reset() override;
    void set_left_boundary(const PathElement& boundary) override;
    void set_right_boundary(ObjectId boundary) override;
    std::unique_ptr<PathBinding> next() override;

    // The next path, left in the row by the scan alone, with no path made of it. For a pattern that no
    // path is on the left of: after an edge·edge join, next chooses among the results of the scan
    bool next_row()
    {
        assert(!required_first_edge);
        return child_iter->next();
    }

    void assign_nulls() override;
    void assign_empty() override;

    // Variables of the pattern that are bound before it: assign_nulls leaves them alone
    void set_outer_vars(std::set<VarId>&& vars);

    bool depends_on_boundary_alone(std::set<VarId>& vars) const override;

    // Whether it is one node without conditions: any at which the path on its left ends
    bool is_any_node() const;

    // MATCH COLLAPSE: nodes of the pattern that are not elements of the path
    void set_off_path_vars(std::set<VarId>&& vars);

    // MATCH COLLAPSE: the scan of the pattern with its first edge bound, for an edge·edge join
    void set_edge_join_iter(std::unique_ptr<BindingIter>&& iter);

    // MATCH COLLAPSE: the scan of the pattern's first edge alone, from its first node. Only where
    // the scan of the whole pattern from a node reads that edge before the rest: its paths are then
    // those of the edge·edge join after each edge that this scan returns, in this order
    void set_first_edge_iter(std::unique_ptr<BindingIter>&& iter);

    bool reads_first_edges() const
    {
        return first_edge_iter != nullptr;
    }

    // The edges that the pattern can start with at a node, from the scan of its first edge alone:
    // next_first_edge returns them after begin_first_edges
    void begin_first_edges(ObjectId node);
    std::optional<PathElement> next_first_edge();

    // node, (edge, direction, node)*
    const std::vector<VarId>& get_vars() const
    {
        return variables_in_pattern;
    }

    // MATCH COLLAPSE: whether the pattern starts with an edge, which joins the edge on its left
    bool starts_with_edge() const
    {
        return pattern_size > 1 && off_path_vars.count(variables_in_pattern.front());
    }

    void print(std::ostream& os, int indent = 0, bool stats = false) override;

private:
    std::unique_ptr<BindingIter> child_iter;
    std::unique_ptr<BindingIter> edge_join_iter;
    std::unique_ptr<BindingIter> first_edge_iter;
    // begun when it is first read, as most patterns never read it
    bool first_edge_begun = false;
    const std::vector<VarId> variables_in_pattern;
    const uint64_t pattern_size;
    std::set<VarId> outer_vars;
    std::set<VarId> off_path_vars;
    // off_path_vars by position in variables_in_pattern, read by next() for each node; empty
    // until set_off_path_vars, when no variable is off the path
    std::vector<char> off_path_at;
    Binding* parent_binding;

    // set by an edge·edge join: the pattern must start with this edge
    std::optional<PathElement> required_first_edge;

    // the scan in use: edge_join_iter after an edge·edge join, if the pattern has one
    BindingIter& scan();

    // the element that the current result of the scan has at position i of variables_in_pattern
    PathElement node_at(size_t i) const;
    PathElement edge_at(size_t i) const;
};

} // namespace GQL
