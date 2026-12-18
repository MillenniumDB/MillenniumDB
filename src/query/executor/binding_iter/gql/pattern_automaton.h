#pragma once

#include <cstdint>
#include <memory>
#include <ostream>
#include <vector>

#include "path_binding_iter.h"

namespace GQL {

// What PatternSearch searches: positions, and transitions between them that may run a step and may
// enter, iterate or leave a loop. A step is run with set_left_boundary and next. The planner builds
// it from the logical pattern (see PatternShape) and plans its steps
struct PatternAutomaton {
    struct Loop {
        uint64_t lower;
        uint64_t upper;
        bool bounded;
    };

    struct Transition {
        uint32_t to;
        int32_t step = -1; // the step to run, if any
        int32_t enters = -1; // the loop it enters: the count starts at zero
        int32_t iterates = -1; // the loop whose body it runs: the count goes up by one
        int32_t exits = -1; // the loop it leaves: the count must have reached the lower bound
    };

    std::vector<std::unique_ptr<PathBindingIter>> steps;
    std::vector<Loop> loops;
    std::vector<std::vector<Transition>> transitions; // by position
    std::vector<int32_t> loop_at; // the loop a position is the head of, or -1
    uint32_t first_position = 0;
    uint32_t last_position = 0;

    uint32_t new_position();

    void print(std::ostream& os, int indent, bool stats) const;
};
} // namespace GQL
