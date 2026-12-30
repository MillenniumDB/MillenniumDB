#pragma once

#include <memory>
#include <optional>
#include <set>
#include <unordered_set>
#include <utility>
#include <vector>

#include "linear_pattern_path.h"
#include "path_binding_iter.h"
#include "query/executor/binding_iter.h"
#include "query/rewriter/gql/op/var_type.h"

class PathToBinding : public BindingIter {
public:
    // distinct: return a path that the pattern matches in two ways once, as GPML does (Deutsch et
    // al., "Graph Pattern Matching in GQL and SQL/PGQ", section 6.5). The two rows would bind every
    // variable of the pattern alike, but for those of its anonymous elements
    // by_start: whether a path and its copies come in one run of the paths of their start, as they
    // do unless the pattern starts with a union (OpGraphPattern::starts_with_union). The paths
    // returned are then only kept until the start changes
    PathToBinding(
        std::unique_ptr<PathBindingIter> iter,
        std::map<VarId, GQL::VarType> types,
        std::shared_ptr<const std::set<VarId>> read_vars,
        std::optional<VarId> path_var = std::nullopt,
        GQL::PathMode::Restrictor restrictor = GQL::PathMode::DEFAULT,
        bool distinct = false,
        bool by_start = false
    );

    void _begin(Binding& parent_binding) override;
    void _reset() override;
    bool _next() override;
    void assign_path_var(const PathBinding& path);
    void assign_nulls() override;

    void print(std::ostream& os, int indent = 0, bool stats = false) const override;

    // The first and the last element of the path of the current row, and its number of edges.
    // An empty path has null for both ends
    struct Ends {
        PathElement first = PathElement::node(ObjectId::get_null());
        PathElement last = PathElement::node(ObjectId::get_null());
        uint64_t edges = 0;
    };

    // Only after keep_path, as path()
    const Ends& ends() const
    {
        return current_ends;
    }

    // A selector reads ends() or path() of each row, and keeps few of them. A list or a path value
    // is stored until the query ends, so only build_values makes them, for the rows that it keeps;
    // but those in read_before, which the conditions between the two read, are made for every row.
    // To be called before begin
    void keep_path(std::set<VarId>&& read_before)
    {
        path_kept = true;
        read_before_selector = std::move(read_before);
    }

    // Puts the lists and the path value that the current row lacks into it (see keep_path)
    void build_values();

    // The path of the current row, its elements with the variables that bind them
    const PathBinding& path() const
    {
        return current_path.get();
    }

    std::unique_ptr<PathBindingIter> child_iter;

    std::optional<VarId> path_var = std::nullopt;

private:
    Binding* parent_binding;

    std::map<VarId, GQL::VarType> types;

    // what something after the pattern reads: a path or a list that it does not read is not built
    std::shared_ptr<const std::set<VarId>> read_vars;
    bool build_path = false;
    bool path_kept = false;
    // The pattern, where it is one linear pattern and nothing reads or tests its path: the scan then
    // leaves each row as it has to be, and no path is made
    GQL::LinearPatternPath* plain_pattern = nullptr;
    std::set<VarId> built_lists;
    // those that build_values makes
    std::set<VarId> read_before_selector;
    std::set<VarId> late_lists;
    bool late_path = false;

    // TRAIL, ACYCLIC or SIMPLE: a path that breaks it is not a match
    const GQL::PathMode::Restrictor restrictor;

    const bool distinct;
    const bool by_start;
    // when distinct, the paths returned, since the start changed if by start, as reduced keys
    std::unordered_set<std::vector<uint64_t>, ReducedKeyHash> returned;
    std::optional<PathElement> returned_start;

    // Elements replaced by group lists in the binding; put back before the child is asked again
    std::vector<std::pair<VarId, ObjectId>> overwritten_values;

    // made once: the list of a group variable that has no element on the path
    ObjectId empty_list;

    Ends current_ends;

    // The iterators list the paths on this one
    GrowingPath current_path;

    void restore_overwritten_values();

    void clear_returned();
    // whether this path was returned already, matched in another way
    bool returned_before(const PathBinding& path);
};
