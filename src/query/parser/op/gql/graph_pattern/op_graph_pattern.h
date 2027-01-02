#pragma once

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <set>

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
    // iterations_alike), from the first k walks that each quantifier keeps of an element, and ALL
    // SHORTEST and SHORTEST k GROUP over walks that a search finds the shortest of (see
    // searches_shortest_walks), where the planner can search the pattern by state (PatternRoute).
    // The planner refuses them over other walks with an unbounded quantifier, which goes on from an
    // element only the first time it reaches it: the paths listed may not hold those they ask for
    bool selects_per_pair() const
    {
        return mode.one_path_per_pair()
            || (mode.selector != PathMode::ALL && (mode.restricted() || bounded()))
            || (mode.k_paths_per_pair() && iterations_alike())
            || (mode.selects_shortest_lengths() && searches_shortest_walks());
    }

    // Whether a search of the pattern's states finds every shortest walk of each pair, as PatternSearch
    // does under ALL SHORTEST, and the walks of the k least numbers of edges under SHORTEST k GROUP:
    // it must run each quantifier itself, its body as one step that returns every path of the body
    // once, and no state may lead to itself with no edge more. Not where a step runs a quantifier
    // with its own iterators, which keep what they find (PatternShape): inside the body of another
    // quantifier, or in a union that starts the path; not where a body may match a path in two ways
    // (by the rule of may_repeat_paths), which a quantifier would return once; and not where an
    // iteration of a quantifier without an upper bound may add no edge. A WHERE that a quantifier is
    // under makes it part of a step too, but the rewriter moves most conditions into the elements
    // they read, so the planner checks that (PatternRoute). It may find a walk more than once (see
    // may_add_no_edge)
    bool searches_shortest_walks() const
    {
        std::map<VarId, uint64_t> names;
        count_names(*op, names);
        bool at_start = true;
        return searches_shortest_walks(*op, names, false, at_start);
    }

    // Whether an iteration of a quantifier of the pattern may add no edge, such as one over a node. It
    // leaves the path as it was. The quantifier returns that path once (Repetition), but a search
    // reaches the end of the quantifier with it once for each way to place such iterations: with two
    // numbers of them, or among the others in another order
    bool may_add_no_edge() const
    {
        return may_add_no_edge(*op);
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
    // two quantifiers. GPML keeps one copy of such a path before a selector counts, so the
    // selectors count paths, not the ways they match, and without one a path is listed once.
    // A quantifier returns each path that it matches once (Repetition), so only what is outside
    // every quantifier counts:
    //   - two branches of a union, unless one of them names in each of its matches a variable that
    //     nothing else in the pattern names, which tells its matches from those of the other;
    //   - two quantifiers or unions in a row, with no named node or edge between them. Such an
    //     element is where one ends and the next starts, as its place on the path tells. So is a
    //     quantifier with at least one iteration, all of one shape, each naming a variable that
    //     nothing else names: where that variable is tells where the quantifier starts and ends;
    //   - under MATCH COLLAPSE, a quantifier with an edge pattern that has no node written at an
    //     end, whose iterations differ in shape, or that may match nothing and names no variable
    //     of its own. Its paths may then end with an edge or a node, and one path can match both
    //     ways: an optional quantifier next to an edge pattern matches that same edge, or nothing.
    bool may_repeat_paths() const
    {
        std::map<VarId, uint64_t> names;
        count_names(*op, names);
        uint64_t in_a_row = 0;
        return may_repeat_paths(*op, names, in_a_row);
    }

    // Whether the pattern starts with a union. Else it starts with a linear pattern, or with a
    // quantifier that goes on from the scan of one node, and the leftmost fragment of its plan
    // returns each of its paths once. The paths that go on from one of them come together
    // (ExtendRight), so a path and its copies come in one run of the paths of their start
    bool starts_with_union() const
    {
        return starts_with_union(*op);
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

    // names: how many nodes and edges of the whole pattern each variable names
    // in_a_row: how many quantifiers and unions came since the last named element, in path order
    static bool may_repeat_paths(const Op& part, const std::map<VarId, uint64_t>& names, uint64_t& in_a_row)
    {
        if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            const bool one_shape = of_one_shape(*repetition->op);
            const bool own_variable = names_own_variable(*repetition->op, names);
            if (has_node_off_path(*repetition->op)
                && (!one_shape || (repetition->lower == 0 && !own_variable)))
            {
                return true;
            }
            if (repetition->lower > 0 && one_shape && own_variable) {
                in_a_row = 0;
                return false;
            }
            return ++in_a_row > 1;
        } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            uint64_t not_told_apart = 0;
            for (const auto& branch : path_union->op_list) {
                uint64_t branch_in_a_row = 0;
                if (may_repeat_paths(*branch, names, branch_in_a_row)) {
                    return true;
                }
                not_told_apart += !names_own_variable(*branch, names);
            }
            return not_told_apart > 1 || ++in_a_row > 1;
        } else if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (const auto& pattern : sequence->patterns) {
                if (may_repeat_paths(*pattern, names, in_a_row)) {
                    return true;
                }
            }
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            return may_repeat_paths(*where->op, names, in_a_row);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            return may_repeat_paths(*nested->op, names, in_a_row);
        } else if (auto* linear_pattern = dynamic_cast<const OpLinearPattern*>(&part)) {
            for (const auto& element : linear_pattern->patterns) {
                if (names_element(*element)) {
                    in_a_row = 0;
                }
            }
        } else if (names_element(part)) {
            in_a_row = 0;
        }
        return false;
    }

    // The fewest edges of a path of a part, and whether one may start or end at an edge, as under
    // MATCH COLLAPSE, where the first or last node of a linear pattern is off the path: two parts
    // that meet at an edge share it. A part of another kind, such as a quantifier, is taken as one
    // that may have no edge
    struct Span {
        uint64_t least = 0;
        bool from_edge = true;
        bool to_edge = true;
    };

    static Span span_of(const Op& part)
    {
        if (auto* linear_pattern = dynamic_cast<const OpLinearPattern*>(&part)) {
            const auto& elements = linear_pattern->patterns;
            if (elements.empty()) {
                return {};
            }
            Span span { 0, is_node_off_path(elements.front()), is_node_off_path(elements.back()) };
            for (auto& element : elements) {
                span.least += dynamic_cast<const OpEdge*>(element.get()) != nullptr;
            }
            return span;
        }
        std::optional<Span> span;
        if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (auto& pattern : sequence->patterns) {
                const Span next = span_of(*pattern);
                if (!span) {
                    span = next;
                    continue;
                }
                const uint64_t shared = span->to_edge && next.from_edge ? 1 : 0;
                span->least = std::max(span->least + next.least, shared) - shared;
                span->to_edge = next.to_edge;
            }
        } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            for (auto& branch : path_union->op_list) {
                const Span next = span_of(*branch);
                if (!span) {
                    span = next;
                    continue;
                }
                span->least = std::min(span->least, next.least);
                span->from_edge |= next.from_edge;
                span->to_edge |= next.to_edge;
            }
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            span = span_of(*where->op);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            span = span_of(*nested->op);
        }
        return span.value_or(Span {});
    }

    static bool is_node_off_path(const std::unique_ptr<Op>& element)
    {
        auto* node = dynamic_cast<const OpNode*>(element.get());
        return node != nullptr && !node->on_path;
    }

    // Whether an iteration of the quantifier may add no edge. One that starts at an edge shares it with
    // the path before: with the iteration before, if one may end at an edge, or, when no iteration is
    // needed, with what comes before the quantifier
    static bool adds_no_edge(const OpRepetition& repetition)
    {
        const Span body = span_of(*repetition.op);
        const bool shares = body.from_edge && (body.to_edge || repetition.lower == 0);
        return body.least <= (shares ? 1 : 0);
    }

    static bool may_add_no_edge(const Op& part)
    {
        const auto any_may = [](const std::vector<std::unique_ptr<Op>>& parts) {
            return std::any_of(parts.begin(), parts.end(), [](const auto& part) {
                return may_add_no_edge(*part);
            });
        };
        if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            return adds_no_edge(*repetition) || may_add_no_edge(*repetition->op);
        }
        if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            return any_may(sequence->patterns);
        }
        if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            return any_may(path_union->op_list);
        }
        if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            return may_add_no_edge(*where->op);
        }
        if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            return nested->may_add_no_edge();
        }
        return false;
    }

    // in_step: the part is in a step that runs its quantifiers with its own iterators
    // at_start: no linear pattern came before the part in the path, so a union is read whole there
    static bool searches_shortest_walks(
        const Op& part,
        const std::map<VarId, uint64_t>& names,
        bool in_step,
        bool& at_start
    )
    {
        if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            uint64_t in_a_row = 0;
            if (in_step || may_repeat_paths(*repetition->op, names, in_a_row)) {
                return false;
            }
            // from the lower bound on, the count is the same, so a state would lead to itself
            if (!repetition->upper.has_value() && adds_no_edge(*repetition)) {
                return false;
            }
            return searches_shortest_walks(*repetition->op, names, true, at_start);
        }
        if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (const auto& pattern : sequence->patterns) {
                if (!searches_shortest_walks(*pattern, names, in_step, at_start)) {
                    return false;
                }
            }
            return true;
        }
        if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            const bool read_whole = in_step || at_start;
            for (const auto& branch : path_union->op_list) {
                bool branch_at_start = at_start;
                if (!searches_shortest_walks(*branch, names, read_whole, branch_at_start)) {
                    return false;
                }
            }
            at_start = false;
            return true;
        }
        if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            return searches_shortest_walks(*where->op, names, in_step, at_start);
        }
        if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            return searches_shortest_walks(*nested->op, names, in_step, at_start);
        }
        if (dynamic_cast<const OpLinearPattern*>(&part) != nullptr) {
            at_start = false;
        }
        return true;
    }

    // Whether each match of the part names a variable that nothing outside the part names
    static bool names_own_variable(const Op& part, const std::map<VarId, uint64_t>& names)
    {
        std::map<VarId, uint64_t> in_part;
        count_names(part, in_part);
        std::set<VarId> always;
        named_in_each_match(part, always);
        for (auto var : always) {
            if (in_part[var] == names.at(var)) {
                return true;
            }
        }
        return false;
    }

    // Adds how many nodes and edges of the part each variable names
    static void count_names(const Op& part, std::map<VarId, uint64_t>& names)
    {
        if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            count_names(*repetition->op, names);
        } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            for (const auto& branch : path_union->op_list) {
                count_names(*branch, names);
            }
        } else if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (const auto& pattern : sequence->patterns) {
                count_names(*pattern, names);
            }
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            count_names(*where->op, names);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            count_names(*nested->op, names);
        } else if (auto* linear_pattern = dynamic_cast<const OpLinearPattern*>(&part)) {
            for (const auto& element : linear_pattern->patterns) {
                count_names(*element, names);
            }
        } else if (names_element(part)) {
            names[element_var(part)]++;
        }
    }

    // Adds the variables that each match of the part names
    static void named_in_each_match(const Op& part, std::set<VarId>& vars)
    {
        if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            if (repetition->lower > 0) {
                named_in_each_match(*repetition->op, vars);
            }
        } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            std::set<VarId> in_all;
            bool first = true;
            for (const auto& branch : path_union->op_list) {
                std::set<VarId> in_branch;
                named_in_each_match(*branch, in_branch);
                if (first) {
                    in_all = std::move(in_branch);
                    first = false;
                } else {
                    std::set<VarId> both;
                    std::set_intersection(
                        in_all.begin(),
                        in_all.end(),
                        in_branch.begin(),
                        in_branch.end(),
                        std::inserter(both, both.begin())
                    );
                    in_all = std::move(both);
                }
            }
            vars.insert(in_all.begin(), in_all.end());
        } else if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (const auto& pattern : sequence->patterns) {
                named_in_each_match(*pattern, vars);
            }
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            named_in_each_match(*where->op, vars);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            named_in_each_match(*nested->op, vars);
        } else if (auto* linear_pattern = dynamic_cast<const OpLinearPattern*>(&part)) {
            for (const auto& element : linear_pattern->patterns) {
                named_in_each_match(*element, vars);
            }
        } else if (names_element(part)) {
            vars.insert(element_var(part));
        }
    }

    // Whether each match of the part has the same shape: no quantifier and no union in it
    static bool of_one_shape(const Op& part)
    {
        if (dynamic_cast<const OpRepetition*>(&part) != nullptr) {
            return false;
        } else if (dynamic_cast<const OpPathUnion*>(&part) != nullptr) {
            return false;
        } else if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (const auto& pattern : sequence->patterns) {
                if (!of_one_shape(*pattern)) {
                    return false;
                }
            }
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            return of_one_shape(*where->op);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            return of_one_shape(*nested->op);
        }
        return true;
    }

    // Whether the part has a node off the path, as MATCH COLLAPSE makes at an end of an edge
    // pattern where no node is written: the part may then start or end with an edge
    static bool has_node_off_path(const Op& part)
    {
        if (auto* node = dynamic_cast<const OpNode*>(&part)) {
            return !node->on_path;
        } else if (auto* repetition = dynamic_cast<const OpRepetition*>(&part)) {
            return has_node_off_path(*repetition->op);
        } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(&part)) {
            for (const auto& branch : path_union->op_list) {
                if (has_node_off_path(*branch)) {
                    return true;
                }
            }
        } else if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            for (const auto& pattern : sequence->patterns) {
                if (has_node_off_path(*pattern)) {
                    return true;
                }
            }
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            return has_node_off_path(*where->op);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            return has_node_off_path(*nested->op);
        } else if (auto* linear_pattern = dynamic_cast<const OpLinearPattern*>(&part)) {
            for (const auto& element : linear_pattern->patterns) {
                if (has_node_off_path(*element)) {
                    return true;
                }
            }
        }
        return false;
    }

    // the variable of a node or an edge
    static VarId element_var(const Op& op)
    {
        if (auto* node = dynamic_cast<const OpNode*>(&op)) {
            return node->id;
        }
        return dynamic_cast<const OpEdge&>(op).id;
    }

    static bool starts_with_union(const Op& part)
    {
        if (dynamic_cast<const OpPathUnion*>(&part) != nullptr) {
            return true;
        } else if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&part)) {
            return !sequence->patterns.empty() && starts_with_union(*sequence->patterns.front());
        } else if (auto* where = dynamic_cast<const OpWhere*>(&part)) {
            return starts_with_union(*where->op);
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&part)) {
            return starts_with_union(*nested->op);
        }
        return false;
    }

    // whether the op is a node or an edge with a name, which binds it in every row
    static bool names_element(const Op& op)
    {
        if (auto* node = dynamic_cast<const OpNode*>(&op)) {
            return !get_query_ctx().is_internal(node->id);
        }
        if (auto* edge = dynamic_cast<const OpEdge*>(&op)) {
            return !get_query_ctx().is_internal(edge->id);
        }
        return false;
    }
};
} // namespace GQL
