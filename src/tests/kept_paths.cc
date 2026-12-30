#include <iostream>
#include <string>
#include <vector>

#include "query/executor/binding_iter/gql/kept_paths.h"

// What an iterator lists from an element, kept: the GQL tests have no node with more edges than are
// kept

typedef bool TestFunction();

const VarId a(0);
const VarId e(1);
const VarId b(2);

// Lists as many edges as it is given from any node, each to a node of its own
class Edges : public PathBindingIter {
public:
    explicit Edges(uint64_t count) :
        count(count)
    { }

    void begin(Binding&) override { }
    void reset() override
    {
        next_edge = 0;
    }
    void set_left_boundary(const PathElement& boundary) override
    {
        from = boundary.id;
        reset();
    }
    void set_right_boundary(ObjectId) override { }
    void assign_nulls() override { }
    void assign_empty() override { }
    void print(std::ostream&, int, bool) override { }

    std::unique_ptr<PathBinding> next() override
    {
        if (next_edge == count) {
            return nullptr;
        }
        next_edge++;
        const ObjectId to(1000 + next_edge);
        auto path = std::make_unique<PathBinding>();
        path->push_right(PathElement::node(from), a);
        path->push_right(
            PathElement::edge(ObjectId(next_edge), ObjectId(ObjectId::DIRECTION_RIGHT), from, to),
            e
        );
        path->push_right(PathElement::node(to), b);
        return path;
    }

private:
    const uint64_t count;
    uint64_t next_edge = 0;
    ObjectId from;
};

bool fails(bool holds, const std::string& what)
{
    if (!holds) {
        std::cerr << "expected: " << what << "\n";
    }
    return !holds;
}

// How many edges iter lists from the node, by itself or from what is kept
uint64_t listed(KeptPaths& kept, uint64_t node, Edges& iter)
{
    if (auto* paths = kept.from(PathElement::node(ObjectId(node)), iter)) {
        return paths->size();
    }
    uint64_t res = 0;
    while (iter.next()) {
        res++;
    }
    return res;
}

// What does not fit is listed whole each time, and what comes after it is kept
bool more_than_fits()
{
    KeptPaths kept;
    Edges many(100'000);
    Edges few(3);
    bool error = false;
    for (int time = 1; time <= 3; time++) {
        const auto which = " the time number " + std::to_string(time);
        error |= fails(listed(kept, 1, many) == 100'000, "100,000 edges from a busy node," + which);
        error |= fails(listed(kept, 2, few) == 3, "3 edges from another node," + which);
    }
    error |= fails(
        kept.from(PathElement::node(ObjectId(1)), many) == nullptr,
        "the 100,000 edges are not kept"
    );
    error |= fails(kept.from(PathElement::node(ObjectId(2)), few) != nullptr, "the 3 edges are kept");
    return error;
}

int main()
{
    std::vector<TestFunction*> tests;

    tests.push_back(&more_than_fits);

    auto error = false;

    for (auto& test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error;
}
