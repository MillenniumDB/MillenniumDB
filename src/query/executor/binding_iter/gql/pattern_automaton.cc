#include "pattern_automaton.h"

#include <string>

#include "extend_right.h"
#include "repetition.h"
#include "union_path.h"

namespace GQL {

namespace {
struct Part {
    uint32_t start;
    uint32_t end;
};

Part compile(PatternAutomaton& automaton, std::unique_ptr<PathBindingIter> iter)
{
    auto& transitions = automaton.transitions;
    if (auto* extend = dynamic_cast<ExtendRight*>(iter.get())) {
        auto [left, right] = extend->release();
        const Part first = compile(automaton, std::move(left));
        const Part second = compile(automaton, std::move(right));
        transitions[first.end].push_back({ second.start });
        return { first.start, second.end };
    }

    if (auto* path_union = dynamic_cast<UnionPath*>(iter.get())) {
        const uint32_t start = automaton.new_position();
        const uint32_t end = automaton.new_position();
        for (auto& branch : path_union->release()) {
            const Part part = compile(automaton, std::move(branch));
            transitions[start].push_back({ part.start });
            transitions[part.end].push_back({ end });
        }
        return { start, end };
    }

    if (auto* repetition = dynamic_cast<Repetition*>(iter.get()); repetition && repetition->is_plain()) {
        // the body is one step: a quantifier or a union inside it is run by its own iterators
        const auto loop = static_cast<int32_t>(automaton.loops.size());
        automaton.loops.push_back({
            repetition->get_lower(),
            repetition->get_upper(),
            repetition->get_upper() != UINT64_MAX,
        });
        const auto step = static_cast<int32_t>(automaton.steps.size());
        automaton.steps.push_back(repetition->release_child());

        const uint32_t start = automaton.new_position();
        const uint32_t head = automaton.new_position();
        const uint32_t end = automaton.new_position();
        automaton.loop_at[head] = loop;
        transitions[start].push_back({ head, -1, loop, -1, -1 });
        transitions[head].push_back({ head, step, -1, loop, -1 });
        transitions[head].push_back({ end, -1, -1, -1, loop });
        return { start, end };
    }

    const auto step = static_cast<int32_t>(automaton.steps.size());
    automaton.steps.push_back(std::move(iter));
    const uint32_t start = automaton.new_position();
    const uint32_t end = automaton.new_position();
    transitions[start].push_back({ end, step });
    return { start, end };
}
} // namespace

std::pair<std::unique_ptr<PathBindingIter>, PatternAutomaton>
    PatternAutomaton::from_tree(std::unique_ptr<PathBindingIter> tree)
{
    // the planner joins the fragments of a path pattern from the left: the leftmost one is the
    // source, and each fragment after it starts where the path on its left ends
    std::vector<std::unique_ptr<PathBindingIter>> fragments;
    while (auto* extend = dynamic_cast<ExtendRight*>(tree.get())) {
        auto [left, right] = extend->release();
        fragments.push_back(std::move(right));
        tree = std::move(left);
    }

    PatternAutomaton automaton;
    automaton.first_position = automaton.new_position();
    uint32_t position = automaton.first_position;
    for (auto it = fragments.rbegin(); it != fragments.rend(); ++it) {
        const Part part = compile(automaton, std::move(*it));
        automaton.transitions[position].push_back({ part.start });
        position = part.end;
    }
    automaton.last_position = position;
    return { std::move(tree), std::move(automaton) };
}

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
