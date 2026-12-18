#pragma once

#include <cstdint>
#include <ostream>
#include <vector>

#include "query/executor/binding_iter/gql/pattern_automaton.h"
#include "query/parser/op/gql/op.h"

namespace GQL {
class OpGraphPattern;

// The automaton that PatternSearch runs for a path pattern, from the logical pattern alone. The
// planner plans its source and fills in its steps, as its visits of the pattern plan them: the
// iterators that join those in a tree, ExtendRight, UnionPath and Repetition, are left out, and the
// positions, transitions and loops do their work
struct PatternShape {
    // What the search starts from
    enum class Source {
        // the first node of the first linear pattern, at which the planner splits it
        FIRST_NODE,
        // the first part, read whole: a linear pattern, a union, or a part under a WHERE
        PART,
    };

    // A step of the automaton, for the planner to fill in
    struct Step {
        // the part of the pattern that the planner plans as the step: a linear pattern, run from
        // its first element, which the part before it binds, alone, in parentheses or under WHEREs
        // on it, as in ((x)-[e]->(y) WHERE e.w > 1); or a part that the iterators run as one step:
        // a WHERE over more than one linear pattern, or the body of a loop that is more than one
        // linear pattern
        Op* op;
        // the rest of the linear pattern whose first node the source scans, which the planner
        // plans with the source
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
    // the first part of the path, which the planner plans for the source: read whole, or a linear
    // pattern, alone or under a WHERE on it, split at its first node
    Op* source_op = nullptr;
    // what follows the source: a sequence
    Part path { Part::Kind::SEQUENCE };
    // by their numbers in the parts
    std::vector<Step> steps;

    // split: the planner splits the first linear pattern of the path at its first node. Throws a
    // LogicException for a path that starts with a quantifier, which the rewriter never leaves: it
    // puts a node before it (AddStartingEnum)
    static PatternShape of(OpGraphPattern& pattern, bool split);

    // the positions, transitions and loops, with no steps yet
    PatternAutomaton automaton() const;

    void print(std::ostream& os) const;
};
} // namespace GQL
