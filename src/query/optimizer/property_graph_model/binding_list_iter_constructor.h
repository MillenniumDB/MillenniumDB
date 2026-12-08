#pragma once

#include <memory>

#include "query/executor/binding_iter.h"
#include "query/executor/binding_iter/aggregation/agg.h"
#include "query/executor/binding_iter/gql/path_binding_iter.h"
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
