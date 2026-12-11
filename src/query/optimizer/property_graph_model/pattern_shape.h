#pragma once

#include <cstdint>
#include <ostream>
#include <vector>

#include "query/executor/binding_iter/gql/pattern_automaton.h"
#include "query/parser/expr/gql/expr.h"
#include "query/parser/op/gql/op.h"

namespace GQL {
class OpGraphPattern;

// The automaton that PatternSearch runs for a path pattern, from the logical pattern alone, before
// the planner fills in its steps. Its positions, transitions and loops are those that
// PatternAutomaton::from_tree takes from the planner's iterators, in the same order, so that a
// search that the planner fills from it returns the same rows in the same order
struct PatternShape {
    // What the search starts from
    enum class Source {
        // the first node of the first linear pattern, at which the planner splits it
        FIRST_NODE,
        // a node, before the quantifier that starts the path
        NEW_NODE,
        // the first part, read whole: a linear pattern, a union, or a part under a WHERE
        PART,
    };

    // A step of the automaton, for the planner to fill in
    struct Step {
        // an OpLinearPattern, run from its first element, which the part before it binds; or the
        // part that the iterators run as one step: a WHERE over more than one linear pattern, or
        // the body of a loop that is more than one linear pattern
        Op* op;
        // of the WHEREs on the linear pattern alone, as in ((x)-[e]->(y) WHERE e.w > 1)
        std::vector<Expr*> conditions;
        // the rest of the linear pattern whose first node the source scans
        bool after_first_node = false;
    };

    // A sequence, a union, a loop over one step, or a step
    struct Part {
        enum class Kind {
            SEQUENCE,
            UNION,
            LOOP,
            STEP
        };

        explicit Part(Kind kind) :
            kind(kind)
        { }

        Kind kind;
        // of a sequence or a union
        std::vector<Part> parts;
        // of a step, or of the body of a loop
        int32_t step = -1;
        // of a loop
        uint64_t lower = 0;
        uint64_t upper = UINT64_MAX;
    };

    Source source;
    // the part read whole, or the linear pattern split at its first node; null for a new node
    Op* source_op = nullptr;
    // what follows the source: a sequence
    Part path { Part::Kind::SEQUENCE };
    // by their numbers in the parts
    std::vector<Step> steps;

    // split: the planner splits the first linear pattern of the path at its first node
    static PatternShape of(OpGraphPattern& pattern, bool split);

    // the positions, transitions and loops, with no steps yet
    PatternAutomaton automaton() const;

    void print(std::ostream& os) const;
};
} // namespace GQL
