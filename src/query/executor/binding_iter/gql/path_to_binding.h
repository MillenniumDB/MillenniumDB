#pragma once

#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "path_binding_iter.h"
#include "query/executor/binding_iter.h"
#include "query/rewriter/gql/op/var_type.h"

class PathToBinding : public BindingIter {
public:
    PathToBinding(
        std::unique_ptr<PathBindingIter> iter,
        std::map<VarId, GQL::VarType> types,
        std::shared_ptr<const std::set<VarId>> read_vars,
        std::optional<VarId> path_var = std::nullopt,
        GQL::PathMode::Restrictor restrictor = GQL::PathMode::DEFAULT
    );

    void _begin(Binding& parent_binding) override;
    void _reset() override;
    bool _next() override;
    void assign_path_var(std::unique_ptr<PathBinding>& list);
    void assign_nulls() override;

    void print(std::ostream& os, int indent = 0, bool stats = false) const override;

    // The first and the last element of the path of the current row, and its number of edges.
    // An empty path has null for both ends
    struct Ends {
        PathElement first = PathElement::node(ObjectId::get_null());
        PathElement last = PathElement::node(ObjectId::get_null());
        uint64_t edges = 0;
    };

    const Ends& ends() const
    {
        return current_ends;
    }

    // The path of the current row, its elements with the variables that bind them
    const PathBinding& path() const
    {
        return *current_path;
    }

    std::unique_ptr<PathBindingIter> child_iter;

    std::optional<VarId> path_var = std::nullopt;

private:
    Binding* parent_binding;

    std::map<VarId, GQL::VarType> types;

    // what something after the pattern reads: a path or a list that it does not read is not built
    std::shared_ptr<const std::set<VarId>> read_vars;
    bool build_path = false;
    std::set<VarId> built_lists;

    // TRAIL, ACYCLIC or SIMPLE: a path that breaks it is not a match
    const GQL::PathMode::Restrictor restrictor;

    // Elements replaced by group lists in the binding; put back before the child is asked again
    std::vector<std::pair<VarId, ObjectId>> overwritten_values;

    // made once: the list of a group variable that has no element on the path
    ObjectId empty_list;

    Ends current_ends;

    std::unique_ptr<PathBinding> current_path;

    void restore_overwritten_values();
};
