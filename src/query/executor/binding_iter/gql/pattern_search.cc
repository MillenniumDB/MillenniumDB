#include "pattern_search.h"

#include <algorithm>
#include <string>

#include "extend_right.h"
#include "linear_pattern_path.h"
#include "path_filter.h"
#include "query/exceptions.h"
#include "repetition.h"
#include "union_path.h"

namespace GQL {

namespace {
// the scan of one node, with or without conditions on the node
bool is_one_node(const PathBindingIter& iter)
{
    if (auto* filter = dynamic_cast<const PathFilter*>(&iter)) {
        return is_one_node(filter->child());
    }
    auto* linear_pattern = dynamic_cast<const LinearPatternPath*>(&iter);
    return linear_pattern != nullptr && linear_pattern->is_one_node();
}
} // namespace

PatternSearch::PatternSearch(std::unique_ptr<PathBindingIter> tree, bool shortest) :
    shortest(shortest)
{
    // the planner joins the fragments of a path pattern from the left: the leftmost one is the
    // source, and each fragment after it starts where the path on its left ends
    std::vector<std::unique_ptr<PathBindingIter>> fragments;
    while (auto* extend = dynamic_cast<ExtendRight*>(tree.get())) {
        auto [left, right] = extend->release();
        fragments.push_back(std::move(right));
        tree = std::move(left);
    }
    source = std::move(tree);
    one_node_starts = is_one_node(*source);

    first_position = new_position();
    uint32_t position = first_position;
    for (auto it = fragments.rbegin(); it != fragments.rend(); ++it) {
        const Part part = compile(std::move(*it));
        transitions[position].push_back({ part.start });
        position = part.end;
    }
    last_position = position;
}

uint32_t PatternSearch::new_position()
{
    transitions.emplace_back();
    loop_at.push_back(-1);
    return static_cast<uint32_t>(transitions.size() - 1);
}

PatternSearch::Part PatternSearch::compile(std::unique_ptr<PathBindingIter> iter)
{
    if (auto* extend = dynamic_cast<ExtendRight*>(iter.get())) {
        auto [left, right] = extend->release();
        const Part first = compile(std::move(left));
        const Part second = compile(std::move(right));
        transitions[first.end].push_back({ second.start });
        return { first.start, second.end };
    }

    if (auto* path_union = dynamic_cast<UnionPath*>(iter.get())) {
        const uint32_t start = new_position();
        const uint32_t end = new_position();
        for (auto& branch : path_union->release()) {
            const Part part = compile(std::move(branch));
            transitions[start].push_back({ part.start });
            transitions[part.end].push_back({ end });
        }
        return { start, end };
    }

    if (auto* repetition = dynamic_cast<Repetition*>(iter.get()); repetition && repetition->is_plain()) {
        // the body is one step: a quantifier or a union inside it is run by its own iterators
        const auto loop = static_cast<int32_t>(loops.size());
        loops.push_back({
            repetition->get_lower(),
            repetition->get_upper(),
            repetition->get_upper() != UINT64_MAX,
        });
        const auto step = static_cast<int32_t>(steps.size());
        steps.push_back(repetition->release_child());

        const uint32_t start = new_position();
        const uint32_t head = new_position();
        const uint32_t end = new_position();
        loop_at[head] = loop;
        transitions[start].push_back({ head, -1, loop, -1, -1 });
        transitions[head].push_back({ head, step, -1, loop, -1 });
        transitions[head].push_back({ end, -1, -1, -1, loop });
        return { start, end };
    }

    const auto step = static_cast<int32_t>(steps.size());
    steps.push_back(std::move(iter));
    const uint32_t start = new_position();
    const uint32_t end = new_position();
    transitions[start].push_back({ end, step });
    return { start, end };
}

void PatternSearch::begin(Binding& binding)
{
    source->begin(binding);
    for (auto& step : steps) {
        step->begin(binding);
    }
    loaded = false;
    starts.clear();
    next_group = 0;
    clear_search();
}

void PatternSearch::reset()
{
    source->reset();
    loaded = false;
    starts.clear();
    next_group = 0;
    clear_search();
}

void PatternSearch::set_left_boundary(const PathElement&)
{
    throw LogicException("PatternSearch is the whole path pattern: it has no left boundary");
}

void PatternSearch::set_right_boundary(ObjectId)
{
    throw LogicException("PatternSearch is the whole path pattern: it has no right boundary");
}

void PatternSearch::assign_nulls()
{
    source->assign_nulls();
    for (auto& step : steps) {
        step->assign_nulls();
    }
}

void PatternSearch::assign_empty()
{
    source->assign_empty();
    for (auto& step : steps) {
        step->assign_empty();
    }
}

void PatternSearch::load_starts()
{
    std::unordered_map<PathElement, size_t, PathElementHash> group_of;
    while (auto path = source->next()) {
        if (path->elements.empty()) {
            continue;
        }
        auto [it, inserted] = group_of.try_emplace(path->elements.front().element, starts.size());
        if (inserted) {
            starts.emplace_back();
        }
        starts[it->second].push_back(std::move(*path));
    }
}

void PatternSearch::clear_search()
{
    states.clear();
    fifo.clear();
    by_length = {};
    best.clear();
    waiting.clear();
}

void PatternSearch::push_start(PathBinding&& path)
{
    uint64_t length = 0;
    for (auto& bound : path.elements) {
        length += bound.element.is_edge;
    }
    const PathElement end = path.end_element();
    push({ NONE, first_position, 0, length, end, std::move(path) });
}

bool PatternSearch::next_start()
{
    clear_search();
    if (one_node_starts) {
        auto path = source->next();
        if (path == nullptr) {
            return false;
        }
        push_start(std::move(*path));
    } else {
        if (!loaded) {
            load_starts();
            loaded = true;
        }
        if (next_group >= starts.size()) {
            return false;
        }
        for (auto& path : starts[next_group]) {
            push_start(std::move(path));
        }
        starts[next_group++].clear();
    }
    stat_starts++;
    return true;
}

uint64_t PatternSearch::rank_of(uint32_t position, uint64_t count) const
{
    const int32_t loop = loop_at[position];
    if (loop < 0) {
        return 0;
    }
    return loops[loop].bounded ? count : std::min(count, loops[loop].lower);
}

PatternSearch::Key PatternSearch::key_of(uint32_t position, const PathElement& element, uint64_t count) const
{
    const int32_t loop = loop_at[position];
    return { position, element, loop < 0 ? 0 : std::min(count, loops[loop].lower) };
}

// Below the lower bound of its loop the count is part of the state: a path that is too short does
// not rule out a longer one. From the lower bound on, the state with fewer iterations can do all
// that one with more can: with an upper bound it has more iterations left, without one the count
// does not matter.
bool PatternSearch::dominated(uint32_t position, const PathElement& element, uint64_t count) const
{
    auto it = best.find(key_of(position, element, count));
    return it != best.end() && it->second <= rank_of(position, count);
}

void PatternSearch::record(uint32_t position, const PathElement& element, uint64_t count)
{
    const uint64_t rank = rank_of(position, count);
    auto [it, inserted] = best.try_emplace(key_of(position, element, count), rank);
    if (!inserted && rank < it->second) {
        it->second = rank;
    }
}

void PatternSearch::push(State&& state)
{
    // ANY: a state is settled when it is first reached. ANY SHORTEST: when it is taken from the
    // queue, as a shorter path may still reach it
    if (dominated(state.position, state.element, state.count)) {
        return;
    }
    if (!shortest) {
        record(state.position, state.element, state.count);
    } else {
        // A path that waits with no more edges and no higher count will do all that this one
        // can, and no later: without this a busy node would queue a state for every pair of its
        // edges. Only the shortest waiting path is remembered, so some states are still queued
        // twice, and left out when they are taken
        const uint64_t rank = rank_of(state.position, state.count);
        auto [it, inserted] = waiting.try_emplace(
            key_of(state.position, state.element, state.count),
            state.length,
            rank
        );
        if (!inserted) {
            auto& [length, count] = it->second;
            if (length <= state.length && count <= rank) {
                return;
            }
            if (state.length < length || (state.length == length && rank < count)) {
                length = state.length;
                count = rank;
            }
        }
    }
    const auto index = static_cast<uint32_t>(states.size());
    const uint64_t length = state.length;
    states.push_back(std::move(state));
    stat_states++;
    if (shortest) {
        by_length.push({ length, index });
    } else {
        fifo.push_back(index);
    }
}

bool PatternSearch::pop(uint32_t& index)
{
    if (!shortest) {
        if (fifo.empty()) {
            return false;
        }
        index = fifo.front();
        fifo.pop_front();
        return true;
    }
    // in order of length, and of arrival among paths of one length
    while (!by_length.empty()) {
        index = by_length.top().second;
        by_length.pop();
        const State& state = states[index];
        if (dominated(state.position, state.element, state.count)) {
            continue;
        }
        record(state.position, state.element, state.count);
        return true;
    }
    return false;
}

void PatternSearch::expand(uint32_t index)
{
    // push may move the states: nothing of this one is read by reference after it
    const uint32_t position = states[index].position;
    const uint64_t count = states[index].count;
    const uint64_t length = states[index].length;
    const PathElement element = states[index].element;
    stat_expanded++;

    for (const auto& transition : transitions[position]) {
        uint64_t next_count = 0;
        if (transition.iterates >= 0) {
            const Loop& loop = loops[transition.iterates];
            if (loop.bounded && count >= loop.upper) {
                continue;
            }
            next_count = loop.bounded ? count + 1 : std::min(count + 1, loop.lower);
        } else if (transition.exits >= 0 && count < loops[transition.exits].lower) {
            continue;
        }

        if (transition.step < 0) {
            push({ index, transition.to, next_count, length, element, {} });
            continue;
        }

        auto& step = *steps[transition.step];
        stat_step_runs++;
        step.set_left_boundary(element);
        while (auto piece = step.next()) {
            stat_pieces++;
            if (piece->elements.empty()) {
                push({ index, transition.to, next_count, length, element, {} });
                continue;
            }
            // an edge that the piece shares with the path before it is counted once
            uint64_t added = 0;
            for (auto& bound : piece->elements) {
                added += bound.element.is_edge;
            }
            if (element.is_edge && piece->elements.front().element.is_edge) {
                added--;
            }
            const PathElement end = piece->end_element();
            push({ index, transition.to, next_count, length + added, end, std::move(*piece) });
        }
    }
}

std::unique_ptr<PathBinding> PatternSearch::build(uint32_t index) const
{
    std::vector<uint32_t> chain;
    for (uint32_t i = index; i != NONE; i = states[i].parent) {
        chain.push_back(i);
    }
    auto path = std::make_unique<PathBinding>(states[chain.back()].piece);
    for (auto it = chain.rbegin() + 1; it != chain.rend(); ++it) {
        path->concat(states[*it].piece);
    }
    return path;
}

std::unique_ptr<PathBinding> PatternSearch::next()
{
    while (true) {
        uint32_t index;
        if (!pop(index)) {
            if (!next_start()) {
                return nullptr;
            }
            continue;
        }

        // One path for each start and end: a state is kept once for each position and element, so
        // the first path to arrive at the last position is the only one, and for ANY SHORTEST it
        // is a shortest
        const bool is_answer = states[index].position == last_position;
        // a state is expanded whole before its path is returned, so no step is in the middle of
        // its scan when the variables are cleared and the row is written
        expand(index);
        if (is_answer) {
            stat_rows++;
            auto path = build(index);
            // The steps ran in the order of the search and left their last values in the row. The
            // parent sets the variables of the path; those of a branch not taken must be null
            assign_nulls();
            return path;
        }
    }
}

void PatternSearch::print(std::ostream& os, int indent, bool stats)
{
    if (stats) {
        os << std::string(indent, ' ') << "[starts: " << stat_starts << " states: " << stat_states
           << " expanded: " << stat_expanded << " step_runs: " << stat_step_runs << " pieces: " << stat_pieces
           << " rows: " << stat_rows << "]\n";
    }
    os << std::string(indent, ' ') << "PatternSearch(" << (shortest ? "ANY SHORTEST" : "ANY")
       << ", positions: " << transitions.size() << ", steps: " << steps.size() << ")\n";
    source->print(os, indent + 2, stats);
    for (auto& step : steps) {
        step->print(os, indent + 2, stats);
    }
}
} // namespace GQL
