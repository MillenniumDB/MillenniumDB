#pragma once

#include <memory>

#include "query/executor/binding_iter.h"
#include "query/executor/binding_iter/aggregation/agg.h"
#include "query/executor/binding_iter/gql/path_binding_iter.h"
#include "query/executor/binding_iter/gql/path_to_binding.h"
#include "query/optimizer/plan/plan.h"
#include "query/optimizer/property_graph_model/expr_read_collector.h"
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
    std::unique_ptr<BindingIter> get_pending_properties(std::unique_ptr<BindingIter> binding_iter);

    bool is_first_iter = true;
    bool is_first_gp = true;
    bool after_return = false;

    DownstreamReads post_statements_reads;
    DownstreamReads current_downstream_reads;

    // TRAIL, ACYCLIC or SIMPLE, alone or after ALL, for the path pattern being built; else DEFAULT
    PathMode::Restrictor restrictor = PathMode::DEFAULT;
    // whether the body has a union or a quantifier: if not, a restrictor reaches each path once
    bool union_or_quantifier = false;

    // ANY, ANY SHORTEST and SHORTEST 1 return one path for each first and last element of the path.
    // PatternSearch finds them when the path pattern being built has a quantifier and can be
    // searched by state: no TRAIL, ACYCLIC or SIMPLE, no variable that the pattern binds in two of
    // its linear patterns, since the later one would read it from the row, and no condition over
    // the pattern that reads more of the path than its two ends. The iterators list the paths of
    // any other pattern, and PathsPerPair keeps one for each pair, after the conditions over the
    // pattern. Without a quantifier they list every path, so nothing is to be searched. Under a
    // restrictor the other selectors but ALL are kept for each pair by PathsPerPair too
    bool one_per_pair_selector = false; // the path pattern being built selects for each pair
    bool search_by_state = true;
    bool has_quantifier = false;
    bool first_linear_pattern = true;
    int quantifier_or_union_depth = 0;
    std::set<VarId> vars_before_pattern;
    std::set<VarId> vars_of_linear_patterns;
    // plans of the labels and properties of last_var_of_path, alone: the nodes that can end a match
    std::vector<std::unique_ptr<Plan>> last_node_plans;
    std::optional<VarId> first_var_of_path; // on the first element of the path
    std::optional<VarId> last_var_of_path; // on the last one, outside quantifiers and unions
    // what the conditions left inside the pattern read outside quantifiers and union branches
    std::set<ExprProperty> properties_read_by_filters;
    std::set<VarId> endpoints_read_by_filters;
    // the conditions over the pattern, which ExtractExprs did not leave inside it, if there are any
    const std::vector<std::unique_ptr<Expr>>* where_over_pattern = nullptr;
    // what that WHERE has to put after its filter: the rows of each pair, from this PathToBinding
    const PathToBinding* pattern_paths = nullptr;
    PathMode pattern_mode;
    bool pattern_start_by_start = false;
    // The first node of the linear pattern just built, if the pattern was split there
    std::optional<VarId> linear_pattern_split_at;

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
};

} // namespace GQL
