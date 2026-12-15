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
// no condition over the pattern that reads more of the path than its two ends. The iterators list
// the paths of any other pattern, and PathsPerPair keeps what the selector asks of each pair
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
