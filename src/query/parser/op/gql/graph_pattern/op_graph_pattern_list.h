#pragma once

#include "query/parser/op/gql/graph_pattern/op_basic_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_linear_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_node.h"
#include "query/parser/op/gql/graph_pattern/op_where.h"
#include "query/parser/op/gql/op.h"

namespace GQL {

class OpGraphPatternList : public Op {
public:
    std::vector<std::unique_ptr<Op>> patterns;

    OpGraphPatternList(std::vector<std::unique_ptr<Op>>&& patterns) :
        patterns(std::move(patterns))
    { }

    std::unique_ptr<Op> clone() const override
    {
        std::vector<std::unique_ptr<Op>> patterns_clone;
        patterns_clone.reserve(patterns.size());
        for (auto& pattern : patterns) {
            patterns_clone.push_back(pattern->clone());
        }
        return std::make_unique<OpGraphPatternList>(std::move(patterns_clone));
    }

    void accept_visitor(OpVisitor& visitor) override
    {
        visitor.visit(*this);
    }

    std::set<VarId> get_all_vars() const override
    {
        std::set<VarId> res;
        for (auto& pattern : patterns) {
            res.merge(pattern->get_all_vars());
        }
        return res;
    }

    std::map<VarId, GQL::VarType> get_var_types() const override
    {
        std::map<VarId, GQL::VarType> result;

        for (auto& pattern : patterns) {
            auto pattern_types = pattern->get_var_types();

            for (auto& [var, type] : pattern_types) {
                if (result.count(var) && !(result[var].is_unconditional() && type.is_unconditional())) {
                    throw QuerySemanticException(
                        "Variable \"" + get_query_ctx().get_var_name(var)
                        + "\" is joined, but not every match binds it once."
                    );
                }
                if (result.count(var) && (result[var] != type || !result[var].is_singleton())) {
                    throw QuerySemanticException(
                        "Variable \"" + get_query_ctx().get_var_name(var) + "\" has more than one type."
                    );
                }
                result[var] = type;
            }
        }

        return result;
    }

    // The variables whose value depends on the path that a selector chose: those of the patterns
    // that return one path for each pair, but for the node at each end of such a pattern. The
    // WHERE of the MATCH comes after the selectors: a condition of it pushed into such a pattern
    // would choose among the paths. A condition on the first or the last node holds for every
    // path of a pair or for none, so it may go into the pattern, where the scan starts from it
    std::set<VarId> get_vars_chosen_by_selector() const
    {
        std::set<VarId> res;
        for (auto& pattern : patterns) {
            auto graph_pattern = dynamic_cast<const OpGraphPattern*>(pattern.get());
            if (graph_pattern == nullptr || !graph_pattern->mode.one_path_per_pair()) {
                continue;
            }
            auto vars = graph_pattern->get_all_vars();

            // the body is under the conditions over the pattern, if it has any
            const Op* body = graph_pattern->op.get();
            if (auto where = dynamic_cast<const OpWhere*>(body)) {
                body = where->op.get();
            }
            auto basic_graph_pattern = dynamic_cast<const OpBasicGraphPattern*>(body);
            if (basic_graph_pattern != nullptr && !basic_graph_pattern->patterns.empty()) {
                // an end inside a quantifier, a union or a parenthesized part is left out
                auto end_node = [&](const Op& part, bool first) {
                    auto linear_pattern = dynamic_cast<const OpLinearPattern*>(&part);
                    if (linear_pattern == nullptr || linear_pattern->patterns.empty()) {
                        return;
                    }
                    auto& element = first ? linear_pattern->patterns.front()
                                          : linear_pattern->patterns.back();
                    auto node = dynamic_cast<const OpNode*>(element.get());
                    if (node != nullptr && node->on_path) {
                        vars.erase(node->id);
                    }
                };
                end_node(*basic_graph_pattern->patterns.front(), true);
                end_node(*basic_graph_pattern->patterns.back(), false);
            }
            res.merge(vars);
        }
        return res;
    }

    std::ostream& print_to_ostream(std::ostream& os, int indent = 0) const override
    {
        os << std::string(indent, ' ');
        os << "OpGraphPatternList(\n";
        for (auto& pattern : patterns) {
            pattern->print_to_ostream(os, indent + 2);
        }
        os << std::string(indent, ' ') << ")\n";
        return os;
    }
};
} // namespace GQL
