#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <boost/unordered/unordered_flat_set.hpp>
#include <boost/unordered/unordered_node_map.hpp>

#include "path_binding_iter.h"

// What an iterator lists from an element, kept for the next path that ends with the element. A listing
// has many more paths than the elements that they end with, and from each element the same goes on
// (PathBindingIter::depends_on_boundary_alone), so it is read from the index twice and not every time.
//
// It is kept from the second time on: where each element is reached once, as in a tree, nothing is.
// And while there is room: what does not fit is read every time.
class KeptPaths {
public:
    using Paths = std::vector<PathBinding>;

    // The paths that iter lists from the element, if they are kept: they stay where they are. Else
    // null, and iter is set to list them
    const Paths* from(const PathElement& element, PathBindingIter& iter)
    {
        const auto it = kept.find(element);
        if (it != kept.end() && it->second) {
            return &*it->second;
        }
        iter.set_left_boundary(element);
        if (it != kept.end() || room == 0 || first_time(element)) {
            return nullptr;
        }

        auto& entry = kept[element];
        room--;
        Paths paths;
        uint64_t size = 0;
        while (auto path = iter.next()) {
            size += 1 + path->elements.size();
            if (size > room) {
                iter.set_left_boundary(element);
                return nullptr;
            }
            paths.push_back(std::move(*path));
        }
        room -= size;
        entry = std::move(paths);
        return &*entry;
    }

private:
    // How many elements, paths and elements of paths are kept: some 20 MB
    static constexpr uint64_t ROOM = 1 << 17;
    uint64_t room = ROOM;

    // By element; none where the paths did not fit
    boost::unordered_node_map<PathElement, std::optional<Paths>, PathElementHash> kept;

    // The elements met once, by their hashes: when they are as many as may be kept, the count of
    // times starts again
    boost::unordered_flat_set<uint64_t> met;

    bool first_time(const PathElement& element)
    {
        if (met.size() == ROOM) {
            met.clear();
        }
        return met.insert(PathElementHash()(element)).second;
    }
};
