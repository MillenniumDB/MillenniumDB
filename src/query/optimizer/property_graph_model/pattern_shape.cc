#include "pattern_shape.h"

#include "query/exceptions.h"
#include "query/parser/op/gql/graph_pattern/op_basic_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_edge.h"
#include "query/parser/op/gql/graph_pattern/op_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_linear_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_node.h"
#include "query/parser/op/gql/graph_pattern/op_path_union.h"
#include "query/parser/op/gql/graph_pattern/op_repetition.h"
#include "query/parser/op/gql/graph_pattern/op_where.h"

namespace GQL {

namespace {
using Part = PatternShape::Part;

// The linear pattern that the planner splits: alone, or under a WHERE of its own
OpLinearPattern* split_linear_pattern(Op& op)
{
    if (auto* where = dynamic_cast<OpWhere*>(&op)) {
        return dynamic_cast<OpLinearPattern*>(where->op.get());
    }
    return dynamic_cast<OpLinearPattern*>(&op);
}

// The one linear pattern that op runs, through nested patterns, sequences of one part and WHEREs,
// whose conditions it adds; null if op runs more
OpLinearPattern* linear_pattern(Op& op, std::vector<Expr*>& conditions)
{
    if (auto* nested = dynamic_cast<OpGraphPattern*>(&op)) {
        return linear_pattern(*nested->op, conditions);
    }
    if (auto* sequence = dynamic_cast<OpBasicGraphPattern*>(&op); sequence && sequence->patterns.size() == 1)
    {
        return linear_pattern(*sequence->patterns[0], conditions);
    }
    if (auto* where = dynamic_cast<OpWhere*>(&op)) {
        for (auto& expr : where->exprs) {
            conditions.push_back(expr.get());
        }
        return linear_pattern(*where->op, conditions);
    }
    return dynamic_cast<OpLinearPattern*>(&op);
}

// The planner builds a path pattern's iterators as its visits of OpBasicGraphPattern, OpPathUnion,
// OpRepetition, OpWhere and OpLinearPattern do. This follows them on the logical pattern, but the
// sequences, unions and quantifiers become positions and transitions of the automaton, down to its
// steps: the linear patterns, the WHEREs and the body of each quantifier. A nested OpGraphPattern
// and a sequence of one part add no iterator. The rewriter leaves no WHERE without conditions
// (RemoveEmptyFilter)
class Builder {
public:
    Builder(PatternShape& shape, bool split) :
        shape(shape),
        split(split)
    { }

    // The first part of the path: the source, and the steps after it within that part
    void first(Op& op)
    {
        if (auto* sequence = dynamic_cast<OpBasicGraphPattern*>(&op)) {
            first(*sequence->patterns[0]);
            for (size_t i = 1; i < sequence->patterns.size(); i++) {
                shape.path.parts.push_back(part(*sequence->patterns[i]));
            }
        } else if (auto* nested = dynamic_cast<OpGraphPattern*>(&op)) {
            first(*nested->op);
        } else if (dynamic_cast<OpRepetition*>(&op) != nullptr) {
            throw LogicException("a GQL path pattern starts with a quantifier, with no node before it");
        } else if (split && split_linear_pattern(op) != nullptr) {
            // the conditions of a WHERE on it are divided between the first node and the rest
            // when the planner builds them
            shape.source = PatternShape::Source::FIRST_NODE;
            shape.source_op = &op;
            shape.path.parts.push_back(step(op, true));
        } else {
            // read whole: a linear pattern that is not split, a union, or a part under a WHERE
            shape.source = PatternShape::Source::PART;
            shape.source_op = &op;
        }
    }

private:
    PatternShape& shape;
    const bool split;

    Part part(Op& op)
    {
        if (auto* sequence = dynamic_cast<OpBasicGraphPattern*>(&op)) {
            Part res { Part::Kind::SEQUENCE };
            for (auto& pattern : sequence->patterns) {
                res.parts.push_back(part(*pattern));
            }
            return res;
        }
        if (auto* nested = dynamic_cast<OpGraphPattern*>(&op)) {
            return part(*nested->op);
        }
        if (auto* path_union = dynamic_cast<OpPathUnion*>(&op)) {
            Part res { Part::Kind::UNION };
            for (auto& branch : path_union->op_list) {
                res.parts.push_back(part(*branch));
            }
            return res;
        }
        if (auto* repetition = dynamic_cast<OpRepetition*>(&op)) {
            Part res { Part::Kind::LOOP };
            res.lower = repetition->lower;
            res.upper = repetition->upper.value_or(UINT64_MAX);
            // the body is one step: a union or a quantifier inside it runs its own iterators
            res.step = step(*repetition->op, false).step;
            return res;
        }
        return step(op, false);
    }

    Part step(Op& op, bool after_first_node)
    {
        Part res { Part::Kind::STEP };
        res.step = static_cast<int32_t>(shape.steps.size());
        shape.steps.push_back({ &op, after_first_node });
        return res;
    }
};

struct Positions {
    uint32_t start;
    uint32_t end;
};

// The positions of a part, with its transitions: a sequence goes from one part to the next, a union
// to any of its branches, and a loop runs its body from its head as many times as it allows
Positions compile(PatternAutomaton& automaton, const Part& part)
{
    auto& transitions = automaton.transitions;
    switch (part.kind) {
    case Part::Kind::SEQUENCE: {
        const Positions first = compile(automaton, part.parts[0]);
        uint32_t end = first.end;
        for (size_t i = 1; i < part.parts.size(); i++) {
            const Positions next = compile(automaton, part.parts[i]);
            transitions[end].push_back({ next.start });
            end = next.end;
        }
        return { first.start, end };
    }
    case Part::Kind::UNION: {
        const uint32_t start = automaton.new_position();
        const uint32_t end = automaton.new_position();
        for (auto& branch : part.parts) {
            const Positions positions = compile(automaton, branch);
            transitions[start].push_back({ positions.start });
            transitions[positions.end].push_back({ end });
        }
        return { start, end };
    }
    case Part::Kind::LOOP: {
        const auto loop = static_cast<int32_t>(automaton.loops.size());
        automaton.loops.push_back({ part.lower, part.upper, part.upper != UINT64_MAX });
        const uint32_t start = automaton.new_position();
        const uint32_t head = automaton.new_position();
        const uint32_t end = automaton.new_position();
        automaton.loop_at[head] = loop;
        transitions[start].push_back({ head, -1, loop, -1, -1 });
        transitions[head].push_back({ head, part.step, -1, loop, -1 });
        transitions[head].push_back({ end, -1, -1, -1, loop });
        return { start, end };
    }
    case Part::Kind::STEP:
        break;
    }
    const uint32_t start = automaton.new_position();
    const uint32_t end = automaton.new_position();
    transitions[start].push_back({ end, part.step });
    return { start, end };
}

void describe(std::ostream& os, const Op* op)
{
    if (auto* linear = dynamic_cast<const OpLinearPattern*>(op)) {
        os << "linear pattern";
        for (auto& element : linear->patterns) {
            if (auto* node = dynamic_cast<const OpNode*>(element.get())) {
                os << " " << node->id;
            } else if (auto* edge = dynamic_cast<const OpEdge*>(element.get())) {
                os << " " << edge->id;
            }
        }
    } else if (auto* where = dynamic_cast<const OpWhere*>(op)) {
        os << "WHERE over a ";
        describe(os, where->op.get());
    } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(op)) {
        os << "union of " << path_union->op_list.size();
    } else if (dynamic_cast<const OpRepetition*>(op) != nullptr) {
        os << "quantifier";
    } else if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(op)) {
        os << "sequence of " << sequence->patterns.size();
    } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(op)) {
        describe(os, nested->op.get());
    } else {
        os << "part";
    }
}
} // namespace

PatternShape PatternShape::of(OpGraphPattern& pattern, bool split)
{
    PatternShape shape;
    Builder(shape, split).first(*pattern.op);
    return shape;
}

PatternAutomaton PatternShape::automaton() const
{
    // the parts after the source, one after another
    PatternAutomaton automaton;
    automaton.first_position = automaton.new_position();
    uint32_t position = automaton.first_position;
    for (auto& part : path.parts) {
        const Positions positions = compile(automaton, part);
        automaton.transitions[position].push_back({ positions.start });
        position = positions.end;
    }
    automaton.last_position = position;
    return automaton;
}

void PatternShape::print(std::ostream& os) const
{
    os << "PatternShape(source: ";
    switch (source) {
    case Source::FIRST_NODE:
        os << "the first node of the ";
        describe(os, split_linear_pattern(*source_op));
        break;
    case Source::PART:
        os << "the ";
        describe(os, source_op);
        os << ", read whole";
        break;
    }
    os << ")\n";
    automaton().print(os, 2, false);
    for (size_t i = 0; i < steps.size(); i++) {
        // a linear pattern with the conditions of the WHEREs on it, or the part
        std::vector<Expr*> conditions;
        const auto* linear = linear_pattern(*steps[i].op, conditions);
        os << "  step " << i << ": ";
        describe(os, linear != nullptr ? linear : steps[i].op);
        if (steps[i].after_first_node) {
            os << ", after its first node";
        }
        if (linear != nullptr && !conditions.empty()) {
            os << ", conditions: " << conditions.size();
        }
        os << "\n";
    }
}
} // namespace GQL
