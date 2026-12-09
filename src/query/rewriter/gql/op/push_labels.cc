#include "push_labels.h"

using namespace GQL;

void PushLabels::visit(OpQueryStatements& op_statements)
{
    std::vector<std::unique_ptr<Op>> new_ops;

    for (auto& op : op_statements.ops) {
        op->accept_visitor(*this);
        new_ops.push_back(std::move(tmp));
    }
    tmp = std::make_unique<OpQueryStatements>(std::move(new_ops));
}

void PushLabels::visit(OpGraphPattern& op_graph_pattern)
{
    op_graph_pattern.op->accept_visitor(*this);
    tmp = std::make_unique<OpGraphPattern>(
        std::move(tmp),
        op_graph_pattern.mode,
        op_graph_pattern.path_var_id
    );
}

void PushLabels::visit(OpGraphPatternList& op_graph_pattern_list)
{
    std::vector<std::unique_ptr<Op>> patterns;

    for (auto& pattern : op_graph_pattern_list.patterns) {
        pattern->accept_visitor(*this);
        patterns.push_back(std::move(tmp));
    }

    tmp = std::make_unique<OpGraphPatternList>(std::move(patterns));
}

void PushLabels::visit(OpBasicGraphPattern& op_basic_graph_pattern)
{
    std::vector<std::unique_ptr<Op>> patterns;

    for (auto& pattern : op_basic_graph_pattern.patterns) {
        pattern->accept_visitor(*this);
        patterns.push_back(std::move(tmp));
    }

    tmp = std::make_unique<OpBasicGraphPattern>(std::move(patterns));
}

void PushLabels::visit(OpLinearPattern& op_linear_pattern)
{
    vars_in_linear_pattern.clear();

    std::vector<std::unique_ptr<Op>> patterns;

    for (auto& pattern : op_linear_pattern.patterns) {
        pattern->accept_visitor(*this);
        patterns.push_back(std::move(tmp));
    }

    auto new_op = std::make_unique<OpLinearPattern>(std::move(patterns));
    new_op->properties = op_linear_pattern.properties;

    for (auto& label : labels_to_push) {
        if (vars_in_linear_pattern.count(label.object)) {
            new_op->add_label(label);
        }
    }

    tmp = std::move(new_op);
}

void PushLabels::visit(OpRepetition& op)
{
    op.op->accept_visitor(*this);
    tmp = std::make_unique<OpRepetition>(std::move(tmp), op.lower, op.upper);
}

void PushLabels::visit(OpReturn& op)
{
    op.op->accept_visitor(*this);
    tmp = std::make_unique<OpReturn>(
        std::move(tmp),
        std::move(op.return_items),
        op.distinct,
        std::move(op.op_order_by)
    );
}

void PushLabels::visit(OpGroupBy& op)
{
    op.op->accept_visitor(*this);
    tmp = std::make_unique<OpGroupBy>(std::move(tmp), std::move(op.exprs));
}

void PushLabels::visit(OpLet& op)
{
    tmp = std::make_unique<OpLet>(std::move(op.items));
}

void PushLabels::visit(OpOrderBy& op)
{
    tmp = std::make_unique<OpOrderBy>(
        std::move(op.items),
        std::move(op.ascending_order),
        std::move(op.null_order),
        op.offset,
        op.limit
    );
}

void PushLabels::visit(OpWhere& op_filter)
{
    std::vector<std::unique_ptr<Expr>> exprs;

    visitor.clear_labels();
    // push a condition only onto a variable that every match of the pattern binds
    visitor.pushable_vars.clear();
    for (auto& [var, type] : op_filter.op->get_var_types()) {
        if (!type.is_conditional()) {
            visitor.pushable_vars.insert(var);
        }
    }
    // nor from the WHERE of a MATCH onto a variable whose value a selector chooses
    if (auto pattern_list = dynamic_cast<OpGraphPatternList*>(op_filter.op.get())) {
        for (auto var : pattern_list->get_vars_chosen_by_selector()) {
            visitor.pushable_vars.erase(var);
        }
    }
    for (auto& expr : op_filter.exprs) {
        expr->accept_visitor(visitor);

        if (visitor.tmp != nullptr) {
            exprs.push_back(std::move(visitor.tmp));
        }
    }

    size_t num_of_new_labels = visitor.labels.size();

    for (auto& label : visitor.labels) {
        labels_to_push.push_back(label);
    }

    op_filter.op->accept_visitor(*this);

    labels_to_push.erase(labels_to_push.end() - num_of_new_labels, labels_to_push.end());

    if (exprs.size() > 0) {
        tmp = std::make_unique<OpWhere>(std::move(tmp), std::move(exprs));
    }
}

void PushLabels::visit(OpPathUnion& op)
{
    std::vector<std::unique_ptr<Op>> patterns;
    for (auto& pattern : op.op_list) {
        pattern->accept_visitor(*this);
        patterns.push_back(std::move(tmp));
    }

    tmp = std::make_unique<OpPathUnion>(std::move(patterns));
}

void PushLabels::visit(OpNode& op)
{
    vars_in_linear_pattern.insert(op.id);
    tmp = op.clone();
}

void PushLabels::visit(OpEdge& op)
{
    vars_in_linear_pattern.insert(op.id);
    tmp = op.clone();
}

void PushLabels::visit(OpFilter& op_filter)
{
    tmp = op_filter.clone();
}

void PushLabels::visit(OpUnitTable& op)
{
    tmp = std::make_unique<OpUnitTable>(op);
}

void PushLabels::visit(OpEmpty& op)
{
    tmp = std::make_unique<OpEmpty>(op);
}
