#pragma once

#include "graph_models/object_id.h"

namespace GQL {

class Comparisons {
public:
    // the order of ORDER BY, min and max: NaN after every other number, and equal to any NaN
    static int64_t compare_null_first(ObjectId lhs, ObjectId rhs)
    {
        return _compare<Mode::Normal, true>(lhs, rhs);
    }

    // for the operators <, <=, > and >=, which answer null where it sets error and false where it
    // sets unordered. error: a value is null, or the two cannot be compared. unordered: a NaN is
    // met, which is neither less than, equal to nor greater than any number, as in IEEE 754
    static int64_t strict_compare(ObjectId lhs, ObjectId rhs, bool* error, bool* unordered)
    {
        return _compare<Mode::Strict, true>(lhs, rhs, error, unordered);
    }

    static int64_t compare_null_last(ObjectId lhs, ObjectId rhs)
    {
        return _compare<Mode::Normal, false>(lhs, rhs);
    }

private:
    enum class Mode {
        Normal,
        Strict
    };

    template<Mode mode, bool null_first>
    static int64_t _compare(ObjectId lhs, ObjectId rhs, bool* error = nullptr, bool* unordered = nullptr);
};
} // namespace GQL
