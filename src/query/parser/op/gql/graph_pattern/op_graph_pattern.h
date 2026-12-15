#pragma once

#include <algorithm>

#include "query/parser/op/gql/graph_pattern/op_basic_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_linear_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_path_union.h"
#include "query/parser/op/gql/graph_pattern/op_repetition.h"
#include "query/parser/op/gql/graph_pattern/op_where.h"
#include "query/parser/op/gql/graph_pattern/path_mode.h"
#include "query/parser/op/gql/op.h"

namespace GQL {

class OpGraphPattern : public Op {
public:
    std::unique_ptr<Op> op;

    PathMode mode;
    std::optional<VarId> path_var_id;

    OpGraphPattern(std::unique_ptr<Op>&& op, PathMode mode, VarId var_id) :
        op(std::move(op)),
        mode(mode),
        path_var_id(var_id)
    { }

    OpGraphPattern(std::unique_ptr<Op>&& op, PathMode mode, std::optional<VarId> var_id) :
        op(std::move(op)),
        mode(mode),
        path_var_id(var_id)
    { }

    OpGraphPattern(std::unique_ptr<Op>&& op, PathMode mode) :
        op(std::move(op)),
        mode(mode),
        path_var_id(std::nullopt)
    { }

    std::unique_ptr<Op> clone() const override
    {
        return std::make_unique<OpGraphPattern>(op->clone(), mode, path_var_id.value());
    }

    // Whether every quantifier of the pattern has an upper bound: its walks are then finitely many
    bool bounded() const
    {
        return bounded(*op);
    }

    // Whether the selector keeps some of the paths of each first and last element. ANY, ANY
    // SHORTEST and SHORTEST 1 do. ALL SHORTEST, SHORTEST k, SHORTEST k GROUP and ANY k do, from
    // every path listed: under TRAIL, ACYCLIC or SIMPLE, and over walks when the pattern is
    // bounded. Over walks with an unbounded quantifier they select nothing: their rows are the
    // paths that a quantifier finds going on from an element only the first time it reaches it
    bool selects_per_pair() const
    {
        return mode.one_path_per_pair()
            || (mode.selector != PathMode::ALL && (mode.restricted() || bounded()));
    }

    void accept_visitor(OpVisitor& visitor) override
    {
        visitor.visit(*this);
    }

    std::set<VarId> get_all_vars() const override
    {
        return op->get_all_vars();
    }

    std::map<VarId, GQL::VarType> get_var_types() const override
    {
        auto result = op->get_var_types();

        if (!path_var_id.has_value()) {
            return result;
        }

        if (result.count(*path_var_id) && result[*path_var_id].type != VarType::Path) {
            throw QuerySemanticException(
                "Variable \"" + get_query_ctx().get_var_name(path_var_id.value())
                + "\" has more than one type."
            );
        }

        result[*path_var_id] = VarType(VarType::Path);
        return result;
    }

    std::ostream& print_to_ostream(std::ostream& os, int indent = 0) const override
    {
        os << std::string(indent, ' ');
        os << "OpGraphPattern(";
        if (path_var_id.has_value()) {
            os << path_var_id.value() << ", ";
        }
        mode.print_to_ostream(os);
        os << ")\n";

        op->print_to_ostream(os, indent + 2);
        return os;
    }

private:
    // The parts of a pattern are quantifiers, sequences, unions, parts under a WHERE, parenthesized
    // parts and linear patterns of nodes and edges. A part of another kind is taken as unbounded
    static bool bounded(const Op& part)
    {
        const auto all_bounded = [](const std::vector<std::unique_ptr<Op>>& parts) {
            return std::all_of(parts.begin(), parts.end(), [](const auto& part) {
                return bounded(*part);
            });
        };
        if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            return repetition->upper.has_value() && bounded(*repetition->op);
        }
        if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            return all_bounded(sequence->patterns);
        }
        if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            return all_bounded(path_union->op_list);
        }
        if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            return bounded(*where->op);
        }
        if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            return nested->bounded();
        }
        return dynamic_cast<const OpLinearPattern*>(&part) != nullptr;
    }
};
} // namespace GQL
