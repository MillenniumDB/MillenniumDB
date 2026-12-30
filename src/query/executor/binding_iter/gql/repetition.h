#pragma once

#include "graph_models/object_id.h"
#include "query/executor/binding_iter/gql/kept_paths.h"
#include "query/executor/binding_iter/gql/path_binding_iter.h"
#include "query/parser/op/gql/graph_pattern/path_mode.h"
#include "query/var_id.h"
#include <deque>
#include <map>
#include <memory>
#include <set>

class Repetition : public PathBindingIter {
public:
    Repetition(
        std::unique_ptr<PathBindingIter> child_iter,
        uint64_t lower,
        std::optional<uint64_t> upper,
        GQL::PathMode::Restrictor restrictor = GQL::PathMode::DEFAULT,
        bool once = false,
        uint64_t kept = 1,
        bool fewest_edges = false
    );

    void begin(Binding& binding) override;

    // set_left_boundary or set_right_boundary must be called before next
    void set_left_boundary(const PathElement& left_boundary) override;
    void set_right_boundary(ObjectId right_boundary) override;
    void reset() override;
    std::unique_ptr<PathBinding> next() override;

    void assign_nulls() override;
    void assign_empty() override;

    void start_onto(GrowingPath& path) override;
    bool next_onto(GrowingPath& path) override;

    void print(std::ostream& os, int indent, bool stats) override;

private:
    std::unique_ptr<PathBindingIter> child_iter;

    bool pending = false;
    // how many paths to an element go on, and how many elements the last of them has
    struct Reached {
        uint64_t paths = 0;
        uint64_t size = 0;
    };
    // the elements reached, each with its number of iterations capped at the lower bound
    std::map<std::pair<PathElement, uint64_t>, Reached> reached;
    // with a restrictor and not once, the paths reached instead
    std::set<std::pair<PathBinding, uint64_t>> visited_paths;
    // when distinct, iterations that went on from cur_list, without variables of anonymous elements
    std::set<PathBinding> iterations_from_path;
    // the paths to go on from, each with its number of iterations. With shortest_first they are
    // under their number of elements, and else all under 0
    std::map<uint64_t, std::deque<std::pair<PathBinding, uint64_t>>> queue;
    uint64_t cur_repetitions = 0;
    PathBinding cur_list;

    uint64_t lower;
    uint64_t upper;

    // WALK, TRAIL, ACYCLIC or SIMPLE: every path that keeps it, which for WALK is every walk.
    // DEFAULT: the first paths that reach each element, as many as kept
    const GQL::PathMode::Restrictor restrictor;
    const bool restricted;
    // a restrictor over a body without unions or quantifiers, which reaches each path once:
    // no set of paths, and the newest path goes on first, so the queue stays short
    const bool once;
    // Without a restrictor, how many of the paths that reach an element go on from it: 1, or k for
    // SHORTEST k and ANY k (PatternRoute::by_element). The search reaches an element with ever more
    // iterations, so these are the paths with the fewest
    const uint64_t kept;
    // Without a restrictor, k paths kept and a body with a union or a quantifier: the body can
    // match one path in two ways, as an edge with two labels matches both branches of a union.
    // GPML counts the path once (PathsPerPair), so the second way does not take one of the k
    const bool distinct;
    // Without a restrictor, under ANY SHORTEST and SHORTEST 1: a path that reaches an element with
    // fewer edges than those before it goes on too. The first path to reach an element has the
    // fewest iterations, and an iteration can add more edges than another
    const bool fewest_edges;
    // With fewest_edges and no upper bound: the shortest path goes on first, so only one goes on
    // from each element. Under an upper bound the paths go on in the order of their iterations, and
    // the longer ones too: they may have more iterations left than a shorter one
    const bool shortest_first;

    // set when a search starts, as a Repetition may be asked for a result before it has a boundary
    bool return_zero_length = false;

    PathElement parent_boundary = PathElement::node(ObjectId(0));

    Binding* parent_binding;

    // Starts the search at parent_boundary
    void start_search();

    // Concatenates an iteration to cur_list; returns the new path if it is a result
    std::unique_ptr<PathBinding> add_iteration(const PathBinding& iteration);

    // With once, next_onto lists the paths that next does, in its order: those that add an iteration
    // to a path, and then what goes on from each of these, the newest first. Of the paths that go on
    // it keeps the iterations alone, by level: a level is a path, which has one iteration more than
    // that of the level below, and the iterations that can follow it
    struct Level {
        explicit Level(GrowingPath::Mark&& path) :
            path(std::move(path))
        { }

        GrowingPath::Mark path;
        // the iterations, if they are kept; else those read so far that a path goes on from
        const KeptPaths::Paths* kept = nullptr;
        KeptPaths::Paths read;
        // how many of them were returned, and then how many are left to go on from
        size_t next = 0;
        bool all_returned = false;
        // whether the path has the iteration that was tried last
        bool extended = false;
    };
    std::vector<Level> levels;

    // The path goes on: a level for the iterations that can follow it
    void add_level(const GrowingPath& path);

    // whether what the body lists depends on the element it starts at alone, and what it lists
    bool keeps_iterations = false;
    KeptPaths kept_iterations;

    // Puts an iteration at the end of the path of the last level; false if that is not a new path
    bool extend(GrowingPath& path, const PathBinding& iteration) const;
};
