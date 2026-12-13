#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <queue>
#include <unordered_map>
#include <vector>

#include <boost/unordered/unordered_flat_map.hpp>
#include <boost/unordered/unordered_flat_set.hpp>

#include "path_binding_iter.h"
#include "pattern_automaton.h"
#include "query/executor/binding_iter.h"

namespace GQL {

// The nodes that can end a match, when the planner knows them: the last node of the path, bound
// before the pattern if scan is null, or else the nodes that scan binds to it
struct PatternEnds {
    VarId var;
    std::unique_ptr<BindingIter> scan;
};

// One search for a whole path pattern under ANY or ANY SHORTEST: it returns one path for each first
// and last element.
//
// It searches a PatternAutomaton from the paths of a source. A step is run with set_left_boundary
// and next, as the planner's tree would run it, so conditions, MATCH COLLAPSE and endpoints work as
// they do there.
//
// The search goes on from a state only once for each start: a state is a position in the pattern,
// the element at which the path so far ends, and the count of the loop it is in. It keeps a
// pointer to the state it came from, and a path is built from the pointers when it is returned.
// The first path to reach each end is returned. ANY takes the states in the order they are
// reached, ANY SHORTEST in the order of their edges. When the nodes that can end a match are known
// and few, the search of a start stops once it has returned a path to each.
//
// It is only right when what can follow a partial path depends on its state alone. The planner
// builds it when no variable that the pattern binds is in two of its linear patterns, and no
// condition of the pattern reads more than its own part or the two ends of the path.
class PatternSearch : public PathBindingIter {
public:
    PatternSearch(
        std::unique_ptr<PathBindingIter> source,
        PatternAutomaton automaton,
        bool shortest,
        std::optional<PatternEnds> ends
    );

    void begin(Binding& binding) override;
    void reset() override;
    void set_left_boundary(const PathElement& boundary) override;
    void set_right_boundary(ObjectId boundary) override;
    std::unique_ptr<PathBinding> next() override;
    void assign_nulls() override;
    void assign_empty() override;

    void print(std::ostream& os, int indent, bool stats) override;

private:
    static constexpr uint32_t NONE = UINT32_MAX;

    struct State {
        uint32_t parent;
        uint32_t position;
        uint64_t count; // iterations of the loop at this position
        uint64_t length; // edges of the path so far
        PathElement element; // where the path so far ends
        PathBinding piece; // what the last step added, starting at the element before it
    };

    // a position, the element reached there, and the count of the loop, capped at its lower bound
    struct Key {
        uint32_t position;
        PathElement element;
        uint64_t count;

        bool operator==(const Key& other) const noexcept
        {
            return position == other.position && count == other.count && element == other.element;
        }
    };

    struct KeyHash {
        size_t operator()(const Key& key) const noexcept
        {
            uint64_t h = PathElementHash()(key.element);
            h ^= (key.position * 0xC2B2AE3D27D4EB4FULL) + (h << 6) + (h >> 2);
            h ^= (key.count * 0x165667B19E3779F9ULL) + (h << 6) + (h >> 2);
            return h;
        }
    };

    // The first fragment of the pattern, run with begin and next: its paths are the starts
    std::unique_ptr<PathBindingIter> source;
    // Whether the source is the scan of one node. Each of its paths is then a start of its own,
    // searched as it comes. If not, the paths that start at the same element belong to one search
    // and all of them are read before the first: no step runs, and no variable is cleared, while
    // a scan of several elements is in the middle of a start
    bool one_node_starts = false;
    PatternAutomaton automaton;
    const bool shortest;

    // unless the starts are one node each: the paths of the source, grouped by their first
    // element, in the order they came
    bool loaded = false;
    std::vector<std::vector<PathBinding>> starts;
    size_t next_group = 0;

    // the search of the current start
    std::vector<State> states;
    // ANY: in the order they are reached
    std::deque<uint32_t> fifo;
    // ANY SHORTEST: in the order of their edges, and of arrival among paths of one length
    using Queued = std::pair<uint64_t, uint32_t>;
    std::priority_queue<Queued, std::vector<Queued>, std::greater<>> by_length;
    // Where paths meet, the paths that arrive are merged in a state: where transitions meet, at the
    // end of a union and the head of a loop, and at the end of a loop that one element can leave
    // with several counts. Elsewhere an empty transition is gone through at once, and these are
    // the positions that one expansion goes through so, with their counts
    std::vector<bool> meets = meeting_positions(automaton);
    std::vector<std::pair<uint32_t, uint64_t>> through;
    // For each state: the least count with which it was settled, and under ANY SHORTEST the
    // shortest path that waits in the queue, as (edges, count). One flat table, so that a push and
    // a pop look a state up once and no state allocates
    struct Seen {
        uint64_t settled = UINT64_MAX;
        uint64_t waiting_length = UINT64_MAX;
        uint64_t waiting_count = UINT64_MAX;
    };
    boost::unordered_flat_map<Key, Seen, KeyHash> seen;

    // The nodes that can end a match, read as the search begins, or for each row of the parent when
    // they are a node bound before the pattern. More than MAX_ENDS are not kept: each start is then
    // searched whole
    static constexpr size_t MAX_ENDS = 1000;
    std::optional<PatternEnds> ends;
    Binding* parent_binding = nullptr;
    bool ends_known = false;
    boost::unordered_flat_set<uint64_t> end_ids;
    // those of them that the current start has answered
    size_t ends_answered = 0;

    // counters, for print
    uint64_t stat_starts = 0;
    uint64_t stat_states = 0;
    uint64_t stat_expanded = 0;
    uint64_t stat_step_runs = 0;
    uint64_t stat_pieces = 0;
    uint64_t stat_rows = 0;
    uint64_t stat_stopped = 0;

    void load_ends();
    void load_starts();
    // starts the search of the next start, if there is one
    bool next_start();
    void push_start(PathBinding&& path);
    void clear_search();

    Key key_of(uint32_t position, const PathElement& element, uint64_t count) const;
    uint64_t rank_of(uint32_t position, uint64_t count) const;
    Seen& seen_of(const State& state);

    void push(State&& state);
    bool pop(uint32_t& index);
    static std::vector<bool> meeting_positions(const PatternAutomaton& automaton);
    void expand(uint32_t index);
    std::unique_ptr<PathBinding> build(uint32_t index) const;
};
} // namespace GQL
