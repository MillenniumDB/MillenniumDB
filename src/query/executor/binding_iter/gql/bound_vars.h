#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "query/query_context.h"
#include "query/var_id.h"

// The variables bound to an element of a path, in order. One or two, as most elements have, are in
// the element itself. Three or more, as in (a)(b)(c), are a set that the query context keeps once,
// and the element points to it. Either way, copying an element copies plain memory
class BoundVars {
public:
    BoundVars() = default;

    explicit BoundVars(VarId var) :
        in_place { var, var },
        count(1)
    { }

    const VarId* begin() const
    {
        return larger ? larger->data() : in_place.data();
    }

    const VarId* end() const
    {
        return begin() + count;
    }

    void insert(VarId var)
    {
        const VarId* at = std::lower_bound(begin(), end(), var);
        if (at != end() && *at == var) {
            return;
        }
        const size_t i = at - begin();
        if (count < in_place.size()) {
            in_place[count] = var;
            std::rotate(in_place.begin() + i, in_place.begin() + count, in_place.begin() + count + 1);
        } else {
            std::vector<VarId> vars(begin(), end());
            vars.insert(vars.begin() + i, var);
            larger = &*get_query_ctx().larger_bound_vars.insert(std::move(vars)).first;
        }
        count++;
    }

    bool operator==(const BoundVars& other) const
    {
        return std::equal(begin(), end(), other.begin(), other.end());
    }

    bool operator!=(const BoundVars& other) const
    {
        return !(*this == other);
    }

    bool operator<(const BoundVars& other) const
    {
        return std::lexicographical_compare(begin(), end(), other.begin(), other.end());
    }

private:
    std::array<VarId, 2> in_place { VarId(0), VarId(0) };
    uint32_t count = 0;
    const std::vector<VarId>* larger = nullptr;
};

static_assert(std::is_trivially_copyable<BoundVars>::value);
