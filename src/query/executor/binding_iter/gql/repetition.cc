#include "repetition.h"

#include <algorithm>
#include <cassert>
#include <map>

Repetition::Repetition(
    std::unique_ptr<PathBindingIter> child_iter,
    uint64_t lower,
    std::optional<uint64_t> upper,
    GQL::PathMode::Restrictor restrictor,
    bool once,
    uint64_t kept
) :
    child_iter(std::move(child_iter)),
    lower(lower),
    // no cap: with a restrictor no edge or no node repeats, and an iteration that adds nothing goes
    // no further; without one, the search goes on from an element only from the first paths that
    // reach it
    upper(upper.value_or(UINT64_MAX)),
    restrictor(restrictor),
    restricted(restrictor != GQL::PathMode::DEFAULT),
    once(restricted && once),
    kept(kept),
    distinct(!restricted && kept > 1 && !once)
{
    // every walk is only asked for under an upper bound: CheckUnboundedRepetition rejects the rest
    assert(restrictor != GQL::PathMode::WALK || upper.has_value());
}

void Repetition::begin(Binding& binding)
{
    parent_binding = &binding;
    child_iter->begin(binding);

    // no search until a boundary is set: one that was left unfinished must not go on
    pending = false;
    queue = {};
    return_zero_length = false;
}

void Repetition::start_search()
{
    pending = false;
    reached.clear();
    visited_paths.clear();
    iterations_from_path.clear();
    queue = {};
    return_zero_length = lower == 0;

    // zero iterations: the path that only has the boundary, without variables
    PathBinding start_list;
    start_list.elements.push_back({ parent_boundary, {} });
    queue.push_back({ start_list, 0 });
    reached[{ parent_boundary, 0 }] = 1;
    visited_paths.insert({ start_list, 0 });
}

// set_left_boundary or set_right_boundary must be called before next
void Repetition::set_left_boundary(const PathElement& left_boundary)
{
    parent_boundary = left_boundary;
    child_iter->set_left_boundary(left_boundary);
    start_search();
}

void Repetition::set_right_boundary(ObjectId right_boundary)
{
    parent_boundary = PathElement::node(right_boundary);
    child_iter->set_right_boundary(right_boundary);
    start_search();
}

void Repetition::reset()
{
    child_iter->reset();
    start_search();
}

std::unique_ptr<PathBinding> Repetition::add_iteration(const PathBinding& iteration)
{
    // Without a path mode (ANY and the other selectors) the search only goes on from the first paths
    // that reach an element: the first, or as many as SHORTEST k or ANY k keep of a pair (kept).
    // Below the lower bound the number of iterations counts too: a path that is too short does not
    // rule out a longer one.
    // A path mode goes on from each path instead, the first time it is reached, if it keeps to it:
    // WALK from every walk.
    const uint64_t repetitions = cur_repetitions + 1;
    if (!restricted) {
        auto& paths = reached[{ iteration.end_element(), std::min(repetitions, lower) }];
        if (paths == kept) {
            return nullptr;
        }
        // Each iteration adds as many edges (PatternRoute::by_element), so the two ways in which
        // the body can match one path are two ways of matching one iteration from one path: the
        // path is one of the k that go on from the element, not two
        if (distinct && !iterations_from_path.insert(iteration.without_internal_vars()).second) {
            return nullptr;
        }
        paths++;
    }

    // No edge occurs twice on cur_list, so TRAIL only tests the edges that the iteration adds, and
    // before the new path is built
    const bool trail = restrictor == GQL::PathMode::TRAIL;
    if (trail && cur_list.repeats_edge_with(iteration)) {
        return nullptr;
    }

    auto path = cur_list.joined(iteration);

    if (restricted) {
        if (!trail && path->breaks(restrictor)) {
            return nullptr;
        }
        if (once) {
            // past the lower bound, an iteration that adds nothing gives the same paths again
            const bool same = path->elements.size() == cur_list.elements.size()
                           && path->without_internal_vars() == cur_list.without_internal_vars();
            if (same && cur_repetitions >= lower) {
                return nullptr;
            }
        } else {
            // unions, nested quantifiers and iterations without edges can reach a path more than once
            auto key = std::make_pair(path->without_internal_vars(), std::min(repetitions, lower));
            if (!visited_paths.insert(std::move(key)).second) {
                return nullptr;
            }
        }
    }

    if (repetitions < upper) {
        queue.push_back({ *path, repetitions });
    }
    if (lower <= repetitions && repetitions <= upper) {
        return path;
    }
    return nullptr;
}

std::unique_ptr<PathBinding> Repetition::next()
{
    if (return_zero_length) {
        return_zero_length = false;
        child_iter->assign_empty();
        return std::make_unique<PathBinding>(queue.front().first);
    }

    // if a node did not visit all its neighbors in the previous call, it continues the visitation
    while (pending) {
        auto child_list = child_iter->next();

        if (child_list == nullptr) {
            break;
        }

        if (auto path = add_iteration(*child_list)) {
            return path;
        }
    }
    pending = false;

    while (!queue.empty()) {
        // with once, the newest path goes on first, so the queue holds a few paths per iteration
        auto& [list, repetitions] = once ? queue.back() : queue.front();
        cur_list = std::move(list);
        cur_repetitions = repetitions;
        if (once) {
            queue.pop_back();
        } else {
            queue.pop_front();
        }
        iterations_from_path.clear();

        child_iter->set_left_boundary(cur_list.end_element());

        while (true) {
            auto child_list = child_iter->next();
            if (child_list == nullptr) {
                break;
            }

            if (auto path = add_iteration(*child_list)) {
                pending = true;
                return path;
            }
        }
    }

    return nullptr;
}

void Repetition::assign_nulls()
{
    child_iter->assign_nulls();
}

void Repetition::assign_empty()
{
    child_iter->assign_empty();
}

void Repetition::print(std::ostream& os, int indent, bool stats)
{
    os << std::string(indent, ' ') << "Repetition(lower:" << lower << ", upper:" << upper;
    const char* name = restrictor == GQL::PathMode::TRAIL   ? ", trail"
                     : restrictor == GQL::PathMode::ACYCLIC ? ", acyclic"
                     : restrictor == GQL::PathMode::SIMPLE  ? ", simple"
                                                            : "";
    os << name << (once ? ", once" : "");
    if (!restricted && kept != 1) {
        os << ", kept: " << kept << (distinct ? ", distinct" : "");
    }
    os << ")\n";
    child_iter->print(os, indent + 2, stats);
}
