#include "one_path_per_pair.h"

#include "extend_right.h"
#include "linear_pattern_path.h"
#include "path_filter.h"

namespace GQL {

OnePathPerPair::OnePathPerPair(
    std::unique_ptr<BindingIter> child,
    const PathToBinding& paths,
    bool shortest,
    bool start_by_start
) :
    child(std::move(child)),
    paths(paths),
    shortest(shortest),
    start_by_start(start_by_start)
{ }

bool OnePathPerPair::lists_start_by_start(const PathBindingIter& tree)
{
    // the planner joins the fragments of a path pattern from the left
    if (auto* extend = dynamic_cast<const ExtendRight*>(&tree)) {
        return lists_start_by_start(extend->first());
    }
    if (auto* filter = dynamic_cast<const PathFilter*>(&tree)) {
        return lists_start_by_start(filter->child());
    }
    auto* linear_pattern = dynamic_cast<const LinearPatternPath*>(&tree);
    return linear_pattern != nullptr && linear_pattern->is_one_node();
}

void OnePathPerPair::_begin(Binding& _parent_binding)
{
    parent_binding = &_parent_binding;
    child->begin(_parent_binding);
    clear();
}

void OnePathPerPair::_reset()
{
    child->reset();
    clear();
}

void OnePathPerPair::clear()
{
    start.reset();
    returned.clear();
    row_of.clear();
    rows.clear();
    next_row = 0;
    ahead.reset();
    child_ended = false;
}

OnePathPerPair::Row OnePathPerPair::current_row() const
{
    Row row { paths.ends(), {} };
    row.values.reserve(parent_binding->size);
    for (size_t i = 0; i < parent_binding->size; i++) {
        row.values.push_back((*parent_binding)[VarId(i)]);
    }
    return row;
}

void OnePathPerPair::keep(Row&& row)
{
    auto [it, inserted] = row_of.try_emplace(pair_of(row.ends), rows.size());
    if (inserted) {
        rows.push_back(std::move(row));
    } else if (row.ends.edges < rows[it->second].ends.edges) {
        rows[it->second] = std::move(row);
    }
}

bool OnePathPerPair::load()
{
    row_of.clear();
    rows.clear();
    next_row = 0;
    if (ahead) {
        // The rows returned since were written over the row that the child is at: it goes on from
        // its own
        for (size_t i = 0; i < ahead->values.size(); i++) {
            parent_binding->add(VarId(i), ahead->values[i]);
        }
        start = ahead->ends.first;
        keep(std::move(*ahead));
        ahead.reset();
    }
    while (!child_ended) {
        if (!child->next()) {
            child_ended = true;
            break;
        }
        if (start_by_start && rows.empty()) {
            start = paths.ends().first;
        }
        if (start_by_start && !(paths.ends().first == *start)) {
            ahead = current_row();
            break;
        }
        // a row is only copied when it is kept
        const auto& ends = paths.ends();
        auto it = row_of.find(pair_of(ends));
        if (it == row_of.end() || ends.edges < rows[it->second].ends.edges) {
            keep(current_row());
        }
    }
    return !rows.empty();
}

bool OnePathPerPair::_next()
{
    if (!shortest) {
        while (child->next()) {
            const auto& ends = paths.ends();
            if (start_by_start && !(start && *start == ends.first)) {
                start = ends.first;
                returned.clear();
            }
            if (returned.insert(pair_of(ends)).second) {
                return true;
            }
        }
        return false;
    }

    if (next_row >= rows.size() && !load()) {
        return false;
    }
    const auto& values = rows[next_row++].values;
    for (size_t i = 0; i < values.size(); i++) {
        parent_binding->add(VarId(i), values[i]);
    }
    return true;
}

void OnePathPerPair::assign_nulls()
{
    child->assign_nulls();
}

void OnePathPerPair::print(std::ostream& os, int indent, bool stats) const
{
    if (stats) {
        print_generic_stats(os, indent);
    }
    os << std::string(indent, ' ') << "OnePathPerPair(" << (shortest ? "ANY SHORTEST" : "ANY")
       << (start_by_start ? ", start by start" : "") << ")\n";
    child->print(os, indent + 2, stats);
}
} // namespace GQL
