#include "read_collector_visitor.h"

#include "query/parser/op/gql/ops.h"

using namespace GQL;

void ReadCollectorVisitor::visit(OpQueryStatements& op_statements)
{
    for (auto& op : op_statements.ops) {
        op->accept_visitor(*this);
    }
}

void ReadCollectorVisitor::visit(OpFilter& op_filter)
{
    ExprReadCollector expr_collector(reads, false);
    for (auto& expr : op_filter.exprs) {
        expr->accept_visitor(expr_collector);
    }
}

void ReadCollectorVisitor::visit(OpLet& op_let)
{
    ExprReadCollector expr_collector(reads, false);
    for (auto& item : op_let.items) {
        item.expr->accept_visitor(expr_collector);
    }
}

void ReadCollectorVisitor::visit(OpOrderBy& op_order_by)
{
    ExprReadCollector expr_collector(reads, false);
    for (auto& item : op_order_by.items) {
        item->accept_visitor(expr_collector);
    }
}

void ReadCollectorVisitor::visit(OpGroupBy& op_group_by)
{
    ExprReadCollector expr_collector(reads, false);
    for (auto& expr : op_group_by.exprs) {
        expr->accept_visitor(expr_collector);
    }
}

void ReadCollectorVisitor::visit(OpReturn& op_return)
{
    ExprReadCollector expr_collector(reads, false);
    for (auto& item : op_return.return_items) {
        if (item.expr != nullptr) {
            item.expr->accept_visitor(expr_collector);
        }
    }
    if (op_return.op_order_by != nullptr) {
        op_return.op_order_by->accept_visitor(*this);
    }
}

void ReadCollectorVisitor::visit(OpGraphPatternList& op)
{
    for (auto& pattern : op.patterns) {
        pattern->accept_visitor(*this);
    }
}

void ReadCollectorVisitor::visit(OpGraphPattern& op_graph_pattern)
{
    if (op_graph_pattern.path_var_id.has_value()) {
        reads.vars.insert(*op_graph_pattern.path_var_id);
    }
    if (is_first_gp) {
        is_first_gp = false;
        op_graph_pattern.op->accept_visitor(*this);
        is_first_gp = true;
    } else {
        op_graph_pattern.op->accept_visitor(*this);
    }
}

void ReadCollectorVisitor::visit(OpPathUnion& op_union)
{
    for (auto& pattern : op_union.op_list) {
        pattern->accept_visitor(*this);
    }
}

void ReadCollectorVisitor::visit(OpRepetition& op_repetition)
{
    op_repetition.op->accept_visitor(*this);
}

void ReadCollectorVisitor::visit(OpBasicGraphPattern& op_basic_graph_pattern)
{
    for (auto& pattern : op_basic_graph_pattern.patterns) {
        pattern->accept_visitor(*this);
    }
}

void ReadCollectorVisitor::visit(OpWhere& op_where)
{
    op_where.op->accept_visitor(*this);
    ExprReadCollector expr_collector(reads, !is_first_gp);
    for (auto& expr : op_where.exprs) {
        expr->accept_visitor(expr_collector);
    }
}

void ReadCollectorVisitor::visit(OpLinearPattern& op_linear_pattern)
{
    for (auto& pattern : op_linear_pattern.patterns) {
        pattern->accept_visitor(*this);
    }
}

void ReadCollectorVisitor::visit(OpNode& op_node)
{
    reads.vars.insert(op_node.id);
}

void ReadCollectorVisitor::visit(OpEdge& op_edge)
{
    reads.vars.insert(op_edge.id);
    reads.vars.insert(op_edge.from);
    reads.vars.insert(op_edge.to);
}

void ReadCollectorVisitor::visit(OpUnitTable&) { }
void ReadCollectorVisitor::visit(OpEmpty&) { }
