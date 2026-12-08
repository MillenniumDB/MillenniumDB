#pragma once

#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "path_binding_iter.h"
#include "path_element.h"
#include "path_to_binding.h"
#include "query/executor/binding_iter.h"

namespace GQL {

// One row for each first and last element of the path: what ANY and ANY SHORTEST return, for a
// path pattern that PatternSearch does not take. The iterators under the PathToBinding list the
// paths, the rows of the child are those that the conditions over the pattern keep, and this
// returns one of them for each pair of ends: under ANY the first, under ANY SHORTEST the first
// of those with the fewest edges.
//
// Under ANY SHORTEST it is a shortest path when the iterators list every path: with TRAIL,
// ACYCLIC or SIMPLE, and without a quantifier. Else a quantifier goes on from an element only
// the first time it is reached, which is with the fewest iterations and not always the fewest
// edges.
class OnePathPerPair : public BindingIter {
public:
    // paths: the PathToBinding that the rows of child come from. It knows the path of each row
    // start_by_start: whether the rows of one start come together (see lists_start_by_start)
    OnePathPerPair(
        std::unique_ptr<BindingIter> child,
        const PathToBinding& paths,
        bool shortest,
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
    const bool shortest;
    const bool start_by_start;
    Binding* parent_binding;

    // the start whose pairs are kept, if they are kept start by start
    std::optional<PathElement> start;

    // ANY: the pairs returned so far, of this start or of all
    std::unordered_set<Pair, PairHash> returned;

    // ANY SHORTEST: the rows of a start, or of all, are read before the first of them is
    // returned. For each pair, in the order the pairs came, the row to return
    std::unordered_map<Pair, size_t, PairHash> row_of;
    std::vector<Row> rows;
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
    void keep(Row&& row);
    // reads the rows of the next start, or all rows; false if there is none
    bool load();
};
} // namespace GQL
