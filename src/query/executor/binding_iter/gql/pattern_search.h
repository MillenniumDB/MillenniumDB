#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <queue>
#include <unordered_map>
#include <vector>

#include <boost/container/flat_set.hpp>
#include <boost/unordered/unordered_flat_map.hpp>
#include <boost/unordered/unordered_flat_set.hpp>

#include "path_binding_iter.h"
#include "pattern_automaton.h"
#include "query/executor/binding_iter.h"

class BindingExpr;

namespace GQL {
class LinearPatternPath;
class PathFilter;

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
// pointer to the state it came from and the piece that its step added, and a path is built from
// the pointers when it is returned. A piece is kept as the ids of its elements, apart from the
// variables that bind them, which most pieces of a step share (see Layout).
// The first path to reach each end is returned. ANY takes the states in the order they are
// reached, ANY SHORTEST in the order of their edges. When the nodes that can end a match are known
// and few, the search of a start stops once it has returned a path to each.
//
// It is only right when what can follow a partial path depends on its state alone. The planner
// builds it when no variable that the pattern binds is in two of its linear patterns, and no
// condition of the pattern reads more than its own part or the two ends of the path.
//
// A busy node is read once for each step that leaves it (see RangeStep): under MATCH COLLAPSE a
// step that follows an edge, such as ( -[x]->()-[y]-> WHERE x.ts < y.ts )+, would otherwise pair
// each edge into the node with every edge out of it. At a node, such as the start, the step would
// pair each edge out of the node with every edge out of the next: its first edge is read alone,
// and the step goes on from each as from an edge.
class PatternSearch : public PathBindingIter {
public:
    // one_node_starts: the source is the scan of one node, as the planner built it
    PatternSearch(
        std::unique_ptr<PathBindingIter> source,
        bool one_node_starts,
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

    // A state reached. The element at which its path ends is the last of its piece, or if its step
    // added nothing the last of the piece its parent ends with: then its layout is that piece's,
    // with ADDED_NOTHING
    struct State {
        uint32_t parent;
        uint32_t position;
        uint32_t layout; // of the piece that the last step added
        uint32_t key_hash; // of its key, for seen
        uint64_t piece; // where that piece starts in piece_words. It starts at the element before
        uint64_t end; // the id of the element at which the path ends, which a node is known by
        uint64_t count; // iterations of the loop at this position
        uint64_t length; // edges of the path so far
    };
    static constexpr uint32_t ADDED_NOTHING = 1u << 31;

    // A state about to be pushed
    struct Arrival {
        uint32_t parent;
        uint32_t position;
        uint64_t count;
        uint64_t length;
        PathElement element; // where the path ends
    };

    // What the elements of a piece are and the variables bound to each. A piece is stored as the
    // ids of its elements, with an edge's direction and ends, and refers to its layout. The pieces
    // of a step mostly share one layout, but a step that is a union, or a part with a WHERE, can
    // return pieces of several: the layouts are a table, learned from the pieces as they come
    struct ElementLayout {
        bool is_edge;
        bool extras; // whether its direction and ends are stored: an edge's are, a node has none
        BoundVars vars;
    };
    struct Layout {
        std::vector<ElementLayout> elements;
        uint32_t words; // that a piece of this layout takes in piece_words
        uint32_t last; // where its last element starts among them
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
    // the pieces of its states, one after another
    std::vector<uint64_t> piece_words;
    // the layouts seen so far, which do not depend on the graph; for each step, and for the
    // starts after them, the layout of its last piece, or NONE
    std::vector<Layout> layouts;
    std::vector<uint32_t> last_layout;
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
    // a pop look a state up once and no state allocates. It holds no key: an entry is kept under
    // the index of the first state reached with its key, whose position, element and count give
    // the key, and is found by the key
    struct Seen {
        uint64_t settled = UINT64_MAX;
        uint64_t waiting_length = UINT64_MAX;
        uint64_t waiting_count = UINT64_MAX;
    };
    struct SeenHash {
        using is_transparent = void;
        const PatternSearch* search;

        size_t operator()(const Key& key) const noexcept
        {
            return hash_of(key);
        }
        size_t operator()(uint32_t index) const noexcept
        {
            return search->states[index].key_hash;
        }
    };
    struct SeenEqual {
        using is_transparent = void;
        const PatternSearch* search;

        bool operator()(uint32_t a, uint32_t b) const noexcept
        {
            const State& state_a = search->states[a];
            const State& state_b = search->states[b];
            return a == b
                || (state_a.key_hash == state_b.key_hash && state_a.position == state_b.position
                    && search->key_of_state(a) == search->key_of_state(b));
        }
        bool operator()(const Key& key, uint32_t index) const noexcept
        {
            // what the state holds first: an element other than a node is read from its piece
            const State& state = search->states[index];
            return state.key_hash == hash_of(key) && state.position == key.position
                && state.end == key.element.id.id && key == search->key_of_state(index);
        }
        bool operator()(uint32_t index, const Key& key) const noexcept
        {
            return (*this)(key, index);
        }
    };
    boost::unordered_flat_map<uint32_t, Seen, SeenHash, SeenEqual> seen;

    // A range step follows an edge, under MATCH COLLAPSE, and one of its conditions compares a
    // value of that edge with a value of the rest of the step: WHERE x.ts < y.ts. No other
    // condition reads both, so which pieces can follow an edge into a node depends on the node,
    // on the conditions of the edge alone, and on the value of the edge.
    //
    // The pieces it can add at a node are then read once, without the comparison, and sorted by
    // the value of the rest. An edge into the node takes those its own value allows, which are a
    // range: a suffix for < and <=, a prefix for > and >=. Less what an earlier edge took by the
    // same transition and count: those were pushed already from a path no longer than this one,
    // and push would leave them out or queue a state that is never expanded. The rest is pushed
    // in the order the step returns it, so the search and its answers are the same.
    //
    // Only where the values that the pieces of a node read are of one kind, which the comparison of
    // the operators orders without an error (range_kind in pattern_search.cc), or integers and
    // floats that it compares exactly (INTS_AND_FLOATS there), where the value of
    // the edge compares with them, and where the step reads at least RANGE_MIN pieces at a node,
    // however few of them its conditions keep: a node with fewer is cheap to read for each edge.
    //
    // A node where the step keeps no piece is read once too: no edge into it adds one. The search
    // checks the conditions of the step itself, those on the edge alone once, on the first piece read
    // after it. So an edge that fails them reads one piece, and so does an edge after the first into a
    // node, for its value: the pieces it adds are a range of those kept.
    //
    // At a node, the step reads the edges it can start with alone, where the planner can read
    // them in the order the step would (LinearPatternPath::set_first_edge_iter), and goes on from
    // each as from an edge: its pieces are those the step returns at the node, in its order.
    struct RangeStep {
        PathFilter* filter;
        LinearPatternPath* pattern; // that the filter is over
        BindingExpr* comparison; // a filter, or a conjunct of one
        BindingExpr* own; // its operand that reads the edge the step follows
        BindingExpr* rest; // its operand that reads the rest of the step
        bool after; // whether the value of the rest must be above that of the edge (< or <=)
        bool strict; // < or >
        // the other conditions, or conjuncts of one: those on the edge alone, or on no variable, and
        // those on the rest of the step alone
        std::vector<BindingExpr*> own_conditions {};
        std::vector<BindingExpr*> rest_conditions {};
    };
    std::vector<std::optional<RangeStep>> range_steps;

    // A piece that a range step can add at a node. Its first element is the edge it was read after,
    // which an edge that takes it replaces, so only the elements after it are kept, as push keeps
    // a state's, in the words of its node: a busy node keeps one candidate for each of its pieces,
    // for each step that reads it, for as long as the search runs for a row of the parent
    struct Candidate {
        ObjectId value;
        uint32_t order; // in which the step returned it
        uint32_t layout; // of the piece, as layout_of gave it
        uint32_t words; // where its elements after the first start in the words of its node
    };
    // what a range step can add at a node: nothing if it keeps no piece there; ranged if the node is
    // busy and its values of one kind, or integers and floats, and then sorted by value; otherwise
    // the step is run as it is for each edge into the node
    struct Candidates {
        bool empty = false;
        bool ranged = false;
        uint64_t kind = 0; // of the values
        std::vector<Candidate> sorted;
        std::vector<uint64_t> words; // the elements of their pieces after the first
    };
    struct NodeStep {
        int32_t step;
        uint64_t node;

        bool operator==(const NodeStep& other) const noexcept
        {
            return step == other.step && node == other.node;
        }
    };
    struct NodeStepHash {
        size_t operator()(const NodeStep& key) const noexcept
        {
            return (key.node * 0x9E3779B97F4A7C15ULL) ^ (static_cast<uint64_t>(key.step) << 1);
        }
    };
    // what a step reads at a node does not change while the search runs for one row of the parent
    boost::unordered_flat_map<NodeStep, Candidates, NodeStepHash> candidates;

    // what the edges into a node have taken of its candidates, by one transition and count: an
    // index, below which (after) or from which (before) the candidates are still to take. Edges
    // read alone at a node are kept apart from those that paths end with: a piece after an edge
    // read at a node adds that edge too, and a path of the same length that ends with an edge,
    // searched later, would add the same piece with one edge less
    struct Taken {
        uint32_t position;
        uint32_t transition;
        uint64_t node;
        uint64_t count;
        bool at_node;

        bool operator==(const Taken& other) const noexcept
        {
            return position == other.position && transition == other.transition && node == other.node
                && count == other.count && at_node == other.at_node;
        }
    };
    struct TakenHash {
        size_t operator()(const Taken& key) const noexcept
        {
            uint64_t h = key.node * 0x9E3779B97F4A7C15ULL;
            h ^= (key.position * 0xC2B2AE3D27D4EB4FULL) + (h << 6) + (h >> 2);
            h ^= (key.transition * 0x165667B19E3779F9ULL) + (h << 6) + (h >> 2);
            h ^= (key.count * 0x27D4EB2F165667C5ULL) + (h << 6) + (h >> 2);
            return h ^ (key.at_node ? 0x5555555555555555ULL : 0);
        }
    };
    boost::unordered_flat_map<Taken, uint32_t, TakenHash> taken;
    // the candidates an edge takes, in the order the step returned them
    std::vector<uint32_t> picked;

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
    uint64_t stat_ranges = 0; // edges whose pieces were taken from a range
    uint64_t stat_range_reads = 0; // busy nodes read for a range step
    uint64_t stat_first_edges = 0; // edges that a range step read alone at a node

    void load_ends();
    void load_starts();
    // starts the search of the next start, if there is one
    bool next_start();
    void push_start(PathBinding&& path);
    void clear_search();

    Key key_of(uint32_t position, const PathElement& element, uint64_t count) const;
    static uint32_t hash_of(const Key& key)
    {
        return static_cast<uint32_t>(KeyHash()(key));
    }
    uint64_t rank_of(uint32_t position, uint64_t count) const;

    // the layout of a piece that a step (or the source, after the steps) returned
    uint32_t layout_of(const PathBinding& piece, size_t step);
    PathElement element_at(uint64_t word, const ElementLayout& layout) const;
    // an element as words keeps it from word on, and an element added to words
    static PathElement
        element_in(const std::vector<uint64_t>& words, uint64_t word, const ElementLayout& layout);
    static void append_element(std::vector<uint64_t>& words, const PathElement& element, bool extras);
    // the element at which the path of a state ends, and its key
    PathElement element_of(uint32_t index) const;
    Key key_of_state(uint32_t index) const;

    void push(const Arrival& arrival, const PathBinding* piece, size_t step);
    bool pop(uint32_t& index);
    static std::vector<bool> meeting_positions(const PatternAutomaton& automaton);
    static std::optional<RangeStep> range_step(PathBindingIter& step);
    void expand(uint32_t index);
    // Runs a range step after an edge, and gives take the pieces to push, in the step's order
    template<typename Take>
    void expand_range(int32_t step_index, const PathElement& edge, const Taken& by, Take&& take);
    // a piece of a range step kept as a candidate, and the piece of a candidate after an edge
    Candidate keep(
        const PathBinding& piece,
        size_t step,
        ObjectId value,
        uint32_t order,
        std::vector<uint64_t>& words
    );
    PathBinding
        piece_of(const Candidate& candidate, const std::vector<uint64_t>& words, const PathElement& edge)
            const;
    std::unique_ptr<PathBinding> build(uint32_t index) const;
};
} // namespace GQL
