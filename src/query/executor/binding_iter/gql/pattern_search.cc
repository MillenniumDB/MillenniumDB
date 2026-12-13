#include "pattern_search.h"

#include <algorithm>
#include <string>

#include "linear_pattern_path.h"
#include "path_filter.h"
#include "query/exceptions.h"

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

PatternSearch::PatternSearch(
    std::unique_ptr<PathBindingIter> source,
    PatternAutomaton automaton,
    bool shortest,
    std::optional<PatternEnds> ends
) :
    source(std::move(source)),
    one_node_starts(is_one_node(*this->source)),
    automaton(std::move(automaton)),
    shortest(shortest),
    ends(std::move(ends))
{ }

void PatternSearch::begin(Binding& binding)
{
    parent_binding = &binding;
    load_ends();
    source->begin(binding);
    for (auto& step : automaton.steps) {
        step->begin(binding);
    }
    loaded = false;
    starts.clear();
    next_group = 0;
    clear_search();
}

void PatternSearch::reset()
{
    if (ends && ends->scan == nullptr) {
        load_ends();
    }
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
    for (auto& step : automaton.steps) {
        step->assign_nulls();
    }
}

void PatternSearch::assign_empty()
{
    source->assign_empty();
    for (auto& step : automaton.steps) {
        step->assign_empty();
    }
}

void PatternSearch::load_ends()
{
    end_ids.clear();
    ends_known = false;
    if (!ends) {
        return;
    }
    if (ends->scan == nullptr) {
        end_ids.insert((*parent_binding)[ends->var].id);
        ends_known = true;
        return;
    }
    ends->scan->begin(*parent_binding);
    while (ends->scan->next()) {
        if (end_ids.size() == MAX_ENDS) {
            end_ids.clear();
            ends->scan->assign_nulls();
            return;
        }
        end_ids.insert((*parent_binding)[ends->var].id);
    }
    ends->scan->assign_nulls();
    ends_known = true;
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
    if (states.size() * 64 < seen.bucket_count()) {
        for (const auto& state : states) {
            seen.erase(key_of(state.position, state.element, state.count));
        }
    } else {
        seen.clear();
    }
    states.clear();
    fifo.clear();
    by_length = {};
    ends_answered = 0;
}

void PatternSearch::push_start(PathBinding&& path)
{
    uint64_t length = 0;
    for (auto& bound : path.elements) {
        length += bound.element.is_edge;
    }
    const PathElement end = path.end_element();
    push({ NONE, automaton.first_position, 0, length, end, std::move(path) });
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
    const int32_t loop = automaton.loop_at[position];
    if (loop < 0) {
        return 0;
    }
    const auto& bounds = automaton.loops[loop];
    return bounds.bounded ? count : std::min(count, bounds.lower);
}

PatternSearch::Key PatternSearch::key_of(uint32_t position, const PathElement& element, uint64_t count) const
{
    const int32_t loop = automaton.loop_at[position];
    return { position, element, loop < 0 ? 0 : std::min(count, automaton.loops[loop].lower) };
}

// Below the lower bound of its loop the count is part of the state: a path that is too short does
// not rule out a longer one. From the lower bound on, the state with fewer iterations can do all
// that one with more can: with an upper bound it has more iterations left, without one the count
// does not matter.
PatternSearch::Seen& PatternSearch::seen_of(const State& state)
{
    return seen[key_of(state.position, state.element, state.count)];
}

void PatternSearch::push(State&& state)
{
    // ANY: a state is settled when it is first reached. ANY SHORTEST: when it is taken from the
    // queue, as a shorter path may still reach it
    const uint64_t rank = rank_of(state.position, state.count);
    Seen& entry = seen_of(state);
    if (entry.settled <= rank) {
        return;
    }
    if (!shortest) {
        entry.settled = rank;
    } else {
        // A path that waits with no more edges and no higher count will do all that this one
        // can, and no later: without this a busy node would queue a state for every pair of its
        // edges. Only the shortest waiting path is remembered, so some states are still queued
        // twice, and left out when they are taken
        if (entry.waiting_length <= state.length && entry.waiting_count <= rank) {
            return;
        }
        if (state.length < entry.waiting_length
            || (state.length == entry.waiting_length && rank < entry.waiting_count))
        {
            entry.waiting_length = state.length;
            entry.waiting_count = rank;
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
        const uint64_t rank = rank_of(state.position, state.count);
        Seen& entry = seen_of(state);
        if (entry.settled <= rank) {
            continue;
        }
        entry.settled = rank;
        return true;
    }
    return false;
}

std::vector<bool> PatternSearch::meeting_positions(const PatternAutomaton& automaton)
{
    std::vector<uint32_t> arrivals(automaton.transitions.size(), 0);
    for (const auto& transitions : automaton.transitions) {
        for (const auto& transition : transitions) {
            arrivals[transition.to]++;
            // Between the bounds of a loop an element keeps a state for each lower count that
            // arrives later, and each of them leaves the loop: they meet at its end
            if (transition.exits >= 0) {
                const auto& loop = automaton.loops[transition.exits];
                if (loop.bounded && loop.lower < loop.upper) {
                    arrivals[transition.to]++;
                }
            }
        }
    }
    std::vector<bool> meets;
    for (const auto count : arrivals) {
        meets.push_back(count > 1);
    }
    return meets;
}

void PatternSearch::expand(uint32_t index)
{
    // push may move the states: nothing of this one is read by reference after it
    const uint64_t length = states[index].length;
    const PathElement element = states[index].element;
    stat_expanded++;

    // An empty transition is gone through at once, with no state of its own: the element and the
    // length do not change on it. Where paths meet, and at the end, it still reaches a state
    through.clear();
    through.push_back({ states[index].position, states[index].count });
    for (size_t i = 0; i < through.size(); i++) {
        const auto [position, count] = through[i];
        for (const auto& transition : automaton.transitions[position]) {
            uint64_t next_count = 0;
            if (transition.iterates >= 0) {
                const auto& loop = automaton.loops[transition.iterates];
                if (loop.bounded && count >= loop.upper) {
                    continue;
                }
                next_count = loop.bounded ? count + 1 : std::min(count + 1, loop.lower);
            } else if (transition.exits >= 0 && count < automaton.loops[transition.exits].lower) {
                continue;
            }

            if (transition.step < 0) {
                if (meets[transition.to] || transition.to == automaton.last_position) {
                    push({ index, transition.to, next_count, length, element, {} });
                } else {
                    through.push_back({ transition.to, next_count });
                }
                continue;
            }

            auto& step = *automaton.steps[transition.step];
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
}

std::unique_ptr<PathBinding> PatternSearch::build(uint32_t index) const
{
    std::vector<uint32_t> chain;
    size_t size = 0;
    for (uint32_t i = index; i != NONE; i = states[i].parent) {
        chain.push_back(i);
        size += states[i].piece.elements.size();
    }
    auto path = std::make_unique<PathBinding>();
    path->elements.reserve(size);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        path->concat(states[*it].piece);
    }
    return path;
}

std::unique_ptr<PathBinding> PatternSearch::next()
{
    // no node can end a match
    if (ends_known && end_ids.empty()) {
        return nullptr;
    }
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
        const bool is_answer = states[index].position == automaton.last_position;
        // a state is expanded whole before its path is returned, so no step is in the middle of
        // its scan when the variables are cleared and the row is written
        expand(index);
        if (is_answer) {
            stat_rows++;
            auto path = build(index);
            // The steps ran in the order of the search and left their last values in the row. The
            // parent sets the variables of the path; those of a branch not taken must be null
            assign_nulls();
            // A start answers each end once: once it has answered every node that can end a match,
            // the rest of its search can return nothing. A path that ends with an edge, under
            // MATCH COLLAPSE, answers none of them
            const PathElement& end = states[index].element;
            if (ends_known && !end.is_edge && end_ids.count(end.id.id) && ++ends_answered == end_ids.size()) {
                fifo.clear();
                by_length = {};
                stat_stopped++;
            }
            return path;
        }
    }
}

void PatternSearch::print(std::ostream& os, int indent, bool stats)
{
    if (stats) {
        os << std::string(indent, ' ') << "[starts: " << stat_starts << " states: " << stat_states
           << " expanded: " << stat_expanded << " step_runs: " << stat_step_runs << " pieces: " << stat_pieces
           << " rows: " << stat_rows << " stopped: " << stat_stopped << "]\n";
    }
    os << std::string(indent, ' ') << "PatternSearch(" << (shortest ? "ANY SHORTEST" : "ANY");
    if (ends) {
        os << ", ends: " << ends->var << (ends->scan ? "" : ", bound before");
    }
    os << ")\n";
    if (ends && ends->scan) {
        ends->scan->print(os, indent + 2, stats);
    }
    source->print(os, indent + 2, stats);
    automaton.print(os, indent + 2, stats);
}
} // namespace GQL
