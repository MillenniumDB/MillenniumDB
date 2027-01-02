#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "query/exceptions.h"
#include "query/executor/binding.h"
#include "query/executor/binding_iter/gql/pattern_search.h"
#include "query/query_context.h"

// The parts of the search that the GQL tests cannot check

using namespace GQL;

typedef bool TestFunction();

constexpr uint64_t LAST_NODE = 4;
const ObjectId dir_right(ObjectId::DIRECTION_RIGHT);

// Stands for the scan of one node, and for the step of -[]->: from each node but the last, two edges
// go to the next one. No scan is behind it, so it never stops a query
class Chain : public PathBindingIter {
public:
    Chain(bool is_step) :
        is_step(is_step)
    { }

    void begin(Binding&) override { }

    void reset() override
    {
        returned = 0;
    }

    void assign_nulls() override { }
    void assign_empty() override { }

    void set_left_boundary(const PathElement& left_boundary) override
    {
        node = left_boundary.end_node().id;
        returned = 0;
    }

    void set_right_boundary(ObjectId) override { }

    std::unique_ptr<PathBinding> next() override
    {
        if (returned == (is_step ? 2 : 1) || (is_step && node == LAST_NODE)) {
            return nullptr;
        }
        returned++;
        auto path = std::make_unique<PathBinding>();
        const ObjectId from(node);
        path->push_right(PathElement::node(from), VarId(0));
        if (is_step) {
            const ObjectId to(node + 1);
            const ObjectId edge(10 * node + returned);
            path->push_right(PathElement::edge(edge, dir_right, from, to), VarId(1));
            path->push_right(PathElement::node(to), VarId(2));
        }
        return path;
    }

    void print(std::ostream&, int, bool) override { }

private:
    const bool is_step;
    uint64_t node = 1;
    int returned = 0;
};

// ALL SHORTEST (a) (-[]->)+ (b) from the first node of the chain
std::unique_ptr<PatternSearch> all_shortest()
{
    PatternAutomaton automaton;
    automaton.steps.push_back(std::make_unique<Chain>(true));
    automaton.loops.push_back({ 1, 0, false });
    const auto first = automaton.new_position();
    const auto head = automaton.new_position();
    const auto last = automaton.new_position();
    // where it goes, the step it runs, and the loop it enters, iterates and leaves, or -1
    automaton.transitions[first].push_back({ head, -1, 0, -1, -1 });
    automaton.transitions[head].push_back({ head, 0, -1, 0, -1 });
    automaton.transitions[head].push_back({ last, -1, -1, -1, 0 });
    automaton.loop_at[head] = 0;
    automaton.first_position = first;
    automaton.last_position = last;
    return std::make_unique<PatternSearch>(
        std::make_unique<Chain>(false),
        true,
        std::move(automaton),
        PatternSearch::Selection::ALL_SHORTEST,
        std::nullopt
    );
}

// The paths that a search returns until it ends or stops the query, which is asked to stop once stop_at
// are returned
std::string paths_until(int stop_at)
{
    Binding binding(0);
    auto search = all_shortest();
    search->begin(binding);
    int paths = 0;
    std::string end = "the end";
    try {
        while (search->next() != nullptr) {
            paths++;
            get_query_ctx().thread_info.interruption_requested = paths == stop_at;
        }
    } catch (const InterruptedException&) {
        end = "a stop";
    }
    get_query_ctx().thread_info.interruption_requested = false;
    return std::to_string(paths) + " paths until " + end;
}

bool differs(const std::string& test, const std::string& received, const std::string& expected)
{
    if (received != expected) {
        std::cerr << test << ": received " << received << ", expected " << expected << "\n";
        return true;
    }
    return false;
}

// ALL SHORTEST lists its paths from memory: it has to see by itself that the query is to stop
bool stops_while_it_lists()
{
    bool error = false;
    error |= differs("never asked to stop", paths_until(-1), "14 paths until the end");
    error |= differs("asked to stop", paths_until(3), "3 paths until a stop");
    return error;
}

int main()
{
    QueryContext ctx;
    QueryContext::set_query_ctx(&ctx);

    std::vector<TestFunction*> tests;

    tests.push_back(&stops_while_it_lists);

    auto error = false;

    for (auto& test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error;
}
