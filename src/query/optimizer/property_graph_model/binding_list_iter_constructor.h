#pragma once

#include <functional>
#include <memory>

#include "query/executor/binding_iter.h"
#include "query/executor/binding_iter/aggregation/agg.h"
#include "query/executor/binding_iter/gql/path_binding_iter.h"
#include "query/executor/binding_iter/gql/path_to_binding.h"
#include "query/optimizer/plan/plan.h"
#include "query/optimizer/property_graph_model/expr_read_collector.h"
#include "query/optimizer/property_graph_model/pattern_route.h"
#include "query/optimizer/property_graph_model/pattern_shape.h"
#include "query/parser/expr/gql/expr.h"
#include "query/parser/expr/gql/expr_property.h"
#include "query/parser/op/gql/graph_pattern/path_mode.h"
#include "query/parser/op/gql/op_visitor.h"

namespace GQL {

class PathBindingIterConstructor : public OpVisitor {
public:
    PathBindingIterConstructor() = default;

    void handle_order_by(
        std::vector<std::unique_ptr<Expr>>& items,
        std::vector<bool>& ascending_order,
        std::vector<bool>& null_order
    );

    void visit(OpQueryStatements& op) override;
    void visit(OpFilter& op) override;
    void visit(OpLet& op) override;
    void visit(OpOrderBy&) override;
    void visit(OpGroupBy&) override;

    void visit(OpReturn&) override;
    void visit(OpGraphPattern&) override;
    void visit(OpBasicGraphPattern&) override;
    void visit(OpGraphPatternList&) override;
    void visit(OpWhere&) override;
    void visit(OpPathUnion&) override;
    void visit(OpRepetition&) override;
    void visit(OpLinearPattern& op) override;

    void visit(OpNode&) override;
    void visit(OpEdge&) override;
    void visit(OpUnitTable& op) override;
    void visit(OpEmpty&) override;

    std::unique_ptr<BindingIter> tmp_iter;

    bool grouping = false;
    std::set<VarId> group_saved_vars;
    std::map<VarId, std::unique_ptr<Agg>> aggregations;

    std::map<ExprProperty, bool> used_properties;

    // the edge variables whose ends (SOURCE(e), DESTINATION(e)) the expressions read, and whether
    // the ends are already assigned
    std::map<VarId, bool> used_endpoints;

    // The variables that something after a path pattern reads. It is complete once the whole query
    // is planned, before any PathToBinding runs, which builds a path or a list only if it is here
    std::shared_ptr<std::set<VarId>> read_vars = std::make_shared<std::set<VarId>>();

private:
    // The conditions of a WHERE on one linear pattern, which visit(OpWhere) hands to the visit of
    // that pattern to be planned with it; and whether what they read goes into
    // properties_read_by_filters and endpoints_read_by_filters: outside quantifiers and unions
    struct StepConditions {
        std::vector<Expr*> exprs;
        bool every_path = true;
    };

    // How the paths of tmp_path start, which the planner records as it builds it. one_node: its
    // leftmost fragment, through the left side of ExtendRight and the child of PathFilter, is the
    // scan of one node, so the paths of one start come together, for PathsPerPair.
    // one_node_source: its leftmost fragment that is not an ExtendRight is the scan of one node
    // through its filters, for PatternSearch, whose source it may be (see plan_search). join: it is
    // an ExtendRight, so that a filter over it is not over the scan of one node
    struct PathStart {
        bool one_node = false;
        bool one_node_source = false;
        bool join = false;
    };

    std::unique_ptr<BindingIter> get_pending_properties(std::unique_ptr<BindingIter> binding_iter);

    // Plans a linear pattern as a step from its first element, which the path on its left binds.
    // reads_bound: a plan reads an element bound before the pattern
    std::unique_ptr<PathBindingIter> plan_step(
        std::vector<std::unique_ptr<Plan>>&& plans,
        std::vector<VarId>&& pattern_vars,
        std::set<VarId>&& outer_vars,
        std::set<VarId>&& off_path_vars,
        bool reads_bound,
        const StepConditions& conditions
    );

    // The paths of path that meet the conditions, and path_start for them
    std::unique_ptr<PathBindingIter>
        filter_path(std::unique_ptr<PathBindingIter> path, const StepConditions& conditions);

    // Plans each branch of a union with plan_branch, which gets its number: a branch sees the
    // variables bound before the union, and what follows the union those of all its branches
    void plan_union(size_t branches, const std::function<void(size_t)>& plan_branch);

    // Plans what PatternSearch searches for a path pattern: its source, the first part of the path,
    // in tmp_path, and the automaton of the rest, with its steps planned as the visits of the
    // pattern plan them
    PatternAutomaton plan_search(OpGraphPattern& op_graph_pattern);

    // Plans the steps of a part of the path for plan_search, without the iterators that would join
    // them, ExtendRight, UnionPath and Repetition, which the automaton takes the place of
    void plan_steps(const PatternShape& shape, const PatternShape::Part& part, PatternAutomaton& automaton);

    bool is_first_iter = true;
    bool is_first_gp = true;
    bool after_return = false;

    DownstreamReads post_statements_reads;
    DownstreamReads current_downstream_reads;

    // TRAIL, ACYCLIC or SIMPLE, alone or after ALL, for the path pattern being built; else DEFAULT
    PathMode::Restrictor restrictor = PathMode::DEFAULT;
    // whether the body has a union or a quantifier: if not, a restrictor reaches each path once
    bool union_or_quantifier = false;
    // without a restrictor, how many of the paths that reach an element each quantifier goes on from
    uint64_t kept_per_element = 1;
    // and whether it also goes on from a later path that reaches an element with fewer edges
    bool fewest_edges_per_element = false;

    // ANY, ANY SHORTEST and SHORTEST 1 return one path for each first and last element of the path.
    // PatternSearch finds them where PatternRoute says so. The iterators list the paths of any
    // other pattern, and PathsPerPair keeps one for each pair, after the conditions over the
    // pattern. Under a restrictor the other selectors but ALL are kept for each pair by
    // PathsPerPair too
    bool one_per_pair_selector = false; // the path pattern being built selects for each pair
    PatternRoute pattern_route; // of the path pattern being built
    int quantifier_or_union_depth = 0;
    std::set<VarId> vars_before_pattern;
    // plans of the labels and properties of pattern_route.last_var, alone: the nodes that can end a
    // match
    std::vector<std::unique_ptr<Plan>> last_node_plans;
    // what the conditions left inside the pattern read outside quantifiers and union branches
    std::set<ExprProperty> properties_read_by_filters;
    std::set<VarId> endpoints_read_by_filters;
    // the conditions over the pattern, which ExtractExprs did not leave inside it, if there are any
    const std::vector<std::unique_ptr<Expr>>* where_over_pattern = nullptr;
    // what that WHERE has to put after its filter: the rows of each pair, from this PathToBinding
    const PathToBinding* pattern_paths = nullptr;
    PathMode pattern_mode;
    bool pattern_distinct = false;
    bool pattern_start_by_start = false;
    // of a WHERE on the linear pattern about to be visited, from visit(OpWhere)
    StepConditions linear_pattern_conditions;
    // plan_search is planning the first linear pattern of the path: if visit(OpLinearPattern)
    // splits it at its first node, the node is the source and the rest goes to split_rest, the
    // first step of the search
    bool planning_search_source = false;
    std::unique_ptr<PathBindingIter> split_rest;

    std::vector<VarId> return_op_vars;

    std::set<VarId> group_vars;
    bool has_group_by = false;

    std::set<VarId> seen_nodes;
    std::set<VarId> possible_disjoint_nodes;
    std::set<VarId> assigned_vars;
    std::set<VarId> bound_vars;
    std::set<VarId> graph_pattern_vars;
    std::vector<VarId> linear_pattern_vars;
    std::set<VarId> linear_pattern_off_path_vars;
    std::set<std::pair<VarId, ObjectId>> setted_vars;
    std::vector<std::unique_ptr<Plan>> base_plans;

    std::unique_ptr<PathBindingIter> tmp_path;
    PathStart path_start; // of tmp_path
};

} // namespace GQL
