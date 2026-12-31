#include "expr_read_collector.h"

#include "query/parser/expr/gql/exprs.h"
#include "query/query_context.h"

using namespace GQL;

void ExprReadCollector::note_var(VarId var)
{
    if (in_path_filter) {
        auto it = get_query_ctx().endpoint_edges.find(var);
        if (it != get_query_ctx().endpoint_edges.end()) {
            reads.vars.insert(it->second);
            return;
        }
    }
    reads.vars.insert(var);
}

void ExprReadCollector::visit(ExprVar& expr)
{
    note_var(expr.id);
}

void ExprReadCollector::visit(ExprProperty& expr)
{
    if (in_path_filter) {
        // PathFilter scans the property from expr.object directly instead of using used_properties
        note_var(expr.object);
    } else {
        reads.properties.insert(expr);
    }
}

void ExprReadCollector::visit(ExprHasNodeLabel& expr)
{
    note_var(expr.node_id);
}

void ExprReadCollector::visit(ExprHasEdgeLabel& expr)
{
    note_var(expr.edge_id);
}

void ExprReadCollector::visit(ExprWildcardLabel& expr)
{
    note_var(expr.var_id);
}

void ExprReadCollector::visit(ExprLabels& expr)
{
    note_var(expr.var);
}

void ExprReadCollector::visit(ExprProperties& expr)
{
    note_var(expr.var);
}

void ExprReadCollector::visit(ExprTerm&) { }
void ExprReadCollector::visit(ExprAggCountAll&) { }

void ExprReadCollector::visit(ExprAnd& expr)
{
    for (auto& e : expr.exprs) {
        e->accept_visitor(*this);
    }
}

void ExprReadCollector::visit(ExprOr& expr)
{
    for (auto& e : expr.exprs) {
        e->accept_visitor(*this);
    }
}

void ExprReadCollector::visit(ExprNot& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprEquals& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprXor& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprConcat& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprGreaterOrEquals& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprGreater& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprIs& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprLessOrEquals& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprLess& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprNotEquals& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAddition& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprSubtraction& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprMultiplication& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprDivision& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprModulo& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprLog& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprPower& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprNullIf& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprIn& expr)
{
    expr.lhs->accept_visitor(*this);
    expr.rhs->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAbs& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprSin& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprCos& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprTan& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprCot& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprSinh& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprCosh& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprTanh& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAsin& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAcos& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAtan& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprDegrees& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprRadians& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprLog10& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprLn& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprExp& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprSqrt& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprFloor& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprCeil& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprLength& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprPathLength& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprFold& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprNormalize& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprCast& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprSubStr& expr)
{
    expr.expr->accept_visitor(*this);
    expr.str_len->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprSingleTrim& expr)
{
    expr.str->accept_visitor(*this);
    if (expr.single_char != nullptr) {
        expr.single_char->accept_visitor(*this);
    }
}

void ExprReadCollector::visit(ExprMultiTrim& expr)
{
    expr.trim_src->accept_visitor(*this);
    if (expr.delim_str != nullptr) {
        expr.delim_str->accept_visitor(*this);
    }
}

void ExprReadCollector::visit(ExprCoalesce& expr)
{
    for (const auto& e : expr.exprs) {
        if (e != nullptr) {
            e->accept_visitor(*this);
        }
    }
}

void ExprReadCollector::visit(ExprList& expr)
{
    for (const auto& e : expr.exprs) {
        e->accept_visitor(*this);
    }
}

void ExprReadCollector::visit(ExprSimpleCase& expr)
{
    expr.case_operand->accept_visitor(*this);
    for (const auto& clauses : expr.when_clauses) {
        for (const auto& clause : clauses.first.second) {
            clause->accept_visitor(*this);
        }
        clauses.second->accept_visitor(*this);
    }
    if (expr.else_expr != nullptr) {
        expr.else_expr->accept_visitor(*this);
    }
}

void ExprReadCollector::visit(ExprSearchedCase& expr)
{
    for (auto& clause : expr.when_clauses) {
        clause.first->accept_visitor(*this);
        clause.second->accept_visitor(*this);
    }
    if (expr.else_clause != nullptr) {
        expr.else_clause->accept_visitor(*this);
    }
}

void ExprReadCollector::visit(ExprAggCount& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggAvg& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggMax& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggMin& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggSum& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggStddevPop& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggStddevSamp& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggCollect& expr)
{
    expr.expr->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggPercentileCont& expr)
{
    expr.expr->accept_visitor(*this);
    expr.percentile->accept_visitor(*this);
}

void ExprReadCollector::visit(ExprAggPercentileDisc& expr)
{
    expr.expr->accept_visitor(*this);
    expr.percentile->accept_visitor(*this);
}
