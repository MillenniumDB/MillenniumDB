#pragma once

#include <optional>
#include <set>

#include "query/var_id.h"

namespace GQL {
class OpGraphPattern;
class OpLinearPattern;

// How the planner answers a path pattern, from the logical pattern alone: it asks before it visits
// the pattern.
//
// ANY, ANY SHORTEST and SHORTEST 1 return one path for each first and last element of the path.
// PatternSearch finds them when the pattern has a quantifier and can be searched by state: no
// TRAIL, ACYCLIC or SIMPLE, no variable that the pattern binds in two of its linear patterns, and
// no condition over the pattern that reads more of the path than its two ends. It finds every
// shortest path of each pair for ALL SHORTEST over walks, and every path of the k least numbers of
// edges of each for SHORTEST k GROUP, where the pattern can also be searched by state and its
// quantifiers are as a search needs them, with or without an upper bound
// (OpGraphPattern::searches_shortest_walks). Not when all of them have one and an iteration of one
// may add no edge: the search would find such a walk many times, and the iterators return it once.
// The iterators list the paths of any other pattern, and PathsPerPair keeps what the selector asks
// of each pair, from the paths listed: every path (see walks), or for SHORTEST k and ANY k over
// walks with an unbounded quantifier the first k walks that each quantifier keeps of an element
// (by_element). Elsewhere over such walks the planner refuses ALL SHORTEST, SHORTEST k, SHORTEST k
// GROUP and ANY k: the paths listed may not hold those they ask for
struct PatternRoute {
    // What the conditions over the pattern read: those that ExtractExprs did not leave inside it
    struct Conditions {
        // one of them aggregates
        bool aggregate = false;
        // of a property the variable that has it, and of an end of an edge the edge
        std::set<VarId> vars;
    };

    // PatternSearch answers the pattern
    bool search = false;

    // Without TRAIL, ACYCLIC or SIMPLE, the iterators list every walk: under ALL, and where a
    // selector keeps some paths of each pair from those listed and every quantifier has an upper
    // bound. Else a quantifier goes on from an element only from the first paths that reach it
    // (see by_element), those with the fewest iterations, which are not always those with the
    // fewest edges. Under ANY SHORTEST and SHORTEST 1 it also goes on from a later path that
    // reaches the element with fewer edges (Repetition)
    bool walks = false;

    // Over walks with an unbounded quantifier, SHORTEST k and ANY k choose from the first k walks
    // that each quantifier keeps of an element (Repetition kept). That is all they need where each
    // iteration of a quantifier adds as many edges as any other (OpGraphPattern::iterations_alike),
    // and no condition over the pattern reads a variable inside a quantifier or the path, or
    // aggregates: it would choose among the walks to an element
    bool by_element = false;

    // The first linear pattern of the path, if it is outside quantifiers and unions: the one that
    // the planner may split at its first node
    const OpLinearPattern* first_linear_pattern = nullptr;

    // The variable on the last element of the path, if its last linear pattern is outside
    // quantifiers and unions: an edge, when MATCH COLLAPSE ends the path with one
    std::optional<VarId> last_var;

    // vars_before_pattern: the variables bound before the pattern
    static PatternRoute
        of(const OpGraphPattern& pattern,
           const std::set<VarId>& vars_before_pattern,
           const Conditions& conditions);
};
} // namespace GQL
