#pragma once

#include <optional>
#include <vector>

#include "query/optimizer/plan/plan.h"

class GreedyOptimizer {
public:
    // the base plan that get_plan starts from when it is not told: the one estimated cheapest
    static size_t first_plan(const std::vector<std::unique_ptr<Plan>>& base_plans);

    // first: the base plan to start from, instead of the one estimated cheapest
    static std::unique_ptr<Plan> get_plan(
        const std::vector<std::unique_ptr<Plan>>& base_plans,
        std::optional<size_t> first = std::nullopt
    );

    // firsts: the base plans to start from, in this order, before the greedy choice of the others
    static std::unique_ptr<Plan>
        get_plan(const std::vector<std::unique_ptr<Plan>>& base_plans, const std::vector<size_t>& firsts);
};
