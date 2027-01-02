#include "binding_list_iter_constructor.h"

#include <algorithm>
#include <cassert>

#include "graph_models/gql/comparisons.h"
#include "graph_models/gql/conversions.h"
#include "graph_models/gql/gql_model.h"
#include "query/exceptions.h"
#include "query/executor/binding_iter/aggregation/aggregation.h"
#include "query/executor/binding_iter/binding_expr/binding_expr_var.h"
#include "query/executor/binding_iter/distinct_hash.h"
#include "query/executor/binding_iter/expr_evaluator.h"
#include "query/executor/binding_iter/filter.h"
#include "query/executor/binding_iter/gql/assign_properties.h"
#include "query/executor/binding_iter/gql/check_repeated_variable.h"
#include "query/executor/binding_iter/gql/distinct_start.h"
#include "query/executor/binding_iter/gql/extend_right.h"
#include "query/executor/binding_iter/gql/linear_pattern_path.h"
#include "query/executor/binding_iter/gql/path_filter.h"
#include "query/executor/binding_iter/gql/path_to_binding.h"
#include "query/executor/binding_iter/gql/paths_per_pair.h"
#include "query/executor/binding_iter/gql/pattern_search.h"
#include "query/executor/binding_iter/gql/repetition.h"
#include "query/executor/binding_iter/gql/union_path.h"
#include "query/executor/binding_iter/index_nested_loop_join.h"
#include "query/executor/binding_iter/object_enum.h"
#include "query/executor/binding_iter/order_by.h"
#include "query/executor/binding_iter/set_variable_value.h"
#include "query/executor/binding_iter/single_result_binding_iter.h"
#include "query/executor/binding_iter/slice.h"
#include "query/executor/binding_iter/union.h"
#include "query/optimizer/plan/join_order/greedy_optimizer.h"
#include "query/optimizer/plan/join_order/leapfrog_optimizer.h"
#include "query/optimizer/plan/join_order/selinger_optimizer.h"
#include "query/optimizer/property_graph_model/expr_to_binding_expr.h"
#include "query/optimizer/property_graph_model/plan/any_direction_edge_plan.h"
#include "query/optimizer/property_graph_model/plan/directed_edge_plan.h"
#include "query/optimizer/property_graph_model/plan/directed_left_right_edge_plan.h"
#include "query/optimizer/property_graph_model/plan/edge_label_plan.h"
#include "query/optimizer/property_graph_model/plan/edge_property_plan.h"
#include "query/optimizer/property_graph_model/plan/node_label_plan.h"
#include "query/optimizer/property_graph_model/plan/node_plan.h"
#include "query/optimizer/property_graph_model/plan/node_property_plan.h"
#include "query/optimizer/property_graph_model/plan/undirected_directed_edge_plan.h"
#include "query/optimizer/property_graph_model/plan/undirected_edge_plan.h"
#include "query/optimizer/property_graph_model/read_collector_visitor.h"
#include "query/parser/expr/gql/expr_property.h"
#include "query/parser/op/gql/ops.h"

using namespace GQL;

namespace {
// The variables that the expression reads. Of a property it only names the variable of the value,
// so the variable that has the property, and the edge whose end is read, are taken from a
// conversion that is thrown away
std::set<VarId> vars_read(Expr& expr)
{
    std::set<ExprProperty> properties;
    std::set<VarId> endpoints;
    ExprToBindingExpr collector;
    collector.collected_properties = &properties;
    collector.collected_endpoints = &endpoints;
    expr.accept_visitor(collector);

    std::set<VarId> vars = expr.get_all_vars();
    for (auto& property : properties) {
        vars.erase(property.value);
        vars.insert(property.object);
    }
    vars.insert(endpoints.begin(), endpoints.end());
    return vars;
}

// What the conditions over a path pattern read, for its route
PatternRoute::Conditions conditions_read(const std::vector<std::unique_ptr<Expr>>* conditions)
{
    PatternRoute::Conditions res;
    if (conditions != nullptr) {
        for (auto& expr : *conditions) {
            if (expr->has_aggregation()) {
                res.aggregate = true;
            } else {
                const auto vars = vars_read(*expr);
                res.vars.insert(vars.begin(), vars.end());
            }
        }
    }
    return res;
}

// A WHERE inside a path pattern, as a filter of the paths of its part. It writes the properties and
// ends it reads into the row; they are added to properties_read and endpoints_read, if given
std::unique_ptr<PathBindingIter> path_filter(
    std::unique_ptr<PathBindingIter> path,
    const std::vector<Expr*>& exprs,
    std::set<ExprProperty>* properties_read,
    std::set<VarId>* endpoints_read
)
{
    if (exprs.empty()) {
        return path;
    }
    std::vector<std::unique_ptr<BindingExpr>> path_exprs;
    std::set<ExprProperty> properties;
    std::set<VarId> endpoints;

    ExprToBindingExpr expr_to_binding_expr;
    expr_to_binding_expr.collected_properties = &properties;
    expr_to_binding_expr.collected_endpoints = &endpoints;
    for (auto expr : exprs) {
        expr->accept_visitor(expr_to_binding_expr);
        path_exprs.push_back(std::move(expr_to_binding_expr.tmp));
    }
    if (properties_read != nullptr) {
        properties_read->insert(properties.begin(), properties.end());
        endpoints_read->insert(endpoints.begin(), endpoints.end());
    }

    return std::make_unique<PathFilter>(
        std::move(path),
        std::move(path_exprs),
        std::vector<ExprProperty>(properties.begin(), properties.end()),
        std::vector<VarId>(endpoints.begin(), endpoints.end())
    );
}

// Whether the first linear pattern of a path whose pairs are kept apart is split at its first node
// (see visit(OpLinearPattern)): it has an edge and does not start with one, and its first node is
// bound before the pattern or is where the scan of the whole pattern would start: first_plan, or
// else the first of the greedy order
bool split_at_first_node(
    const std::vector<VarId>& pattern_vars,
    const std::set<VarId>& off_path_vars,
    const std::set<VarId>& outer_vars,
    const std::vector<std::unique_ptr<Plan>>& plans,
    std::optional<size_t> first_plan
)
{
    const auto first_var = pattern_vars.front();
    if (pattern_vars.size() == 1 || off_path_vars.count(first_var)) {
        return false;
    }
    const auto& first_scan = *plans[first_plan ? *first_plan : GreedyOptimizer::first_plan(plans)];
    return outer_vars.count(first_var) || first_scan.get_vars().count(first_var);
}

// A property scan of at most one leaf of its index, 170 rows: few enough to bound the work of
// each row
constexpr double FEW = BPlusTree<3>::leaf_max_records;

bool is_property_scan(const Plan& plan)
{
    return dynamic_cast<const NodePropertyPlan*>(&plan) != nullptr
        || dynamic_cast<const EdgePropertyPlan*>(&plan) != nullptr;
}

// Whether `plan` reads an edge bound before it: at most one row in each direction, however busy its
// nodes
bool reads_bound_edge(const Plan& plan)
{
    if (auto directed = dynamic_cast<const DirectedEdgePlan*>(&plan)) {
        return directed->edge_is_bound();
    }
    if (auto any = dynamic_cast<const AnyDirectionEdgePlan*>(&plan)) {
        return any->edge_is_bound();
    }
    if (auto either = dynamic_cast<const DirectedLeftRightEdgePlan*>(&plan)) {
        return either->edge_is_bound();
    }
    if (auto undirected = dynamic_cast<const UndirectedEdgePlan*>(&plan)) {
        return undirected->edge_is_bound();
    }
    if (auto mixed = dynamic_cast<const UndirectedDirectedEdgePlan*>(&plan)) {
        return mixed->edge_is_bound();
    }
    return false;
}

// Whether `plan` looks up an edge bound before it and binds an end of it. The end may be a busy
// node: what is read after the lookup is planned as after a bound node
bool looks_up_bound_edge(const Plan& plan)
{
    return reads_bound_edge(plan) && !plan.get_vars().empty();
}

// The smallest property scan of few rows that binds a variable, if any. A plan that reads an
// element bound before it is estimated at the edges of an average node, and a busy node has many
// times that: such a scan, read first after the checks, bounds the work of each row whatever the
// bound node's edges
std::optional<size_t> few_first(const std::vector<std::unique_ptr<Plan>>& plans)
{
    std::optional<size_t> best;
    for (size_t i = 0; i < plans.size(); i++) {
        const auto& plan = *plans[i];
        if (is_property_scan(plan) && !plan.get_vars().empty() && plan.estimate_output_size() <= FEW
            && (!best || plan.estimate_output_size() < plans[*best]->estimate_output_size()))
        {
            best = i;
        }
    }
    return best;
}

// The plans that the greedy plan of `plans` starts with: their checks, then the lookups of the
// edges bound before them, and then `first`. A plan whose variables are all bound before it reads
// one row or none, and the greedy order, which joins each plan to one that shares a variable, would
// put it last. A lookup reads one row in each direction, and `first` after it is checked against
// the ends it binds
std::vector<size_t>
    checks_first_order(const std::vector<std::unique_ptr<Plan>>& plans, std::optional<size_t> first)
{
    std::vector<size_t> firsts;
    for (size_t i = 0; i < plans.size(); i++) {
        if (plans[i]->get_vars().empty() && first != i) {
            firsts.push_back(i);
        }
    }
    for (size_t i = 0; i < plans.size(); i++) {
        if (looks_up_bound_edge(*plans[i]) && first != i) {
            firsts.push_back(i);
        }
    }
    if (first) {
        firsts.push_back(*first);
    }
    return firsts;
}

// The greedy plan of `plans`, started by the plans of checks_first_order
std::unique_ptr<Plan>
    checks_first(const std::vector<std::unique_ptr<Plan>>& plans, std::optional<size_t> first)
{
    return GreedyOptimizer::get_plan(plans, checks_first_order(plans, first));
}

// The plan that the plan of checks_first reads first, in its outermost loop
size_t checks_first_start(const std::vector<std::unique_ptr<Plan>>& plans, std::optional<size_t> first)
{
    const auto firsts = checks_first_order(plans, first);
    return firsts.empty() ? GreedyOptimizer::first_plan(plans) : firsts[0];
}

// Whether a property scan of more than few rows binds a variable
bool many_bind(const std::vector<std::unique_ptr<Plan>>& plans)
{
    for (auto& plan : plans) {
        if (is_property_scan(*plan) && !plan->get_vars().empty() && plan->estimate_output_size() > FEW) {
            return true;
        }
    }
    return false;
}

// The forms of the plan of an edge of any direction, -[e]-, or of either direction, <-[e]->: the
// plans whose union it is (see AnyDirectionEdgePlan::forms). None for any other plan
std::vector<std::unique_ptr<Plan>> edge_forms(const Plan& plan)
{
    if (auto any = dynamic_cast<const AnyDirectionEdgePlan*>(&plan)) {
        return any->forms();
    }
    if (auto either = dynamic_cast<const DirectedLeftRightEdgePlan*>(&plan)) {
        return either->forms();
    }
    return {};
}

// At most this many edges of a linear pattern are joined as the union of their forms: two edges of
// any direction make nine joins
constexpr int UNION_EDGES = 2;

// The plans joined by leapfrog (see leapfrog_iter). The plan of an edge of any or of either
// direction has no leapfrog iterator, as its scans are a union of indexes, but its forms have: the
// plans are joined once for each form, by leapfrog where they can be and else in the greedy order
// from `first`, as the caller would. nullptr where no form is joined by leapfrog, so that the
// caller keeps its greedy order, and where a plan has no leapfrog iterator
std::unique_ptr<BindingIter> leapfrog_join_forms(
    const std::vector<std::unique_ptr<Plan>>& plans,
    std::optional<size_t> first,
    int union_edges
)
{
    for (size_t i = 0; union_edges > 0 && i < plans.size(); i++) {
        auto forms = edge_forms(*plans[i]);
        if (forms.empty()) {
            continue;
        }
        std::vector<std::unique_ptr<BindingIter>> iters;
        bool leapfrog = false;
        for (auto& form : forms) {
            // the form in the place of the edge's plan, so `first` names the same plan
            std::vector<std::unique_ptr<Plan>> alternative;
            for (size_t j = 0; j < plans.size(); j++) {
                alternative.push_back(j == i ? std::move(form) : plans[j]->clone());
            }
            auto iter = leapfrog_join_forms(alternative, first, union_edges - 1);
            if (iter == nullptr) {
                iter = checks_first(alternative, first)->get_binding_iter();
            } else {
                leapfrog = true;
            }
            iters.push_back(std::move(iter));
        }
        if (!leapfrog) {
            return nullptr;
        }
        return std::make_unique<Union>(std::move(iters));
    }
    auto iter = LeapfrogOptimizer::try_get_iter_with_assigned(plans);
    if (iter == nullptr) {
        return nullptr;
    }
    // the direction of each edge is set as its own scan sets it
    for (auto& plan : plans) {
        if (auto edge = dynamic_cast<const DirectedEdgePlan*>(plan.get())) {
            iter = edge->add_direction_iter(std::move(iter));
        }
    }
    return iter;
}

// The plans joined by leapfrog where a property scan of more than few rows binds a variable: the
// scan is intersected with the edges of the nodes it meets, where nested loops read every edge of a
// busy node, or the whole scan for each row. The variables go in the order of their plans' costs,
// which needs nothing bound: the order that seeks to choose made chains of edges slower. `first` is
// where the caller's greedy order starts. nullptr where they are not joined by leapfrog.
//
// The lookup of an edge bound before the pattern has no leapfrog iterator. It is read first, as in
// the greedy order, and the other plans are joined by leapfrog with its ends bound
std::unique_ptr<BindingIter>
    leapfrog_iter(const std::vector<std::unique_ptr<Plan>>& plans, std::optional<size_t> first)
{
    if (!many_bind(plans)) {
        return nullptr;
    }
    std::vector<std::unique_ptr<Plan>> lookups;
    std::vector<std::unique_ptr<Plan>> others;
    std::optional<size_t> others_first;
    std::set<VarId> ends;
    for (size_t i = 0; i < plans.size(); i++) {
        if (looks_up_bound_edge(*plans[i])) {
            for (auto var : plans[i]->get_vars()) {
                ends.insert(var);
            }
            lookups.push_back(plans[i]->clone());
        } else {
            if (first == i) {
                others_first = others.size();
            }
            others.push_back(plans[i]->clone());
        }
    }
    if (lookups.empty()) {
        return leapfrog_join_forms(plans, first, UNION_EDGES);
    }
    for (auto& plan : others) {
        plan->set_input_vars(ends);
    }
    if (!many_bind(others)) {
        return nullptr;
    }
    auto iter = leapfrog_join_forms(others, others_first, UNION_EDGES);
    if (iter == nullptr) {
        return nullptr;
    }
    return std::make_unique<IndexNestedLoopJoin>(
        GreedyOptimizer::get_plan(lookups)->get_binding_iter(),
        std::move(iter)
    );
}

// The part of a linear pattern from its first node to its first element after that node that is
// bound before the pattern: copies of the plans that bind only variables of that part, the first
// node's own plans among them. Its scan starts at the cheapest of them that reads a bound element.
// None where no element after the first node is bound. The variables of a linear pattern come as
// its first node, then an edge, its direction and its far node for each edge, so a bound edge
// brings its far node into the part
struct BoundPart {
    std::vector<std::unique_ptr<Plan>> plans;
    size_t first = 0;
};

BoundPart part_to_bound_element(
    const std::vector<VarId>& pattern_vars,
    const std::set<VarId>& outer_vars,
    const std::vector<std::unique_ptr<Plan>>& plans,
    const std::set<const Plan*>& reading_plans
)
{
    BoundPart part;
    size_t end = 1;
    while (end < pattern_vars.size() && !outer_vars.count(pattern_vars[end])) {
        end++;
    }
    if (end == pattern_vars.size()) {
        return part;
    }
    if (end % 3 == 1) {
        end = std::min(end + 2, pattern_vars.size() - 1);
    }
    const std::set<VarId> part_vars(pattern_vars.begin(), pattern_vars.begin() + end + 1);
    bool reads = false;
    for (auto& plan : plans) {
        const auto vars = plan->get_vars();
        const bool in_part = std::all_of(vars.begin(), vars.end(), [&](VarId var) {
            return part_vars.count(var) > 0;
        });
        if (vars.empty() || !in_part) {
            continue;
        }
        if (reading_plans.count(plan.get())
            && (!reads || plan->estimate_cost() < part.plans[part.first]->estimate_cost()))
        {
            part.first = part.plans.size();
            reads = true;
        }
        part.plans.push_back(plan->clone());
    }
    if (!reads) {
        part.plans.clear();
    }
    return part;
}
} // namespace

std::vector<std::pair<VarId, std::unique_ptr<BindingExpr>>>
    get_non_redundant_exprs(std::vector<std::pair<VarId, std::unique_ptr<BindingExpr>>>& exprs)
{
    std::vector<std::pair<VarId, std::unique_ptr<BindingExpr>>> res;

    for (auto&& [var, e] : exprs) {
        auto casted_expr_var = dynamic_cast<BindingExprVar*>(e.get());
        if (casted_expr_var) {
            if (casted_expr_var->var == var) {
                // avoid redundant assignation
                continue;
            }
        }

        res.emplace_back(var, std::move(e));
    }
    exprs.clear();
    return res;
}

void PathBindingIterConstructor::visit(OpReturn& op_return)
{
    for (auto& item : op_return.return_items) {
        if (item.expr != nullptr && item.expr->has_aggregation()) {
            grouping = true;
            break;
        }
    }

    for (auto& var : op_return.get_expr_vars()) {
        return_op_vars.push_back(var);
        // the items of RETURN * have no alias, so no expression notes what they read
        read_vars->insert(var);
    }

    post_statements_reads = {};
    ReadCollectorVisitor return_read_collector(post_statements_reads);
    return_read_collector.visit(op_return);
    current_downstream_reads = post_statements_reads;

    op_return.op->accept_visitor(*this);

    std::vector<std::pair<VarId, std::unique_ptr<BindingExpr>>> exprs_without_agg;
    std::set<VarId> aliases_not_in_group_by;

    for (auto& item : op_return.return_items) {
        if (item.alias.has_value()) {
            ExprToBindingExpr expr_to_binding_expr(this, *item.alias, true);
            expr_to_binding_expr.aggregates_allowed = true;
            item.expr->accept_visitor(expr_to_binding_expr);

            if (!item.expr->has_aggregation()) {
                exprs_without_agg.emplace_back(*item.alias, std::move(expr_to_binding_expr.tmp));
            }

            if (!group_vars.count(*item.alias)) {
                aliases_not_in_group_by.insert(*item.alias);
            }
        }
    }
    // the aggregates of the ORDER BY are computed with those of the RETURN, or not at all; where
    // the RETURN does not group, they are refused
    if (auto* order_by = dynamic_cast<OpOrderBy*>(op_return.op_order_by.get())) {
        for (auto& item : order_by->items) {
            if (item->has_aggregation()) {
                ExprToBindingExpr expr_to_binding_expr(this, {}, true);
                expr_to_binding_expr.aggregates_allowed = true;
                item->accept_visitor(expr_to_binding_expr);
            }
        }
    }

    tmp_iter = get_pending_properties(std::move(tmp_iter));

    auto non_redundant_exprs = get_non_redundant_exprs(exprs_without_agg);
    if (non_redundant_exprs.size() > 0) {
        tmp_iter = std::make_unique<ExprEvaluator>(std::move(tmp_iter), std::move(non_redundant_exprs));
    }

    if (has_group_by) {
        std::vector<bool> ascending(group_vars.size(), true);
        std::vector<VarId> group_vars_vector(group_vars.begin(), group_vars.end());

        tmp_iter = std::make_unique<OrderBy>(
            std::move(tmp_iter),
            std::move(group_saved_vars),
            std::move(group_vars_vector),
            std::move(ascending),
            &OrderBy::internal_compare
        );
    }

    if (aggregations.size() > 0 || group_vars.size() > 0) {
        tmp_iter = std::make_unique<Aggregation>(
            std::move(tmp_iter),
            std::move(aggregations),
            std::move(group_vars)
        );

        // we need to evaluate properties again if there are any in the return statement
        used_properties.clear();
        used_endpoints.clear();

        std::vector<std::pair<VarId, std::unique_ptr<BindingExpr>>> return_exprs;
        for (auto& item : op_return.return_items) {
            if (item.alias.has_value()) {
                ExprToBindingExpr expr_to_binding_expr(this, *item.alias, false);
                expr_to_binding_expr.aggregates_allowed = true;
                item.expr->accept_visitor(expr_to_binding_expr);

                if (aliases_not_in_group_by.count(*item.alias)) {
                    return_exprs.emplace_back(*item.alias, std::move(expr_to_binding_expr.tmp));
                }
            }
        }
        tmp_iter = get_pending_properties(std::move(tmp_iter));

        non_redundant_exprs = get_non_redundant_exprs(return_exprs);
        if (non_redundant_exprs.size() > 0) {
            tmp_iter = std::make_unique<ExprEvaluator>(std::move(tmp_iter), std::move(non_redundant_exprs));
        }
    }

    if (op_return.distinct) {
        auto projected_vars_set = op_return.get_expr_vars();
        std::vector<VarId> projected_vars;
        std::copy(projected_vars_set.begin(), projected_vars_set.end(), std::back_inserter(projected_vars));
        tmp_iter = std::make_unique<DistinctHash>(std::move(tmp_iter), std::move(projected_vars));
    }

    if (op_return.op_order_by != nullptr) {
        after_return = true;
        op_return.op_order_by->accept_visitor(*this);
        after_return = false;
    }
}

void PathBindingIterConstructor::visit(OpQueryStatements& op_statements)
{
    for (size_t i = 0; i < op_statements.ops.size(); i++) {
        auto* op_order_by = dynamic_cast<OpOrderBy*>(op_statements.ops[i].get());
        if (op_order_by != nullptr && !op_order_by->items.empty()) {
            current_downstream_reads = post_statements_reads;
            ReadCollectorVisitor collector(current_downstream_reads);
            for (size_t j = i + 1; j < op_statements.ops.size(); j++) {
                op_statements.ops[j]->accept_visitor(collector);
            }
        }
        op_statements.ops[i]->accept_visitor(*this);
    }
}

void PathBindingIterConstructor::visit(OpFilter& op_filter)
{
    std::vector<std::unique_ptr<BindingExpr>> binding_exprs;

    ExprToBindingExpr expr_to_binding_expr(this, {}, false);
    for (auto& expr : op_filter.exprs) {
        expr->accept_visitor(expr_to_binding_expr);
        binding_exprs.push_back(std::move(expr_to_binding_expr.tmp));
    }

    tmp_iter = get_pending_properties(std::move(tmp_iter));

    tmp_iter = std::make_unique<Filter>(
        &Conversions::to_boolean,
        std::move(tmp_iter),
        std::move(binding_exprs)
    );
}

void PathBindingIterConstructor::visit(OpOrderBy& op_order_by)
{
    if (!op_order_by.items.empty()) {
        handle_order_by(op_order_by.items, op_order_by.ascending_order, op_order_by.null_order);
        if (op_order_by.offset != Op::DEFAULT_OFFSET || op_order_by.limit != Op::DEFAULT_LIMIT) {
            tmp_iter = std::make_unique<Slice>(std::move(tmp_iter), op_order_by.offset, op_order_by.limit);
        }
    } else {
        tmp_iter = std::make_unique<Slice>(std::move(tmp_iter), op_order_by.offset, op_order_by.limit);
    }
}

void PathBindingIterConstructor::handle_order_by(
    std::vector<std::unique_ptr<Expr>>& items,
    std::vector<bool>& ascending_order,
    std::vector<bool>& null_order
)
{
    std::vector<std::pair<VarId, std::unique_ptr<BindingExpr>>> exprs_to_eval;

    std::vector<VarId> order_vars;

    std::set<VarId> order_saved_vars;

    for (auto& item : items) {
        auto casted_expr_var = dynamic_cast<ExprVar*>(item.get());
        auto casted_expr_property = dynamic_cast<ExprProperty*>(item.get());
        if (casted_expr_var) {
            order_vars.push_back(casted_expr_var->id);
            order_saved_vars.insert(casted_expr_var->id);

            // an end of an edge (SOURCE(e)) is read as a property is
            ExprToBindingExpr expr_to_binding_expr(this, {}, false);
            casted_expr_var->accept_visitor(expr_to_binding_expr);
        } else if (casted_expr_property) {
            order_vars.push_back(casted_expr_property->value);
            order_saved_vars.insert(casted_expr_property->value);

            ExprToBindingExpr expr_to_binding_expr(this, {}, false);
            casted_expr_property->accept_visitor(expr_to_binding_expr);
            exprs_to_eval.emplace_back(casted_expr_property->value, std::move(expr_to_binding_expr.tmp));
        } else {
            auto expr = item.get();
            auto var = get_query_ctx().get_internal_var();

            order_vars.push_back(var);
            order_saved_vars.insert(var);

            ExprToBindingExpr expr_to_binding_expr(this, {}, false);
            expr_to_binding_expr.aggregates_allowed = after_return;
            expr->accept_visitor(expr_to_binding_expr);
            exprs_to_eval.emplace_back(var, std::move(expr_to_binding_expr.tmp));
        }
    }

    tmp_iter = get_pending_properties(std::move(tmp_iter));

    if (!exprs_to_eval.empty()) {
        tmp_iter = std::make_unique<ExprEvaluator>(std::move(tmp_iter), std::move(exprs_to_eval));
    }

    if (after_return) {
        for (auto& var : return_op_vars) {
            order_saved_vars.insert(var);
        }
    } else {
        auto add_var_if_bound = [&](VarId var) {
            auto ep_it = get_query_ctx().endpoint_edges.find(var);
            if (ep_it != get_query_ctx().endpoint_edges.end()) {
                VarId edge = ep_it->second;
                auto used_ep_it = used_endpoints.find(edge);
                if (used_ep_it != used_endpoints.end() && used_ep_it->second) {
                    order_saved_vars.insert(var);
                } else if (bound_vars.count(edge)) {
                    order_saved_vars.insert(edge);
                }
            } else if (bound_vars.count(var)) {
                order_saved_vars.insert(var);
            }
        };

        for (const auto& prop : current_downstream_reads.properties) {
            auto it = used_properties.find(prop);
            if (it != used_properties.end() && it->second) {
                order_saved_vars.insert(prop.value);
            } else {
                add_var_if_bound(prop.object);
            }
        }

        for (const auto& var : current_downstream_reads.vars) {
            add_var_if_bound(var);
        }
    }
    // Each key places its NULLs by itself. null_order is already for the key's direction: under
    // DESC, NULLs compared first come last
    std::vector<int64_t (*)(ObjectId, ObjectId)> compare;
    for (bool nulls_first : null_order) {
        compare.push_back(
            nulls_first ? &GQL::Comparisons::compare_null_first : &GQL::Comparisons::compare_null_last
        );
    }
    tmp_iter = std::make_unique<OrderBy>(
        std::move(tmp_iter),
        std::move(order_saved_vars),
        std::move(order_vars),
        std::move(ascending_order),
        std::move(compare)
    );
}

void PathBindingIterConstructor::visit(OpGroupBy& op_group_by)
{
    ReadCollectorVisitor group_read_collector(post_statements_reads);
    group_read_collector.visit(op_group_by);
    current_downstream_reads = post_statements_reads;

    op_group_by.op->accept_visitor(*this);
    grouping = true;
    has_group_by = true;

    for (auto& e : op_group_by.exprs) {
        Expr* expr = e.get();
        if (auto casted = dynamic_cast<ExprVar*>(expr); casted != nullptr) {
            auto var = casted->id;
            group_vars.insert(var);
            read_vars->insert(var);
        } else {
            // TODO: impossible case for now
        }
    }
}

void PathBindingIterConstructor::visit(OpLet& op_let)
{
    std::vector<std::pair<VarId, std::unique_ptr<BindingExpr>>> binding_exprs;

    ExprToBindingExpr expr_to_binding_expr(this, {}, false);
    for (auto& let_item : op_let.items) {
        let_item.expr->accept_visitor(expr_to_binding_expr);
        binding_exprs.emplace_back(let_item.var_id, std::move(expr_to_binding_expr.tmp));
        bound_vars.insert(let_item.var_id);
    }

    auto cur_iter = get_pending_properties(std::make_unique<SingleResultBindingIter>());
    cur_iter = std::make_unique<SetVariableValues>(std::move(cur_iter), std::move(binding_exprs));

    if (tmp_iter != nullptr) {
        tmp_iter = std::make_unique<IndexNestedLoopJoin>(std::move(tmp_iter), std::move(cur_iter));
    } else {
        tmp_iter = std::move(cur_iter);
    }
}

void PathBindingIterConstructor::visit(OpGraphPatternList& op)
{
    std::unique_ptr<BindingIter> current_tmp;
    auto previous_iter = std::move(tmp_iter);

    for (auto& pattern : op.patterns) {
        is_first_iter = true;
        graph_pattern_vars.clear();

        pattern->accept_visitor(*this);

        if (current_tmp == nullptr) {
            current_tmp = std::move(tmp_iter);
        } else {
            current_tmp = std::make_unique<IndexNestedLoopJoin>(std::move(current_tmp), std::move(tmp_iter));
        }
    }

    if (previous_iter != nullptr) {
        tmp_iter = std::make_unique<IndexNestedLoopJoin>(std::move(previous_iter), std::move(current_tmp));
    } else {
        tmp_iter = std::move(current_tmp);
    }
}

void PathBindingIterConstructor::visit(OpGraphPattern& op_graph_pattern)
{
    // if there are nested graph patterns, we ignore the inner patterns
    if (is_first_gp) {
        is_first_gp = false;
        const auto& mode = op_graph_pattern.mode;
        const bool one_per_pair = mode.one_path_per_pair();

        quantifier_or_union_depth = 0;
        vars_before_pattern = assigned_vars;
        properties_read_by_filters.clear();
        endpoints_read_by_filters.clear();
        const auto* conditions = std::exchange(where_over_pattern, nullptr);
        pattern_route = PatternRoute::of(op_graph_pattern, vars_before_pattern, conditions_read(conditions));

        // Over walks with an unbounded quantifier where a condition over the pattern chooses among
        // the walks to an element, SHORTEST k and ANY k select nothing. ALL SHORTEST and SHORTEST k
        // GROUP select there when the search answers them
        const bool unbounded_walks = !mode.restricted() && !op_graph_pattern.bounded();
        const bool per_pair = pattern_route.search
                           || (op_graph_pattern.selects_per_pair()
                               && (one_per_pair || !unbounded_walks || pattern_route.by_element));
        // Where nothing selects, the walks listed may not hold those that the selector asks for
        if (mode.selector != PathMode::ALL && !per_pair) {
            throw NotSupportedException(
                "this selector over this pattern without an upper bound, TRAIL, ACYCLIC or SIMPLE"
            );
        }
        one_per_pair_selector = per_pair;

        // ALL, which is the default, wants every path that keeps the restrictor, and every walk
        // when there is none. With a restrictor, what any other selector keeps of a pair is some
        // of those paths, so they are listed too. Without one, so are the walks that a selector
        // chooses from when they are finitely many (PatternRoute::walks). Else a quantifier goes
        // on from an element only the first time it is reached, or for SHORTEST k and ANY k the
        // first k times where that is all they need (PatternRoute::by_element)
        restrictor = PathMode::DEFAULT;
        if (mode.restricted()) {
            restrictor = mode.restrictor;
        } else if (pattern_route.walks) {
            restrictor = PathMode::WALK;
        }
        kept_per_element = pattern_route.by_element ? mode.path_count : 1;
        // ANY SHORTEST and SHORTEST 1 keep the path of the fewest edges of each pair, so a quantifier
        // also goes on from a path that reaches an element with fewer edges than those before it.
        // Where the search takes the pattern this is for the quantifiers inside its steps
        fewest_edges_per_element = one_per_pair && mode.selector != PathMode::ANY;

        PatternAutomaton automaton;
        if (pattern_route.search) {
            automaton = plan_search(op_graph_pattern);
        } else {
            op_graph_pattern.op->accept_visitor(*this);
        }

        if (op_graph_pattern.path_var_id.has_value()) {
            bound_vars.insert(*op_graph_pattern.path_var_id);
        }

        // A path that the pattern matches in two ways is one path: the selectors count it once, and
        // so does the listing that they do not choose from. PathsPerPair counts it once, and so
        // does a search that returns one path for each pair
        const bool search = pattern_route.search;
        const bool distinct = op_graph_pattern.may_repeat_paths()
                           || (search && op_graph_pattern.may_add_no_edge());
        const bool counted_once = search ? one_per_pair : per_pair;
        one_per_pair_selector = false;
        const bool start_by_start = path_start.one_node;
        const bool copies_by_start = !op_graph_pattern.starts_with_union();
        if (search) {
            // the nodes that can end a match: the last node if it is bound before the pattern, or
            // else those that its labels and properties select
            std::optional<PatternEnds> ends;
            const auto& last_var = pattern_route.last_var;
            if (last_var && vars_before_pattern.count(*last_var)) {
                ends = PatternEnds { *last_var, nullptr };
            } else if (last_var && !last_node_plans.empty()) {
                auto scan = GreedyOptimizer::get_plan(last_node_plans)->get_binding_iter();
                ends = PatternEnds { *last_var, std::move(scan) };
            }
            using Selection = PatternSearch::Selection;
            Selection selection { Selection::ALL_SHORTEST, mode.shortest_lengths() };
            if (one_per_pair) {
                selection = mode.selector == PathMode::ANY ? Selection::ANY : Selection::ANY_SHORTEST;
            }
            tmp_path = std::make_unique<PatternSearch>(
                std::move(tmp_path),
                path_start.one_node_source,
                std::move(automaton),
                selection,
                std::move(ends)
            );
        }

        auto path_to_binding = std::make_unique<PathToBinding>(
            std::move(tmp_path),
            op_graph_pattern.get_var_types(),
            read_vars,
            op_graph_pattern.path_var_id,
            restrictor,
            distinct && !counted_once,
            copies_by_start
        );
        const PathToBinding* paths = path_to_binding.get();
        tmp_iter = std::move(path_to_binding);
        if (!search) {
            // what the filters of a path read is in its row, so what follows reads it there; not
            // after the search, which runs them on other paths before it returns one
            for (auto& property : properties_read_by_filters) {
                used_properties[property] = true;
            }
            for (auto edge : endpoints_read_by_filters) {
                used_endpoints[edge] = true;
            }
        }

        if (per_pair && !search) {
            if (conditions != nullptr) {
                // after the conditions over the pattern: see visit(OpWhere)
                pattern_paths = paths;
                pattern_mode = mode;
                pattern_start_by_start = start_by_start;
                pattern_distinct = distinct;
            } else {
                tmp_iter = std::make_unique<PathsPerPair>(
                    std::move(tmp_iter),
                    *paths,
                    PathsPerPair::Selection::of(mode),
                    start_by_start,
                    distinct
                );
            }
        }
        is_first_gp = true;
    } else {
        op_graph_pattern.op->accept_visitor(*this);
    }
}

void PathBindingIterConstructor::visit(OpPathUnion& op_union)
{
    std::vector<std::unique_ptr<PathBindingIter>> iters;
    plan_union(op_union.op_list.size(), [&](size_t branch) {
        op_union.op_list[branch]->accept_visitor(*this);
        iters.push_back(std::move(tmp_path));
    });
    tmp_path = std::make_unique<UnionPath>(std::move(iters));
}

void PathBindingIterConstructor::plan_union(size_t branches, const std::function<void(size_t)>& plan_branch)
{
    std::set<VarId> previous_assigned_vars = assigned_vars;
    bool previous_is_first_iter = is_first_iter; // consider handling this in the logical plan

    // a branch sees the variables bound before the union, not those of the branches before it
    std::set<VarId> previous_graph_pattern_vars = graph_pattern_vars;
    std::set<VarId> union_graph_pattern_vars = graph_pattern_vars;
    std::set<VarId> union_assigned_vars = assigned_vars;

    for (size_t branch = 0; branch < branches; branch++) {
        is_first_iter = previous_is_first_iter;
        graph_pattern_vars = previous_graph_pattern_vars;
        quantifier_or_union_depth++;
        plan_branch(branch);
        quantifier_or_union_depth--;

        union_graph_pattern_vars.insert(graph_pattern_vars.begin(), graph_pattern_vars.end());
        union_assigned_vars.insert(assigned_vars.begin(), assigned_vars.end());
        assigned_vars = previous_assigned_vars;
    }
    // what follows the union sees the variables of all its branches
    graph_pattern_vars = std::move(union_graph_pattern_vars);
    assigned_vars = std::move(union_assigned_vars);

    path_start = {};
    union_or_quantifier = true;
}

void PathBindingIterConstructor::visit(OpWhere& op_filter)
{
    if (!is_first_gp) {
        // A WHERE inside the pattern (see ExtractExprs) becomes a PathFilter. Inside a quantifier
        // or a union branch, a row may hold what it read of another path
        StepConditions conditions;
        for (auto& expr : op_filter.exprs) {
            conditions.exprs.push_back(expr.get());
        }
        conditions.every_path = quantifier_or_union_depth == 0;
        if (auto* linear_pattern = dynamic_cast<OpLinearPattern*>(op_filter.op.get())) {
            // on one linear pattern: planned with it (see visit(OpLinearPattern))
            linear_pattern_conditions = std::move(conditions);
            linear_pattern->accept_visitor(*this);
            return;
        }
        op_filter.op->accept_visitor(*this);
        tmp_path = filter_path(std::move(tmp_path), conditions);
        return;
    }

    // The conditions over one path pattern are what ExtractExprs did not leave inside it. They are
    // part of the pattern, so its selector comes after them. The WHERE of the MATCH is over the
    // list of patterns and comes after the selectors
    const bool over_pattern = dynamic_cast<OpGraphPattern*>(op_filter.op.get()) != nullptr;
    if (over_pattern) {
        where_over_pattern = &op_filter.exprs;
    }
    op_filter.op->accept_visitor(*this);

    std::vector<std::unique_ptr<BindingExpr>> binding_exprs;

    ExprToBindingExpr expr_to_binding_expr(this, {}, false);
    for (auto& expr : op_filter.exprs) {
        expr->accept_visitor(expr_to_binding_expr);
        binding_exprs.push_back(std::move(expr_to_binding_expr.tmp));
    }

    tmp_iter = get_pending_properties(std::move(tmp_iter));

    tmp_iter = std::make_unique<Filter>(
        &GQL::Conversions::to_boolean,
        std::move(tmp_iter),
        std::move(binding_exprs)
    );

    if (over_pattern && pattern_paths != nullptr) {
        // a selector over paths that the iterators list: for each pair, what it keeps of the rows
        // that the conditions keep
        tmp_iter = std::make_unique<PathsPerPair>(
            std::move(tmp_iter),
            *std::exchange(pattern_paths, nullptr),
            PathsPerPair::Selection::of(pattern_mode),
            pattern_start_by_start,
            pattern_distinct
        );
    }
}

void PathBindingIterConstructor::visit(OpRepetition& op_repetition)
{
    union_or_quantifier = false;
    if (is_first_iter) {
        is_first_iter = false;
        quantifier_or_union_depth++;
        op_repetition.op->accept_visitor(*this);
        quantifier_or_union_depth--;

        auto node_var = get_query_ctx().get_internal_var();
        NodePlan node_plan(node_var);
        auto node_iter = node_plan.get_binding_iter();
        auto node_list_iter = std::make_unique<LinearPatternPath>(
            std::move(node_iter),
            std::vector<VarId> { node_var }
        );
        tmp_path = std::make_unique<Repetition>(
            std::move(tmp_path),
            op_repetition.lower,
            op_repetition.upper,
            restrictor,
            !union_or_quantifier,
            kept_per_element,
            fewest_edges_per_element
        );
        tmp_path = std::make_unique<ExtendRight>(std::move(node_list_iter), std::move(tmp_path));
        path_start = { true, true, true };
    } else {
        quantifier_or_union_depth++;
        op_repetition.op->accept_visitor(*this);
        quantifier_or_union_depth--;
        tmp_path = std::make_unique<Repetition>(
            std::move(tmp_path),
            op_repetition.lower,
            op_repetition.upper,
            restrictor,
            !union_or_quantifier,
            kept_per_element,
            fewest_edges_per_element
        );
        path_start = {};
    }
    union_or_quantifier = true;
}

void PathBindingIterConstructor::visit(OpBasicGraphPattern& op_basic_graph_pattern)
{
    bool first = true;

    std::unique_ptr<PathBindingIter> local_tmp;
    PathStart local_start;

    for (auto& pattern : op_basic_graph_pattern.patterns) {
        pattern->accept_visitor(*this);

        if (first) {
            local_tmp = std::move(tmp_path);
            local_start = path_start;
            first = false;
        } else {
            local_tmp = std::make_unique<ExtendRight>(std::move(local_tmp), std::move(tmp_path));
            local_start.join = true;
        }
    }

    tmp_path = std::move(local_tmp);
    path_start = local_start;
}

void PathBindingIterConstructor::visit(OpLinearPattern& op_linear_pattern)
{
    // of a WHERE on this pattern alone (see visit(OpWhere))
    const auto conditions = std::exchange(linear_pattern_conditions, {});

    possible_disjoint_nodes.clear();
    linear_pattern_vars.clear();
    linear_pattern_off_path_vars.clear();
    seen_nodes.clear();
    base_plans.clear();

    for (auto& pattern : op_linear_pattern.patterns) {
        pattern->accept_visitor(*this);
    }

    const bool first_of_path = &op_linear_pattern == pattern_route.first_linear_pattern;

    // the plans of the first node alone, its properties and labels, and of the path's last variable
    std::vector<size_t> plans_of_first_node;
    std::vector<size_t> plans_of_last_node;
    auto note_plan_of = [&](VarId node) {
        if (node == linear_pattern_vars.front()) {
            plans_of_first_node.push_back(base_plans.size());
        }
        if (pattern_route.last_var && node == *pattern_route.last_var) {
            plans_of_last_node.push_back(base_plans.size());
        }
    };

    for (auto& property : op_linear_pattern.properties) {
        setted_vars.insert({ property.var_with_property, property.value });

        if (property.type == VarType::Node) {
            seen_nodes.insert(property.object);
            note_plan_of(property.object);
            base_plans.push_back(
                std::make_unique<NodePropertyPlan>(property.object, property.key, property.value)
            );
        } else {
            base_plans.push_back(
                std::make_unique<EdgePropertyPlan>(property.object, property.key, property.value)
            );
        }
    }

    for (auto& label : op_linear_pattern.labels) {
        if (label.type == VarType::Node) {
            seen_nodes.insert(label.object);
            note_plan_of(label.object);
            base_plans.push_back(std::make_unique<NodeLabelPlan>(label.object, label.label_id));
        } else {
            base_plans.push_back(std::make_unique<EdgeLabelPlan>(label.object, label.label_id));
        }
    }

    // the plans that read an element bound before the pattern: their variables shrink
    std::set<const Plan*> reading_plans;

    for (auto& node_id : possible_disjoint_nodes) {
        if (!seen_nodes.count(node_id)) {
            base_plans.push_back(std::make_unique<NodePlan>(node_id));
        }
    }

    // copied before their variables become inputs: they scan for the last node alone
    last_node_plans.clear();
    for (auto i : plans_of_last_node) {
        last_node_plans.push_back(base_plans[i]->clone());
    }

    for (auto& plan : base_plans) {
        const auto vars_before = plan->get_vars().size();
        plan->set_input_vars(assigned_vars);
        if (plan->get_vars().size() < vars_before) {
            reading_plans.insert(plan.get());
        }
    }

    // the variables of the pattern that are bound before it, which it must not set to null
    std::set<VarId> outer_vars;
    for (auto var : linear_pattern_vars) {
        if (assigned_vars.count(var)) {
            outer_vars.insert(var);
        }
    }

    // insert new assigned vars
    for (auto& plan : base_plans) {
        for (auto var : plan->get_vars()) {
            assigned_vars.insert(var);
            bound_vars.insert(var);
        }
    }
    // get_vars leaves out input vars, such as the first node when the path on its left binds it
    assigned_vars.insert(linear_pattern_vars.front());
    bound_vars.insert(linear_pattern_vars.front());

    auto first_var = linear_pattern_vars.front();

    if (!is_first_iter) {
        // a step after the path on its left, which binds its first element
        tmp_path = plan_step(
            std::move(base_plans),
            std::move(linear_pattern_vars),
            std::move(outer_vars),
            std::move(linear_pattern_off_path_vars),
            !reading_plans.empty(),
            conditions
        );
        graph_pattern_vars.insert(assigned_vars.begin(), assigned_vars.end());
        return;
    }

    // Where the scan of the whole pattern starts. Bound before the pattern, a first edge (MATCH
    // COLLAPSE) is a lookup, base_plans[0]: the scan starts from it. Else, where a plan reads a
    // bound element, a property scan of few rows goes first, after the checks
    const bool starts_with_edge = linear_pattern_off_path_vars.count(first_var);
    std::optional<size_t> first_plan;
    if (starts_with_edge && outer_vars.count(linear_pattern_vars[1])) {
        first_plan = 0;
    } else if (!reading_plans.empty()) {
        first_plan = few_first(base_plans);
    }

    // The paths of each pair are found one start node at a time when the first linear pattern of
    // the path is split at its first node: the node is the first fragment, and the rest of the
    // pattern is a step from it. PatternSearch then searches from one start at a time, and
    // PathsPerPair keeps the pairs of one start at a time. Only when the scan of the whole
    // pattern starts at that node anyway. When it starts elsewhere, at a condition further on,
    // the pattern is cheaper read whole, and the pairs of all starts are then kept together.
    //
    // Where an element after the first node is bound before the pattern, the starts are not every
    // node: they are found from that element, by a scan of the part of the pattern up to it that
    // starts there, each start once for each row. The rest of the pattern checks that part again
    if (one_per_pair_selector && first_of_path
        && split_at_first_node(
            linear_pattern_vars,
            linear_pattern_off_path_vars,
            outer_vars,
            base_plans,
            first_plan
        ))
    {
        // a condition on the first node alone goes with the node; the others with the rest
        StepConditions on_first_node { {}, conditions.every_path };
        StepConditions on_rest { {}, conditions.every_path };
        for (auto expr : conditions.exprs) {
            const bool first_node_alone = vars_read(*expr) == std::set<VarId> { first_var };
            (first_node_alone ? on_first_node : on_rest).exprs.push_back(expr);
        }

        BoundPart part;
        if (!outer_vars.count(first_var)) {
            part = part_to_bound_element(linear_pattern_vars, outer_vars, base_plans, reading_plans);
        }
        std::vector<std::unique_ptr<Plan>> first_node_plans;
        for (auto it = plans_of_first_node.rbegin(); it != plans_of_first_node.rend(); ++it) {
            first_node_plans.push_back(std::move(base_plans[*it]));
            base_plans.erase(base_plans.begin() + *it);
        }
        std::unique_ptr<BindingIter> starts;
        if (!part.plans.empty() && !first_node_plans.empty()) {
            // the first node has conditions of its own: for each row, DistinctStart reads side by
            // side the first step of the part and that of the scan of those conditions, and takes
            // the starts from the one that ends first: the part, or that scan, as where nothing
            // after the first node is bound
            const auto own_first = GreedyOptimizer::first_plan(first_node_plans);
            starts = std::make_unique<DistinctStart>(
                GreedyOptimizer::get_plan(part.plans, part.first)->get_binding_iter(),
                GreedyOptimizer::get_plan(first_node_plans)->get_binding_iter(),
                part.plans[part.first]->get_binding_iter(),
                first_node_plans[own_first]->get_binding_iter(),
                first_var
            );
        } else if (!part.plans.empty()) {
            starts = std::make_unique<DistinctStart>(
                GreedyOptimizer::get_plan(part.plans, part.first)->get_binding_iter(),
                first_var
            );
        } else {
            if (first_node_plans.empty()) {
                first_node_plans.push_back(std::make_unique<NodePlan>(first_var));
                first_node_plans.back()->set_input_vars(outer_vars);
            }
            starts = GreedyOptimizer::get_plan(first_node_plans)->get_binding_iter();
        }
        auto first_node = std::make_unique<LinearPatternPath>(
            std::move(starts),
            std::vector<VarId> { first_var }
        );
        if (outer_vars.count(first_var)) {
            first_node->set_outer_vars({ first_var });
        }
        path_start = { true, true, false };
        auto first_part = filter_path(std::move(first_node), on_first_node);

        // the rest starts at the node, as a linear pattern does that is not the first of its path
        auto rest = plan_step(
            std::move(base_plans),
            std::move(linear_pattern_vars),
            std::move(outer_vars),
            std::move(linear_pattern_off_path_vars),
            !reading_plans.empty(),
            on_rest
        );
        if (planning_search_source) {
            // PatternSearch runs the rest as its first step (see plan_search)
            tmp_path = std::move(first_part);
            split_rest = std::move(rest);
            path_start = { true, true, false };
        } else {
            tmp_path = std::make_unique<ExtendRight>(std::move(first_part), std::move(rest));
            path_start = { true, true, true };
        }

        graph_pattern_vars.insert(assigned_vars.begin(), assigned_vars.end());
        is_first_iter = false;
        return;
    }

    // the whole pattern, from where its scan starts
    tmp_iter = leapfrog_iter(base_plans, first_plan);
    if (tmp_iter == nullptr) {
        tmp_iter = checks_first(base_plans, first_plan)->get_binding_iter();
    }

    const bool one_node = linear_pattern_vars.size() == 1;
    auto linear_pattern_path = std::make_unique<LinearPatternPath>(
        std::move(tmp_iter),
        std::move(linear_pattern_vars)
    );
    linear_pattern_path->set_outer_vars(std::move(outer_vars));
    linear_pattern_path->set_off_path_vars(std::move(linear_pattern_off_path_vars));
    tmp_path = std::move(linear_pattern_path);
    path_start = { one_node, one_node, false };

    if (graph_pattern_vars.count(first_var)) {
        tmp_path = std::make_unique<CheckRepeatedVariable>(std::move(tmp_path), first_var);
        path_start = {};
    }
    tmp_path = filter_path(std::move(tmp_path), conditions);

    graph_pattern_vars.insert(assigned_vars.begin(), assigned_vars.end());
    is_first_iter = false;
}

std::unique_ptr<PathBindingIter> PathBindingIterConstructor::plan_step(
    std::vector<std::unique_ptr<Plan>>&& plans,
    std::vector<VarId>&& pattern_vars,
    std::set<VarId>&& outer_vars,
    std::set<VarId>&& off_path_vars,
    bool reads_bound,
    const StepConditions& conditions
)
{
    const auto first_var = pattern_vars.front();
    for (auto& plan : plans) {
        const auto vars_before = plan->get_vars().size();
        plan->set_input_vars({ first_var });
        reads_bound = reads_bound || plan->get_vars().size() < vars_before;
    }

    // MATCH COLLAPSE: pattern starts with an edge. Bound before the pattern, the edge is a lookup,
    // plans[0]: the scan starts from it. Else, where a plan reads a bound element, the 1st element
    // or one bound before the pattern, a property scan of few rows goes first, after the checks
    const bool starts_with_edge = off_path_vars.count(first_var);
    const bool first_edge_is_outer = starts_with_edge && outer_vars.count(pattern_vars[1]);
    std::optional<size_t> first_plan;
    if (first_edge_is_outer) {
        first_plan = 0;
    } else if (reads_bound) {
        first_plan = few_first(plans);
    }
    auto scan = leapfrog_iter(plans, first_plan);
    // whether the scan from the first node reads the first edge, plans[0], in its outermost loop
    bool first_edge_outermost = false;
    if (scan == nullptr) {
        scan = checks_first(plans, first_plan)->get_binding_iter();
        first_edge_outermost = checks_first_start(plans, first_plan) == 0;
    }

    // after an edge the pattern starts with that edge: a second plan has it bound and starts there
    std::unique_ptr<BindingIter> edge_join_iter;
    // From a node, when the scan reads the first edge in its outermost loop, the first edge alone:
    // its edges are those of that loop, in its order, and for each the rest of the scan is planned
    // as the second plan plans it, with the same variables bound
    std::unique_ptr<BindingIter> first_edge_iter;
    if (starts_with_edge && !first_edge_is_outer) {
        auto first_edge = pattern_vars[1];
        // visit(OpEdge) adds the plan of the first edge before any other plan of the pattern
        assert(plans[0]->get_vars().count(first_edge));
        if (first_edge_outermost) {
            first_edge_iter = plans[0]->get_binding_iter();
        }
        for (auto& plan : plans) {
            plan->set_input_vars({ first_edge });
        }
        edge_join_iter = GreedyOptimizer::get_plan(plans, 0)->get_binding_iter();
    }

    const bool one_node = pattern_vars.size() == 1;
    auto linear_pattern_path = std::make_unique<LinearPatternPath>(std::move(scan), std::move(pattern_vars));
    linear_pattern_path->set_outer_vars(std::move(outer_vars));
    linear_pattern_path->set_off_path_vars(std::move(off_path_vars));
    linear_pattern_path->set_edge_join_iter(std::move(edge_join_iter));
    linear_pattern_path->set_first_edge_iter(std::move(first_edge_iter));
    std::unique_ptr<PathBindingIter> step = std::move(linear_pattern_path);
    path_start = { one_node, one_node, false };

    if (graph_pattern_vars.count(first_var)) {
        step = std::make_unique<CheckRepeatedVariable>(std::move(step), first_var);
        path_start = {};
    }
    return filter_path(std::move(step), conditions);
}

std::unique_ptr<PathBindingIter> PathBindingIterConstructor::filter_path(
    std::unique_ptr<PathBindingIter> path,
    const StepConditions& conditions
)
{
    if (conditions.exprs.empty()) {
        return path;
    }
    // as a source of PatternSearch, the filter is the scan of one node through its filters when
    // what it is over is, unless that is an ExtendRight
    path_start = { path_start.one_node, !path_start.join && path_start.one_node_source, false };
    return path_filter(
        std::move(path),
        conditions.exprs,
        conditions.every_path ? &properties_read_by_filters : nullptr,
        conditions.every_path ? &endpoints_read_by_filters : nullptr
    );
}

PatternAutomaton PathBindingIterConstructor::plan_search(OpGraphPattern& op_graph_pattern)
{
    auto shape = PatternShape::of(op_graph_pattern, true);

    // The first part of the path is the source. When it is a linear pattern that
    // visit(OpLinearPattern) splits at its first node, the node is the source and the rest of the
    // pattern the first step; when the planner reads it whole, the automaton is that of the parts
    // after it
    planning_search_source = shape.source == PatternShape::Source::FIRST_NODE;
    shape.source_op->accept_visitor(*this);
    planning_search_source = false;
    if (shape.source == PatternShape::Source::FIRST_NODE && split_rest == nullptr) {
        shape = PatternShape::of(op_graph_pattern, false);
    }
    auto source = std::move(tmp_path);
    const PathStart source_start = path_start;

    auto automaton = shape.automaton();
    automaton.steps.resize(shape.steps.size());
    plan_steps(shape, shape.path, automaton);

    tmp_path = std::move(source);
    path_start = source_start;
    return automaton;
}

void PathBindingIterConstructor::plan_steps(
    const PatternShape& shape,
    const PatternShape::Part& part,
    PatternAutomaton& automaton
)
{
    using Kind = PatternShape::Part::Kind;
    auto plan = [&](int32_t step) {
        if (shape.steps[step].after_first_node) {
            automaton.steps[step] = std::move(split_rest);
        } else {
            shape.steps[step].op->accept_visitor(*this);
            automaton.steps[step] = std::move(tmp_path);
        }
    };

    switch (part.kind) {
    case Kind::SEQUENCE:
        for (auto& next : part.parts) {
            plan_steps(shape, next, automaton);
        }
        break;
    case Kind::UNION:
        plan_union(part.parts.size(), [&](size_t branch) {
            plan_steps(shape, part.parts[branch], automaton);
        });
        break;
    case Kind::LOOP:
        // as visit(OpRepetition) plans a quantifier after the first part of the path
        union_or_quantifier = false;
        quantifier_or_union_depth++;
        plan(part.step);
        quantifier_or_union_depth--;
        path_start = {};
        union_or_quantifier = true;
        break;
    case Kind::STEP:
        plan(part.step);
        break;
    }
}

void PathBindingIterConstructor::visit(OpNode& op_node)
{
    possible_disjoint_nodes.insert(op_node.id);
    linear_pattern_vars.push_back(op_node.id);
    if (!op_node.on_path) {
        linear_pattern_off_path_vars.insert(op_node.id);
    }
}

void PathBindingIterConstructor::visit(OpEdge& op_edge)
{
    seen_nodes.insert(op_edge.from);
    seen_nodes.insert(op_edge.to);

    linear_pattern_vars.push_back(op_edge.id);
    linear_pattern_vars.push_back(op_edge.direction_var);

    switch (op_edge.type) {
    case OpEdge::Directed:
        base_plans.push_back(std::make_unique<DirectedEdgePlan>(
            op_edge.id,
            op_edge.from,
            op_edge.to,
            op_edge.direction_var,
            op_edge.direction.value()
        ));
        break;
    case OpEdge::Undirected:
        base_plans.push_back(
            std::make_unique<UndirectedEdgePlan>(op_edge.id, op_edge.from, op_edge.to, op_edge.direction_var)
        );
        break;
    case OpEdge::UndirectedOrDirectedTo:
        base_plans.push_back(std::make_unique<UndirectedDirectedEdgePlan>(
            op_edge.id,
            op_edge.from,
            op_edge.to,
            op_edge.direction_var,
            op_edge.direction.value()
        ));
        break;
    case OpEdge::DirectedLeftOrRight:
        base_plans.push_back(std::make_unique<DirectedLeftRightEdgePlan>(
            op_edge.id,
            op_edge.from,
            op_edge.to,
            op_edge.direction_var
        ));
        break;
    case OpEdge::AnyDirection:
        base_plans.push_back(std::make_unique<AnyDirectionEdgePlan>(
            op_edge.id,
            op_edge.from,
            op_edge.to,
            op_edge.direction_var
        ));
        break;
    }
}

void PathBindingIterConstructor::visit(OpUnitTable&)
{
    tmp_iter = std::make_unique<SingleResultBindingIter>();
}

void PathBindingIterConstructor::visit(OpEmpty&)
{
    tmp_iter = std::make_unique<EmptyBindingIter>();
}

std::unique_ptr<BindingIter>
    PathBindingIterConstructor::get_pending_properties(std::unique_ptr<BindingIter> binding_iter)
{
    std::vector<ExprProperty> var_properties;
    for (auto& [expr_var_property, assigned] : used_properties) {
        if (!assigned) {
            assigned = true;
            var_properties.push_back(expr_var_property);
        }
    }

    std::vector<VarId> endpoint_edges;
    for (auto& [edge, assigned] : used_endpoints) {
        if (!assigned) {
            assigned = true;
            endpoint_edges.push_back(edge);
        }
    }

    if (var_properties.size() > 0 || endpoint_edges.size() > 0) {
        return std::make_unique<AssignProperties>(
            std::move(binding_iter),
            std::move(var_properties),
            std::move(endpoint_edges)
        );
    }

    return binding_iter;
}
