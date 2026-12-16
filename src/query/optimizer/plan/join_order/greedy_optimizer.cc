#include "greedy_optimizer.h"

#include <algorithm>
#include <cassert>
#include <limits>

#include "query/optimizer/plan/join/index_nested_loop_plan.h"

size_t GreedyOptimizer::first_plan(const std::vector<std::unique_ptr<Plan>>& base_plans)
{
    size_t best_index = 0;
    double best_cost = std::numeric_limits<double>::infinity();
    for (size_t j = 0; j < base_plans.size(); j++) {
        auto current_element_cost = base_plans[j]->estimate_cost();
        if (current_element_cost < best_cost) {
            best_cost = current_element_cost;
            best_index = j;
        }
    }
    return best_index;
}

std::unique_ptr<Plan> GreedyOptimizer::get_plan(
    const std::vector<std::unique_ptr<Plan>>& base_plans,
    std::optional<size_t> first
)
{
    return get_plan(base_plans, first ? std::vector<size_t> { *first } : std::vector<size_t> {});
}

std::unique_ptr<Plan> GreedyOptimizer::get_plan(
    const std::vector<std::unique_ptr<Plan>>& real_base_plans,
    const std::vector<size_t>& firsts
)
{
    assert(!real_base_plans.empty());
    const auto base_plans_size = real_base_plans.size();

    // We have to duplicate the base plans to not affect them outside this function
    std::vector<std::unique_ptr<Plan>> base_plans;
    for (auto& plan : real_base_plans) {
        base_plans.push_back(plan->clone());
    }

    // choose the first scan, and take the others given in their order
    size_t best_index = firsts.empty() ? first_plan(base_plans) : firsts[0];
    assert(best_index < base_plans_size);
    double best_cost = std::numeric_limits<double>::infinity();
    auto root_plan = std::move(base_plans[best_index]);
    for (size_t k = 1; k < firsts.size(); k++) {
        assert(firsts[k] < base_plans_size && base_plans[firsts[k]] != nullptr);
        root_plan = std::make_unique<IndexNestedLoopPlan>(
            std::move(root_plan),
            std::move(base_plans[firsts[k]])
        );
    }

    // choose the next scan and make a Join (left deep plan)
    for (size_t i = std::max<size_t>(firsts.size(), 1); i < base_plans_size; i++) {
        best_index = 0;
        best_cost = std::numeric_limits<double>::infinity();
        std::unique_ptr<Plan> best_step_plan = nullptr;

        for (size_t j = 0; j < base_plans_size; j++) {
            if (base_plans[j] != nullptr && !base_plans[j]->cartesian_product_needed(*root_plan)) {
                auto nested_loop_plan = std::make_unique<IndexNestedLoopPlan>(
                    root_plan->clone(),
                    base_plans[j]->clone()
                );
                auto nested_loop_cost = nested_loop_plan->estimate_cost();

                if (nested_loop_cost < best_cost) {
                    best_cost = nested_loop_cost;
                    best_index = j;
                    best_step_plan = std::move(nested_loop_plan);
                }
                // auto hash_join_plan = make_unique<HashJoinPlan>(
                //     root_plan->clone(),
                //     base_plans[j]->clone()
                // );
                // auto hash_join_cost = hash_join_plan->estimate_cost();

                // if (hash_join_cost < best_cost) {
                //     best_cost = hash_join_cost;
                //     best_index = j;
                //     best_step_plan = move(hash_join_plan);
                // }
            }
        }

        // All elements would form a cross product, iterate again, allowing cross products
        if (best_cost == std::numeric_limits<double>::infinity()) {
            best_index = 0;

            for (size_t j = 0; j < base_plans_size; j++) {
                if (base_plans[j] == nullptr) {
                    continue;
                }
                auto nested_loop_plan = std::make_unique<IndexNestedLoopPlan>(
                    root_plan->clone(),
                    base_plans[j]->clone()
                );
                auto nested_loop_cost = nested_loop_plan->estimate_cost();

                if (nested_loop_cost <= best_cost) {
                    best_cost = nested_loop_cost;
                    best_index = j;
                    best_step_plan = std::move(nested_loop_plan);
                }
            }
        }
        base_plans[best_index] = nullptr;
        root_plan = std::move(best_step_plan);
    }

    return root_plan;
}
