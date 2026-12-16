#pragma once

#include <array>
#include <climits>
#include <memory>
#include <vector>

#include "query/executor/binding_iter/scan_ranges/scan_range.h"
#include "query/id.h"
#include "query/query_context.h"
#include "storage/index/bplus_tree/bplus_tree.h"
#include "storage/index/leapfrog/leapfrog_bpt_iter.h"

namespace GQL {

// The place of a column in a leapfrog order: -1 for a constant or a variable bound before the join,
// the variable's place in var_order where scans meet in it, INT32_MAX where only this scan has it
inline int
    leapfrog_place(Id id, bool assigned, const std::vector<VarId>& var_order, uint_fast32_t enumeration_level)
{
    if (!id.is_var() || assigned) {
        return -1;
    }
    for (uint_fast32_t i = 0; i < enumeration_level; i++) {
        if (var_order[i] == id.get_var()) {
            return static_cast<int>(i);
        }
    }
    return INT32_MAX;
}

// Adds the leapfrog iterator of an index whose columns, in the index's order, are `ids`, at the
// places `places`, where the places do not decrease: the index is then read in the leapfrog order
template<std::size_t N>
bool add_leapfrog_iter(
    std::vector<std::unique_ptr<LeapfrogIter>>& leapfrog_iters,
    const BPlusTree<N>& index,
    const std::array<Id, N>& ids,
    const std::array<int, N>& places
)
{
    for (std::size_t i = 1; i < N; i++) {
        if (places[i - 1] > places[i]) {
            return false;
        }
    }
    std::vector<std::unique_ptr<ScanRange>> initial_ranges;
    std::vector<VarId> intersection_vars;
    std::vector<VarId> enumeration_vars;
    for (std::size_t i = 0; i < N; i++) {
        if (places[i] == -1) {
            initial_ranges.push_back(ScanRange::get(ids[i], true));
        } else if (places[i] == INT32_MAX) {
            enumeration_vars.push_back(ids[i].get_var());
        } else {
            intersection_vars.push_back(ids[i].get_var());
        }
    }
    leapfrog_iters.push_back(std::make_unique<LeapfrogBptIter<N>>(
        &get_query_ctx().thread_info.interruption_requested,
        index,
        std::move(initial_ranges),
        std::move(intersection_vars),
        std::move(enumeration_vars)
    ));
    return true;
}

} // namespace GQL
