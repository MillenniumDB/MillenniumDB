#pragma once

#include <set>

#include "query/parser/expr/gql/expr_property.h"
#include "query/parser/expr/gql/expr_visitor.h"
#include "query/var_id.h"

namespace GQL {

struct DownstreamReads {
    std::set<VarId> vars;
    std::set<ExprProperty> properties;
};

class ExprReadCollector : public ExprVisitor {
public:
    DownstreamReads& reads;
    bool in_path_filter;

    ExprReadCollector(DownstreamReads& reads, bool in_path_filter) :
        reads(reads),
        in_path_filter(in_path_filter)
    { }

    void note_var(VarId var);

    void visit(ExprOr&) override;
    void visit(ExprAnd&) override;
    void visit(ExprNot&) override;
    void visit(ExprHasNodeLabel&) override;
    void visit(ExprHasEdgeLabel&) override;
    void visit(ExprWildcardLabel&) override;

    void visit(ExprEquals&) override;
    void visit(ExprVar&) override;
    void visit(ExprProperty&) override;
    void visit(ExprConcat&) override;
    void visit(ExprGreaterOrEquals&) override;
    void visit(ExprGreater&) override;
    void visit(ExprIs&) override;
    void visit(ExprLessOrEquals&) override;
    void visit(ExprLess&) override;
    void visit(ExprNotEquals&) override;
    void visit(ExprXor&) override;
    void visit(ExprTerm&) override;
    void visit(ExprAddition&) override;
    void visit(ExprSubtraction&) override;
    void visit(ExprMultiplication&) override;
    void visit(ExprDivision&) override;
    void visit(ExprAbs&) override;
    void visit(ExprModulo&) override;
    void visit(ExprSin&) override;
    void visit(ExprCos&) override;
    void visit(ExprTan&) override;
    void visit(ExprCot&) override;
    void visit(ExprSinh&) override;
    void visit(ExprCosh&) override;
    void visit(ExprTanh&) override;
    void visit(ExprAsin&) override;
    void visit(ExprAcos&) override;
    void visit(ExprAtan&) override;
    void visit(ExprDegrees&) override;
    void visit(ExprRadians&) override;
    void visit(ExprLog&) override;
    void visit(ExprLog10&) override;
    void visit(ExprLn&) override;
    void visit(ExprExp&) override;
    void visit(ExprPower&) override;
    void visit(ExprSqrt&) override;
    void visit(ExprFloor&) override;
    void visit(ExprCeil&) override;
    void visit(ExprLength&) override;
    void visit(ExprPathLength&) override;
    void visit(ExprSubStr&) override;
    void visit(ExprFold&) override;
    void visit(ExprSingleTrim&) override;
    void visit(ExprMultiTrim&) override;
    void visit(ExprNormalize&) override;
    void visit(ExprNullIf&) override;
    void visit(ExprCoalesce&) override;
    void visit(ExprList&) override;
    void visit(ExprSimpleCase&) override;
    void visit(ExprSearchedCase&) override;
    void visit(ExprCast&) override;
    void visit(ExprLabels&) override;
    void visit(ExprProperties&) override;
    void visit(ExprIn&) override;

    void visit(ExprAggCountAll&) override;
    void visit(ExprAggCount&) override;
    void visit(ExprAggAvg&) override;
    void visit(ExprAggMax&) override;
    void visit(ExprAggMin&) override;
    void visit(ExprAggSum&) override;
    void visit(ExprAggStddevPop&) override;
    void visit(ExprAggStddevSamp&) override;
    void visit(ExprAggCollect&) override;
    void visit(ExprAggPercentileCont&) override;
    void visit(ExprAggPercentileDisc&) override;
};

} // namespace GQL
