#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include <boost/unordered/unordered_flat_set.hpp>

#include "path_binding.h"
#include "query/parser/op/gql/graph_pattern/path_mode.h"
#include "query/query_context.h"
#include "query/var_id.h"

// One path that the iterators of a pattern extend and cut back in place, each with its own part, to
// list every path of the pattern (PathBindingIter::next_onto). Making each path anew would copy its
// beginning, which many paths share, once for every one of them.
//
// It keeps to its path mode: it knows which edges a TRAIL, or which nodes an ACYCLIC or SIMPLE path,
// has gone through, so only what a part adds is tested. It also knows which of its variables a row
// reads, so a row does not go through a long path for the few variables at its ends.
class GrowingPath {
    using Vars = decltype(PathBinding::BoundElement::vars);

public:
    // Where the path stood, to cut it back to
    struct Mark {
        size_t elements = 0;
        size_t used = 0;
        size_t read = 0;
        bool closed = false;
        Vars vars; // of the last element, which the next part adds to
    };

    // The empty path, of a path mode. A row reads the variables that are not in unread
    void start(GQL::PathMode::Restrictor mode, std::vector<bool>&& unread)
    {
        restrictor = mode;
        unread_vars = std::move(unread);
        clear();
    }

    void clear()
    {
        cut({});
    }

    const PathBinding& get() const
    {
        return path;
    }

    // The variables that a row reads, each with the element it binds, in the order of the path
    const std::vector<std::pair<VarId, size_t>>& read_vars() const
    {
        return read;
    }

    size_t edges() const
    {
        // nodes and edges alternate
        const auto& elements = path.elements;
        return elements.empty()
                 ? 0
                 : (elements.size() - 1 + elements.front().element.is_edge + elements.back().element.is_edge)
                       / 2;
    }

    Mark mark() const
    {
        const auto& elements = path.elements;
        return { elements.size(),
                 used.size(),
                 read.size(),
                 closed,
                 elements.empty() ? Vars() : elements.back().vars };
    }

    void cut(const Mark& mark)
    {
        forget(mark.used);
        read.erase(read.begin() + mark.read, read.end());
        closed = mark.closed;
        path.elements.erase(path.elements.begin() + mark.elements, path.elements.end());
        if (!path.elements.empty()) {
            path.elements.back().vars = mark.vars;
        }
    }

    // Whether the path is as it was at the mark, but for variables of anonymous elements
    bool same_as(const Mark& mark) const
    {
        return path.elements.size() == mark.elements && named(path.elements.back().vars) == named(mark.vars);
    }

    // Concatenates a part to the path (see PathBinding::concat), unless the path would then break its
    // mode: it returns false, and the path is as it was
    bool extend(PathBinding&& part)
    {
        if (!keeps_mode(part)) {
            return false;
        }
        note_read(part);
        if (path.elements.empty()) {
            path.elements = std::move(part.elements);
        } else {
            path.concat(part);
        }
        return true;
    }

    bool extend(const PathBinding& part)
    {
        if (!keeps_mode(part)) {
            return false;
        }
        note_read(part);
        path.concat(part);
        return true;
    }

private:
    PathBinding path;

    GQL::PathMode::Restrictor restrictor = GQL::PathMode::DEFAULT;

    // The edges of a TRAIL, or the nodes of an ACYCLIC or SIMPLE path, in the order of the path; past
    // FEW of them also in a table. The last node of a SIMPLE path that closes it is not among them
    static constexpr size_t FEW = 64;
    std::vector<uint64_t> used;
    boost::unordered_flat_set<uint64_t> used_table;
    bool closed = false;

    std::vector<bool> unread_vars;
    std::vector<std::pair<VarId, size_t>> read;

    // The first element of a part that is not on the path yet: the path may end with the part's first
    size_t first_new(const PathBinding& part) const
    {
        return !path.elements.empty() && !part.elements.empty()
            && path.elements.back().element.is_edge == part.elements.front().element.is_edge;
    }

    bool use(ObjectId element)
    {
        if (used.size() < FEW) {
            bool found = false;
            for (auto other : used) {
                found |= other == element.id; // to the end: the compiler compares several at once
            }
            if (found) {
                return false;
            }
        } else {
            if (used_table.empty()) {
                used_table.insert(used.begin(), used.end());
            }
            if (!used_table.insert(element.id).second) {
                return false;
            }
        }
        used.push_back(element.id);
        return true;
    }

    // Leaves the first ones used
    void forget(size_t first)
    {
        if (!used_table.empty()) {
            // one by one: to clear the table takes the time of the longest path that it had
            for (size_t i = first < FEW ? 0 : first; i < used.size(); i++) {
                used_table.erase(used[i]);
            }
        }
        used.resize(first);
    }

    // Tests what the part adds against what the path has, and against one another
    bool keeps_mode(const PathBinding& part)
    {
        const bool edges = restrictor == GQL::PathMode::TRAIL;
        const bool simple = restrictor == GQL::PathMode::SIMPLE;
        if ((!edges && !simple && restrictor != GQL::PathMode::ACYCLIC) || part.elements.empty()) {
            return true;
        }
        const size_t used_before = used.size();
        const bool closed_before = closed;
        if (!edges && used.empty()) {
            use(part.elements.front().element.start_node());
        }
        for (size_t i = first_new(part); i < part.elements.size(); i++) {
            const auto& element = part.elements[i].element;
            if (!element.is_edge) {
                continue; // the edge before it goes to it
            }
            bool keeps;
            if (edges) {
                keeps = use(element.id);
            } else if (closed) {
                keeps = false;
            } else if (simple && element.to.id == used.front()) {
                keeps = closed = true;
            } else {
                keeps = use(element.to);
            }
            if (!keeps) {
                forget(used_before);
                closed = closed_before;
                return false;
            }
        }
        return true;
    }

    bool is_read(VarId var) const
    {
        return var.id >= unread_vars.size() || !unread_vars[var.id];
    }

    void note_read(const PathBinding& part)
    {
        const size_t joined = first_new(part);
        for (size_t i = 0; i < part.elements.size(); i++) {
            for (auto var : part.elements[i].vars) {
                // an element that both have is on the path once, with the variables of both
                if (is_read(var) && !(i < joined && has_var(path.elements.back().vars, var))) {
                    read.emplace_back(var, path.elements.size() + i - joined);
                }
            }
        }
    }

    static bool has_var(const Vars& vars, VarId var)
    {
        for (auto other : vars) {
            if (other == var) {
                return true;
            }
        }
        return false;
    }

    static Vars named(const Vars& vars)
    {
        Vars res;
        for (auto var : vars) {
            if (!get_query_ctx().is_internal(var)) {
                res.insert(var);
            }
        }
        return res;
    }
};
