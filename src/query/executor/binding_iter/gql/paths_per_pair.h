#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <boost/container/small_vector.hpp>

#include "path_binding_iter.h"
#include "path_element.h"
#include "path_to_binding.h"
#include "query/executor/binding_iter.h"
#include "query/parser/op/gql/graph_pattern/path_mode.h"

namespace GQL {

// The rows that a selector keeps for each first and last element of the path, for a path pattern
// that PatternSearch does not take. The iterators under the PathToBinding list the paths, the rows
// of the child are those that the conditions over the pattern keep, and of the rows of each pair
// of ends this returns: under ANY k the first k; under ANY SHORTEST and SHORTEST k the first k of
// the fewest edges; under ALL SHORTEST and SHORTEST k GROUP those whose number of edges is one of
// the k least.
//
// It is exact when the iterators list every path: with TRAIL, ACYCLIC or SIMPLE, and over walks
// when every quantifier has an upper bound (PatternRoute::walks). So it is for SHORTEST k and ANY
// k where each quantifier goes on from the first k walks that reach an element
// (PatternRoute::by_element). Else, over walks with an unbounded quantifier, a quantifier goes on
// from an element only the first time it is reached, which is with the fewest iterations and not
// always the fewest edges.
class PathsPerPair : public BindingIter {
public:
    // What a selector keeps of the rows of a pair: at most paths rows, of those whose number of
    // edges is one of the groups least. The fewest edges first if shortest, else the first to come
    struct Selection {
        bool shortest;
        uint64_t paths;
        uint64_t groups;

        static Selection of(const PathMode& mode);
    };

    // paths: the PathToBinding that the rows of child come from. It knows the path of each row
    // start_by_start: whether the rows of one start come together (see lists_start_by_start)
    PathsPerPair(
        std::unique_ptr<BindingIter> child,
        const PathToBinding& paths,
        Selection selection,
        bool start_by_start
    );

    // Whether the iterator tree of a path pattern lists its paths start by start: its leftmost
    // fragment is the scan of one node, which returns each node once. Then only the pairs of one
    // start are kept at a time
    static bool lists_start_by_start(const PathBindingIter& tree);

    void _begin(Binding& parent_binding) override;
    void _reset() override;
    bool _next() override;
    void assign_nulls() override;

    void print(std::ostream& os, int indent = 0, bool stats = false) const override;

private:
    using Pair = std::pair<PathElement, PathElement>;

    struct PairHash {
        size_t operator()(const Pair& pair) const noexcept
        {
            const uint64_t h = PathElementHash()(pair.first);
            return h ^ (PathElementHash()(pair.second) * 0xC2B2AE3D27D4EB4FULL + (h << 6) + (h >> 2));
        }
    };

    // a row as it left the child: every variable, as the conditions fetched properties into it
    struct Row {
        PathToBinding::Ends ends;
        std::vector<ObjectId> values;
    };

    std::unique_ptr<BindingIter> child;
    const PathToBinding& paths;
    const Selection selection;
    const bool start_by_start;
    Binding* parent_binding;

    // the start whose pairs are kept, if they are kept start by start
    std::optional<PathElement> start;

    // Not shortest: how many rows of each pair were returned so far, of this start or of all
    std::unordered_map<Pair, uint64_t, PairHash> returned;

    // the rows kept for a pair that have one number of edges, in the order they came
    struct Group {
        uint64_t edges;
        std::vector<Row> rows;
    };

    // The rows kept for a pair, the fewest edges first. A row is added at the end of its group and
    // dropped from the end of the last one, so no row is moved for another, however many tie.
    // Most pairs have paths of one length
    struct Kept {
        boost::container::small_vector<Group, 1> groups;
        uint64_t rows = 0;

        // how many of the groups have fewer edges
        size_t shorter(uint64_t edges) const;
    };

    // Shortest: the rows of a start, or of all, are read before the first of them is returned.
    // For each pair, in the order the pairs came, the rows to return
    std::unordered_map<Pair, size_t, PairHash> rows_of;
    std::vector<Kept> kept;
    size_t next_pair = 0;
    size_t next_group = 0;
    size_t next_row = 0;
    // the row that the child is at: the first of the next start
    std::optional<Row> ahead;
    bool child_ended = false;

    static Pair pair_of(const PathToBinding::Ends& ends)
    {
        return { ends.first, ends.last };
    }

    void clear();
    Row current_row() const;
    // whether a row with this number of edges would stay among the rows kept for its pair
    bool wanted(const Kept& of_pair, uint64_t edges) const;
    void keep(Row&& row);
    // reads the rows of the next start, or all rows; false if there is none
    bool load();
};
} // namespace GQL
