#pragma once

#include "graph_models/object_id.h"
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
        uint64_t kept = 1
    );

    void begin(Binding& binding) override;

    // set_left_boundary or set_right_boundary must be called before next
    void set_left_boundary(const PathElement& left_boundary) override;
    void set_right_boundary(ObjectId right_boundary) override;
    void reset() override;
    std::unique_ptr<PathBinding> next() override;

    void assign_nulls() override;
    void assign_empty() override;

    void print(std::ostream& os, int indent, bool stats) override;

    // for PatternAutomaton: PatternSearch runs the body itself. Plain: without a restrictor
    bool is_plain() const
    {
        return !restricted;
    }

    uint64_t get_lower() const
    {
        return lower;
    }

    uint64_t get_upper() const
    {
        return upper;
    }

    std::unique_ptr<PathBindingIter> release_child()
    {
        return std::move(child_iter);
    }

private:
    std::unique_ptr<PathBindingIter> child_iter;

    bool pending = false;
    // the elements reached, each with its number of iterations capped at the lower bound, and how
    // many paths went on from it
    std::map<std::pair<PathElement, uint64_t>, uint64_t> reached;
    // with a restrictor and not once, the paths reached instead
    std::set<std::pair<PathBinding, uint64_t>> visited_paths;
    // when distinct, iterations that went on from cur_list, without variables of anonymous elements
    std::set<PathBinding> iterations_from_path;
    std::deque<std::pair<PathBinding, uint64_t>> queue;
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

    // set when a search starts, as a Repetition may be asked for a result before it has a boundary
    bool return_zero_length = false;

    PathElement parent_boundary = PathElement::node(ObjectId(0));

    Binding* parent_binding;

    // Starts the search at parent_boundary
    void start_search();

    // Concatenates an iteration to cur_list; returns the new path if it is a result
    std::unique_ptr<PathBinding> add_iteration(const PathBinding& iteration);
};
