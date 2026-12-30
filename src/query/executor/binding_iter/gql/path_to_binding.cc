#include "path_to_binding.h"

#include <algorithm>
#include <cassert>

#include "graph_models/gql/conversions.h"

PathToBinding::PathToBinding(
    std::unique_ptr<PathBindingIter> iter,
    std::map<VarId, GQL::VarType> types,
    std::shared_ptr<const std::set<VarId>> read_vars,
    std::optional<VarId> path_var,
    GQL::PathMode::Restrictor restrictor,
    bool distinct,
    bool by_start
) :
    child_iter(std::move(iter)),
    path_var(path_var),
    types(types),
    read_vars(std::move(read_vars)),
    restrictor(restrictor),
    distinct(distinct),
    by_start(by_start)
{ }

void PathToBinding::_begin(Binding& parent_binding)
{
    this->parent_binding = &parent_binding;
    empty_list = GQL::Conversions::pack_list({});

    // the query is planned whole by now
    const auto late = [this](VarId var) {
        return path_kept && !read_before_selector.count(var);
    };
    const bool path_read = path_var.has_value() && read_vars->count(*path_var);
    late_path = path_read && late(*path_var);
    build_path = path_read && !late_path;
    built_lists.clear();
    late_lists.clear();
    std::vector<bool> unread;
    for (auto& [var, type] : types) {
        if (!type.is_group()) {
            continue;
        }
        const bool list_read = read_vars->count(var);
        if (list_read && !late(var)) {
            built_lists.insert(var);
        } else {
            if (list_read) {
                late_lists.insert(var);
            }
            unread.resize(std::max<size_t>(unread.size(), var.id + 1));
            unread[var.id] = true;
        }
    }
    plain_pattern = nullptr;
    const bool any_path = restrictor == GQL::PathMode::DEFAULT || restrictor == GQL::PathMode::WALK;
    if (any_path && !build_path && !path_kept) {
        plain_pattern = dynamic_cast<GQL::LinearPatternPath*>(child_iter.get());
    }
    // one linear pattern matches no path in two ways
    assert(plain_pattern == nullptr || !distinct);
    clear_returned();
    current_path.start(restrictor, std::move(unread));
    child_iter->begin(parent_binding);
    child_iter->start_onto(current_path);
}

void PathToBinding::_reset()
{
    restore_overwritten_values();
    clear_returned();
    current_path.clear();
    child_iter->reset();
    child_iter->start_onto(current_path);
}

void PathToBinding::clear_returned()
{
    // erased rather than cleared, which would take the time of all the buckets that the largest
    // start needed
    returned.erase(returned.begin(), returned.end());
    returned_start.reset();
}

bool PathToBinding::returned_before(const PathBinding& path)
{
    if (!distinct) {
        return false;
    }
    // a copy starts where the path does
    if (by_start && !path.elements.empty()
        && !(returned_start && *returned_start == path.elements.front().element))
    {
        clear_returned();
        returned_start = path.elements.front().element;
    }
    return !returned.insert(path.reduced_key()).second;
}

void PathToBinding::restore_overwritten_values()
{
    for (auto& [var, value] : overwritten_values) {
        parent_binding->add(var, value);
    }
    overwritten_values.clear();
}

bool PathToBinding::_next()
{
    if (plain_pattern != nullptr) {
        return plain_pattern->next_row();
    }
    restore_overwritten_values();

    // the path that comes keeps the path mode
    do {
        if (!child_iter->next_onto(current_path)) {
            return false;
        }
    } while (returned_before(current_path.get()));

    // each list that is read starts empty, unless the path has elements for it
    for (auto var : built_lists) {
        overwritten_values.emplace_back(var, (*parent_binding)[var]);
        parent_binding->add(var, empty_list);
    }

    std::map<VarId, std::vector<ObjectId>> groups;

    const auto& elements = current_path.get().elements;
    current_ends = {};
    if (!elements.empty()) {
        current_ends = { elements.front().element, elements.back().element, current_path.edges() };
    }
    for (auto& [var, at] : current_path.read_vars()) {
        const auto element = elements[at].element.id;
        if (built_lists.count(var)) {
            groups[var].push_back(element);
        } else {
            parent_binding->add(var, element);
        }
    }

    for (auto&& [var, oids] : groups) {
        parent_binding->add(var, GQL::Conversions::pack_list(oids));
    }
    if (build_path) {
        assign_path_var(current_path.get());
    }

    return true;
}

void PathToBinding::build_values()
{
    std::map<VarId, std::vector<ObjectId>> groups;
    for (auto var : late_lists) {
        overwritten_values.emplace_back(var, (*parent_binding)[var]);
        groups[var];
    }
    if (!groups.empty()) {
        for (auto& [element, vars] : current_path.get().elements) {
            for (auto var : vars) {
                if (auto group = groups.find(var); group != groups.end()) {
                    group->second.push_back(element.id);
                }
            }
        }
    }
    for (auto& [var, oids] : groups) {
        parent_binding->add(var, GQL::Conversions::pack_list(oids));
    }
    if (late_path) {
        assign_path_var(current_path.get());
    }
}

void PathToBinding::assign_path_var(const PathBinding& path)
{
    // A GQL path value is node, (edge, direction, node)*
    assert(!path.elements.empty());
    assert(!path.elements.front().element.is_edge && !path.elements.back().element.is_edge);

    std::vector<ObjectId> path_oids;

    for (auto& bound : path.elements) {
        path_oids.push_back(bound.element.id);
        if (bound.element.is_edge) {
            path_oids.push_back(bound.element.direction);
        }
    }

    parent_binding->add(*path_var, GQL::Conversions::pack_path(path_oids));
}

void PathToBinding::assign_nulls()
{
    overwritten_values.clear();
    child_iter->assign_nulls();
}

void PathToBinding::print(std::ostream& os, int indent, bool stats) const
{
    os << std::string(indent, ' ');

    os << "PathToBinding(";
    if (path_var.has_value()) {
        os << *path_var << (distinct ? ", " : "");
    }
    os << (distinct ? "distinct" : "") << (distinct && by_start ? ", by start" : "") << ")\n";

    child_iter->print(os, indent + 2, stats);
}
