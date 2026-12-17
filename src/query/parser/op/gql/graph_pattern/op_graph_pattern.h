#pragma once

#include <algorithm>
#include <optional>

#include "query/parser/op/gql/graph_pattern/op_basic_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_edge.h"
#include "query/parser/op/gql/graph_pattern/op_linear_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_node.h"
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
    // bounded. SHORTEST k and ANY k also do over walks whose quantifiers repeat alike (see
    // iterations_alike), from the first k walks that each quantifier keeps of an element. Over
    // other walks with an unbounded quantifier they select nothing: their rows are the paths that a
    // quantifier finds going on from an element only the first time it reaches it
    bool selects_per_pair() const
    {
        return mode.one_path_per_pair()
            || (mode.selector != PathMode::ALL && (mode.restricted() || bounded()))
            || (mode.k_paths_per_pair() && iterations_alike());
    }

    // Whether each iteration of every quantifier of the pattern adds as many edges as any other of
    // it, and at least one. A quantifier that goes on with ever more iterations then goes on with
    // ever more edges, so the walks it keeps of an element can be those of the fewest edges. Under
    // MATCH COLLAPSE the edge that two iterations share counts once (see Stretch)
    bool iterations_alike() const
    {
        return iterations_alike(*op);
    }

    // Whether two rows of the pattern can hold one path, matched in two ways with the same named
    // variables: through two branches of a union, or with its edges shared out differently between
    // two quantifiers. GPML keeps one copy of such a path before a selector counts, so SHORTEST k
    // and ANY k count paths, not the ways they match. A quantifier returns each path that it
    // matches once (Repetition), so only the unions and quantifiers outside every quantifier count
    bool may_repeat_paths() const
    {
        uint64_t unions = 0;
        uint64_t quantifiers = 0;
        count_outer_unions_and_quantifiers(*op, unions, quantifiers);
        return unions > 0 || quantifiers > 1;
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
    // A part all of whose paths have as many edges, and begin and end alike: at a node, or at an
    // edge. Under MATCH COLLAPSE a part begins or ends at an edge where its first or last node is
    // off the path, and two parts that meet at an edge share it
    struct Stretch {
        uint64_t edges;
        bool from_edge;
        bool to_edge;

        // an iteration of a quantifier over it shares its first edge with the iteration before
        bool shares_an_edge() const
        {
            return from_edge && to_edge;
        }

        bool operator==(const Stretch& other) const
        {
            return edges == other.edges && from_edge == other.from_edge && to_edge == other.to_edge;
        }
    };

    static std::optional<Stretch> stretch_of(const Op& part)
    {
        if (auto* linear_pattern = dynamic_cast<const OpLinearPattern*>(&part)) {
            const auto& elements = linear_pattern->patterns;
            const auto off_path = [](const std::unique_ptr<Op>& element) {
                auto* node = dynamic_cast<const OpNode*>(element.get());
                return node != nullptr && !node->on_path;
            };
            if (elements.empty()) {
                return std::nullopt;
            }
            Stretch stretch { 0, off_path(elements.front()), off_path(elements.back()) };
            for (auto& element : elements) {
                stretch.edges += dynamic_cast<const OpEdge*>(element.get()) != nullptr;
            }
            return stretch;
        }
        std::optional<Stretch> stretch;
        if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (auto& element : sequence->patterns) {
                const auto next = stretch_of(*element);
                if (!next) {
                    return std::nullopt;
                }
                if (!stretch) {
                    stretch = next;
                    continue;
                }
                stretch->edges += next->edges - (stretch->to_edge && next->from_edge ? 1 : 0);
                stretch->to_edge = next->to_edge;
            }
        } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            for (auto& branch : path_union->op_list) {
                const auto of_branch = stretch_of(*branch);
                if (!of_branch || (stretch && !(*stretch == *of_branch))) {
                    return std::nullopt;
                }
                stretch = of_branch;
            }
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            stretch = stretch_of(*where->op);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            stretch = stretch_of(*nested->op);
        } else if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            stretch = stretch_of(*repetition->op);
            if (!stretch || repetition->upper != repetition->lower || repetition->lower == 0) {
                return std::nullopt;
            }
            const uint64_t shared = stretch->shares_an_edge() ? repetition->lower - 1 : 0;
            stretch->edges = stretch->edges * repetition->lower - shared;
        }
        return stretch;
    }

    static bool iterations_alike(const Op& part)
    {
        const auto all_alike = [](const std::vector<std::unique_ptr<Op>>& parts) {
            return std::all_of(parts.begin(), parts.end(), [](const auto& part) {
                return iterations_alike(*part);
            });
        };
        if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            const auto body = stretch_of(*repetition->op);
            return body && body->edges > (body->shares_an_edge() ? 1 : 0)
                && iterations_alike(*repetition->op);
        }
        if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            return all_alike(sequence->patterns);
        }
        if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            return all_alike(path_union->op_list);
        }
        if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            return iterations_alike(*where->op);
        }
        if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            return nested->iterations_alike();
        }
        return dynamic_cast<const OpLinearPattern*>(&part) != nullptr;
    }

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

    static void count_outer_unions_and_quantifiers(const Op& part, uint64_t& unions, uint64_t& quantifiers)
    {
        if (dynamic_cast<const OpRepetition*>(&part) != nullptr) {
            quantifiers++;
        } else if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (const auto& pattern : sequence->patterns) {
                count_outer_unions_and_quantifiers(*pattern, unions, quantifiers);
            }
        } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            unions++;
            for (const auto& branch : path_union->op_list) {
                count_outer_unions_and_quantifiers(*branch, unions, quantifiers);
            }
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            count_outer_unions_and_quantifiers(*where->op, unions, quantifiers);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            count_outer_unions_and_quantifiers(*nested->op, unions, quantifiers);
        }
    }
};
} // namespace GQL
