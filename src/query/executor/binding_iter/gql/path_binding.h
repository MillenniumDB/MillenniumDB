#pragma once

#include <algorithm>
#include <cassert>
#include <memory>
#include <ostream>
#include <tuple>
#include <vector>

#include <boost/container/flat_set.hpp>
#include <boost/container/small_vector.hpp>

#include "path_element.h"
#include "query/parser/op/gql/graph_pattern/path_mode.h"
#include "query/query_context.h"
#include "query/var_id.h"

// A path with the variables bound to its elements: the result of a path pattern or of a fragment.
//
// It is an annotated path of Arenas, Libkin and Martens, "A Compositional Language for Property
// Graphs" (arXiv 2606.23399): nodes and edges alternate, and a path may start and end with a node
// or with an edge, or be empty. GQL path patterns only match paths that start and end with a node.
class PathBinding {
public:
    // An element of the path and the variables of the pattern that are bound to it
    struct BoundElement {
        PathElement element;
        // Up to two variables fit in the element, so copying a path allocates nothing for them
        boost::container::small_flat_set<VarId, 2> vars;

        bool operator<(const BoundElement& other) const
        {
            return std::tie(element, vars) < std::tie(other.element, other.vars);
        }

        bool operator==(const BoundElement& other) const
        {
            return std::tie(element, vars) == std::tie(other.element, other.vars);
        }
    };

    std::vector<BoundElement> elements;

    // Any strict order, to keep paths in a set
    bool operator<(const PathBinding& other) const
    {
        return elements < other.elements;
    }

    bool operator==(const PathBinding& other) const
    {
        return elements == other.elements;
    }

    // The element at which the path ends
    const PathElement& end_element() const
    {
        return elements.back().element;
    }

    // Whether an edge occurs twice, either way round. An edge that concat joins occurs once.
    bool repeats_edge() const
    {
        Ids edges;
        for (auto& bound : elements) {
            if (bound.element.is_edge) {
                edges.push_back(bound.element.id);
            }
        }
        return repeats(edges);
    }

    // Whether an edge would occur twice once other is concatenated, given that none does on this
    // path: only the edges that other adds are tested, against this path and one another. An edge
    // that concat joins is not added.
    bool repeats_edge_with(const PathBinding& other) const
    {
        const auto occurs = [](ObjectId edge, auto first, auto last) {
            return std::any_of(first, last, [&](const BoundElement& bound) {
                return bound.element.is_edge && bound.element.id == edge;
            });
        };
        auto first = other.elements.begin();
        if (!elements.empty() && elements.back().element.is_edge && first != other.elements.end()
            && first->element.is_edge)
        {
            ++first;
        }
        for (auto it = first; it != other.elements.end(); ++it) {
            const ObjectId edge = it->element.id;
            if (it->element.is_edge
                && (occurs(edge, first, it) || occurs(edge, elements.begin(), elements.end())))
            {
                return true;
            }
        }
        return false;
    }

    // Whether the path goes through a node twice, but for a last node that closes the path at its
    // first one when closing is allowed. A path goes through its own nodes and, if it starts or
    // ends with an edge (MATCH COLLAPSE), through that edge's outer endpoint. A node that concat
    // joins occurs once.
    bool repeats_node(bool closing_allowed) const
    {
        if (elements.empty()) {
            return false;
        }
        Ids path_nodes;
        if (elements.front().element.is_edge) {
            path_nodes.push_back(elements.front().element.start_node());
        }
        for (auto& bound : elements) {
            if (!bound.element.is_edge) {
                path_nodes.push_back(bound.element.id);
            }
        }
        if (elements.back().element.is_edge) {
            path_nodes.push_back(elements.back().element.end_node());
        }

        if (closing_allowed && path_nodes.front() == path_nodes.back()) {
            path_nodes.pop_back();
        }
        return repeats(path_nodes);
    }

    // Whether the path breaks the restrictor: TRAIL repeats no edge, ACYCLIC no node, and SIMPLE no
    // node but for ending where it starts
    bool breaks(GQL::PathMode::Restrictor restrictor) const
    {
        switch (restrictor) {
        case GQL::PathMode::TRAIL:
            return repeats_edge();
        case GQL::PathMode::ACYCLIC:
            return repeats_node(false);
        case GQL::PathMode::SIMPLE:
            return repeats_node(true);
        default:
            return false;
        }
    }

    // The same path without the variables of anonymous elements, which do not tell paths apart
    PathBinding without_internal_vars() const
    {
        PathBinding res = *this;
        for (auto& bound : res.elements) {
            for (auto it = bound.vars.begin(); it != bound.vars.end();) {
                it = get_query_ctx().is_internal(*it) ? bound.vars.erase(it) : it + 1;
            }
        }
        return res;
    }

    // What tells the path apart from another that is not a copy of it, as words: the path without
    // the variables of anonymous elements, as without_internal_vars, in less memory for a large
    // set of them. The number of elements and whether the first is an edge, then each element: a
    // node as its id, an edge as its id, its direction and the node it is taken from, which tell
    // the node it goes to. Then each named variable with the place of the element it binds
    std::vector<uint64_t> reduced_key() const
    {
        std::vector<uint64_t> key;
        key.reserve(1 + 3 * elements.size());
        key.push_back(elements.size() << 1 | (!elements.empty() && elements.front().element.is_edge));
        for (auto& bound : elements) {
            key.push_back(bound.element.id.id);
            if (bound.element.is_edge) {
                key.push_back(bound.element.direction.id);
                key.push_back(bound.element.from.id);
            }
        }
        for (uint64_t i = 0; i < elements.size(); i++) {
            for (auto var : elements[i].vars) {
                if (!get_query_ctx().is_internal(var)) {
                    key.push_back(i << 32 | var.id);
                }
            }
        }
        return key;
    }

    void push_right(const PathElement& element, VarId var)
    {
        // nodes and edges alternate, and an edge starts and ends at the nodes next to it
        assert(elements.empty() || elements.back().element.is_edge != element.is_edge);
        assert(elements.empty() || elements.back().element.end_node() == element.start_node());
        // the variable is inserted as it is: built from a list, the set would sort it
        auto& bound = elements.emplace_back();
        bound.element = element;
        bound.vars.insert(var);
    }

    // Concatenates other to the right of this path. The last element of this path and the first
    // element of other are joined as annotated elements:
    //   - node·node and edge·edge: both are the same element, which gets the variables of both
    //       this   : (a:n1)-[x:e1]->(b:n2)
    //       other  : (c:n2)-[y:e2]->(d:n3)
    //       result : (a:n1)-[x:e1]->([b,c]:n2)-[y:e2]->(d:n3)
    //   - node·edge and edge·node: the edge starts, or ends, at the node
    // The empty path is the identity. The iterators only return paths that can be joined, as each
    // fragment starts where the fragment on its left ends (see PathBindingIter::set_left_boundary).
    void concat(const PathBinding& other)
    {
        if (other.elements.empty()) {
            return;
        }

        auto first = other.elements.begin();
        if (!elements.empty()) {
            BoundElement& last = elements.back();
            if (last.element.is_edge == first->element.is_edge) {
                assert(last.element == first->element);
                for (auto var : first->vars) {
                    last.vars.insert(var);
                }
                ++first;
            } else {
                assert(last.element.end_node() == first->element.start_node());
            }
        }
        elements.insert(elements.end(), first, other.elements.end());
    }

    std::unique_ptr<PathBinding> clone() const
    {
        return std::make_unique<PathBinding>(*this);
    }

    // This path with other concatenated, in one allocation
    std::unique_ptr<PathBinding> joined(const PathBinding& other) const
    {
        auto path = std::make_unique<PathBinding>();
        path->elements.reserve(elements.size() + other.elements.size());
        path->elements.assign(elements.begin(), elements.end());
        path->concat(other);
        return path;
    }

    void debug_print(std::ostream& os) const
    {
        if (elements.empty()) {
            os << "EMPTY_PATH_BINDING";
        }

        for (auto& [element, vars] : elements) {
            const char* open = "(";
            const char* close = ")";
            if (element.is_edge) {
                switch (element.direction.id) {
                case ObjectId::DIRECTION_LEFT:
                    open = "<-[";
                    close = "]-";
                    break;
                case ObjectId::DIRECTION_RIGHT:
                    open = "-[";
                    close = "]->";
                    break;
                default:
                    open = "~[";
                    close = "]~";
                    break;
                }
            }

            os << open;
            bool first = true;
            for (auto& var : vars) {
                os << (first ? "" : ",") << var;
                first = false;
            }
            os << ":" << element.id << close;
        }
    }

private:
    // The ids of a path's edges or nodes. Up to 64 take no allocation
    using Ids = boost::container::small_vector<ObjectId, 64>;

    // Whether an id occurs twice. It sorts the ids: a set would allocate each of them
    static bool repeats(Ids& ids)
    {
        std::sort(ids.begin(), ids.end());
        return std::adjacent_find(ids.begin(), ids.end()) != ids.end();
    }
};

// For unordered containers of reduced keys (PathBinding::reduced_key)
struct ReducedKeyHash {
    size_t operator()(const std::vector<uint64_t>& key) const noexcept
    {
        uint64_t h = key.size();
        for (auto word : key) {
            h = (h ^ word) * 0x9E3779B97F4A7C15ULL;
            h ^= h >> 32;
        }
        return h;
    }
};
