#include "pattern_search.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <set>
#include <string>
#include <utility>

#include "graph_models/common/datatypes/datetime.h"
#include "graph_models/gql/comparisons.h"
#include "graph_models/gql/conversions.h"
#include "linear_pattern_path.h"
#include "macros/likely.h"
#include "path_filter.h"
#include "query/exceptions.h"
#include "query/executor/binding_iter/binding_expr/binding_expr_term.h"
#include "query/executor/binding_iter/binding_expr/binding_expr_var.h"
#include "query/executor/binding_iter/binding_expr/gql_binding_exprs.h"

namespace GQL {

namespace {
// The variables that a condition reads, for the expressions that a range step is judged by. Any
// other expression throws, and its step is not a range step
class VarsRead : public BindingExprVisitor {
public:
    std::set<VarId> vars;

    void visit(BindingExprVar& expr) override
    {
        vars.insert(expr.var);
    }

    void visit(BindingExprTerm&) override { }

    void visit(BindingExprAnd& expr) override
    {
        for (auto& child : expr.and_list) {
            child->accept_visitor(*this);
        }
    }

    void visit(BindingExprOr& expr) override
    {
        for (auto& child : expr.or_list) {
            child->accept_visitor(*this);
        }
    }

    void visit(BindingExprNot& expr) override
    {
        expr.expr->accept_visitor(*this);
    }

    void visit(BindingExprAbs& expr) override
    {
        expr.expr->accept_visitor(*this);
    }

    void visit(BindingExprHasNodeLabel& expr) override
    {
        vars.insert(expr.node_id);
    }

    void visit(BindingExprHasEdgeLabel& expr) override
    {
        vars.insert(expr.edge_id);
    }

    void visit(BindingExprXor& expr) override
    {
        both(expr);
    }
    void visit(BindingExprIs& expr) override
    {
        both(expr);
    }
    void visit(BindingExprEquals& expr) override
    {
        both(expr);
    }
    void visit(BindingExprNotEquals& expr) override
    {
        both(expr);
    }
    void visit(BindingExprLess& expr) override
    {
        both(expr);
    }
    void visit(BindingExprLessOrEquals& expr) override
    {
        both(expr);
    }
    void visit(BindingExprGreater& expr) override
    {
        both(expr);
    }
    void visit(BindingExprGreaterOrEquals& expr) override
    {
        both(expr);
    }
    void visit(BindingExprAddition& expr) override
    {
        both(expr);
    }
    void visit(BindingExprSubtraction& expr) override
    {
        both(expr);
    }
    void visit(BindingExprMultiplication& expr) override
    {
        both(expr);
    }
    void visit(BindingExprDivision& expr) override
    {
        both(expr);
    }
    void visit(BindingExprModulo& expr) override
    {
        both(expr);
    }

private:
    template<typename Binary>
    void both(Binary& expr)
    {
        expr.lhs->accept_visitor(*this);
        expr.rhs->accept_visitor(*this);
    }
};

// A node with fewer candidates than this is read again for each edge into it. Reading a node once
// and sorting it pays from four candidates on; below, it saves little and keeps the candidates in
// memory for the rest of the search
constexpr size_t RANGE_MIN = 4;

// what a variable of a range step belongs to
enum Side {
    OWN = 1, // the edge that the step follows: its first node, the edge and its direction
    REST = 2, // the rest of the step
    OUTSIDE = 4, // neither: bound before the pattern, or at the start of the search
};

// The kind of a value that a range step can sort, or 0. Values of one kind compare as the operators
// compare them, in one order and without an error: integers; floats but NaN; dates, times or
// datetimes, where a datetimestamp is a datetime, with a time zone or without one. A value that
// keeps its year alone compares by its year, which no value of full precision has
uint64_t range_kind(ObjectId value)
{
    const uint64_t sub_type = value.get_sub_type();
    switch (sub_type) {
    case ObjectId::MASK_INT:
        return sub_type;
    case ObjectId::MASK_FLOAT:
        return std::isnan(Conversions::unpack_float(value)) ? 0 : sub_type;
    case ObjectId::MASK_DT_DATE:
    case ObjectId::MASK_DT_TIME:
    case ObjectId::MASK_DT_DATETIME:
    case ObjectId::MASK_DT_DATETIMESTAMP: {
        const DateTime date(value);
        const uint64_t date_kind = sub_type == ObjectId::MASK_DT_DATETIMESTAMP ? ObjectId::MASK_DT_DATETIME
                                                                               : sub_type;
        return date_kind | (date.has_tz() ? 1 : 0);
    }
    default:
        return 0;
    }
}

// The kind of a node whose values are integers and floats, which no one value has. The operators
// compare an integer with a float as two floats (Conversions::calculate_optype), which is exact for
// an integer within FLOAT_EXACT of zero: such integers and floats compare as their values do, in one
// order. A node with an integer beyond that is not of this kind, nor ranged: two of its integers
// could equal one float and not each other, and no order would give the operators' answers
constexpr uint64_t INTS_AND_FLOATS = 2;
constexpr int64_t FLOAT_EXACT = int64_t { 1 } << 24;

bool is_number(uint64_t kind)
{
    return kind == ObjectId::MASK_INT || kind == ObjectId::MASK_FLOAT || kind == INTS_AND_FLOATS;
}

// Whether a value compares with a float as its own value does: any value but an integer beyond FLOAT_EXACT
bool exact_as_float(ObjectId value)
{
    if (value.get_sub_type() != ObjectId::MASK_INT) {
        return true;
    }
    const int64_t i = Conversions::unpack_int(value);
    return -FLOAT_EXACT <= i && i <= FLOAT_EXACT;
}

// The kind of the values read so far (UINT64_MAX before the first) with one more of value_kind: the
// same kind, integers and floats, or else 0
uint64_t joined_kind(uint64_t kind, uint64_t value_kind)
{
    if (kind == UINT64_MAX || kind == value_kind) {
        return value_kind;
    }
    return is_number(kind) && is_number(value_kind) ? INTS_AND_FLOATS : 0;
}

// Whether a value of own_kind compares with the values of kind as their order says: of the same
// kind, or a number with numbers, which the comparison converts in an order-keeping way
bool ranks_with(uint64_t own_kind, uint64_t kind)
{
    return own_kind != 0 && (own_kind == kind || (is_number(own_kind) && is_number(kind)));
}

// Whether the value of an edge compares with the values of a node of kind as their order says. At a
// node of integers and floats an integer beyond FLOAT_EXACT does not: it compares with the node's
// integers as itself and with its floats as the float it rounds to, so it can be above an integer and
// not above a float of the same value
bool ranks_at(ObjectId own, uint64_t kind)
{
    return ranks_with(range_kind(own), kind) && (kind != INTS_AND_FLOATS || exact_as_float(own));
}
} // namespace

PatternSearch::PatternSearch(
    std::unique_ptr<PathBindingIter> source,
    bool one_node_starts,
    PatternAutomaton automaton,
    Selection selection,
    std::optional<PatternEnds> ends
) :
    source(std::move(source)),
    one_node_starts(one_node_starts),
    automaton(std::move(automaton)),
    shortest(selection.kind != Selection::ANY),
    all_shortest(selection.kind == Selection::ALL_SHORTEST),
    kept_lengths(all_shortest ? selection.groups : 1),
    seen(0, SeenHash { this }, SeenEqual { this }),
    ends(std::move(ends))
{
    for (auto& step : this->automaton.steps) {
        range_steps.push_back(range_step(*step));
    }
    last_layout.assign(this->automaton.steps.size() + 1, NONE);
}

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
    candidates.clear();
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
    candidates.clear();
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
        for (uint32_t i = 0; i < states.size(); i++) {
            Key key = key_of_state(i);
            seen.erase(key);
            if (kept_lengths != 1) {
                key.length = 0;
                lengths_settled.erase(key);
            }
        }
    } else {
        seen.clear();
        lengths_settled.clear();
    }
    states.clear();
    ways.clear();
    groups.clear();
    piece_words.clear();
    fifo.clear();
    by_length = {};
    ends_answered = 0;
    ends_reached = 0;
    ends_length = 0;
    ends_found.clear();
    next_end = 0;
    chain.clear();
    taken.clear();
}

void PatternSearch::push_start(PathBinding&& path)
{
    uint64_t length = 0;
    for (auto& bound : path.elements) {
        length += bound.element.is_edge;
    }
    push({ NONE, automaton.first_position, 0, length, path.end_element() }, &path, automaton.steps.size());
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

PatternSearch::Key
    PatternSearch::key_of(uint32_t position, const PathElement& element, uint64_t count, uint64_t edges) const
{
    const int32_t loop = automaton.loop_at[position];
    // Under SHORTEST k GROUP a state is expanded once for each of its k least numbers of edges (see
    // push_way), unless k is 1, as it is for ALL SHORTEST
    const uint64_t of_length = kept_lengths != 1 ? edges : 0;
    // Under ALL SHORTEST each count of a bounded loop is a state of its own (see push_way)
    if (all_shortest && loop >= 0 && automaton.loops[loop].bounded) {
        return { position, element, count, of_length };
    }
    return { position, element, loop < 0 ? 0 : std::min(count, automaton.loops[loop].lower), of_length };
}

uint32_t PatternSearch::layout_of(const PathBinding& piece, size_t step)
{
    const auto extras = [](const PathElement& element) {
        return !element.direction.is_null() || !element.from.is_null() || !element.to.is_null();
    };
    const auto fits = [&](const Layout& layout) {
        if (layout.elements.size() != piece.elements.size()) {
            return false;
        }
        for (size_t i = 0; i < piece.elements.size(); i++) {
            const auto& [element, vars] = piece.elements[i];
            const ElementLayout& of_element = layout.elements[i];
            if (of_element.is_edge != element.is_edge || of_element.extras != extras(element)
                || of_element.vars != vars)
            {
                return false;
            }
        }
        return true;
    };
    // most pieces of a step have the layout of the one before, and a pattern has few layouts
    uint32_t& last = last_layout[step];
    if (last != NONE && fits(layouts[last])) {
        return last;
    }
    for (uint32_t i = 0; i < layouts.size(); i++) {
        if (fits(layouts[i])) {
            return last = i;
        }
    }
    Layout layout { {}, 0, 0 };
    for (const auto& [element, vars] : piece.elements) {
        layout.last = layout.words;
        layout.elements.push_back({ element.is_edge, extras(element), vars });
        layout.words += extras(element) ? 4 : 1;
    }
    layouts.push_back(std::move(layout));
    return last = static_cast<uint32_t>(layouts.size() - 1);
}

PathElement PatternSearch::element_at(uint64_t word, const ElementLayout& layout) const
{
    return element_in(piece_words, word, layout);
}

PathElement
    PatternSearch::element_in(const std::vector<uint64_t>& words, uint64_t word, const ElementLayout& layout)
{
    PathElement element { ObjectId(words[word]) };
    element.is_edge = layout.is_edge;
    if (layout.extras) {
        element.direction = ObjectId(words[word + 1]);
        element.from = ObjectId(words[word + 2]);
        element.to = ObjectId(words[word + 3]);
    }
    return element;
}

void PatternSearch::append_element(std::vector<uint64_t>& words, const PathElement& element, bool extras)
{
    words.push_back(element.id.id);
    if (extras) {
        words.push_back(element.direction.id);
        words.push_back(element.from.id);
        words.push_back(element.to.id);
    }
}

PathElement PatternSearch::element_of(uint32_t index) const
{
    const State& state = states[index];
    const Layout& layout = layouts[state.layout & ~ADDED_NOTHING];
    const ElementLayout& last = layout.elements.back();
    // a node is known by its id
    if (!last.extras) {
        PathElement element { ObjectId(state.end) };
        element.is_edge = last.is_edge;
        return element;
    }
    return element_at(state.piece + layout.last, last);
}

PatternSearch::Key PatternSearch::key_of_state(uint32_t index) const
{
    const State& state = states[index];
    return key_of(state.position, element_of(index), state.count, state.length);
}

// Below the lower bound of its loop the count is part of the state: a path that is too short does
// not rule out a longer one. From the lower bound on, the state with fewer iterations can do all
// that one with more can: with an upper bound it has more iterations left, without one the count
// does not matter.
uint32_t PatternSearch::push(const Arrival& arrival, const PathBinding* piece, size_t step)
{
    if (all_shortest) {
        return push_way(arrival, piece, step);
    }
    // ANY: a state is settled when it is first reached. ANY SHORTEST: when it is taken from the
    // queue, as a shorter path may still reach it
    const uint64_t rank = rank_of(arrival.position, arrival.count);
    const Key key = key_of(arrival.position, arrival.element, arrival.count, arrival.length);
    const auto found = seen.find(key);
    Seen* entry = found == seen.end() ? nullptr : &found->second;
    if (entry != nullptr && entry->settled <= rank) {
        return NONE;
    }
    // A path that waits with no more edges and no higher count will do all that this one can, and
    // no later: without this a busy node would queue a state for every pair of its edges. Only the
    // shortest waiting path is remembered, so some states are still queued twice, and left out
    // when they are taken
    if (shortest && entry != nullptr && entry->waiting_length <= arrival.length
        && entry->waiting_count <= rank)
    {
        return NONE;
    }
    const uint32_t index = add_state(arrival, piece, step, hash_of(key));
    const uint64_t length = arrival.length;
    if (entry == nullptr) {
        // the first state of its key, by which the table keeps the key
        entry = &seen.try_emplace(index).first->second;
    }
    if (!shortest) {
        entry->settled = rank;
    } else if (length < entry->waiting_length
               || (length == entry->waiting_length && rank < entry->waiting_count))
    {
        entry->waiting_length = length;
        entry->waiting_count = rank;
    }
    if (shortest) {
        by_length.push({ length, index });
    } else {
        fifo.push_back(index);
    }
    return index;
}

// ALL SHORTEST: the paths of a state with more iterations are not those of one with fewer, so with
// an upper bound each count is a state of its own (see key_of), and a path is left out only when the
// state was reached with fewer edges.
//
// SHORTEST k GROUP, unless k is 1: each number of edges with which a state is reached has an entry of
// its own, and a path is left out once the state was expanded with k smaller numbers (see
// settle_length). Until then every number of edges is queued: those beyond the k least are left out
// when they are taken from the queue, as the smaller ones are expanded first
uint32_t PatternSearch::push_way(const Arrival& arrival, const PathBinding* piece, size_t step)
{
    const Key key = key_of(arrival.position, arrival.element, arrival.count, arrival.length);
    const auto found = seen.find(key);
    Seen* entry = found == seen.end() ? nullptr : &found->second;
    if ((entry != nullptr && entry->waiting_length < arrival.length) || past_ends(arrival.length)) {
        return NONE;
    }
    if (kept_lengths != 1 && entry == nullptr && lengths_settled_of(key) >= kept_lengths) {
        return NONE;
    }
    const uint32_t index = add_state(arrival, piece, step, hash_of(key));
    const uint64_t length = arrival.length;
    ways.emplace_back();
    if (entry != nullptr && entry->waiting_length == length) {
        // another way in with the least edges, listed after the first, which is queued
        const uint32_t first = found->first;
        ways[index].next = ways[first].next;
        ways[first].next = index;
        stat_ways++;
        return index;
    }
    if (entry != nullptr) {
        // a shorter way in, to a state that was not expanded yet, as the queue gives the states in
        // the order of their edges: the ways before it are of no shortest path
        assert(entry->settled == UINT64_MAX);
        seen.erase(found);
    } else if (kept_lengths == 1 && arrival.position == automaton.last_position && ends_known
               && !arrival.element.is_edge && end_ids.count(arrival.element.id.id))
    {
        ends_reached++;
        ends_length = std::max(ends_length, length);
    }
    seen.try_emplace(index).first->second.waiting_length = length;
    by_length.push({ length, index });
    return index;
}

uint32_t
    PatternSearch::add_state(const Arrival& arrival, const PathBinding* piece, size_t step, uint32_t hash)
{
    const uint64_t end = arrival.element.id.id;
    State state { arrival.parent, arrival.position, 0, hash, 0, end, arrival.count, arrival.length };
    if (piece == nullptr || piece->elements.empty()) {
        // a start has a piece: its path from the source
        const State& parent = states[arrival.parent];
        state.layout = parent.layout | ADDED_NOTHING;
        state.piece = parent.piece;
    } else {
        state.layout = layout_of(*piece, step);
        state.piece = piece_words.size();
        const Layout& layout = layouts[state.layout];
        for (size_t i = 0; i < piece->elements.size(); i++) {
            append_element(piece_words, piece->elements[i].element, layout.elements[i].extras);
        }
    }
    const auto index = static_cast<uint32_t>(states.size());
    states.push_back(state);
    stat_states++;
    return index;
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
    if (all_shortest) {
        return pop_way(index);
    }
    // in order of length, and of arrival among paths of one length
    while (!by_length.empty()) {
        index = by_length.top().second;
        by_length.pop();
        const State& state = states[index];
        const uint64_t rank = rank_of(state.position, state.count);
        Seen& entry = seen.find(key_of_state(index))->second;
        if (entry.settled <= rank) {
            continue;
        }
        entry.settled = rank;
        return true;
    }
    return false;
}

bool PatternSearch::pop_way(uint32_t& index)
{
    while (!by_length.empty()) {
        index = by_length.top().second;
        by_length.pop();
        // a shorter way in came after this one was queued
        const Key key = key_of_state(index);
        const auto found = seen.find(key);
        if (found->first != index) {
            continue;
        }
        if (kept_lengths != 1 && !settle_length(index, key)) {
            continue;
        }
        found->second.settled = 0;
        return true;
    }
    return false;
}

uint32_t PatternSearch::lengths_settled_of(Key key) const
{
    key.length = 0;
    const auto found = lengths_settled.find(key);
    return found == lengths_settled.end() ? 0 : found->second;
}

// The queue gives the states in the order of their edges, so the numbers of edges of a state that are
// expanded before this one are all its numbers below this one's: if they are k, this one is not
// among its k least
bool PatternSearch::settle_length(uint32_t index, Key key)
{
    key.length = 0;
    uint32_t& settled = lengths_settled[key];
    if (settled >= kept_lengths) {
        return false;
    }
    if (++settled > 1) {
        stat_later_lengths++;
    }
    const State& state = states[index];
    if (settled == kept_lengths && state.position == automaton.last_position && ends_known
        && !key.element.is_edge && end_ids.count(key.element.id.id))
    {
        ends_reached++;
        ends_length = std::max(ends_length, state.length);
    }
    return true;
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

std::optional<PatternSearch::RangeStep> PatternSearch::range_step(PathBindingIter& step)
{
    auto* filter = dynamic_cast<PathFilter*>(&step);
    if (filter == nullptr) {
        return std::nullopt;
    }
    auto* linear_pattern = dynamic_cast<LinearPatternPath*>(&filter->child());
    if (linear_pattern == nullptr || !linear_pattern->starts_with_edge()) {
        return std::nullopt;
    }
    const auto& vars = linear_pattern->get_vars();
    const std::set<VarId> own(vars.begin(), vars.begin() + 3);
    const std::set<VarId> rest(vars.begin() + 3, vars.end());
    // a variable twice in the pattern would tie the edge to the rest
    if (own.size() + rest.size() != vars.size() || std::any_of(own.begin(), own.end(), [&](VarId var) {
            return rest.count(var) > 0;
        }))
    {
        return std::nullopt;
    }
    // the sides that an expression reads, or none if it is not one that a range step is judged by
    auto sides_of = [&](BindingExpr& expr) -> std::optional<int> {
        VarsRead read;
        try {
            expr.accept_visitor(read);
        } catch (const LogicException&) {
            return std::nullopt;
        }
        int sides = 0;
        for (auto var : read.vars) {
            // a property or an end belongs to its element, and a property may be that of an end
            for (VarId owner = filter->owner_of(var); owner != var; owner = filter->owner_of(var)) {
                var = owner;
            }
            sides |= own.count(var) ? OWN : rest.count(var) ? REST : OUTSIDE;
        }
        return sides;
    };

    // the conditions: the filters, and the conjuncts of a filter that is a conjunction
    std::vector<BindingExpr*> conditions;
    for (auto& filter_expr : filter->get_filters()) {
        conditions.push_back(filter_expr.get());
    }
    for (size_t i = 0; i < conditions.size();) {
        if (auto* conjunction = dynamic_cast<BindingExprAnd*>(conditions[i])) {
            conditions.erase(conditions.begin() + i);
            for (auto& conjunct : conjunction->and_list) {
                conditions.push_back(conjunct.get());
            }
        } else {
            i++;
        }
    }

    std::optional<RangeStep> range;
    for (auto* condition : conditions) {
        // a condition that reads from outside the step could change from one start to the next
        const auto sides = sides_of(*condition);
        if (!sides || (*sides & OUTSIDE)) {
            return std::nullopt;
        }
        // a condition on one side is met by an edge, or by a piece, whatever the other side is
        if (!(*sides & OWN) || !(*sides & REST)) {
            continue;
        }
        // the only condition on both is a comparison of a value of each
        if (range) {
            return std::nullopt;
        }
        BindingExpr* lhs = nullptr;
        BindingExpr* rhs = nullptr;
        bool less = false;
        bool strict = false;
        if (auto* e = dynamic_cast<BindingExprLess*>(condition)) {
            lhs = e->lhs.get(), rhs = e->rhs.get(), less = true, strict = true;
        } else if (auto* e = dynamic_cast<BindingExprLessOrEquals*>(condition)) {
            lhs = e->lhs.get(), rhs = e->rhs.get(), less = true, strict = false;
        } else if (auto* e = dynamic_cast<BindingExprGreater*>(condition)) {
            lhs = e->lhs.get(), rhs = e->rhs.get(), less = false, strict = true;
        } else if (auto* e = dynamic_cast<BindingExprGreaterOrEquals*>(condition)) {
            lhs = e->lhs.get(), rhs = e->rhs.get(), less = false, strict = false;
        } else {
            return std::nullopt;
        }
        const auto lhs_sides = sides_of(*lhs);
        const auto rhs_sides = sides_of(*rhs);
        if (!lhs_sides || !rhs_sides) {
            return std::nullopt;
        }
        const int lhs_side = *lhs_sides & (OWN | REST);
        const int rhs_side = *rhs_sides & (OWN | REST);
        if (lhs_side == OWN && rhs_side == REST) {
            range = RangeStep { filter, linear_pattern, condition, lhs, rhs, less, strict };
        } else if (lhs_side == REST && rhs_side == OWN) {
            range = RangeStep { filter, linear_pattern, condition, rhs, lhs, !less, strict };
        } else {
            return std::nullopt;
        }
    }
    return range;
}

void PatternSearch::expand(uint32_t index)
{
    // push may move the states: nothing of this one is read by reference after it
    const uint64_t length = states[index].length;
    const PathElement element = element_of(index);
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
                    push({ index, transition.to, next_count, length, element }, nullptr, 0);
                } else {
                    through.push_back({ transition.to, next_count });
                }
                continue;
            }

            auto take = [&](PathBinding&& piece) {
                stat_pieces++;
                if (piece.elements.empty()) {
                    return push({ index, transition.to, next_count, length, element }, nullptr, 0);
                }
                // an edge that the piece shares with the path before it is counted once
                uint64_t added = 0;
                for (auto& bound : piece.elements) {
                    added += bound.element.is_edge;
                }
                if (element.is_edge && piece.elements.front().element.is_edge) {
                    added--;
                }
                const Arrival arrival { index,
                                        transition.to,
                                        next_count,
                                        length + added,
                                        piece.end_element() };
                return push(arrival, &piece, transition.step);
            };

            stat_step_runs++;
            const auto& range = range_steps[transition.step];
            if (range && (element.is_edge || range->pattern->reads_first_edges())) {
                const auto number = static_cast<uint32_t>(&transition - &automaton.transitions[position][0]);
                if (element.is_edge) {
                    const Taken by { position, number, element.end_node().id, next_count, false };
                    expand_range(transition.step, element, by, index, length, take);
                    continue;
                }
                // At a node, after each edge that the step can start with, in the order in which
                // the step reads them: a piece adds the edge too, as it does when the step is run
                // at the node
                range->pattern->begin_first_edges(element.id);
                while (auto edge = range->pattern->next_first_edge()) {
                    stat_first_edges++;
                    const Taken by { position, number, edge->end_node().id, next_count, true };
                    expand_range(transition.step, *edge, by, index, length, take);
                }
                continue;
            }
            auto& step = *automaton.steps[transition.step];
            step.set_left_boundary(element);
            while (auto piece = step.next()) {
                take(std::move(*piece));
            }
        }
    }
}

// SHORTEST k GROUP: what the edges of one length took, among the k earlier lengths that took most. A
// candidate is taken by the lengths whose least candidate (after) is at or below it: once k such
// lengths are kept, a later one pushes none from the greatest of them on (see TakenBounds)
void PatternSearch::add_earlier(TakenBounds& bounds, bool after) const
{
    auto& earlier = bounds.earlier;
    const auto at = std::find_if(earlier.begin(), earlier.end(), [&](uint32_t bound) {
        return after ? bounds.current < bound : bounds.current > bound;
    });
    earlier.insert(at, bounds.current);
    if (earlier.size() > kept_lengths) {
        earlier.pop_back();
    }
}

template<typename Take>
void PatternSearch::expand_range(
    int32_t step_index,
    const PathElement& edge,
    const Taken& by,
    uint32_t parent,
    uint64_t length,
    Take&& take
)
{
    auto& step = *automaton.steps[step_index];
    const RangeStep& range = *range_steps[step_index];
    BindingExpr& comparison = *range.comparison;
    auto run_as_is = [&]() {
        step.set_left_boundary(edge);
        while (auto piece = step.next()) {
            take(std::move(*piece));
        }
    };
    // the candidates that a value allows, as indexes into the sorted candidates, of kind
    auto allowed = [&](const std::vector<Candidate>& sorted, uint64_t kind, ObjectId own) {
        // integers by their ids, which the comparison orders them by
        const bool ids = kind == ObjectId::MASK_INT && own.get_sub_type() == ObjectId::MASK_INT;
        // the first candidate that is not below the value, or that is above it
        const auto first = [&](bool or_equal) {
            const auto it = std::partition_point(sorted.begin(), sorted.end(), [&](const Candidate& c) {
                if (ids) {
                    return or_equal ? c.value.id < own.id : c.value.id <= own.id;
                }
                const auto cmp = Comparisons::compare_null_first(c.value, own);
                return or_equal ? cmp < 0 : cmp <= 0;
            });
            return static_cast<uint32_t>(it - sorted.begin());
        };
        if (range.after) {
            return std::make_pair(first(!range.strict), static_cast<uint32_t>(sorted.size()));
        }
        return std::make_pair(uint32_t { 0 }, first(range.strict));
    };

    const NodeStep at { step_index, by.node };
    auto found = candidates.find(at);
    if (found != candidates.end() && !found->second.ranged) {
        run_as_is();
        return;
    }
    const bool first_edge = found == candidates.end();

    // The step without the comparison. For the first edge into the node: every piece that the node
    // can add, of which those that the edge's value allows are its own, pushed as the step returns
    // them. For a later edge: its first piece, which shows that the edge meets its own conditions
    ObjectId own_value = ObjectId::get_null();
    std::vector<Candidate> read;
    // the elements of their pieces after the first
    std::vector<uint64_t> words;
    // ALL SHORTEST: the first edge's own pieces, pushed once the node is known to be ranged or not
    std::vector<PathBinding> own_pieces;
    // the kind of the values read while they are of one, or integers and floats, else 0
    uint64_t kind = UINT64_MAX;
    // whether every value read compares with a float as itself
    bool exact = true;
    uint32_t pieces = 0;
    range.filter->skip_condition(range.comparison);
    step.set_left_boundary(edge);
    while (auto piece = step.next()) {
        if (pieces++ == 0) {
            own_value = range.own->eval(*parent_binding);
        }
        if (!first_edge) {
            break;
        }
        const ObjectId value = range.rest->eval(*parent_binding);
        const bool passes = Conversions::to_boolean(comparison.eval(*parent_binding)).is_true();
        // a null is above and below nothing: no edge takes it
        if (!value.is_null()) {
            kind = joined_kind(kind, range_kind(value));
            exact = exact && exact_as_float(value);
            read.push_back(keep(*piece, step_index, value, pieces, words));
        }
        if (passes) {
            if (all_shortest) {
                own_pieces.push_back(std::move(*piece));
            } else {
                take(std::move(*piece));
            }
        }
    }
    range.filter->skip_condition(nullptr);
    // the edge does not meet its own conditions, or the node has no piece to add
    if (pieces == 0) {
        return;
    }
    const auto take_own_pieces = [&]() {
        for (auto& piece : own_pieces) {
            take(std::move(piece));
        }
    };
    if (first_edge) {
        if (kind == INTS_AND_FLOATS && !exact) {
            kind = 0;
        }
        Candidates& added = candidates[at];
        added.ranged = kind != 0 && read.size() >= RANGE_MIN;
        if (!added.ranged) {
            take_own_pieces();
            return;
        }
        stat_range_reads++;
        // integers by their ids, which the comparison orders them by; any other kind by the comparison
        if (kind == ObjectId::MASK_INT) {
            std::stable_sort(read.begin(), read.end(), [](const Candidate& a, const Candidate& b) {
                return a.value.id < b.value.id;
            });
        } else {
            std::stable_sort(read.begin(), read.end(), [](const Candidate& a, const Candidate& b) {
                return Comparisons::compare_null_first(a.value, b.value) < 0;
            });
        }
        // kept at their size: a node is read once
        read.shrink_to_fit();
        words.shrink_to_fit();
        added.sorted = std::move(read);
        added.words = std::move(words);
        added.kind = kind;
        if (!ranks_at(own_value, kind)) {
            take_own_pieces();
            return;
        }
        if (!all_shortest) {
            // what the edge took, as the step returned it
            const auto [from, to] = allowed(added.sorted, kind, own_value);
            taken[by] = { range.after ? from : to };
            return;
        }
        // ALL SHORTEST: the edge joins its group, and takes its pieces from the range as a later edge
        found = candidates.find(at);
    } else if (!ranks_at(own_value, found->second.kind)) {
        run_as_is();
        return;
    }

    // what the value allows, less what an earlier edge took by the same transition and count
    const auto& sorted = found->second.sorted;
    auto [from, to] = allowed(sorted, found->second.kind, own_value);
    const uint32_t none = range.after ? static_cast<uint32_t>(sorted.size()) : 0;
    TakenBounds& bounds = taken.try_emplace(by, TakenBounds { none }).first->second;
    // ALL SHORTEST: the edge is a way into the states of every candidate it allows, whichever edge of
    // its group pushed them (see Group)
    uint32_t group = NONE;
    if (all_shortest) {
        if (bounds.group == NONE || bounds.length != length) {
            // SHORTEST k GROUP: the edges of the length before are done, and are one more length
            // that took what they took
            if (kept_lengths != 1) {
                if (bounds.group != NONE) {
                    add_earlier(bounds, range.after);
                }
                bounds.current = none;
            }
            bounds.group = static_cast<uint32_t>(groups.size());
            bounds.length = length;
            groups.push_back({ range.after, false, {} });
        }
        group = bounds.group;
        groups[group].members.push_back({ parent, range.after ? from : to, edge });
        stat_members++;
    }
    if (kept_lengths != 1) {
        // less what k earlier lengths took, and what an edge of this length took (see TakenBounds)
        const uint32_t cut = bounds.earlier.size() >= kept_lengths ? bounds.earlier.back() : none;
        if (range.after) {
            to = std::min({ to, cut, bounds.current });
            bounds.current = std::min(bounds.current, from);
        } else {
            from = std::max({ from, cut, bounds.current });
            bounds.current = std::max(bounds.current, to);
        }
    } else if (range.after) {
        to = std::min(to, bounds.bound);
        bounds.bound = std::min(bounds.bound, from);
    } else {
        from = std::max(from, bounds.bound);
        bounds.bound = std::max(bounds.bound, to);
    }
    if (from >= to) {
        return;
    }
    stat_ranges++;
    picked.clear();
    for (uint32_t i = from; i < to; i++) {
        picked.push_back(i);
    }
    std::sort(picked.begin(), picked.end(), [&](uint32_t a, uint32_t b) {
        return sorted[a].order < sorted[b].order;
    });
    for (const auto i : picked) {
        const uint32_t pushed = take(piece_of(sorted[i], found->second.words, edge));
        if (group != NONE && pushed != NONE) {
            ways[pushed].group = group;
            ways[pushed].candidate = i;
            stat_shared++;
        }
    }
}

PatternSearch::Candidate PatternSearch::keep(
    const PathBinding& piece,
    size_t step,
    ObjectId value,
    uint32_t order,
    std::vector<uint64_t>& words
)
{
    // a range step's pattern starts with the edge it follows, which an edge that takes the piece
    // replaces: the elements after it are kept
    assert(!piece.elements.empty() && piece.elements.front().element.is_edge);
    const uint32_t layout = layout_of(piece, step);
    const Candidate candidate { value, order, layout, static_cast<uint32_t>(words.size()) };
    for (size_t i = 1; i < piece.elements.size(); i++) {
        append_element(words, piece.elements[i].element, layouts[layout].elements[i].extras);
    }
    return candidate;
}

PathBinding PatternSearch::piece_of(
    const Candidate& candidate,
    const std::vector<uint64_t>& words,
    const PathElement& edge
) const
{
    const Layout& layout = layouts[candidate.layout];
    PathBinding piece;
    piece.elements.reserve(layout.elements.size());
    piece.elements.push_back({ edge, layout.elements[0].vars });
    uint64_t word = candidate.words;
    for (size_t i = 1; i < layout.elements.size(); i++) {
        const ElementLayout& element = layout.elements[i];
        piece.elements.push_back({ element_in(words, word, element), element.vars });
        word += element.extras ? 4 : 1;
    }
    return piece;
}

std::unique_ptr<PathBinding> PatternSearch::build(uint32_t index) const
{
    std::vector<uint32_t> chain;
    size_t size = 0;
    for (uint32_t i = index; i != NONE; i = states[i].parent) {
        if (!(states[i].layout & ADDED_NOTHING)) {
            chain.push_back(i);
            size += layouts[states[i].layout].elements.size();
        }
    }
    auto path = std::make_unique<PathBinding>();
    path->elements.reserve(size);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        append_piece(*path, states[*it], nullptr);
    }
    return path;
}

std::unique_ptr<PathBinding> PatternSearch::build(const std::vector<Link>& links) const
{
    size_t size = 0;
    for (const auto& link : links) {
        if (!(states[link.way].layout & ADDED_NOTHING)) {
            size += layouts[states[link.way].layout].elements.size();
        }
    }
    auto path = std::make_unique<PathBinding>();
    path->elements.reserve(size);
    for (auto it = links.rbegin(); it != links.rend(); ++it) {
        const State& state = states[it->way];
        if (state.layout & ADDED_NOTHING) {
            continue;
        }
        // a way for a group: the piece after one of its edges
        const PathElement* edge = it->member == NONE ? nullptr
                                                     : &groups[ways[it->way].group].members[it->member].edge;
        append_piece(*path, state, edge);
    }
    return path;
}

void PatternSearch::append_piece(PathBinding& path, const State& state, const PathElement* front) const
{
    uint64_t word = state.piece;
    bool first = true;
    for (const ElementLayout& layout : layouts[state.layout].elements) {
        const PathElement element = first && front != nullptr ? *front : element_at(word, layout);
        word += layout.extras ? 4 : 1;
        // as concat joins a piece to the path: its first element, if it is the last one of the
        // path, gets the variables of both
        if (std::exchange(first, false) && !path.elements.empty()
            && path.elements.back().element.is_edge == element.is_edge)
        {
            assert(path.elements.back().element == element);
            for (auto var : layout.vars) {
                path.elements.back().vars.insert(var);
            }
            continue;
        }
        path.elements.push_back({ element, layout.vars });
    }
}

std::unique_ptr<PathBinding> PatternSearch::next()
{
    // no node can end a match
    if (ends_known && end_ids.empty()) {
        return nullptr;
    }
    if (all_shortest) {
        return next_shortest();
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
            const PathElement end = element_of(index);
            if (ends_known && !end.is_edge && end_ids.count(end.id.id) && ++ends_answered == end_ids.size()) {
                fifo.clear();
                by_length = {};
                stat_stopped++;
            }
            return path;
        }
    }
}

void PatternSearch::descend(uint32_t way)
{
    while (way != NONE) {
        const Way& of_way = ways[way];
        Link link { way, NONE };
        if (of_way.group != NONE) {
            // the first member to take its candidate, once the members are sorted
            [[maybe_unused]] const uint32_t count = takers(of_way.group, of_way.candidate);
            assert(count > 0);
            link.member = 0;
        }
        chain.push_back(link);
        way = parent_of(link);
    }
}

uint32_t PatternSearch::takers(uint32_t group, uint32_t candidate)
{
    Group& of = groups[group];
    if (!of.sorted) {
        // those that take each candidate first: the least bounds after, the greatest before
        std::stable_sort(of.members.begin(), of.members.end(), [&](const Member& a, const Member& b) {
            return of.after ? a.bound < b.bound : a.bound > b.bound;
        });
        of.sorted = true;
    }
    const auto end = std::partition_point(of.members.begin(), of.members.end(), [&](const Member& member) {
        return of.after ? member.bound <= candidate : member.bound > candidate;
    });
    return static_cast<uint32_t>(end - of.members.begin());
}

std::unique_ptr<PathBinding> PatternSearch::next_shortest()
{
    while (true) {
        // the paths are listed from memory, where no scan sees that the query has to stop
        if (MDB_unlikely(get_query_ctx().thread_info.interruption_requested)) {
            throw InterruptedException();
        }
        if (!chain.empty()) {
            auto path = build(chain);
            // The next chain: from the start on, the first way that has another into its state
            // after it, or another member of its group, takes that one, and the first ways into the
            // states before it follow
            while (!chain.empty()) {
                const Link link = chain.back();
                chain.pop_back();
                const Way& way = ways[link.way];
                if (link.member != NONE && link.member + 1 < takers(way.group, way.candidate)) {
                    const Link next { link.way, link.member + 1 };
                    chain.push_back(next);
                    descend(parent_of(next));
                    break;
                }
                if (way.next != NONE) {
                    descend(way.next);
                    break;
                }
            }
            stat_rows++;
            // The steps ran in the order of the search and left their last values in the row. The
            // parent sets the variables of the path; those of a branch not taken must be null
            assign_nulls();
            return path;
        }
        // every node that can end a match is reached, and the queue has passed them
        if (!by_length.empty() && past_ends(by_length.top().first)) {
            by_length = {};
            stat_stopped++;
        }
        // An end is listed once the queue has passed it: no way into it or into a state before it
        // can come, as they have at most its edges, and the states with at most its edges are
        // expanded
        if (next_end < ends_found.size()
            && (by_length.empty() || by_length.top().first > states[ends_found[next_end]].length))
        {
            descend(ends_found[next_end++]);
            continue;
        }
        uint32_t index;
        if (!pop(index)) {
            // the queue ran out: the ends found are listed before the next start
            if (next_end < ends_found.size()) {
                continue;
            }
            if (!next_start()) {
                return nullptr;
            }
            continue;
        }
        expand(index);
        if (states[index].position == automaton.last_position) {
            ends_found.push_back(index);
        }
    }
}

void PatternSearch::print(std::ostream& os, int indent, bool stats)
{
    std::string range_list;
    for (size_t i = 0; i < range_steps.size(); i++) {
        if (range_steps[i]) {
            range_list += (range_list.empty() ? "" : " ") + std::to_string(i);
        }
    }
    if (stats) {
        os << std::string(indent, ' ') << "[starts: " << stat_starts << " states: " << stat_states
           << " expanded: " << stat_expanded << " step_runs: " << stat_step_runs << " pieces: " << stat_pieces
           << " rows: " << stat_rows << " stopped: " << stat_stopped;
        if (!range_list.empty()) {
            os << " ranges: " << stat_ranges << " range_reads: " << stat_range_reads
               << " first_edges: " << stat_first_edges;
        }
        if (all_shortest) {
            os << " ways: " << stat_ways << " shared: " << stat_shared << " members: " << stat_members;
        }
        if (kept_lengths != 1) {
            os << " later_lengths: " << stat_later_lengths;
        }
        os << "]\n";
    }
    os << std::string(indent, ' ') << "PatternSearch(";
    if (all_shortest && kept_lengths != 1) {
        os << "SHORTEST " << kept_lengths << " GROUP";
    } else {
        os << (all_shortest ? "ALL SHORTEST" : (shortest ? "ANY SHORTEST" : "ANY"));
    }
    if (ends) {
        os << ", ends: " << ends->var << (ends->scan ? "" : ", bound before");
    }
    if (!range_list.empty()) {
        os << ", range steps: " << range_list;
    }
    os << ")\n";
    if (ends && ends->scan) {
        ends->scan->print(os, indent + 2, stats);
    }
    source->print(os, indent + 2, stats);
    automaton.print(os, indent + 2, stats);
}
} // namespace GQL
