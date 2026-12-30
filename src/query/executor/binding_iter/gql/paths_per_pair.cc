#include "paths_per_pair.h"

#include <algorithm>
#include <limits>
#include <string>

namespace GQL {

namespace {
constexpr uint64_t ALL_ROWS = std::numeric_limits<uint64_t>::max();

// The tables of pairs are emptied for each start. Their clear() takes the time of all the buckets,
// as many as the largest start needed; erasing the pairs takes the time of the pairs
template<typename Table>
void erase_all(Table& table)
{
    table.erase(table.begin(), table.end());
}
} // namespace

size_t PathsPerPair::Kept::shorter(uint64_t edges) const
{
    const auto fewer = [](const Group& group, uint64_t edges) {
        return group.edges < edges;
    };
    return std::lower_bound(groups.begin(), groups.end(), edges, fewer) - groups.begin();
}

PathsPerPair::Selection PathsPerPair::Selection::of(const PathMode& mode)
{
    switch (mode.selector) {
    case PathMode::ANY:
        return { false, mode.path_count, ALL_ROWS };
    case PathMode::ANY_SHORTEST:
        return { true, 1, ALL_ROWS };
    case PathMode::SHORTEST_PATH_COUNT:
        return { true, mode.path_count, ALL_ROWS };
    case PathMode::ALL_SHORTEST:
        return { true, ALL_ROWS, 1 };
    case PathMode::SHORTEST_GROUP_COUNT:
        return { true, ALL_ROWS, mode.path_count };
    case PathMode::ALL:
        break;
    }
    return { false, ALL_ROWS, ALL_ROWS };
}

PathsPerPair::PathsPerPair(
    std::unique_ptr<BindingIter> child,
    const PathToBinding& paths,
    Selection selection,
    bool start_by_start,
    bool distinct
) :
    child(std::move(child)),
    paths(paths),
    selection(selection),
    start_by_start(start_by_start),
    // with one path for each pair, any copy will do
    distinct(distinct && selection.paths > 1)
{ }

void PathsPerPair::_begin(Binding& _parent_binding)
{
    parent_binding = &_parent_binding;
    child->begin(_parent_binding);
    clear();
}

void PathsPerPair::_reset()
{
    // the rows returned were written over the row that the child left, where the variables of the
    // union branches that do not match are null
    child->assign_nulls();
    child->reset();
    clear();
}

void PathsPerPair::clear()
{
    start.reset();
    erase_all(returned);
    erase_all(returned_paths);
    erase_all(rows_of);
    kept.clear();
    erase_all(kept_paths);
    next_pair = 0;
    next_group = 0;
    next_row = 0;
    ahead.reset();
    child_ended = false;
}

PathsPerPair::Row PathsPerPair::current_row() const
{
    Row row { paths.ends(), {}, {} };
    row.values.reserve(parent_binding->size);
    for (size_t i = 0; i < parent_binding->size; i++) {
        row.values.push_back((*parent_binding)[VarId(i)]);
    }
    if (distinct) {
        row.path = paths.path().reduced_key();
    }
    return row;
}

bool PathsPerPair::wanted(const Kept& of_pair, uint64_t edges) const
{
    const auto& groups = of_pair.groups;
    // a row goes after those with as many edges as it
    if (of_pair.rows >= selection.paths && (groups.empty() || edges >= groups.back().edges)) {
        return false;
    }
    return of_pair.shorter(edges) < selection.groups;
}

void PathsPerPair::keep(Row&& row)
{
    // a copy of a path that was kept: the path counts once
    if (distinct && !kept_paths.insert(std::move(row.path)).second) {
        return;
    }
    auto [it, inserted] = rows_of.try_emplace(pair_of(row.ends), kept.size());
    if (inserted) {
        kept.emplace_back();
    }
    auto& of_pair = kept[it->second];
    auto& groups = of_pair.groups;

    const uint64_t edges = row.ends.edges;
    auto group = groups.begin() + of_pair.shorter(edges);
    if (group == groups.end() || group->edges != edges) {
        group = groups.insert(group, Group { edges, {} });
    }
    group->rows.push_back(std::move(row));
    of_pair.rows++;

    // one row too many: the last to come of those with the most edges goes
    if (of_pair.rows > selection.paths) {
        groups.back().rows.pop_back();
        of_pair.rows--;
        if (groups.back().rows.empty()) {
            groups.pop_back();
        }
    }
    // one number of edges too many: the rows with the most edges go
    if (groups.size() > selection.groups) {
        of_pair.rows -= groups.back().rows.size();
        groups.pop_back();
    }
}

bool PathsPerPair::load()
{
    static const Kept none;
    erase_all(rows_of);
    kept.clear();
    erase_all(kept_paths);
    next_pair = 0;
    next_group = 0;
    next_row = 0;
    bool read = false;
    if (ahead) {
        // The rows returned since were written over the row that the child is at: it goes on from
        // its own
        for (size_t i = 0; i < ahead->values.size(); i++) {
            parent_binding->add(VarId(i), ahead->values[i]);
        }
        start = ahead->ends.first;
        keep(std::move(*ahead));
        ahead.reset();
        read = true;
    }
    while (!child_ended) {
        if (!child->next()) {
            child_ended = true;
            break;
        }
        const auto& ends = paths.ends();
        if (start_by_start && !read) {
            start = ends.first;
        }
        read = true;
        if (start_by_start && !(ends.first == *start)) {
            ahead = current_row();
            break;
        }
        // a row is only copied when it is kept
        auto it = rows_of.find(pair_of(ends));
        if (wanted(it == rows_of.end() ? none : kept[it->second], ends.edges)) {
            keep(current_row());
        }
    }
    return read;
}

bool PathsPerPair::_next()
{
    if (!selection.shortest) {
        while (child->next()) {
            const auto& ends = paths.ends();
            if (start_by_start && !(start && *start == ends.first)) {
                start = ends.first;
                erase_all(returned);
                erase_all(returned_paths);
            }
            auto& count = returned[pair_of(ends)];
            if (count >= selection.paths) {
                continue;
            }
            if (distinct) {
                auto path = paths.path().without_internal_vars();
                auto& of_pair = returned_paths[pair_of(ends)];
                if (std::find(of_pair.begin(), of_pair.end(), path) != of_pair.end()) {
                    continue;
                }
                of_pair.push_back(std::move(path));
            }
            count++;
            return true;
        }
        return false;
    }

    while (true) {
        for (; next_pair < kept.size(); next_pair++, next_group = 0) {
            const auto& groups = kept[next_pair].groups;
            for (; next_group < groups.size(); next_group++, next_row = 0) {
                if (next_row < groups[next_group].rows.size()) {
                    const auto& values = groups[next_group].rows[next_row++].values;
                    for (size_t i = 0; i < values.size(); i++) {
                        parent_binding->add(VarId(i), values[i]);
                    }
                    return true;
                }
            }
        }
        if (!load()) {
            return false;
        }
    }
}

void PathsPerPair::assign_nulls()
{
    child->assign_nulls();
}

void PathsPerPair::print(std::ostream& os, int indent, bool stats) const
{
    if (stats) {
        print_generic_stats(os, indent);
    }
    auto bound = [](uint64_t n) {
        return n == ALL_ROWS ? std::string("all") : std::to_string(n);
    };
    os << std::string(indent, ' ') << "PathsPerPair(" << (selection.shortest ? "fewest edges" : "first")
       << ", paths: " << bound(selection.paths) << ", groups: " << bound(selection.groups)
       << (start_by_start ? ", start by start" : "") << (distinct ? ", distinct" : "") << ")\n";
    child->print(os, indent + 2, stats);
}
} // namespace GQL
