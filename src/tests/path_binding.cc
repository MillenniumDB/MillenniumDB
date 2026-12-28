#include <iostream>
#include <string>
#include <vector>

#include "query/executor/binding_iter/gql/path_binding.h"

// The parts of the path model that the GQL tests cannot check

typedef bool TestFunction();

const ObjectId dir_right(ObjectId::DIRECTION_RIGHT);
const ObjectId dir_left(ObjectId::DIRECTION_LEFT);
const ObjectId dir_undirected(ObjectId::DIRECTION_UNDIRECTED);

// The last digit of an id is the number in the name of the element
const PathElement n1 = PathElement::node(ObjectId(11));
const PathElement n2 = PathElement::node(ObjectId(12));
const PathElement e1 = PathElement::edge(ObjectId(21), dir_right, n1.id, n2.id);
const PathElement e1_back = PathElement::edge(e1.id, dir_left, n2.id, n1.id);

// The variables are printed as the letters a, b, x and y
const VarId a(0);
const VarId b(1);
const VarId x(23);
const VarId y(24);

// The path that has the given elements, each with one variable
PathBinding path(const std::vector<PathElement>& elements, const std::vector<VarId>& vars)
{
    PathBinding res;
    for (size_t i = 0; i < elements.size(); i++) {
        res.push_right(elements[i], vars[i]);
    }
    return res;
}

// The elements of a path and their variables, for example "n1{a} e1{x,y} n2{b}"
std::string to_string(const PathBinding& path)
{
    std::string res;
    for (auto& [element, vars] : path.elements) {
        res += res.empty() ? "" : " ";
        res += (element.is_edge ? "e" : "n") + std::to_string(element.id.id % 10) + "{";
        for (auto& var : vars) {
            res += res.back() == '{' ? "" : ",";
            res += static_cast<char>('a' + var.id);
        }
        res += "}";
    }
    return res;
}

bool differs(const std::string& test, const PathBinding& received, const std::string& expected)
{
    const auto received_str = to_string(received);
    if (received_str != expected) {
        std::cerr << test << ": received " << received_str << ", expected " << expected << "\n";
        return true;
    }
    return false;
}

// (a:n1)-[x:e1]-> · -[y:e1]->(b:n2): e1 is one edge with both variables
bool edge_edge()
{
    auto res = path({ n1, e1 }, { a, x });
    res.concat(path({ e1, n2 }, { y, b }));

    return differs("edge·edge", res, "n1{a} e1{x,y} n2{b}");
}

// (a:n1) · -[x:e1]->(b:n2): the edge starts at the node
bool node_edge()
{
    auto res = path({ n1 }, { a });
    res.concat(path({ e1, n2 }, { x, b }));

    return differs("node·edge", res, "n1{a} e1{x} n2{b}");
}

// (a:n1)-[x:e1]->(b:n2) · (b:n2): a variable that both sides bind is kept once
bool same_variable()
{
    auto res = path({ n1, e1, n2 }, { a, x, b });
    res.concat(path({ n2 }, { b }));

    return differs("same variable", res, "n1{a} e1{x} n2{b}");
}

// (y:n1) · (b:n1) · (x:n1) · (a:n1): the variables of an element are in order, however many it has
bool variable_order()
{
    auto res = path({ n1 }, { y });
    for (auto var : { b, x, a }) {
        res.concat(path({ n1 }, { var }));
    }

    // two sets of three that differ in their third variable are two sets
    auto first = path({ n1 }, { a });
    first.concat(path({ n1 }, { b }));
    auto second = first;
    first.concat(path({ n1 }, { x }));
    second.concat(path({ n1 }, { y }));
    if (first == second) {
        std::cerr << "variable order: n1{a,b,x} equals n1{a,b,y}\n";
        return true;
    }

    return differs("variable order", res, "n1{a,b,x,y}");
}

// The empty path is the identity
bool empty_path()
{
    auto res1 = path({ n1, e1, n2 }, { a, x, b });
    res1.concat(PathBinding());

    PathBinding res2;
    res2.concat(path({ n1, e1, n2 }, { a, x, b }));

    bool error = differs("path·empty", res1, "n1{a} e1{x} n2{b}");
    error |= differs("empty·path", res2, "n1{a} e1{x} n2{b}");
    return error;
}

// Whether the check of the edges that other adds to res is wrong
bool wrong_repeat(const PathBinding& res, const PathBinding& other, bool expected)
{
    if (res.repeats_edge_with(other) != expected) {
        std::cerr << to_string(res) << " · " << to_string(other) << ": expected "
                  << (expected ? "a repeated edge" : "no repeated edge") << "\n";
        return true;
    }
    return false;
}

// The edges that a path adds to a trail repeat one of the trail, or one another, either way round
bool added_edges()
{
    const auto trail = path({ n1, e1, n2 }, { a, x, b });

    bool error = wrong_repeat(trail, path({ n2, e1_back, n1 }, { b, y, a }), true);
    error |= wrong_repeat(path({ n1 }, { a }), path({ e1, n2, e1_back, n1 }, { x, b, y, a }), true);
    // the edge at which the two are joined is not added
    error |= wrong_repeat(path({ n1, e1 }, { a, x }), path({ e1, n2 }, { y, b }), false);
    // but an edge taken back over it is a repeat
    error |= wrong_repeat(path({ n1, e1 }, { a, x }), path({ e1, n2, e1_back, n1 }, { y, b, x, a }), true);
    return error;
}

// Returns true, and says which check it was, if the condition does not hold
bool fails(bool condition, const std::string& check)
{
    if (!condition) {
        std::cerr << "PathElement: " << check << "\n";
    }
    return !condition;
}

// Whether two elements differ and operator< puts them in an order
bool distinct(const PathElement& lhs, const PathElement& rhs)
{
    return lhs != rhs && (lhs < rhs) != (rhs < lhs);
}

// Two elements differ if their ids, their directions or their endpoints differ
bool path_element()
{
    // the two ways through a self-loop only differ in the direction
    const PathElement loop = PathElement::edge(ObjectId(23), dir_right, n1.id, n1.id);
    const PathElement loop_back = PathElement::edge(loop.id, dir_left, n1.id, n1.id);

    // the two ways through an undirected edge only differ in the endpoints
    const PathElement und = PathElement::edge(ObjectId(24), dir_undirected, n1.id, n2.id);
    const PathElement und_back = PathElement::edge(und.id, dir_undirected, n2.id, n1.id);

    bool error = fails(distinct(n1, n2), "two nodes differ");
    error |= fails(distinct(loop, loop_back), "the two ways through a self-loop differ");
    error |= fails(distinct(und, und_back), "the two ways through an undirected edge differ");
    return error;
}

int main()
{
    QueryContext ctx;
    QueryContext::set_query_ctx(&ctx);

    std::vector<TestFunction*> tests;

    tests.push_back(&edge_edge);
    tests.push_back(&node_edge);
    tests.push_back(&same_variable);
    tests.push_back(&variable_order);
    tests.push_back(&empty_path);
    tests.push_back(&added_edges);
    tests.push_back(&path_element);

    auto error = false;

    for (auto& test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error;
}
