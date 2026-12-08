#pragma once

#include "query/optimizer/property_graph_model/expr_read_collector.h"
#include "query/parser/op/gql/op_visitor.h"

namespace GQL {

class ReadCollectorVisitor : public OpVisitor {
public:
    DownstreamReads& reads;
    bool is_first_gp = true;

    ReadCollectorVisitor(DownstreamReads& reads) :
        reads(reads)
    { }

    void visit(OpQueryStatements& op) override;
    void visit(OpFilter& op) override;
    void visit(OpLet& op) override;
    void visit(OpOrderBy& op) override;
    void visit(OpGroupBy& op) override;

    void visit(OpReturn& op) override;
    void visit(OpGraphPattern& op) override;
    void visit(OpBasicGraphPattern& op) override;
    void visit(OpGraphPatternList& op) override;
    void visit(OpWhere& op) override;
    void visit(OpPathUnion& op) override;
    void visit(OpRepetition& op) override;
    void visit(OpLinearPattern& op) override;

    void visit(OpNode& op) override;
    void visit(OpEdge& op) override;
    void visit(OpUnitTable& op) override;
    void visit(OpEmpty& op) override;
};

} // namespace GQL
