#include <iostream>
#include <string>
#include <vector>

#include "query/executor/binding_iter/gql/growing_path.h"

// The parts of the path on which the paths of a GQL pattern are listed that the GQL tests cannot
// check: they have no path that is long enough, and a row does not tell a path's number of edges

typedef bool TestFunction();

const VarId e(0);
const VarId n(1);

PathElement node(uint64_t id)
{
    return PathElement::node(ObjectId(id));
}

PathElement edge(uint64_t id, uint64_t from, uint64_t to)
{
    return PathElement::edge(ObjectId(id), ObjectId(ObjectId::DIRECTION_RIGHT), ObjectId(from), ObjectId(to));
}

PathBinding path(const std::vector<PathElement>& elements)
{
    PathBinding res;
    for (auto& element : elements) {
        res.push_right(element, element.is_edge ? e : n);
    }
    return res;
}

bool fails(bool holds, const std::string& what)
{
    if (!holds) {
        std::cerr << "expected: " << what << "\n";
    }
    return !holds;
}

// A path of 40 edges from node 0, and two cycles of 60 edges at its last node
const uint64_t STEM = 40;
const uint64_t CYCLE = 60;

PathBinding stem_step(uint64_t i)
{
    return path({ node(i), edge(i, i, i + 1), node(i + 1) });
}

PathBinding cycle_step(uint64_t cycle, uint64_t i)
{
    const uint64_t from = i == 0 ? STEM : 100 * cycle + i;
    const uint64_t to = i + 1 == CYCLE ? STEM : 100 * cycle + i + 1;
    return path({ node(from), edge(1000 * cycle + i, from, to), node(to) });
}

// The edges of a long TRAIL are looked up in a table. It must have the first ones too, and those of
// a path that was cut back and went on along other edges
bool long_trail()
{
    GrowingPath trail;
    trail.start(GQL::PathMode::TRAIL, {});
    for (uint64_t i = 0; i < STEM; i++) {
        trail.extend(stem_step(i));
    }
    const auto stem = trail.mark();

    bool error = false;
    for (uint64_t cycle : { 1, 2 }) {
        trail.cut(stem);
        for (uint64_t i = 0; i < CYCLE; i++) {
            error |= fails(trail.extend(cycle_step(cycle, i)), "a TRAIL goes on along a new edge");
        }
        error |= fails(!trail.extend(cycle_step(cycle, 0)), "a TRAIL does not take an edge again");
    }
    error |= fails(trail.extend(cycle_step(1, 0)), "a TRAIL takes an edge that was cut off");
    return error;
}

bool number_of_edges()
{
    const auto edges = [](const std::vector<PathElement>& elements) {
        GrowingPath res;
        res.start(GQL::PathMode::DEFAULT, {});
        res.extend(path(elements));
        return res.edges();
    };
    bool error = fails(edges({}) == 0, "the empty path has no edge");
    error |= fails(edges({ node(1) }) == 0, "a node has no edge");
    error |= fails(edges({ edge(1, 1, 2) }) == 1, "an edge is one edge");
    error |= fails(edges({ node(1), edge(1, 1, 2), node(2) }) == 1, "an edge with its nodes is one edge");
    error |= fails(edges({ edge(1, 1, 2), node(2), edge(2, 2, 3) }) == 2, "two edges are two");
    return error;
}

int main()
{
    std::vector<TestFunction*> tests;

    tests.push_back(&long_trail);
    tests.push_back(&number_of_edges);

    auto error = false;

    for (auto& test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error;
}
