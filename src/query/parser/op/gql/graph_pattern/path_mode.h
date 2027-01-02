#pragma once

#include <cstdint>
#include <map>
#include <ostream>

namespace GQL {
class PathMode {
public:
    enum Selector {
        ALL,
        ANY,
        ALL_SHORTEST,
        ANY_SHORTEST,
        SHORTEST_PATH_COUNT,
        SHORTEST_GROUP_COUNT,
    };

    enum Restrictor {
        WALK,
        TRAIL,
        SIMPLE,
        ACYCLIC,
        DEFAULT,
    };

    Selector selector = ALL;
    Restrictor restrictor = DEFAULT;
    uint64_t path_count = 1;

    // ANY, ANY SHORTEST and SHORTEST 1 return one path for each first and last element
    bool one_path_per_pair() const
    {
        return path_count == 1
            && (selector == ANY || selector == ANY_SHORTEST || selector == SHORTEST_PATH_COUNT);
    }

    // ANY k and SHORTEST k, for k above 1, return k paths for each first and last element
    bool k_paths_per_pair() const
    {
        return path_count > 1 && (selector == ANY || selector == SHORTEST_PATH_COUNT);
    }

    // ALL SHORTEST and SHORTEST k GROUP return every path whose number of edges is among the least
    // shortest_lengths() of its first and last element: one for ALL SHORTEST, k for SHORTEST k GROUP
    bool selects_shortest_lengths() const
    {
        return selector == ALL_SHORTEST || selector == SHORTEST_GROUP_COUNT;
    }
    uint64_t shortest_lengths() const
    {
        return selector == SHORTEST_GROUP_COUNT ? path_count : 1;
    }

    // TRAIL, ACYCLIC and SIMPLE: the iterators list every path that keeps the restrictor
    bool restricted() const
    {
        return restrictor == TRAIL || restrictor == ACYCLIC || restrictor == SIMPLE;
    }

    std::ostream& print_to_ostream(std::ostream& os, int indent = 0) const
    {
        std::map<Selector, std::string> selector_to_str = {
            {                  ALL,                  "ALL" },
            {                  ANY,                  "ANY" },
            {         ALL_SHORTEST,         "ALL_SHORTEST" },
            {         ANY_SHORTEST,         "ANY_SHORTEST" },
            {  SHORTEST_PATH_COUNT,  "SHORTEST_PATH_COUNT" },
            { SHORTEST_GROUP_COUNT, "SHORTEST_GROUP_COUNT" },
        };

        std::map<Restrictor, std::string> prefix_to_str = {
            {    WALK,    "WALK" },
            {   TRAIL,   "TRAIL" },
            {  SIMPLE,  "SIMPLE" },
            { ACYCLIC, "ACYCLIC" },
            { DEFAULT, "DEFAULT" },
        };

        os << std::string(indent, ' ');
        os << "Mode(" << selector_to_str[selector] << ", ";
        os << path_count << ", ";
        os << prefix_to_str[restrictor] << ")";
        return os;
    }
};
} // namespace GQL
