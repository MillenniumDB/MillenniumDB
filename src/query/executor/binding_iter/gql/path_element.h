#pragma once

#include <tuple>

#include "graph_models/object_id.h"

// A node or an edge as it occurs in a path.
//
// A path goes through an edge from one of its endpoints (from) to the other (to). The direction
// relates this to the edge in the graph: DIRECTION_RIGHT if the path follows a directed edge,
// DIRECTION_LEFT if it goes against it and DIRECTION_UNDIRECTED for an undirected edge.
struct PathElement {
    ObjectId id;
    bool is_edge = false;

    // only for edges
    ObjectId direction = ObjectId::get_null();
    ObjectId from = ObjectId::get_null();
    ObjectId to = ObjectId::get_null();

    static PathElement node(ObjectId id)
    {
        return PathElement { id };
    }

    static PathElement edge(ObjectId id, ObjectId direction, ObjectId from, ObjectId to)
    {
        return PathElement { id, true, direction, from, to };
    }

    // The node at which a path that starts with this element starts
    ObjectId start_node() const
    {
        return is_edge ? from : id;
    }

    // The node at which a path that ends with this element ends
    ObjectId end_node() const
    {
        return is_edge ? to : id;
    }

    // The same node, or the same edge traversed in the same direction
    bool operator==(const PathElement& other) const noexcept
    {
        return std::tie(is_edge, id, direction, from, to)
            == std::tie(other.is_edge, other.id, other.direction, other.from, other.to);
    }

    bool operator!=(const PathElement& other) const noexcept
    {
        return !(*this == other);
    }

    // For ordered set
    bool operator<(const PathElement& other) const noexcept
    {
        return std::tie(is_edge, id, direction, from, to)
             < std::tie(other.is_edge, other.id, other.direction, other.from, other.to);
    }
};

// For unordered containers
struct PathElementHash {
    size_t operator()(const PathElement& element) const noexcept
    {
        // an edge taken in the other direction starts at its other end
        uint64_t h = element.id.id * 0x9E3779B97F4A7C15ULL;
        h ^= (element.from.id + 0x7F4A7C15ULL + (h << 6) + (h >> 2));
        return h ^ (element.is_edge ? 0x5555555555555555ULL : 0);
    }
};
