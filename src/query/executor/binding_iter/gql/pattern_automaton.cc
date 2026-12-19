#include "pattern_automaton.h"

#include <string>

namespace GQL {

uint32_t PatternAutomaton::new_position()
{
    transitions.emplace_back();
    loop_at.push_back(-1);
    return static_cast<uint32_t>(transitions.size() - 1);
}

void PatternAutomaton::print(std::ostream& os, int indent, bool stats) const
{
    const std::string pad(indent, ' ');
    os << pad << "PatternAutomaton(positions: " << transitions.size() << ", first: " << first_position
       << ", last: " << last_position << ")\n";
    for (size_t i = 0; i < loops.size(); i++) {
        os << pad << "  loop " << i << ": {" << loops[i].lower << ",";
        if (loops[i].bounded) {
            os << loops[i].upper;
        }
        os << "}\n";
    }
    for (size_t position = 0; position < transitions.size(); position++) {
        if (transitions[position].empty()) {
            continue;
        }
        os << pad << "  " << position << ":";
        const char* separator = " ";
        for (auto& transition : transitions[position]) {
            os << separator << "-> " << transition.to;
            if (transition.step >= 0) {
                os << " step " << transition.step;
            }
            if (transition.enters >= 0) {
                os << " enters " << transition.enters;
            }
            if (transition.iterates >= 0) {
                os << " iterates " << transition.iterates;
            }
            if (transition.exits >= 0) {
                os << " exits " << transition.exits;
            }
            separator = ", ";
        }
        os << "\n";
    }
    for (size_t i = 0; i < steps.size(); i++) {
        os << pad << "  step " << i << ":\n";
        steps[i]->print(os, indent + 4, stats);
    }
}
} // namespace GQL
