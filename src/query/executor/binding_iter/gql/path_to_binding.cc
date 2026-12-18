#include "path_to_binding.h"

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
    build_path = path_var.has_value() && read_vars->count(*path_var);
    built_lists.clear();
    for (auto& [var, type] : types) {
        if (type.is_group() && read_vars->count(var)) {
            built_lists.insert(var);
        }
    }
    clear_returned();
    child_iter->begin(parent_binding);
}

void PathToBinding::_reset()
{
    restore_overwritten_values();
    clear_returned();
    child_iter->reset();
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
    restore_overwritten_values();

    current_path = child_iter->next();
    while (current_path != nullptr && (current_path->breaks(restrictor) || returned_before(*current_path))) {
        current_path = child_iter->next();
    }
    if (current_path == nullptr) {
        return false;
    }

    // each list that is read starts empty, unless the path has elements for it
    for (auto var : built_lists) {
        overwritten_values.emplace_back(var, (*parent_binding)[var]);
        parent_binding->add(var, empty_list);
    }

    std::map<VarId, std::vector<ObjectId>> groups;

    current_ends = {};
    if (!current_path->elements.empty()) {
        current_ends.first = current_path->elements.front().element;
        current_ends.last = current_path->elements.back().element;
    }
    for (auto& [element, vars] : current_path->elements) {
        current_ends.edges += element.is_edge;
        for (auto& var : vars) {
            if (!types[var].is_group()) {
                parent_binding->add(var, element.id);
            } else if (built_lists.count(var)) {
                groups[var].push_back(element.id);
            }
        }
    }

    for (auto&& [var, oids] : groups) {
        parent_binding->add(var, GQL::Conversions::pack_list(oids));
    }
    if (build_path) {
        assign_path_var(current_path);
    }

    return true;
}

void PathToBinding::assign_path_var(std::unique_ptr<PathBinding>& list)
{
    // A GQL path value is node, (edge, direction, node)*
    assert(!list->elements.empty());
    assert(!list->elements.front().element.is_edge && !list->elements.back().element.is_edge);

    std::vector<ObjectId> path_oids;

    for (auto& bound : list->elements) {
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
